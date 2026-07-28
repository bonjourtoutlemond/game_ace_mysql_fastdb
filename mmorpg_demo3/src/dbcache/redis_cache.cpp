#include "redis_cache.h"

#include "common/common.h"

#if defined(DEMO_USE_HIREDIS)
#if __has_include(<hiredis/hiredis.h>)
#include <hiredis/hiredis.h>
#else
#include <hiredis.h>
#endif
#endif

#include <sstream>

namespace {

#if defined(DEMO_USE_HIREDIS)

bool flatten_reply(redisReply* reply, std::vector<std::string>& out, std::string& error) {
    if (reply == nullptr) {
        error = "empty Redis reply";
        return false;
    }

    switch (reply->type) {
        case REDIS_REPLY_STATUS:
        case REDIS_REPLY_STRING:
            out.emplace_back(reply->str != nullptr ? reply->str : "");
            return true;
        case REDIS_REPLY_INTEGER:
            out.emplace_back(std::to_string(reply->integer));
            return true;
        case REDIS_REPLY_NIL:
            out.emplace_back("");
            return true;
        case REDIS_REPLY_ERROR:
            error = reply->str != nullptr ? reply->str : "Redis error";
            return false;
        case REDIS_REPLY_ARRAY:
            for (size_t i = 0; i < reply->elements; ++i) {
                if (!flatten_reply(reply->element[i], out, error)) {
                    return false;
                }
            }
            return true;
#if defined(REDIS_REPLY_MAP)
        case REDIS_REPLY_MAP:
        case REDIS_REPLY_SET:
        case REDIS_REPLY_ATTR:
            for (size_t i = 0; i < reply->elements; ++i) {
                if (!flatten_reply(reply->element[i], out, error)) {
                    return false;
                }
            }
            return true;
        case REDIS_REPLY_DOUBLE:
        case REDIS_REPLY_BOOL:
        case REDIS_REPLY_VERB:
        case REDIS_REPLY_BIGNUM:
            out.emplace_back(reply->str != nullptr ? reply->str : std::to_string(reply->integer));
            return true;
#endif
        default:
            error = "unsupported Redis reply type";
            return false;
    }
}

#else

std::string redis_bulk(const std::string& value) {
    return "$" + std::to_string(value.size()) + "\r\n" + value + "\r\n";
}

std::string redis_array(const std::vector<std::string>& args) {
    std::string wire = "*" + std::to_string(args.size()) + "\r\n";
    for (const auto& arg : args) {
        wire += redis_bulk(arg);
    }
    return wire;
}

bool recv_byte(demo::TcpStream& stream, char& ch) {
    return stream.recv_some(&ch, 1) == 1;
}

bool recv_crlf_line(demo::TcpStream& stream, std::string& line) {
    line.clear();
    char ch = 0;
    while (recv_byte(stream, ch)) {
        if (ch == '\r') {
            char lf = 0;
            return recv_byte(stream, lf) && lf == '\n';
        }
        line.push_back(ch);
    }
    return false;
}

bool read_resp(demo::TcpStream& stream, std::vector<std::string>& out, std::string& error);

bool read_bulk(demo::TcpStream& stream, std::string& out, std::string& error) {
    std::string len_line;
    if (!recv_crlf_line(stream, len_line)) {
        error = "short bulk length";
        return false;
    }
    const int len = demo::parse_int(len_line.c_str(), -2);
    if (len == -1) {
        out.clear();
        return true;
    }
    if (len < 0) {
        error = "bad bulk length";
        return false;
    }

    out.assign(static_cast<size_t>(len), '\0');
    size_t got = 0;
    while (got < out.size()) {
        const std::ptrdiff_t n = stream.recv_some(&out[got], out.size() - got);
        if (n <= 0) {
            error = "short bulk body";
            return false;
        }
        got += static_cast<size_t>(n);
    }

    char cr = 0;
    char lf = 0;
    if (!recv_byte(stream, cr) || !recv_byte(stream, lf) || cr != '\r' || lf != '\n') {
        error = "bad bulk terminator";
        return false;
    }
    return true;
}

bool read_resp(demo::TcpStream& stream, std::vector<std::string>& out, std::string& error) {
    char type = 0;
    if (!recv_byte(stream, type)) {
        error = "empty Redis response";
        return false;
    }

    std::string line;
    switch (type) {
        case '+':
        case ':':
            if (!recv_crlf_line(stream, line)) {
                error = "short Redis scalar";
                return false;
            }
            out.push_back(line);
            return true;
        case '-':
            recv_crlf_line(stream, line);
            error = line.empty() ? "Redis error" : line;
            return false;
        case '$': {
            std::string value;
            if (!read_bulk(stream, value, error)) {
                return false;
            }
            out.push_back(value);
            return true;
        }
        case '*': {
            if (!recv_crlf_line(stream, line)) {
                error = "short array length";
                return false;
            }
            const int count = demo::parse_int(line.c_str(), -1);
            if (count < 0) {
                error = "bad array length";
                return false;
            }
            for (int i = 0; i < count; ++i) {
                if (!read_resp(stream, out, error)) {
                    return false;
                }
            }
            return true;
        }
        default:
            error = "unknown Redis RESP type";
            return false;
    }
}

#endif

int to_int(const std::string& value, int fallback) {
    return demo::parse_int(value.c_str(), fallback);
}

}  // namespace

