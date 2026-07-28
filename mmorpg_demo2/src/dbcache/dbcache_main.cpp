#include "common.h"
#include "redis_cache.h"

// dbcache 进程用到的 ACE 组件：
//   - ACE_Guard_T.h       ：RAII 锁守卫
//   - ACE_OS_NS_unistd.h  ：跨平台 sleep（ACE_OS::sleep）
//   - ACE_Thread_Manager.h：线程管理器，可创建/等待后台工作线程
//   - ACE_Thread_Mutex.h  ：线程互斥量，保护"缓存+MySQL"临界区
#include <ace/Guard_T.h>
#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>
#include <ace/Thread_Mutex.h>

#include <atomic>
#include <memory>
#include <sstream>

namespace {

struct State {
    demo::RedisCache cache;
    demo::MysqlStore mysql;
    // ACE_Thread_Mutex：保证 LOGIN/ADD_EXP/FLUSH/LIST 等请求与 flush_loop 后台线程
    // 不会同时碰到 Redis/MySQL，避免"读-改-写"与周期写回并发交错。
    ACE_Thread_Mutex storage_mutex;
    std::atomic<bool> running{true};
    int flush_sec = 5;
};

std::string player_line(const demo::PlayerRecord& player) {
    std::ostringstream os;
    os << "OK PLAYER " << player.name << " " << player.level << " " << player.exp;
    return os.str();
}

// flush_loop：由 ACE_Thread_Manager 派生的后台线程，周期性把 Redis 中的 dirty 玩家写回 MySQL。
ACE_THR_FUNC_RETURN flush_loop(void* arg) {
    auto* state = static_cast<State*>(arg);
    LOG_ACE("dbcache flush_loop 由 ACE_Thread_Manager 创建；线程内用 ACE_OS::sleep 周期等待，用 ACE_Guard 保护缓存和 MySQL 写回");
    while (state->running.load()) {
        // ACE_OS::sleep：跨平台休眠 flush_sec 秒（对应 POSIX sleep / Windows Sleep）。
        ACE_OS::sleep(state->flush_sec);
        LOG_ACE_DBG("ACE_OS::sleep 返回，准备进入 ACE_Guard<ACE_Thread_Mutex> 临界区刷新 dirty 玩家");
        // 进入临界区：持有 storage_mutex，期间其它请求线程被阻塞在各自的 ACE_Guard 上。
        ACE_Guard<ACE_Thread_Mutex> guard(state->storage_mutex);
        const int n = state->cache.flush_dirty(state->mysql);
        if (n > 0) {
            demo::log("dbcache", "flushed dirty players to MySQL: " + std::to_string(n));
        }
    }
    return 0;
}

void handle_client(State& state, ACE_SOCK_Stream& stream) {
    std::string line;
    if (!demo::recv_line(stream, line)) {
        stream.close();
        return;
    }
    const auto parts = demo::split_ws(line, 4);
    if (parts.empty()) {
        demo::send_line(stream, "ERR empty command");
    } else if (parts[0] == "PING") {
        demo::send_line(stream, "OK PONG");
    } else if (parts[0] == "LOGIN" && parts.size() >= 2) {
        LOG_ACE_DBG("dbcache 使用 ACE_Guard<ACE_Thread_Mutex> 保护 LOGIN：Redis 缓存和 MySQL 访问在临界区内串行执行");
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        demo::PlayerRecord player;
        if (state.cache.login(parts[1], state.mysql, player)) {
            demo::send_line(stream, player_line(player));
        } else {
            demo::send_line(stream, "ERR mysql " + state.mysql.last_error());
        }
    } else if (parts[0] == "ADD_EXP" && parts.size() >= 3) {
        LOG_ACE_DBG("dbcache 使用 ACE_Guard<ACE_Thread_Mutex> 保护 ADD_EXP：避免同一玩家经验更新和 flush 并发交错");
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        demo::PlayerRecord player;
        if (!state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player)) {
            state.cache.login(parts[1], state.mysql, player);
            state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player);
        }
        demo::send_line(stream, player_line(player));
    } else if (parts[0] == "FLUSH") {
        LOG_ACE_DBG("dbcache 收到 FLUSH，使用 ACE_Guard<ACE_Thread_Mutex> 串行刷新 Redis dirty set 到 MySQL");
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        const int n = state.cache.flush_dirty(state.mysql);
        demo::send_line(stream, "OK FLUSHED " + std::to_string(n));
    } else if (parts[0] == "LIST_PLAYERS" && parts.size() >= 3) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        const int offset = demo::parse_int(parts[1].c_str(), 0);
        const int limit = demo::parse_int(parts[2].c_str(), 10);
        std::vector<demo::PlayerRecord> players;
        const int n = state.mysql.list_players(offset, limit, players);
        std::ostringstream os;
        os << "OK LIST " << n;
        for (const auto& p : players) {
            os << " " << p.name << " " << p.level;
        }
        demo::send_line(stream, os.str());
    } else if (parts[0] == "PLAYER_EXISTS" && parts.size() >= 2) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        demo::send_line(stream, state.mysql.player_exists(parts[1]) ? "OK EXISTS 1" : "OK EXISTS 0");
    } else if (parts[0] == "FRIEND_ADD" && parts.size() >= 3) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        if (!state.mysql.player_exists(parts[1]) || !state.mysql.player_exists(parts[2])) {
            demo::send_line(stream, "ERR player not found");
        } else if (state.mysql.add_friendship(parts[1], parts[2])) {
            demo::send_line(stream, "OK FRIEND_ADDED " + parts[2]);
        } else {
            demo::send_line(stream, "ERR mysql " + state.mysql.last_error());
        }
    } else if (parts[0] == "FRIEND_LIST" && parts.size() >= 2) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        std::vector<std::string> friends;
        const int n = state.mysql.list_friends(parts[1], friends);
        std::ostringstream os;
        os << "OK FRIENDS " << n;
        for (const auto& name : friends) {
            os << " " << name;
        }
        demo::send_line(stream, os.str());
    } else if (parts[0] == "IS_FRIEND" && parts.size() >= 3) {
        ACE_Guard<ACE_Thread_Mutex> guard(state.storage_mutex);
        demo::send_line(stream, state.mysql.are_friends(parts[1], parts[2]) ? "OK FRIEND YES" : "OK FRIEND NO");
    } else {
        demo::send_line(stream, "ERR unknown command");
    }
    stream.close();
}

