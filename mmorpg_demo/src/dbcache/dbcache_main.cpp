#include "common.h"
#include "fastdb_cache.h"

#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <sstream>

namespace {

struct State {
    demo::FastDbCache cache;
    demo::MysqlStore mysql;
    std::atomic<bool> running{true};
    int flush_sec = 5;
};

std::string player_line(const demo::PlayerRecord& player) {
    std::ostringstream os;
    os << "OK PLAYER " << player.name << " " << player.level << " " << player.exp;
    return os.str();
}

ACE_THR_FUNC_RETURN flush_loop(void* arg) {
    auto* state = static_cast<State*>(arg);
    while (state->running.load()) {
        ACE_OS::sleep(state->flush_sec);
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
        demo::PlayerRecord player;
        if (state.cache.login(parts[1], state.mysql, player)) {
            demo::send_line(stream, player_line(player));
        } else {
            demo::send_line(stream, "ERR mysql " + state.mysql.last_error());
        }
    } else if (parts[0] == "ADD_EXP" && parts.size() >= 3) {
        demo::PlayerRecord player;
        if (!state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player)) {
            state.cache.login(parts[1], state.mysql, player);
            state.cache.add_exp(parts[1], demo::parse_int(parts[2].c_str(), 0), player);
        }
        demo::send_line(stream, player_line(player));
    } else if (parts[0] == "FLUSH") {
        const int n = state.cache.flush_dirty(state.mysql);
        demo::send_line(stream, "OK FLUSHED " + std::to_string(n));
    } else if (parts[0] == "LIST_PLAYERS" && parts.size() >= 3) {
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
        demo::send_line(stream, state.mysql.player_exists(parts[1]) ? "OK EXISTS 1" : "OK EXISTS 0");
    } else {
        demo::send_line(stream, "ERR unknown command");
    }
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
    uint16_t port = 9000;
    std::string fastdb_file = "data/fastdb/player_cache.fdb";
    int flush_sec = 5;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<uint16_t>(demo::parse_int(argv[++i], port));
        } else if (arg == "--fastdb" && i + 1 < argc) {
            fastdb_file = argv[++i];
        } else if (arg == "--flush-sec" && i + 1 < argc) {
            flush_sec = demo::parse_int(argv[++i], flush_sec);
        }
    }

    std::filesystem::create_directories("data/fastdb");

    State state;
    state.flush_sec = flush_sec;
    if (!state.mysql.connect_from_env() || !state.mysql.ensure_schema()) {
        demo::log("dbcache", "MySQL connect/schema failed: " + state.mysql.last_error());
        return 2;
    }
    if (!state.cache.open(fastdb_file)) {
        demo::log("dbcache", "FastDB open failed: " + fastdb_file);
        return 3;
    }

    ACE_Thread_Manager::instance()->spawn(flush_loop, &state);

    ACE_INET_Addr listen_addr(port);
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log("dbcache", "listen failed on port " + std::to_string(port));
        return 4;
    }
    demo::log("dbcache", "listening on 127.0.0.1:" + std::to_string(port));

    while (true) {
        auto* arg = new ClientArg{&state, ACE_SOCK_Stream{}};
        if (acceptor.accept(arg->stream) == 0) {
            ACE_Thread_Manager::instance()->spawn(client_thread, arg);
        } else {
            delete arg;
        }
    }
}
