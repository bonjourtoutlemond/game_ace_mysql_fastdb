#include "common.h"

#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>

#include <atomic>
#include <iostream>
#include <string>

namespace {

struct ClientState {
    ACE_SOCK_Stream stream;
    std::atomic<bool> running{true};
};

ACE_THR_FUNC_RETURN recv_thread(void* arg) {
    auto* state = static_cast<ClientState*>(arg);
    std::string line;
    while (state->running.load() && demo::recv_line(state->stream, line)) {
        std::cout << "\n<< " << line << "\n> " << std::flush;
        if (line == "bye") {
            state->running.store(false);
            break;
        }
    }
    state->running.store(false);
    return 0;
}

void print_help() {
    std::cout
        << "Commands:\n"
        << "  login <name>\n"
        << "  say <target> <message>\n"
        << "  team <target> <message>\n"
        << "  guild <target> <message>\n"
        << "  exp [amount]\n"
        << "  quit\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    demo::Endpoint game{"127.0.0.1", 5001};
    std::string auto_login;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) {
            game.host = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            game.port = static_cast<uint16_t>(demo::parse_int(argv[++i], game.port));
        } else if (arg == "--login" && i + 1 < argc) {
            auto_login = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: game_client [--host 127.0.0.1] [--port 5001] [--login alice]\n";
            print_help();
            return 0;
        }
    }

    ACE_INET_Addr addr(game.port, game.host.c_str());
    ACE_SOCK_Connector connector;
    ClientState state;
    if (connector.connect(state.stream, addr) != 0) {
        std::cerr << "connect failed: " << game.host << ":" << game.port << "\n";
        return 2;
    }

    std::cout << "connected to " << game.host << ":" << game.port << "\n";
    print_help();

    ACE_Thread_Manager::instance()->spawn(recv_thread, &state);
    ACE_OS::sleep(1);

    if (!auto_login.empty()) {
        demo::send_line(state.stream, "login " + auto_login);
    }

    std::string input;
    while (state.running.load()) {
        std::cout << "> " << std::flush;
        if (!std::getline(std::cin, input)) {
            break;
        }
        input = demo::trim(input);
        if (input.empty()) {
            continue;
        }
        if (!demo::send_line(state.stream, input)) {
            std::cerr << "send failed\n";
            break;
        }
        if (input == "quit") {
            break;
        }
    }

    state.running.store(false);
    state.stream.close();
    ACE_Thread_Manager::instance()->wait();
    return 0;
}

