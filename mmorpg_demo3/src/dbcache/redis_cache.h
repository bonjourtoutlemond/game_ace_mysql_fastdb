#pragma once

#include "mysql_store.h"
#include "player_record.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace demo {

struct RedisClientHandle;

class RedisCache {
public:
    RedisCache();
    ~RedisCache();

    RedisCache(const RedisCache&) = delete;
    RedisCache& operator=(const RedisCache&) = delete;

    bool open(const std::string& host, uint16_t port, const std::string& key_prefix);

    bool login(const std::string& name, MysqlStore& mysql, PlayerRecord& out);
    bool add_exp(const std::string& name, int amount, PlayerRecord& out);
    int flush_dirty(MysqlStore& mysql);

    std::string last_error() const;

private:
    mutable std::mutex mutex_;
    std::string host_ = "127.0.0.1";
    uint16_t port_ = 6379;
    std::string prefix_ = "asio:mmorpg3:";
    std::string last_error_;
    RedisClientHandle* client_ = nullptr;

    std::string player_key(const std::string& name) const;
    std::string dirty_key() const;
    bool get_player_locked(const std::string& name, PlayerRecord& out);
    bool put_player_locked(const PlayerRecord& player, bool dirty);
    bool request_locked(const std::vector<std::string>& args, std::vector<std::string>& out);
};

}  // namespace demo
