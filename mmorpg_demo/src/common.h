#pragma once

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

std::string trim(const std::string& value);
std::vector<std::string> split_ws(const std::string& line, size_t max_parts = 0);
std::string join_from(const std::vector<std::string>& parts, size_t begin);
std::string now_text();

void log(const std::string& service, const std::string& message);

bool send_line(ACE_SOCK_Stream& stream, const std::string& line);
bool recv_line(ACE_SOCK_Stream& stream, std::string& line, size_t max_len = 8192);
bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response = nullptr);

int parse_int(const char* value, int fallback);
Endpoint parse_endpoint(const std::string& host, const char* port_text, uint16_t fallback_port);

}  // namespace demo

