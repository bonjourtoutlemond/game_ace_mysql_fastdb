#pragma once

#include "player_record.h"

#include <memory>
#include <string>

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

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace demo

