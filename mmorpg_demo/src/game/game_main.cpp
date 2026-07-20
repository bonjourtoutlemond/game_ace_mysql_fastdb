#include "common/common.h"

#include <ace/Guard_T.h>
#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>
#include <ace/Thread_Mutex.h>

#include <map>
#include <memory>
#include <cctype>
#include <sstream>
#include <vector>

namespace {

struct Session {
    ACE_SOCK_Stream stream;
    ACE_Thread_Mutex write_mutex;
    std::string player;
    bool json_mode = false;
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

std::string json_escape(const std::string& value) {
    std::string out;
    for (const char ch : value) {
        switch (ch) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20) {
                    out += ' ';
                } else {
                    out += ch;
                }
                break;
        }
    }
    return out;
}

std::string json_string(const std::string& value) {
    return "\"" + json_escape(value) + "\"";
}

std::string json_error(const std::string& message) {
    return "{\"type\":\"error\",\"ok\":false,\"message\":" + json_string(message) + "}";
}

std::string json_ack(const std::string& type, const std::string& message) {
    return "{\"type\":" + json_string(type) + ",\"ok\":true,\"message\":" + json_string(message) + "}";
}

void skip_json_ws(const std::string& text, size_t& pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
}

bool parse_json_string_value(const std::string& text, size_t& pos, std::string& out) {
    skip_json_ws(text, pos);
    if (pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < text.size()) {
        const char ch = text[pos++];
        if (ch == '"') {
            return true;
        }
        if (ch == '\\' && pos < text.size()) {
            const char esc = text[pos++];
            switch (esc) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                default: out += esc; break;
            }
        } else {
            out += ch;
        }
    }
    return false;
}

bool parse_json_bare_value(const std::string& text, size_t& pos, std::string& out) {
    skip_json_ws(text, pos);
    const size_t begin = pos;
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}') {
        ++pos;
    }
    out = demo::trim(text.substr(begin, pos - begin));
    return !out.empty();
}

bool parse_json_object(const std::string& text, std::map<std::string, std::string>& out) {
    out.clear();
    size_t pos = 0;
    skip_json_ws(text, pos);
    if (pos >= text.size() || text[pos] != '{') {
        return false;
    }
    ++pos;

    while (pos < text.size()) {
        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }

        std::string key;
        if (!parse_json_string_value(text, pos, key)) {
            return false;
        }
        skip_json_ws(text, pos);
        if (pos >= text.size() || text[pos] != ':') {
            return false;
        }
        ++pos;

        std::string value;
        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == '"') {
            if (!parse_json_string_value(text, pos, value)) {
                return false;
            }
        } else if (!parse_json_bare_value(text, pos, value)) {
            return false;
        }
        out[key] = value;

        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }
    }
    return false;
}

std::string json_field(const std::map<std::string, std::string>& object, const std::string& name) {
    const auto it = object.find(name);
    return it == object.end() ? std::string{} : it->second;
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

bool check_friend(State& state, const std::string& player, const std::string& target, std::string& error) {
    std::string response;
    if (!demo::request_line(state.inter, "IS_FRIEND " + player + " " + target, &response)) {
        error = "ERR inter offline";
        return false;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() >= 3 && parts[0] == "OK" && parts[1] == "FRIEND" && parts[2] == "YES") {
        return true;
    }

    error = "ERR not friend with " + target + ", add friend first";
    return false;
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

    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(state, session->player, target, error)) {
            safe_send(session, error);
            return;
        }
    }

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

