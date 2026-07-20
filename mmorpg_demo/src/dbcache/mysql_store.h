#pragma once

#include "player_record.h"

#include <memory>
#include <string>
#include <vector>

namespace demo {

class MysqlStore {
public:
    MysqlStore();
    ~MysqlStore();

    bool connect_from_env();
    bool is_connected() const;
    std::string last_error() const;

    bool ensure_schema();
    bool load_or_create_player(const std::string& name, PlayerRecord& out);
    bool save_player(const PlayerRecord& player);
    bool player_exists(const std::string& name);
    int list_players(int offset, int limit, std::vector<PlayerRecord>& out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace demo
