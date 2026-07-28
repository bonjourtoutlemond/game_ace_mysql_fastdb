#include "fastdb_cache.h"

#include "common.h"

#include <ace/Guard_T.h>

// fastdb 公共头：dbDatabase、dbCursor、dbQuery、insert、REGISTER 等都在这里
#include <fastdb.h>

#include <filesystem>

// 把 fastdb 的符号引入当前命名空间，这样 dbDatabase/CachedPlayer 等无需加 fastdb:: 前缀
USE_FASTDB_NAMESPACE

namespace {

// 玩家缓存记录：对应 fastdb 中的一张“内存表”
// 字段类型都用 fastdb 内建类型：char const* 字符串、int4 32位整型、bool 布尔、db_int8 64位整型
class CachedPlayer {
public:
    char const* name;   // 玩家名（主键）
    int4 level;         // 等级
    int4 exp;           // 经验
    bool dirty;         // 脏标记：true 表示该记录在内存中被改过、尚未落盘到 MySQL
    db_int8 last_save;  // 上次落盘时间（Unix 秒），用于追踪缓存寿命

    // 用 TYPE_DESCRIPTOR 描述表结构：KEY 声明主键并建“索引+哈希”加速按 name 查询；
    // FIELD 声明其余普通字段
    TYPE_DESCRIPTOR((
        KEY(name, INDEXED | HASHED),
        FIELD(level),
        FIELD(exp),
        FIELD(dirty),
        FIELD(last_save)));
};

// 把 CachedPlayer 注册成 fastdb 的一张表（fastdb 通过注册宏识别可持久化的类）
REGISTER(CachedPlayer);

// 返回当前 Unix 时间戳（秒），用于 last_save 字段
db_int8 unix_now() {
    return static_cast<db_int8>(std::time(nullptr));
}

// RAII 辅助类：fastdb 要求“每个线程在使用 dbDatabase 前先 attach，用完后 detach”
// 构造时 attach，析构时 detach，保证多线程访问 fastdb 时正确绑定/解绑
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

// 打开 fastdb 数据库：以文件持久化模式建立本地库，数据落在 .fdb 文件（崩溃可恢复）
bool FastDbCache::open(const std::string& file_name) {
    // 确保 .fdb 所在目录存在
    std::filesystem::create_directories(std::filesystem::path(file_name).parent_path());
    // 创建 fastdb 数据库对象
    auto* db = new dbDatabase;
    // 以 "ace_game_fastdb_cache" 为库名、file_name 为文件名打开（返回 false 表示打开失败）
    if (!db->open("ace_game_fastdb_cache", file_name.c_str())) {
        delete db;
        return false;
    }
    // 保存句柄供后续操作使用
    db_ = db;
    return true;
}

// 关闭 fastdb 数据库并释放资源（需在持有 mutex_ 时调用，保证无并发访问）
void FastDbCache::close() {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    if (db_ != nullptr) {
        auto* db = static_cast<dbDatabase*>(db_);
        // 关闭库（写盘并释放文件句柄）
        db->close();
        delete db;
        db_ = nullptr;
    }
}

// 在 fastdb 中按玩家名查找一条记录，并填充到 out
// for_update=true 时用“可更新游标”（加锁，便于后续原地修改），false 时用“只读游标”
bool FastDbCache::find_locked(const std::string& name, PlayerRecord& out, bool for_update) {
    auto* db = static_cast<dbDatabase*>(db_);
    (void)db;
    // 创建指向 CachedPlayer 表的游标；模式由 for_update 决定（更新 or 只读）
    dbCursor<CachedPlayer> cursor(for_update ? dbCursorForUpdate : dbCursorViewOnly);
    // 构造查询：等价于 SQL 的 "name = ?"
    dbQuery query;
    query = "name=", name.c_str();
    // select 返回命中的记录数；0 表示没找到该玩家
    if (cursor.select(query) == 0) {
        return false;
    }
    // 读出当前记录的字段（游标 -> 指向当前行）
    out.name = cursor->name;
    out.level = cursor->level;
    out.exp = cursor->exp;
    return true;
}

// 在 fastdb 中“插入或更新”一条玩家记录（upsert）
// dirty 表示写回后是否标记脏（true=经验变化待刷盘，false=刚从 MySQL 载入无需刷盘）
bool FastDbCache::upsert_locked(const PlayerRecord& player, bool dirty) {
    auto* db = static_cast<dbDatabase*>(db_);
    // 用可更新游标定位记录
    dbCursor<CachedPlayer> cursor(dbCursorForUpdate);
    dbQuery query;
    query = "name=", player.name.c_str();
    if (cursor.select(query) != 0) {
        // 已存在：原地修改字段并提交
        cursor->level = player.level;
        cursor->exp = player.exp;
        cursor->dirty = dirty;
        // 若本次标记为脏则保留原 last_save（等待真正刷盘时再更新），否则刷新落盘时间
        cursor->last_save = dirty ? cursor->last_save : unix_now();
        cursor.update();
        db->commit();
        return true;
    }

    // 不存在：构造一条新记录并插入表
    CachedPlayer cached{};
    cached.name = player.name.c_str();
    cached.level = player.level;
    cached.exp = player.exp;
    cached.dirty = dirty;
    // 新记录若为脏，last_save 暂置 0（表示尚未落盘）；否则记录当前时间
    cached.last_save = dirty ? 0 : unix_now();
    insert(cached);
    db->commit();
    return true;
}

// 登录：先查 fastdb 缓存，命中直接返回；未命中则回源 MySQL（载入或新建），再写入缓存
bool FastDbCache::login(const std::string& name, MysqlStore& mysql, PlayerRecord& out) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    // 将当前线程绑定到 fastdb（多线程安全访问）
    DbThreadScope scope(db_);
    // 1) 缓存命中：直接返回内存中的玩家数据，无需访问 MySQL
    if (find_locked(name, out, false)) {
        return true;
    }
    // 2) 缓存未命中：从 MySQL 载入（不存在则创建默认玩家）
    if (!mysql.load_or_create_player(name, out)) {
        return false;
    }
    // 3) 把 MySQL 的数据写进 fastdb 缓存（dirty=false：刚载入，无需再刷盘）
    return upsert_locked(out, false);
}

