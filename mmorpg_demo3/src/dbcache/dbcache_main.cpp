#include "common.h"
#include "redis_cache.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct State {
    demo::RedisCache cache;
    demo::MysqlStore mysql;
    std::mutex storage_mutex;
    std::atomic<bool> running{true};
    int flush_sec = 5;
};

std::string player_line(const demo::PlayerRecord& player) {
    std::ostringstream os;
    os << "OK PLAYER " << player.name << " " << player.level << " " << player.exp;
    return os.str();
}

void flush_loop(State* state) {
    LOG_ASIO("dbcache flush loop started");
    while (state->running.load()) {
        std::this_thread::sleep_for(std::chrono::seconds(state->flush_sec));
        std::lock_guard<std::mutex> guard(state->storage_mutex);
        const int n = state->cache.flush_dirty(state->mysql);
        if (n > 0) {
            LOG_SVC_INF("dbcache", "flushed dirty players to MySQL: %d", n);
        }
    }
}

std::string handle_request(State& state, const std::string& line) {
    const auto parts = demo::split_ws(line, 4);
    if (parts.empty()) {
        return "ERR empty command";
    }
    if (parts[0] == "PING") {
        return "OK PONG";
    }
    if (parts[0] == "LOGIN" && parts.size() >= 2) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        demo::PlayerRecord player;
        if (state.cache.login(parts[1], state.mysql, player)) {
            return player_line(player);
        }
        return "ERR mysql " + state.mysql.last_error();
    }
    if (parts[0] == "ADD_EXP" && parts.size() >= 3) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        demo::PlayerRecord player;
        if (!state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player)) {
            state.cache.login(parts[1], state.mysql, player);
            state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player);
        }
        return player_line(player);
    }
    if (parts[0] == "FLUSH") {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        const int n = state.cache.flush_dirty(state.mysql);
        return "OK FLUSHED " + std::to_string(n);
    }
    if (parts[0] == "LIST_PLAYERS" && parts.size() >= 3) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        const int offset = demo::parse_int(parts[1].c_str(), 0);
        const int limit = demo::parse_int(parts[2].c_str(), 10);
        std::vector<demo::PlayerRecord> players;
        const int n = state.mysql.list_players(offset, limit, players);
        std::ostringstream os;
        os << "OK LIST " << n;
        for (const auto& p : players) {
            os << " " << p.name << " " << p.level;
        }
        return os.str();
    }
    if (parts[0] == "PLAYER_EXISTS" && parts.size() >= 2) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        return state.mysql.player_exists(parts[1]) ? "OK EXISTS 1" : "OK EXISTS 0";
    }
    if (parts[0] == "FRIEND_ADD" && parts.size() >= 3) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        if (!state.mysql.player_exists(parts[1]) || !state.mysql.player_exists(parts[2])) {
            return "ERR player not found";
        }
        if (state.mysql.add_friendship(parts[1], parts[2])) {
            return "OK FRIEND_ADDED " + parts[2];
        }
        return "ERR mysql " + state.mysql.last_error();
    }
    if (parts[0] == "FRIEND_LIST" && parts.size() >= 2) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        std::vector<std::string> friends;
        const int n = state.mysql.list_friends(parts[1], friends);
        std::ostringstream os;
        os << "OK FRIENDS " << n;
        for (const auto& name : friends) {
            os << " " << name;
        }
        return os.str();
    }
    if (parts[0] == "IS_FRIEND" && parts.size() >= 3) {
        std::lock_guard<std::mutex> guard(state.storage_mutex);
        return state.mysql.are_friends(parts[1], parts[2]) ? "OK FRIEND YES" : "OK FRIEND NO";
    }

    return "ERR unknown command";
}

void start_accept(demo::TcpAcceptor& acceptor, State& state) {
    // 为本次 accept 准备一个 socket，并用 shared_ptr 延长生命周期到 async_accept 回调结束。
    // accept 成功后，socket 的所有权会 move 给 AsyncLineConnection。
    auto socket = std::make_shared<demo::Tcp::socket>(acceptor.acceptor().get_executor());
    // dbcache 的网络入口也跑在 Reactor 上：async_accept 只登记兴趣事件，不创建连接线程。
    acceptor.acceptor().async_accept(*socket, [&acceptor, &state, socket](const boost::system::error_code& ec) {
        if (!ec) {
            auto conn = std::make_shared<demo::AsyncLineConnection>(std::move(*socket));
            // 一条内部短连接只处理一行命令。业务可能访问 MySQL/Redis，因此仍用 storage_mutex 串行保护存储状态。
            conn->start([&state](const demo::AsyncLineConnection::Ptr& c, const std::string& line) {
                c->send_line_and_close(handle_request(state, line));
                return true;
            });
        } else {
            LOG_SVC_ERR("asio", "dbcache async_accept failed: %s", ec.message().c_str());
        }
        // 继续登记下一次 accept，形成“一个连接完成 -> 处理 -> 重新监听”的异步循环。
        // 只要 acceptor 和 reactor 还活着，服务就会持续接收内部 RPC 连接。
        start_accept(acceptor, state);
    });
}

}  // namespace

int main(int argc, char* argv[]) 
{
    uint16_t port = 9000;
    std::string redis_host = "127.0.0.1";
    uint16_t redis_port = 6379;
    std::string redis_prefix = "asio:mmorpg3:";
    int flush_sec = 5;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<uint16_t>(demo::parse_int(argv[++i], port));
        } else if (arg == "--redis-host" && i + 1 < argc) {
            redis_host = argv[++i];
        } else if (arg == "--redis-port" && i + 1 < argc) {
            redis_port = static_cast<uint16_t>(demo::parse_int(argv[++i], redis_port));
        } else if (arg == "--redis-prefix" && i + 1 < argc) {
            redis_prefix = argv[++i];
        } else if (arg == "--flush-sec" && i + 1 < argc) {
            flush_sec = demo::parse_int(argv[++i], flush_sec);
        }
    }

    State state;
    state.flush_sec = flush_sec;
    if (!state.mysql.connect_from_env() || !state.mysql.ensure_schema()) {
        LOG_SVC_ERR("dbcache", "MySQL connect/schema failed: %s", state.mysql.last_error().c_str());
        return 2;
    }
    if (!state.cache.open(redis_host, redis_port, redis_prefix)) {
        LOG_SVC_ERR("dbcache", "Redis open failed: %s", state.cache.last_error().c_str());
        return 3;
    }

    std::thread(flush_loop, &state).detach();

    demo::CDemoBoostAsioReactor reactor;
    demo::TcpAcceptor acceptor(reactor.io());
    if (!acceptor.open(port, 64)) {
        LOG_SVC_ERR("dbcache", "listen failed on port %u", static_cast<unsigned>(port));
        return 4;
    }

    LOG_SVC_INF("dbcache", "reactor listening on 0.0.0.0:%u", static_cast<unsigned>(port));
    start_accept(acceptor, state);
    reactor.run();
    return 0;
}