struct ClientArg {
    State* state;
    // 每个短连接独占一个 ACE_SOCK_Stream（已连接通道）。
    ACE_SOCK_Stream stream;
};

// client_thread：ACE_Thread_Manager 为每条接入连接派生的工作线程入口。
ACE_THR_FUNC_RETURN client_thread(void* arg) {
    std::unique_ptr<ClientArg> client(static_cast<ClientArg*>(arg));
    LOG_ACE_DBG("ACE_Thread_Manager 派生的 dbcache 客户端线程开始处理一条短连接请求");
    handle_client(*client->state, client->stream);
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    uint16_t port = 9000;
    std::string redis_host = "127.0.0.1";
    uint16_t redis_port = 6379;
    std::string redis_prefix = "ace:mmorpg2:";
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

    // ACE_Thread_Manager::spawn：从进程级线程管理器派生一条后台线程跑 flush_loop。
    // 这是"一请求一线程"模型之外的常驻线程，只负责周期刷盘。
    LOG_ACE("ACE_Thread_Manager::spawn 启动 dbcache flush_loop 后台线程，负责周期性写回 Redis dirty 玩家到 MySQL");
    ACE_Thread_Manager::instance()->spawn(flush_loop, &state);

    LOG_ACE("ACE_INET_Addr 封装 dbcache 监听端口 %u；ACE_SOCK_Acceptor 将执行 bind/listen",
            static_cast<unsigned>(port));
    // ACE_INET_Addr：把监听端口封装成 ACE 地址（host 省略表示监听本机所有网卡）。
    ACE_INET_Addr listen_addr(port);
    // ACE_SOCK_Acceptor：被动连接方（对应 BSD socket + bind + listen + accept）。
    ACE_SOCK_Acceptor acceptor;
    // acceptor.open：完成 bind + listen；第二个参数 1 表示 listen 队列 backlog=1（demo 够用）。
    if (acceptor.open(listen_addr, 1) != 0) {
        LOG_SVC_ERR("dbcache", "listen failed on port %u", static_cast<unsigned>(port));
        return 4;
    }
    demo::log("dbcache", "listening on 127.0.0.1:" + std::to_string(port));

    // 主循环：每接入一条短连接，就交给一条新线程处理（一请求一线程模型，逻辑简单）。
    while (true) {
        auto* arg = new ClientArg{&state, ACE_SOCK_Stream{}};
        // acceptor.accept：阻塞等待并接受新连接，成功后 arg->stream 成为已连接通道。
        if (acceptor.accept(arg->stream) == 0) {
            LOG_ACE_DBG("ACE_SOCK_Acceptor::accept 接入 dbcache 短连接；交给 ACE_Thread_Manager::spawn 创建线程处理");
            // 每次 accept 都 spawn 一条线程跑 client_thread，处理完即退出并释放 arg。
            ACE_Thread_Manager::instance()->spawn(client_thread, arg);
        } else {
            LOG_SVC_ERR("ACE", "ACE_SOCK_Acceptor::accept dbcache 短连接失败");
            delete arg;
        }
    }
}
