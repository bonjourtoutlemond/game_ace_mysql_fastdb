#include "common/common.h"

#include <ace/Guard_T.h>
#include <ace/Thread_Manager.h>
#include <ace/Thread_Mutex.h>

#include <map>
#include <memory>
#include <set>
#include <sstream>

namespace {

struct GameInfo {
    std::string id;
    demo::Endpoint endpoint;
};

struct State {
    demo::Endpoint dbcache{"127.0.0.1", 9000};
    ACE_Thread_Mutex mutex;
    std::map<std::string, GameInfo> games;
    std::map<std::string, std::string> player_game;
    std::map<std::string, std::set<std::string>> friends;
};

bool are_friends_locked(State& state, const std::string& a, const std::string& b) {
    const auto it = state.friends.find(a);
    return it != state.friends.end() && it->second.count(b) != 0;
}

void cache_friend_locked(State& state, const std::string& a, const std::string& b) {
    state.friends[a].insert(b);
    state.friends[b].insert(a);
}

std::string route_to_game(State& state, const std::string& verb, const std::vector<std::string>& parts) {
    if (parts.size() < 4) {
        return "ERR bad route command";
    }

    const std::string& from = parts[1];
    const std::string& to = parts[2];
    const std::string body = demo::join_from(parts, 3);

    GameInfo target;
    {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        const auto owner_it = state.player_game.find(to);
        if (owner_it == state.player_game.end()) {
            return "ERR target offline " + to;
        }
        const auto game_it = state.games.find(owner_it->second);
        if (game_it == state.games.end()) {
            return "ERR target game missing " + owner_it->second;
        }
        target = game_it->second;
    }

    const std::string deliver = "DELIVER_" + verb + " " + from + " " + to + " " + body;
    std::string response;
    if (!demo::request_line(target.endpoint, deliver, &response)) {
        return "ERR deliver failed " + target.id;
    }
    return "OK ROUTED " + target.id + " " + response;
}

std::string add_friend(State& state, const std::vector<std::string>& parts) {
    if (parts.size() < 3) {
        return "ERR usage FRIEND_ADD <player> <target>";
    }
    const std::string& player = parts[1];
    const std::string& target = parts[2];
    if (player == target) {
        return "ERR cannot add yourself";
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "FRIEND_ADD " + player + " " + target, &response)) {
        return "ERR dbcache offline";
    }

    const auto resp_parts = demo::split_ws(response);
    if (!resp_parts.empty() && resp_parts[0] == "OK") {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        cache_friend_locked(state, player, target);
    }
    return response;
}

std::string list_friends(State& state, const std::vector<std::string>& parts) {
    if (parts.size() < 2) {
        return "ERR usage FRIEND_LIST <player>";
    }

    const std::string player = parts[1];
    std::string response;
    if (!demo::request_line(state.dbcache, "FRIEND_LIST " + player, &response)) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        const auto it = state.friends.find(player);
        std::ostringstream os;
        os << "OK FRIENDS " << (it == state.friends.end() ? 0 : static_cast<int>(it->second.size()));
        if (it != state.friends.end()) {
            for (const auto& name : it->second) {
                os << " " << name;
            }
        }
        return os.str();
    }

    const auto db_parts = demo::split_ws(response);
    if (db_parts.size() >= 3 && db_parts[0] == "OK" && db_parts[1] == "FRIENDS") {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        state.friends[player].clear();
        const int count = demo::parse_int(db_parts[2].c_str(), 0);
        for (int i = 0; i < count; ++i) {
            const size_t index = static_cast<size_t>(3 + i);
            if (index >= db_parts.size()) {
                break;
            }
            cache_friend_locked(state, player, db_parts[index]);
        }
    }
    return response;
}