// 加经验：在 fastdb 中查到玩家 -> 累加经验、满 100 升 1 级 -> 标记脏并写回缓存
bool FastDbCache::add_exp(const std::string& name, int amount, PlayerRecord& out) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    DbThreadScope scope(db_);
    // 用可更新游标定位该玩家（加锁，便于原地修改）
    if (!find_locked(name, out, true)) {
        return false;
    }
    // 累加经验，每满 100 经验升 1 级
    out.exp += amount;
    while (out.exp >= 100) {
        out.exp -= 100;
        ++out.level;
    }
    // 写回缓存并标记 dirty=true（数据已变，等待 flush_dirty 落盘到 MySQL）
    return upsert_locked(out, true);
}

// 刷盘：扫描所有 dirty 记录，逐条落盘到 MySQL；成功后清除脏标记并更新 last_save
int FastDbCache::flush_dirty(MysqlStore& mysql) {
    ACE_Guard<ACE_Thread_Mutex> guard(mutex_);
    DbThreadScope scope(db_);
    auto* db = static_cast<dbDatabase*>(db_);
    // 可更新游标，用于遍历并修改 dirty 记录
    dbCursor<CachedPlayer> cursor(dbCursorForUpdate);
    int flushed = 0;
    // select("dirty") 选出所有 dirty 字段为 true 的记录
    if (cursor.select("dirty") != 0) {
        do {
            PlayerRecord player;
            player.name = cursor->name;
            player.level = cursor->level;
            player.exp = cursor->exp;
            // 落盘持久化：把这条脏记录写回 MySQL
            if (mysql.save_player(player)) 
            {
                // 落盘成功：清除脏标记并记录本次落盘时间
                cursor->dirty = false;
                cursor->last_save = unix_now();
                cursor.update();
                ++flushed;
            }
        } while (cursor.next());  // 游标移到下一条 dirty 记录
        db->commit();  // 一次性提交所有更新
    }
    return flushed;  // 返回本次成功落盘的玩家数量
}

}  // namespace demo
