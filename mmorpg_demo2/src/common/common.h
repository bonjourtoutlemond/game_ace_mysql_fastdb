#pragma once

#include "async_log.h"

// ACE_INET_Addr / ACE_SOCK_* 是 ACE 对 BSD socket 的面向对象封装。
// demo 的服务间通信统一走这些类型，而不是直接散落 sockaddr/socket fd。
#include <ace/INET_Addr.h>
#include <ace/SOCK_Acceptor.h>
#include <ace/SOCK_Connector.h>
#include <ace/SOCK_Stream.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace demo {

struct Endpoint {
    std::string host = "127.0.0.1";
    uint16_t port = 0;
};

// 去掉字符串前后空白字符（空格/Tab/回车/换行）。
std::string trim(const std::string& value);
// 按空白切分字符串；max_parts!=0 时最多切出 max_parts 段（最后一段保留余下全部）。
std::vector<std::string> split_ws(const std::string& line, size_t max_parts = 0);
// 把 parts 从 begin 下标开始用空格拼成一个字符串（用于重组消息正文）。
std::string join_from(const std::vector<std::string>& parts, size_t begin);
// 返回当前本地时间，格式 HH:MM:SS（用 std::chrono，非 ACE）。
std::string now_text();

// 便捷日志：以 info 级别、service 标签记一条日志（最终走 async_log 的异步队列）。
void log(const std::string& service, const std::string& message);

// 通过 ACE_SOCK_Stream（已连接的 TCP 通道）发送一行以 '\n' 结尾的协议文本。
// 内部用 ACE 的 send_n 保证把整行写满，避免只发出半包。
bool send_line(ACE_SOCK_Stream& stream, const std::string& line);
// 通过 ACE_SOCK_Stream 逐字节读，直到读到 '\n' 得到一行（去掉 '\r'）。
// max_len 为单行上限，防止畸形客户端发送超长行拖垮内存。
bool recv_line(ACE_SOCK_Stream& stream, std::string& line, size_t max_len = 8192);
// 一次性"短连接 RPC"：连到 endpoint→发送 request→可选等待一行 response→关闭连接。
// 用于 game/inter 等进程互相调用（如 game 向 dbcache 发 LOGIN）。
bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response = nullptr);

// 把 C 字符串解析成 int，失败或空则返回 fallback。
int parse_int(const char* value, int fallback);
// 把 "host" 与端口文本解析成一个 Endpoint（端口解析失败用 fallback_port）。
Endpoint parse_endpoint(const std::string& host, const char* port_text, uint16_t fallback_port);

}  // namespace demo