std::string is_friend(State& state, const std::vector<std::string>& parts) {
    if (parts.size() < 3) {
        return "ERR usage IS_FRIEND <player> <target>";
    }

    {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        if (are_friends_locked(state, parts[1], parts[2])) {
            return "OK FRIEND YES";
        }
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "IS_FRIEND " + parts[1] + " " + parts[2], &response)) {
        return "ERR dbcache offline";
    }

    const auto resp_parts = demo::split_ws(response);
    if (resp_parts.size() >= 3 && resp_parts[0] == "OK" && resp_parts[1] == "FRIEND" && resp_parts[2] == "YES") {
        ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
        cache_friend_locked(state, parts[1], parts[2]);
    }
    return response;
}

void handle_client(State& state, ACE_SOCK_Stream& stream) {
    std::string line;
    if (!demo::recv_line(stream, line)) {
        stream.close();
        return;
    }

    const auto parts = demo::split_ws(line, 5);
    std::string response = "ERR unknown command";

    if (parts.empty()) {
        response = "ERR empty command";
    } else if (parts[0] == "PING") {
        response = "OK PONG";
    } else if (parts[0] == "GAME_REGISTER" && parts.size() >= 4) {
        GameInfo game;
        game.id = parts[1];
        game.endpoint.host = parts[2];
        game.endpoint.port = static_cast<uint16_t>(demo::parse_int(parts[3].c_str(), 0));
        {
            ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
            state.games[game.id] = game;
        }
        demo::log("inter", "registered " + game.id + " at " + game.endpoint.host + ":" + std::to_string(game.endpoint.port));
        response = "OK GAME_REGISTERED";
    } else if (parts[0] == "PLAYER_ONLINE" && parts.size() >= 3) {
        {
            ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
            state.player_game[parts[1]] = parts[2];
        }
        demo::log("inter", "player online " + parts[1] + " via " + parts[2]);
        response = "OK PLAYER_ONLINE";
    } else if (parts[0] == "PLAYER_OFFLINE" && parts.size() >= 2) {
        {
            ACE_Guard<ACE_Thread_Mutex> guard(state.mutex);
            state.player_game.erase(parts[1]);
        }
        response = "OK PLAYER_OFFLINE";
    } else if (parts[0] == "FRIEND_ADD") {
        response = add_friend(state, parts);
    } else if (parts[0] == "FRIEND_LIST") {
        response = list_friends(state, parts);
    } else if (parts[0] == "IS_FRIEND") {
        response = is_friend(state, parts);
    } else if (parts[0] == "ROUTE_CHAT") {
        response = route_to_game(state, "CHAT", parts);
    } else if (parts[0] == "ROUTE_TEAM") {
        response = route_to_game(state, "TEAM", parts);
    } else if (parts[0] == "ROUTE_GUILD") {
        response = route_to_game(state, "GUILD", parts);
    }

    demo::send_line(stream, response);
    stream.close();
}

struct ClientArg {
    State* state;
    ACE_SOCK_Stream stream;
};

ACE_THR_FUNC_RETURN client_thread(void* arg) {
    std::unique_ptr<ClientArg> client(static_cast<ClientArg*>(arg));
    handle_client(*client->state, client->stream);
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    uint16_t port = 7000;
    State state;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<uint16_t>(demo::parse_int(argv[++i], port));
        } else if (arg == "--db-host" && i + 1 < argc) {
            state.dbcache.host = argv[++i];
        } else if (arg == "--db-port" && i + 1 < argc) {
            state.dbcache.port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.dbcache.port));
        }
    }

    ACE_INET_Addr listen_addr(port);
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log("inter", "listen failed on port " + std::to_string(port));
        return 2;
    }

    demo::log("inter", "listening on 127.0.0.1:" + std::to_string(port));
    while (true) {
        auto* arg = new ClientArg{&state, ACE_SOCK_Stream{}};
        if (acceptor.accept(arg->stream) == 0) {
            ACE_Thread_Manager::instance()->spawn(client_thread, arg);
        } else {
            delete arg;
        }
    }
}
