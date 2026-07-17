#pragma once

#include "mysql_store.h"
#include "player_record.h"

#include <ace/Thread_Mutex.h>

#include <chrono>
#include <string>
#include <vector>

namespace demo {

class FastDbCache {
public:
    bool open(const std::string& file_name);
    void close();

    bool login(const std::string& name, MysqlStore& mysql, PlayerRecord& out);
    bool add_exp(const std::string& name, int amount, PlayerRecord& out);
    int flush_dirty(MysqlStore& mysql);

private:
    ACE_Thread_Mutex mutex_;
    void* db_ = nullptr;

    bool find_locked(const std::string& name, PlayerRecord& out, bool for_update);
    bool upsert_locked(const PlayerRecord& player, bool dirty);
};

}  // namespace demo

