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
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream os;
    os << std::put_time(&tm, "%H:%M:%S");
    return os.str();
}

void log(const std::string& service, const std::string& message) {
    log_message(LogPriority::info, service.c_str(), message);
}

bool send_line(ACE_SOCK_Stream& stream, const std::string& line) {
    std::string wire = line;
    wire += "\n";
    LOG_ACE_DBG("ACE_SOCK_Stream::send_n 准备发送一行协议数据，字节数=%zu；send_n 会尽量阻塞发送直到写满指定长度", wire.size());
    // ACE_SOCK_Stream 代表一个已经 connect/accept 成功的 TCP 连接。
    // send_n 是 ACE 的“发送指定长度”辅助函数：它会循环调用底层 send，
    // 直到写满 wire.size() 字节或遇到错误，避免普通 send 只写出半包。
    const bool ok = stream.send_n(wire.data(), wire.size()) == static_cast<ssize_t>(wire.size());
    if (!ok) {
        LOG_SVC_ERR("ACE", "ACE_SOCK_Stream::send_n 发送失败，连接可能已断开或对端关闭");
    }
    return ok;
}

bool recv_line(ACE_SOCK_Stream& stream, std::string& line, size_t max_len) {
    line.clear();
    char ch = 0;
    LOG_ACE_DBG("ACE_SOCK_Stream::recv 开始逐字节读取一行协议数据，最大长度=%zu", max_len);
    while (line.size() < max_len) {
        // recv 是 ACE_SOCK_Stream 对底层 socket recv 的包装。
        // 这里按字节读是为了 demo 协议简单可靠：以 '\n' 作为消息边界。
        const ssize_t n = stream.recv(&ch, 1);
        if (n <= 0) {
            LOG_ACE_DBG("ACE_SOCK_Stream::recv 返回 n=%zd；当前缓冲长度=%zu，返回是否已有半行=%d", n, line.size(), !line.empty() ? 1 : 0);
            return !line.empty();
        }
        if (ch == '\n') {
            LOG_ACE_DBG("ACE_SOCK_Stream::recv 读取到换行符，一行协议数据完成，长度=%zu", line.size());
            return true;
        }
        if (ch != '\r') {
            line.push_back(ch);
        }
    }
    return true;
}

bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response) {
    LOG_ACE("ACE_INET_Addr 封装目标地址 %s:%u；后续交给 ACE_SOCK_Connector 发起 TCP 短连接",
            endpoint.host.c_str(), static_cast<unsigned>(endpoint.port));
    ACE_INET_Addr addr(endpoint.port, endpoint.host.c_str());
    // ACE_SOCK_Connector 封装主动连接逻辑，对应传统 socket + connect。
    ACE_SOCK_Connector connector;
    // ACE_SOCK_Stream 是连接成功后的数据通道，后续 send_line/recv_line 都在它上面收发。
    ACE_SOCK_Stream stream;
    LOG_ACE("ACE_SOCK_Connector::connect 正在连接 %s:%u；成功后得到 ACE_SOCK_Stream 代表已连接 socket",
            endpoint.host.c_str(), static_cast<unsigned>(endpoint.port));
    if (connector.connect(stream, addr) != 0) {
        LOG_SVC_ERR("ACE", "ACE_SOCK_Connector::connect 连接 %s:%u 失败",
                    endpoint.host.c_str(), static_cast<unsigned>(endpoint.port));
        return false;
    }
    if (!send_line(stream, request)) {
        LOG_SVC_ERR("ACE", "短连接请求发送失败，请求内容=%s", request.c_str());
        stream.close();
        return false;
    }
    if (response != nullptr) {
        LOG_ACE_DBG("短连接已发送请求，等待对端返回一行响应；请求内容=%s", request.c_str());
        // demo 内部 RPC 都是“一请求一响应一行文本”，因此短连接发送后只读一行。
        recv_line(stream, *response);
        LOG_ACE_DBG("短连接收到响应：%s", response->c_str());
    }
    LOG_ACE_DBG("ACE_SOCK_Stream::close 关闭短连接 socket");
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
