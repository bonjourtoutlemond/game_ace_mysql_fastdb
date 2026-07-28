#include "common/common.h"

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct GameInfo {
    std::string id;
    demo::Endpoint endpoint;
};

struct State {
    demo::Endpoint dbcache{"127.0.0.1", 9000};
    std::mutex mutex;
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
        std::lock_guard<std::mutex> guard(state.mutex);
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
        std::lock_guard<std::mutex> guard(state.mutex);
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
        std::lock_guard<std::mutex> guard(state.mutex);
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
        std::lock_guard<std::mutex> guard(state.mutex);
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
        std::lock_guard<std::mutex> guard(state.mutex);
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
        std::lock_guard<std::mutex> guard(state.mutex);
        cache_friend_locked(state, parts[1], parts[2]);
    }
    return response;
}

std::string handle_request(State& state, const std::string& line) {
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
            std::lock_guard<std::mutex> guard(state.mutex);
            state.games[game.id] = game;
        }
        LOG_SVC_INF("inter", "registered %s at %s:%u",
                    game.id.c_str(), game.endpoint.host.c_str(), static_cast<unsigned>(game.endpoint.port));
        response = "OK GAME_REGISTERED";
    } else if (parts[0] == "PLAYER_ONLINE" && parts.size() >= 3) {
        {
            std::lock_guard<std::mutex> guard(state.mutex);
            state.player_game[parts[1]] = parts[2];
        }
        LOG_SVC_INF("inter", "player online %s via %s", parts[1].c_str(), parts[2].c_str());
        response = "OK PLAYER_ONLINE";
    } else if (parts[0] == "PLAYER_OFFLINE" && parts.size() >= 2) {
        {
            std::lock_guard<std::mutex> guard(state.mutex);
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

    return response;
}

void start_accept(demo::TcpAcceptor& acceptor, State& state) {
    // socket 用 shared_ptr 临时持有，是因为 async_accept 返回后当前函数已经结束；
    // 如果 socket 是局部变量，真正连接到达时回调会访问已经析构的对象。
    auto socket = std::make_shared<demo::Tcp::socket>(acceptor.acceptor().get_executor());
    // async_accept 把“等待新 TCP 连接”注册到 Reactor。
    // 没有连接时线程睡眠；连接到达后，io_context::run() 调用这个回调。
    acceptor.acceptor().async_accept(*socket, [&acceptor, &state, socket](const boost::system::error_code& ec) {
        if (!ec) {
            auto conn = std::make_shared<demo::AsyncLineConnection>(std::move(*socket));
            // inter_server 是内部短连接 RPC：读一行请求，写一行响应，然后关闭连接。
            conn->start([&state](const demo::AsyncLineConnection::Ptr& c, const std::string& line) {
                c->send_line_and_close(handle_request(state, line));
                return true;
            });
        } else {
            LOG_SVC_ERR("asio", "inter async_accept failed: %s", ec.message().c_str());
        }
        // Asio 的一次 async_accept 只接收一个连接。要让服务器持续监听，必须在回调里重新注册下一次 accept。
        // 这不是递归占用栈：下一次 start_accept 只是登记异步操作，真正回调要等未来事件到达。
        start_accept(acceptor, state);
    });
}

}  // namespace

int main(int argc, char* argv[]) 
{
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

    demo::CDemoBoostAsioReactor reactor;
    // TcpAcceptor 绑定到 Reactor 的 io_context；后续 accept/read/write 全部由 io_context.run() 分发。
    demo::TcpAcceptor acceptor(reactor.io());
    if (!acceptor.open(port, 64)) {
        LOG_SVC_ERR("inter", "listen failed on port %u", static_cast<unsigned>(port));
        return 2;
    }

    LOG_SVC_INF("inter", "reactor listening on 0.0.0.0:%u", static_cast<unsigned>(port));
    start_accept(acceptor, state);
    reactor.run();
    return 0;
}
