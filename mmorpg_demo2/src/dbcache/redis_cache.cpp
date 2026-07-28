#include "redis_cache.h"

#include "common/common.h"

// 这里的 ACE 头文件用于建立到 Redis 的 TCP 短连接并收发 RESP 字节流：
//   - ACE_Guard_T.h    ：ACE_Guard 模板（RAII 加锁/解锁 ACE_Thread_Mutex）
//   - ACE_INET_Addr.h  ：把 "host:port" 封装成 ACE 地址对象
//   - ACE_SOCK_Connector.h ：主动连接（对应 BSD connect）
//   - ACE_SOCK_Stream.h    ：已连接后的数据通道（send_n/recv）
#include <ace/Guard_T.h>
#include <ace/INET_Addr.h>
#include <ace/SOCK_Connector.h>
#include <ace/SOCK_Stream.h>

#include <cctype>
#include <sstream>

namespace {

// Redis 没有在这里引入第三方 C/C++ 客户端库，而是直接按 RESP 协议拼包：
// RESP（Redis Serialization Protocol）是 Redis 的通信协议，跑在 TCP 之上。
// 命令总是以 "*<参数个数>\r\n" 开头、后面每个参数用 bulk string 编码。
// bulk string 格式为 "$<长度>\r\n<内容>\r\n"（长度行 + 内容 + 结尾 CRLF）。
std::string redis_bulk(const std::string& value) {
    return "$" + std::to_string(value.size()) + "\r\n" + value + "\r\n";
}

// RESP array 格式为 "*<参数个数>\r\n" 后面连续跟多个 bulk string。
// 例如 {"HSET","key","field","value"} 会被编码成 Redis 能直接解析的命令。
std::string redis_array(const std::vector<std::string>& args) {
    std::string wire = "*" + std::to_string(args.size()) + "\r\n";
    for (const auto& arg : args) {
        wire += redis_bulk(arg);
    }
    return wire;
}

bool recv_byte(ACE_SOCK_Stream& stream, char& ch) {
    // Redis 响应也是跑在 TCP 上，这里用 ACE_SOCK_Stream::recv 读取一个字节，
    // 供上层 RESP 解析器识别 '+', '-', '$', '*', ':' 等类型前缀。
    return stream.recv(&ch, 1) == 1;
}

bool recv_crlf_line(ACE_SOCK_Stream& stream, std::string& line) {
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

bool read_resp(ACE_SOCK_Stream& stream, std::vector<std::string>& out, std::string& error);

bool read_bulk(ACE_SOCK_Stream& stream, std::string& out, std::string& error) {
    std::string len_line;
    // bulk string 先读长度行，长度为 -1 代表 Redis Null bulk（空值）。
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
        // bulk 内容可能比一次 TCP recv 更长，所以循环读取直到拿满 Redis 声明的长度。
        const ssize_t n = stream.recv(&out[got], out.size() - got);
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

bool read_resp(ACE_SOCK_Stream& stream, std::vector<std::string>& out, std::string& error) {
    char type = 0;
    // RESP 的第一个字节决定后续解析方式：
    // '+' simple string（如 "+PONG"）,'-' error, ':' integer（如 ":1"）,
    // '$' bulk string（带长度前缀的二进制安全字符串）,'*' array（元素个数前缀的数组）。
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
            // 数组：按声明的元素个数递归解析每个 RESP 值（可能是嵌套 bulk/array）。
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

int to_int(const std::string& value, int fallback) {
    return demo::parse_int(value.c_str(), fallback);
}

}  // namespace

namespace demo {

bool RedisCache::open(const std::string& host, uint16_t port, const std::string& key_prefix) {
    LOG_ACE("RedisCache::open 使用 ACE_Guard<ACE_Thread_Mutex> 保护 Redis 连接参数初始化和 PING 探测");
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    host_ = host.empty() ? "127.0.0.1" : host;
    port_ = port == 0 ? 6379 : port;
    prefix_ = key_prefix.empty() ? "ace:mmorpg2:" : key_prefix;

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
    LOG_ACE_DBG("RedisCache::request_locked 已在互斥锁内；用 ACE_INET_Addr 封装 Redis 地址 %s:%u",
                host_.c_str(), static_cast<unsigned>(port_));
    ACE_INET_Addr addr(port_, host_.c_str());
    // 每条 Redis 命令创建一条短连接，代码最简单；生产环境通常会换成连接池或长连接。
    ACE_SOCK_Connector connector;
    ACE_SOCK_Stream stream;
    LOG_ACE_DBG("ACE_SOCK_Connector::connect 正在连接 Redis；每条 Redis 命令使用一条短连接");
    if (connector.connect(stream, addr) != 0) {
        last_error_ = "connect Redis " + host_ + ":" + std::to_string(port_) + " failed";
        LOG_SVC_ERR("ACE", "连接 Redis 失败：%s", last_error_.c_str());
        return false;
    }

    const std::string wire = redis_array(args);
    LOG_ACE_DBG("ACE_SOCK_Stream::send_n 向 Redis 发送 RESP 命令，参数个数=%zu，字节数=%zu", args.size(), wire.size());
    if (stream.send_n(wire.data(), wire.size()) != static_cast<ssize_t>(wire.size())) {
        stream.close();
        last_error_ = "send Redis command failed";
        LOG_SVC_ERR("ACE", "向 Redis 发送 RESP 命令失败");
        return false;
    }

    out.clear();
    LOG_ACE_DBG("通过 ACE_SOCK_Stream::recv 读取 Redis RESP 响应，并解析 simple string / bulk / array");
    const bool ok = read_resp(stream, out, last_error_);
    stream.close();
    LOG_ACE_DBG("ACE_SOCK_Stream::close 关闭 Redis 短连接，响应字段数=%zu，ok=%d", out.size(), ok ? 1 : 0);
    return ok;
}

bool RedisCache::get_player_locked(const std::string& name, PlayerRecord& out) {
    std::vector<std::string> response;
    // HMGET key field... ：从 Redis hash（玩家缓存）里一次性取多个字段。
    // 这里取 level 和 exp 两个字段；key 形如 ace:mmorpg2:player:alice。
    // 返回数组里每个字段对应一个 bulk，字段不存在则为 Null bulk（空串）。
    if (!request_locked({"HMGET", player_key(name), "level", "exp"}, response)) {
        return false;
    }
    if (response.size() < 2 || response[0].empty() || response[1].empty()) {
        return false;  // 任一字段为空说明该玩家缓存不存在，调用方会回源 MySQL
    }
    out.name = name;
    out.level = to_int(response[0], 1);
    out.exp = to_int(response[1], 0);
    return true;
}

bool RedisCache::put_player_locked(const PlayerRecord& player, bool dirty) {
    std::vector<std::string> response;
    // HSET key field value... ：把玩家 level/exp（以及 dirty 标记）写入 Redis hash 缓存。
    // dirty 字段只是可观测标记，真正的"待刷列表"由下面的 dirty set 维护。
    if (!request_locked({"HSET", player_key(player.name),
                         "level", std::to_string(player.level),
                         "exp", std::to_string(player.exp),
                         "dirty", dirty ? "1" : "0"}, response)) {
        return false;
    }
    if (dirty) {
        // SADD set key member：把玩家名加进 "dirty 玩家集合"，flush_dirty 后续用 SMEMBERS 扫它。
        return request_locked({"SADD", dirty_key(), player.name}, response);
    }
    // SREM set key member：玩家已写回 MySQL，从 dirty 集合移除，避免被重复 flush。
    return request_locked({"SREM", dirty_key(), player.name}, response);
}

bool RedisCache::login(const std::string& name, MysqlStore& mysql, PlayerRecord& out) {
    LOG_ACE_DBG("RedisCache::login 使用 ACE_Guard<ACE_Thread_Mutex> 串行化 Redis 读写和 MySQL 回源");
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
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
    LOG_ACE_DBG("RedisCache::add_exp 使用 ACE_Guard<ACE_Thread_Mutex> 保护玩家经验读取、计算、写回和 dirty 标记");
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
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
    LOG_ACE_DBG("RedisCache::flush_dirty 使用 ACE_Guard<ACE_Thread_Mutex> 保护 dirty set 扫描和 MySQL 写回");
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    std::vector<std::string> names;
    // SMEMBERS 拿到所有脏玩家名；demo 数据量小可以一次性取出，
    // 大型线上服务应改成 SSCAN 分批处理，避免单次阻塞 Redis。          
    if (!request_locked({"SMEMBERS", dirty_key()}, names)) {
        return 0;
    }

    int flushed = 0;
    for (const auto& name : names) {
        PlayerRecord player;
        if (!get_player_locked(name, player)) {
            continue;
        }
        // 落盘持久化
        if (mysql.save_player(player)) 
        {
            // 写回 MySQL 成功后：把缓存里 dirty 标记改回 0，并从 dirty set 移除该玩家。
            std::vector<std::string> ignored;
            request_locked({"HSET", player_key(name), "dirty", "0"}, ignored);            // ① 等价于fastdb的 TYPE_DESCRIPTOR 的 FIELD：把一个玩家存成 hash
            request_locked({"SREM", dirty_key(), name}, ignored);                         // ② 等价于 KEY(name, INDEXED|HASHED)：自己维护一个"按名字索引"的 set
            ++flushed;
        }
    }
    return flushed;
}

}  // namespace demo
