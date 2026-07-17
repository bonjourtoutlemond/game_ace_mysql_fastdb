#include "common.h"

#include <ace/OS_NS_sys_time.h>

#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace demo {

std::string trim(const std::string& value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::vector<std::string> split_ws(const std::string& line, size_t max_parts) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) {
            ++pos;
        }
        if (pos >= line.size()) {
            break;
        }
        if (max_parts != 0 && out.size() + 1 == max_parts) {
            out.push_back(trim(line.substr(pos)));
            break;
        }
        size_t end = pos;
        while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end]))) {
            ++end;
        }
        out.push_back(line.substr(pos, end - pos));
        pos = end;
    }
    return out;
}

std::string join_from(const std::vector<std::string>& parts, size_t begin) {
    std::string out;
    for (size_t i = begin; i < parts.size(); ++i) {
        if (!out.empty()) {
            out += ' ';
        }
        out += parts[i];
    }
    return out;
}

std::string now_text() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &t);
    std::ostringstream os;
    os << std::put_time(&tm, "%H:%M:%S");
    return os.str();
}

void log(const std::string& service, const std::string& message) {
    std::printf("[%s][%s] %s\n", now_text().c_str(), service.c_str(), message.c_str());
    std::fflush(stdout);
}

bool send_line(ACE_SOCK_Stream& stream, const std::string& line) {
    std::string wire = line;
    wire += "\n";
    return stream.send_n(wire.data(), wire.size()) == static_cast<ssize_t>(wire.size());
}

bool recv_line(ACE_SOCK_Stream& stream, std::string& line, size_t max_len) {
    line.clear();
    char ch = 0;
    while (line.size() < max_len) {
        const ssize_t n = stream.recv(&ch, 1);
        if (n <= 0) {
            return !line.empty();
        }
        if (ch == '\n') {
            return true;
        }
        if (ch != '\r') {
            line.push_back(ch);
        }
    }
    return true;
}

bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response) {
    ACE_INET_Addr addr(endpoint.port, endpoint.host.c_str());
    ACE_SOCK_Connector connector;
    ACE_SOCK_Stream stream;
    if (connector.connect(stream, addr) != 0) {
        return false;
    }
    if (!send_line(stream, request)) {
        stream.close();
        return false;
    }
    if (response != nullptr) {
        recv_line(stream, *response);
    }
    stream.close();
    return true;
}

int parse_int(const char* value, int fallback) {
    if (value == nullptr || *value == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    return end != value ? static_cast<int>(parsed) : fallback;
}

Endpoint parse_endpoint(const std::string& host, const char* port_text, uint16_t fallback_port) {
    Endpoint ep;
    ep.host = host.empty() ? "127.0.0.1" : host;
    ep.port = static_cast<uint16_t>(parse_int(port_text, fallback_port));
    return ep;
}

}  // namespace demo
