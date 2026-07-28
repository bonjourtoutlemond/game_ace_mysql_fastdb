#pragma once

#include "mysql_store.h"
#include "player_record.h"

// ACE 的线程互斥量。RedisCache 内部所有对 Redis/MySQL 的访问都用同一把
// ACE_Thread_Mutex 串行化，保证"读-改-写"和周期性 flush 不会并发交错（见 redis_cache.cpp）。
#include <ace/Thread_Mutex.h>

#include <cstdint>
#include <string>
#include <vector>

namespace demo {

// RedisCache 负责玩家热数据的缓存层：
// 注意——本项目没有引入官方 hiredis 等第三方 Redis 客户端库，而是直接在 TCP 上
// 按 RESP（Redis Serialization Protocol）协议拼包/解析（实现见 redis_cache.cpp）。
// 这样做是为了演示"用 ACE 的 socket 封装也能对接任意 TCP 服务"，生产环境建议用成熟客户端。
class RedisCache {
public:
    // 连接 Redis 并进行 PING/PONG 探活；参数来自命令行 --redis-host/--redis-port/--redis-prefix。
    bool open(const std::string& host, uint16_t port, const std::string& key_prefix);

    // 玩家登录：先查 Redis 缓存，未命中再回源 MySQL（load_or_create_player），并回填缓存。
    bool login(const std::string& name, MysqlStore& mysql, PlayerRecord& out);
    // 给玩家加经验：读缓存→改经验→写回缓存，并把该玩家标记为 dirty（待 flush 到 MySQL）。
    bool add_exp(const std::string& name, int amount, PlayerRecord& out);
    // 把 Redis 中所有 dirty 玩家（存于 dirty set）写回 MySQL，写完清除 dirty 标记。
    int flush_dirty(MysqlStore& mysql);

    // 最近一次 Redis 操作失败的原因。
    std::string last_error() const;

private:
    // 保护整个缓存/回源临界区的互斥量（ACE 封装，跨平台）。
    ACE_Thread_Mutex mutex_;
    // Redis 服务器地址与 key 前缀（如 "ace:mmorpg2:"）。
    std::string host_ = "127.0.0.1";
    uint16_t port_ = 6379;
    std::string prefix_ = "ace:mmorpg2:";
    std::string last_error_;

    // 玩家缓存 key，形如 "ace:mmorpg2:player:alice"（Redis hash 结构）。
    std::string player_key(const std::string& name) const;
    // dirty 玩家集合 key，形如 "ace:mmorpg2:dirty_players"（Redis set 结构）。
    std::string dirty_key() const;
    // 以下 *_locked 方法都要求调用方已持有 mutex_，内部直接做 RESP 收发。
    bool get_player_locked(const std::string& name, PlayerRecord& out);
    bool put_player_locked(const PlayerRecord& player, bool dirty);
    // 与 Redis 的一次完整往返：建短连接→发 RESP 命令→收 RESP 响应并解析。
    bool request_locked(const std::vector<std::string>& args, std::vector<std::string>& out);
};

}  // namespace demo
