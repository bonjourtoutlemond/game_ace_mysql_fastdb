#include "common.h"

#include <ace/Guard_T.h>
#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>
#include <ace/Thread_Mutex.h>

#include <map>
#include <memory>
#include <sstream>

namespace {

struct Session {
    ACE_SOCK_Stream stream;
    ACE_Thread_Mutex write_mutex;
    std::string player;
};

struct State {
    std::string game_id = "game1";
    std::string public_host = "127.0.0.1";
    uint16_t client_port = 5001;
    uint16_t intra_port = 6001;
    demo::Endpoint inter{"127.0.0.1", 7000};
    demo::Endpoint dbcache{"127.0.0.1", 9000};

    ACE_Thread_Mutex sessions_mutex;
    std::map<std::string, std::shared_ptr<Session>> sessions;
};

bool safe_send(const std::shared_ptr<Session>& session, const std::string& line) {
    ACE_Guard<ACE_Thread_Mutex> guard(session->write_mutex);
    return demo::send_line(session->stream, line);
}

void publish_online(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_ONLINE " + player + " " + state.game_id, &response);
}

void publish_offline(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_OFFLINE " + player, &response);
}

bool login_player(State& state, const std::shared_ptr<Session>& session, const std::string& player) {
    std::string response;
    if (!demo::request_line(state.dbcache, "LOGIN " + player, &response)) {
        safe_send(session, "ERR dbcache offline");
        return false;
    }
    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        safe_send(session, "ERR login failed: " + response);
        return false;
    }

    {
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        if (!session->player.empty()) {
            state.sessions.erase(session->player);
        }
        session->player = player;
        state.sessions[player] = session;
    }
    publish_online(state, player);

    std::ostringstream os;
    os << "OK login " << player << " level=" << parts[3] << " exp=" << parts[4]
       << " game=" << state.game_id;
    safe_send(session, os.str());
    return true;
}