void friend_add(State& state, const std::shared_ptr<Session>& session, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }
    if (parts.size() < 3) {
        safe_send(session, "ERR usage: friend add <target>");
        return;
    }

    const std::string target = parts[2];
    if (target == session->player) {
        safe_send(session, "ERR cannot add yourself");
        return;
    }

    std::string exist_resp;
    if (!demo::request_line(state.dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        safe_send(session, "ERR dbcache offline");
        return;
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        safe_send(session, "ERR player not found: " + target);
        return;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_ADD " + session->player + " " + target, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

void friend_list(State& state, const std::shared_ptr<Session>& session) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_LIST " + session->player, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

bool json_login(State& state, const std::shared_ptr<Session>& session, const std::string& player) {
    if (player.empty()) {
        safe_send(session, json_error("missing field: name"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "LOGIN " + player, &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        safe_send(session, json_error("login failed: " + response));
        return true;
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
    os << "{\"type\":\"login\",\"ok\":true,\"name\":" << json_string(player)
       << ",\"level\":" << parts[3]
       << ",\"exp\":" << parts[4]
       << ",\"game\":" << json_string(state.game_id) << "}";
    safe_send(session, os.str());
    return true;
}

bool json_friend_add(State& state, const std::shared_ptr<Session>& session, const std::string& target) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }
    if (target.empty()) {
        safe_send(session, json_error("missing field: target"));
        return true;
    }
    if (target == session->player) {
        safe_send(session, json_error("cannot add yourself"));
        return true;
    }

    std::string exist_resp;
    if (!demo::request_line(state.dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        safe_send(session, json_error("player not found: " + target));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_ADD " + session->player + " " + target, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }
    safe_send(session, "{\"type\":\"friend_added\",\"ok\":true,\"target\":" + json_string(target) + "}");
    return true;
}

bool json_friend_list(State& state, const std::shared_ptr<Session>& session) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_LIST " + session->player, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "FRIENDS") {
        safe_send(session, json_error("friend list failed: " + response));
        return true;
    }

    const int count = demo::parse_int(parts[2].c_str(), 0);
    std::ostringstream os;
    os << "{\"type\":\"friend_list\",\"ok\":true,\"friends\":[";
    for (int i = 0; i < count; ++i) {
        const size_t index = static_cast<size_t>(3 + i);
        if (index >= parts.size()) {
            break;
        }
        if (i > 0) {
            os << ",";
        }
        os << json_string(parts[index]);
    }
    os << "]}";
    safe_send(session, os.str());
    return true;
}

bool json_list_players(State& state, const std::shared_ptr<Session>& session, int offset, int limit) {
    if (limit <= 0 || limit > 50) {
        limit = 10;
    }
    if (offset < 0) {
        offset = 0;
    }

    std::string response;
    const std::string request = "LIST_PLAYERS " + std::to_string(offset) + " " + std::to_string(limit);
    if (!demo::request_line(state.dbcache, request, &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "LIST") {
        safe_send(session, json_error("list players failed: " + response));
        return true;
    }

    const int count = demo::parse_int(parts[2].c_str(), 0);
    std::ostringstream os;
    os << "{\"type\":\"player_list\",\"ok\":true,\"offset\":" << offset << ",\"players\":[";
    for (int i = 0; i < count; ++i) {
        const size_t base = static_cast<size_t>(3 + i * 2);
        if (base + 1 >= parts.size()) {
            break;
        }
        if (i > 0) {
            os << ",";
        }
        os << "{\"name\":" << json_string(parts[base]) << ",\"level\":" << parts[base + 1] << "}";
    }
    os << "]}";
    safe_send(session, os.str());
    return true;
}

bool json_social(State& state, const std::shared_ptr<Session>& session, const std::string& verb, const std::string& target, const std::string& body) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }
    if (target.empty()) {
        safe_send(session, json_error("missing field: target"));
        return true;
    }
    if (body.empty()) {
        safe_send(session, json_error("missing field: message"));
        return true;
    }

    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(state, session->player, target, error)) {
            safe_send(session, json_error(error));
            return true;
        }
    }

    std::string response;
    const std::string request = "ROUTE_" + verb + " " + session->player + " " + target + " " + body;
    if (!demo::request_line(state.inter, request, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }
    safe_send(session, json_ack("route", response));
    return true;
}

bool json_add_exp(State& state, const std::shared_ptr<Session>& session, int amount) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "ADD_EXP " + session->player + " " + std::to_string(amount), &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() >= 5 && parts[0] == "OK" && parts[1] == "PLAYER") {
        std::ostringstream os;
        os << "{\"type\":\"player\",\"ok\":true,\"name\":" << json_string(parts[2])
           << ",\"level\":" << parts[3] << ",\"exp\":" << parts[4] << "}";
        safe_send(session, os.str());
    } else {
        safe_send(session, json_ack("player", response));
    }
    return true;
}

bool handle_json_command(State& state, const std::shared_ptr<Session>& session, const std::string& line) {
    session->json_mode = true;
    std::map<std::string, std::string> object;
    if (!parse_json_object(line, object)) {
        safe_send(session, json_error("bad json object"));
        return true;
    }

    const std::string cmd = json_field(object, "cmd");
    if (cmd == "quit") {
        safe_send(session, "{\"type\":\"bye\",\"ok\":true}");
        return false;
    }
    if (cmd == "login") {
        return json_login(state, session, json_field(object, "name"));
    }
    if (cmd == "friend_add") {
        return json_friend_add(state, session, json_field(object, "target"));
    }
    if (cmd == "friend_list") {
        return json_friend_list(state, session);
    }
    if (cmd == "list_players") {
        const int offset = demo::parse_int(json_field(object, "offset").c_str(), 0);
        const int limit = demo::parse_int(json_field(object, "limit").c_str(), 10);
        return json_list_players(state, session, offset, limit);
    }
    if (cmd == "say") {
        return json_social(state, session, "CHAT", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "team") {
        return json_social(state, session, "TEAM", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "guild") {
        return json_social(state, session, "GUILD", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "exp") {
        return json_add_exp(state, session, demo::parse_int(json_field(object, "amount").c_str(), 10));
    }

    safe_send(session, json_error("unknown cmd: " + cmd));
    return true;
}

void handle_client(State& state, const std::shared_ptr<Session>& session) {
    safe_send(session, "hello from " + state.game_id + ". commands: login <name>, say <target> <msg>, friend add <name>, friend list, exp [n], quit");

    std::string line;
    while (demo::recv_line(session->stream, line)) {
        line = demo::trim(line);
        if (line.empty()) {
            continue;
        }
        if (!line.empty() && line.front() == '{') {
            if (!handle_json_command(state, session, line)) {
                break;
            }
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
        } else if (parts[0] == "friend" && parts.size() >= 2) {
            if (parts[1] == "add") {
                friend_add(state, session, parts);
            } else if (parts[1] == "list") {
                friend_list(state, session);
            } else {
                safe_send(session, "ERR usage: friend add <target> | friend list");
            }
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

    if (target->json_mode) {
        const char* type = "message";
        if (verb == "DELIVER_CHAT") {
            type = "chat";
        } else if (verb == "DELIVER_TEAM") {
            type = "team";
        } else if (verb == "DELIVER_GUILD") {
            type = "guild";
        }
        safe_send(target, "{\"type\":\"" + std::string(type) + "\",\"from\":" +
                          json_string(from) + ",\"message\":" + json_string(body) + "}");
    } else if (verb == "DELIVER_CHAT") {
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
