#include "fastdb_cache.h"

#include "common.h"

#include <ace/Guard_T.h>

#include <fastdb.h>

#include <filesystem>

USE_FASTDB_NAMESPACE

namespace {

class CachedPlayer {
public:
    char const* name;
    int4 level;
    int4 exp;
    bool dirty;
    db_int8 last_save;

    TYPE_DESCRIPTOR((
        KEY(name, INDEXED | HASHED),
        FIELD(level),
        FIELD(exp),
        FIELD(dirty),
        FIELD(last_save)));
};

REGISTER(CachedPlayer);

db_int8 unix_now() {
    return static_cast<db_int8>(std::time(nullptr));
}

class DbThreadScope {
public:
    explicit DbThreadScope(void* raw) : db_(static_cast<dbDatabase*>(raw)) {
        db_->attach();
    }

    ~DbThreadScope() {
        db_->detach();
    }

private:
    dbDatabase* db_;
};

}  // namespace

namespace demo {

bool FastDbCache::open(const std::string& file_name) {
    std::filesystem::create_directories(std::filesystem::path(file_name).parent_path());
    auto* db = new dbDatabase;
    if (!db->open("ace_game_fastdb_cache", file_name.c_str())) {
        delete db;
        return false;
    }
    db_ = db;
    return true;
}

void FastDbCache::close() {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    if (db_ != nullptr) {
        auto* db = static_cast<dbDatabase*>(db_);
        db->close();
        delete db;
        db_ = nullptr;
    }
}

bool FastDbCache::find_locked(const std::string& name, PlayerRecord& out, bool for_update) {
    auto* db = static_cast<dbDatabase*>(db_);
    (void)db;
    dbCursor<CachedPlayer> cursor(for_update ? dbCursorForUpdate : dbCursorViewOnly);
    dbQuery query;
    query = "name=", name.c_str();
    if (cursor.select(query) == 0) {
        return false;
    }
    out.name = cursor->name;
    out.level = cursor->level;
    out.exp = cursor->exp;
    return true;
}

bool FastDbCache::upsert_locked(const PlayerRecord& player, bool dirty) {
    auto* db = static_cast<dbDatabase*>(db_);
    dbCursor<CachedPlayer> cursor(dbCursorForUpdate);
    dbQuery query;
    query = "name=", player.name.c_str();
    if (cursor.select(query) != 0) {
        cursor->level = player.level;
        cursor->exp = player.exp;
        cursor->dirty = dirty;
        cursor->last_save = dirty ? cursor->last_save : unix_now();
        cursor.update();
        db->commit();
        return true;
    }

    CachedPlayer cached{};
    cached.name = player.name.c_str();
    cached.level = player.level;
    cached.exp = player.exp;
    cached.dirty = dirty;
    cached.last_save = dirty ? 0 : unix_now();
    insert(cached);
    db->commit();
    return true;
}

bool FastDbCache::login(const std::string& name, MysqlStore& mysql, PlayerRecord& out) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    DbThreadScope scope(db_);
    if (find_locked(name, out, false)) {
        return true;
    }
    if (!mysql.load_or_create_player(name, out)) {
        return false;
    }
    return upsert_locked(out, false);
}

bool FastDbCache::add_exp(const std::string& name, int amount, PlayerRecord& out) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    DbThreadScope scope(db_);
    if (!find_locked(name, out, true)) {
        return false;
    }
    out.exp += amount;
    while (out.exp >= 100) {
        out.exp -= 100;
        ++out.level;
    }
    return upsert_locked(out, true);
}

int FastDbCache::flush_dirty(MysqlStore& mysql) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    DbThreadScope scope(db_);
    auto* db = static_cast<dbDatabase*>(db_);
    dbCursor<CachedPlayer> cursor(dbCursorForUpdate);
    int flushed = 0;
    if (cursor.select("dirty") != 0) {
        do {
            PlayerRecord player;
            player.name = cursor->name;
            player.level = cursor->level;
            player.exp = cursor->exp;
            if (mysql.save_player(player)) {
                cursor->dirty = false;
                cursor->last_save = unix_now();
                cursor.update();
                ++flushed;
            }
        } while (cursor.next());
        db->commit();
    }
    return flushed;
}

}  // namespace demo