void route_social(State& state, const std::shared_ptr<Session>& session, const std::string& verb, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }
    if (parts.size() < 3) {
        safe_send(session, "ERR usage: say|team|guild <target> <message>");
        return;
    }
    const std::string target = parts[1];
    const std::string body = demo::join_from(parts, 2);
    std::string response;
    const std::string request = "ROUTE_" + verb + " " + session->player + " " + target + " " + body;
    if (!demo::request_line(state.inter, request, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

void add_exp(State& state, const std::shared_ptr<Session>& session, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }
    const int amount = parts.size() >= 2 ? demo::parse_int(parts[1].c_str(), 10) : 10;
    std::string response;
    if (!demo::request_line(state.dbcache, "ADD_EXP " + session->player + " " + std::to_string(amount), &response)) {
        safe_send(session, "ERR dbcache offline");
        return;
    }
    safe_send(session, response);
}

void handle_client(State& state, const std::shared_ptr<Session>& session) {
    safe_send(session, "hello from " + state.game_id + ". commands: login <name>, say <target> <msg>, team <target> <msg>, guild <target> <msg>, exp [n], quit");

    std::string line;
    while (demo::recv_line(session->stream, line)) {
        line = demo::trim(line);
        if (line.empty()) {
            continue;
        }
        const auto parts = demo::split_ws(line, 4);
        if (parts[0] == "quit") {
            safe_send(session, "bye");
            break;
        } else if (parts[0] == "login" && parts.size() >= 2) {
            login_player(state, session, parts[1]);
        } else if (parts[0] == "say") {
            route_social(state, session, "CHAT", parts);
        } else if (parts[0] == "team") {
            route_social(state, session, "TEAM", parts);
        } else if (parts[0] == "guild") {
            route_social(state, session, "GUILD", parts);
        } else if (parts[0] == "exp") {
            add_exp(state, session, parts);
        } else {
            safe_send(session, "ERR unknown command");
        }
    }

    std::string old_player;
    {
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        old_player = session->player;
        if (!old_player.empty()) {
            state.sessions.erase(old_player);
            session->player.clear();
        }
    }
    if (!old_player.empty()) {
        publish_offline(state, old_player);
    }
    session->stream.close();
}

struct ClientArg {
    State* state;
    std::shared_ptr<Session> session;
};

ACE_THR_FUNC_RETURN client_thread(void* arg) {
    std::unique_ptr<ClientArg> client(static_cast<ClientArg*>(arg));
    handle_client(*client->state, client->session);
    return 0;
}

void handle_inter_delivery(State& state, ACE_SOCK_Stream& stream) {
    std::string line;
    if (!demo::recv_line(stream, line)) {
        stream.close();
        return;
    }
    const auto parts = demo::split_ws(line, 4);
    if (parts.size() < 4) {
        demo::send_line(stream, "ERR bad delivery");
        stream.close();
        return;
    }

    const std::string verb = parts[0];
    const std::string from = parts[1];
    const std::string to = parts[2];
    const std::string body = parts[3];

    std::shared_ptr<Session> target;
    {
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        const auto it = state.sessions.find(to);
        if (it != state.sessions.end()) {
            target = it->second;
        }
    }

    if (!target) {
        demo::send_line(stream, "ERR player not on this game");
        stream.close();
        return;
    }

    if (verb == "DELIVER_CHAT") {
        safe_send(target, "[chat] " + from + ": " + body);
    } else if (verb == "DELIVER_TEAM") {
        safe_send(target, "[team] invite from " + from + ": " + body);
    } else if (verb == "DELIVER_GUILD") {
        safe_send(target, "[guild] " + from + ": " + body);
    } else {
        safe_send(target, "[inter] " + from + ": " + body);
    }

    demo::send_line(stream, "OK DELIVERED");
    stream.close();
}

struct InterArg {
    State* state;
    ACE_SOCK_Stream stream;
};

ACE_THR_FUNC_RETURN inter_connection_thread(void* arg) {
    std::unique_ptr<InterArg> client(static_cast<InterArg*>(arg));
    handle_inter_delivery(*client->state, client->stream);
    return 0;
}

ACE_THR_FUNC_RETURN inter_listener_thread(void* arg) {
    auto* state = static_cast<State*>(arg);
    ACE_INET_Addr listen_addr(state->intra_port);
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log(state->game_id, "inter-listen failed on port " + std::to_string(state->intra_port));
        return 0;
    }
    demo::log(state->game_id, "inter-listening on " + std::to_string(state->intra_port));

    while (true) {
        auto* client = new InterArg{state, ACE_SOCK_Stream{}};
        if (acceptor.accept(client->stream) == 0) {
            ACE_Thread_Manager::instance()->spawn(inter_connection_thread, client);
        } else {
            delete client;
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    State state;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--id" && i + 1 < argc) {
            state.game_id = argv[++i];
        } else if (arg == "--client-port" && i + 1 < argc) {
            state.client_port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.client_port));
        } else if (arg == "--intra-port" && i + 1 < argc) {
            state.intra_port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.intra_port));
        } else if (arg == "--inter-port" && i + 1 < argc) {
            state.inter.port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.inter.port));
        } else if (arg == "--db-port" && i + 1 < argc) {
            state.dbcache.port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.dbcache.port));
        }
    }

    ACE_Thread_Manager::instance()->spawn(inter_listener_thread, &state);
    ACE_OS::sleep(1);

    std::string response;
    const std::string register_cmd = "GAME_REGISTER " + state.game_id + " " + state.public_host + " " + std::to_string(state.intra_port);
    if (!demo::request_line(state.inter, register_cmd, &response)) {
        demo::log(state.game_id, "warning: inter register failed, start inter_server first");
    } else {
        demo::log(state.game_id, "registered to inter: " + response);
    }

    ACE_INET_Addr listen_addr(state.client_port);
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log(state.game_id, "client-listen failed on port " + std::to_string(state.client_port));
        return 2;
    }

    demo::log(state.game_id, "client-listening on 127.0.0.1:" + std::to_string(state.client_port));
    while (true) {
        auto session = std::make_shared<Session>();
        if (acceptor.accept(session->stream) == 0) {
            auto* arg = new ClientArg{&state, session};
            ACE_Thread_Manager::instance()->spawn(client_thread, arg);
        }
    }
}