namespace demo {

struct RedisClientHandle {
#if defined(DEMO_USE_HIREDIS)
    redisContext* context = nullptr;
#endif
};

RedisCache::RedisCache() : client_(new RedisClientHandle) {}

RedisCache::~RedisCache() {
#if defined(DEMO_USE_HIREDIS)
    if (client_ != nullptr && client_->context != nullptr) {
        redisFree(client_->context);
        client_->context = nullptr;
    }
#endif
    delete client_;
}

bool RedisCache::open(const std::string& host, uint16_t port, const std::string& key_prefix) {
    LOG_ASIO("RedisCache::open initializes Redis client and sends PING");
    std::lock_guard<std::mutex> guard(mutex_);
    host_ = host.empty() ? "127.0.0.1" : host;
    port_ = port == 0 ? 6379 : port;
    prefix_ = key_prefix.empty() ? "asio:mmorpg3:" : key_prefix;

#if defined(DEMO_USE_HIREDIS)
    if (client_->context != nullptr) {
        redisFree(client_->context);
        client_->context = nullptr;
    }

    timeval timeout{};
    timeout.tv_sec = 3;
    timeout.tv_usec = 0;
    client_->context = redisConnectWithTimeout(host_.c_str(), static_cast<int>(port_), timeout);
    if (client_->context == nullptr) {
        last_error_ = "connect Redis " + host_ + ":" + std::to_string(port_) + " failed: no context";
        LOG_SVC_ERR("redis", "%s", last_error_.c_str());
        return false;
    }
    if (client_->context->err != 0) {
        last_error_ = "connect Redis " + host_ + ":" + std::to_string(port_) + " failed: " + client_->context->errstr;
        LOG_SVC_ERR("redis", "%s", last_error_.c_str());
        redisFree(client_->context);
        client_->context = nullptr;
        return false;
    }
    LOG_SVC_INF("redis", "using hiredis client for %s:%u", host_.c_str(), static_cast<unsigned>(port_));
#endif

    std::vector<std::string> response;
    if (!request_locked({"PING"}, response)) {
        return false;
    }
    return !response.empty() && response[0] == "PONG";
}

std::string RedisCache::last_error() const {
    return last_error_;
}

std::string RedisCache::player_key(const std::string& name) const {
    return prefix_ + "player:" + name;
}

std::string RedisCache::dirty_key() const {
    return prefix_ + "dirty_players";
}

bool RedisCache::request_locked(const std::vector<std::string>& args, std::vector<std::string>& out) {
#if defined(DEMO_USE_HIREDIS)
    if (client_ == nullptr || client_->context == nullptr) {
        last_error_ = "Redis client is not connected";
        return false;
    }

    std::vector<const char*> argv;
    std::vector<size_t> argvlen;
    argv.reserve(args.size());
    argvlen.reserve(args.size());
    for (const auto& arg : args) {
        argv.push_back(arg.data());
        argvlen.push_back(arg.size());
    }

    redisReply* reply = static_cast<redisReply*>(
        redisCommandArgv(client_->context, static_cast<int>(argv.size()), argv.data(), argvlen.data()));
    if (reply == nullptr) {
        last_error_ = client_->context->errstr != nullptr && client_->context->errstr[0] != '\0'
            ? client_->context->errstr
            : "Redis command failed";
        LOG_SVC_ERR("redis", "hiredis command failed: %s", last_error_.c_str());
        return false;
    }

    out.clear();
    const bool ok = flatten_reply(reply, out, last_error_);
    freeReplyObject(reply);
    return ok;
#else
    demo::TcpStream stream;
    try {
        demo::Tcp::resolver resolver(demo::sync_io_context());
        boost::asio::connect(stream.socket(), resolver.resolve(host_, std::to_string(port_)));
    } catch (const std::exception&) {
        last_error_ = "connect Redis " + host_ + ":" + std::to_string(port_) + " failed";
        LOG_SVC_ERR("asio", "connect Redis failed: %s", last_error_.c_str());
        return false;
    }

    const std::string wire = redis_array(args);
    if (!stream.send_all(wire.data(), wire.size())) {
        stream.close();
        last_error_ = "send Redis command failed";
        LOG_SVC_ERR("asio", "send Redis command failed");
        return false;
    }

    out.clear();
    const bool ok = read_resp(stream, out, last_error_);
    stream.close();
    return ok;
#endif
}

bool RedisCache::get_player_locked(const std::string& name, PlayerRecord& out) {
    std::vector<std::string> response;
    if (!request_locked({"HMGET", player_key(name), "level", "exp"}, response)) {
        return false;
    }
    if (response.size() < 2 || response[0].empty() || response[1].empty()) {
        return false;
    }
    out.name = name;
    out.level = to_int(response[0], 1);
    out.exp = to_int(response[1], 0);
    return true;
}

bool RedisCache::put_player_locked(const PlayerRecord& player, bool dirty) {
    std::vector<std::string> response;
    if (!request_locked({"HSET", player_key(player.name),
                         "level", std::to_string(player.level),
                         "exp", std::to_string(player.exp),
                         "dirty", dirty ? "1" : "0"}, response)) {
        return false;
    }
    if (dirty) {
        return request_locked({"SADD", dirty_key(), player.name}, response);
    }
    return request_locked({"SREM", dirty_key(), player.name}, response);
}

bool RedisCache::login(const std::string& name, MysqlStore& mysql, PlayerRecord& out) {
    LOG_ASIO_DBG("RedisCache::login serializes Redis/MySQL access");
    std::lock_guard<std::mutex> guard(mutex_);
    if (get_player_locked(name, out)) {
        return true;
    }
    if (!mysql.load_or_create_player(name, out)) {
        last_error_ = mysql.last_error();
        return false;
    }
    return put_player_locked(out, false);
}

bool RedisCache::add_exp(const std::string& name, int amount, PlayerRecord& out) {
    LOG_ASIO_DBG("RedisCache::add_exp serializes read-modify-write");
    std::lock_guard<std::mutex> guard(mutex_);
    if (!get_player_locked(name, out)) {
        return false;
    }
    out.exp += amount;
    while (out.exp >= 100) {
        out.exp -= 100;
        ++out.level;
    }
    return put_player_locked(out, true);
}

int RedisCache::flush_dirty(MysqlStore& mysql) {
    LOG_ASIO_DBG("RedisCache::flush_dirty serializes dirty scan and writeback");
    std::lock_guard<std::mutex> guard(mutex_);
    std::vector<std::string> names;
    if (!request_locked({"SMEMBERS", dirty_key()}, names)) {
        return 0;
    }

    int flushed = 0;
    for (const auto& name : names) {
        PlayerRecord player;
        if (!get_player_locked(name, player)) {
            continue;
        }
        if (mysql.save_player(player)) {
            std::vector<std::string> ignored;
            request_locked({"HSET", player_key(name), "dirty", "0"}, ignored);
            request_locked({"SREM", dirty_key(), name}, ignored);
            ++flushed;
        }
    }
    return flushed;
}

}  // namespace demo
