#include "mysql_store.h"

#include "common.h"

// libmysqlclient 的 C 接口头文件：提供 MYSQL* 连接句柄与所有客户端函数声明。
// 这是 MySQL 官方提供的客户端库，编译时需要链接 libmysql / libmysqlclient。
#include <mysql.h>

#include <algorithm>

#include <cstdlib>
#include <sstream>

namespace demo {

struct MysqlStore::Impl {
    // MYSQL* 是 libmysqlclient 的连接句柄：连接成功后它内部持有 socket、
    // 鉴权信息、字符集等状态；后续所有 mysql_query / mysql_store_result 都靠它。
    MYSQL* mysql = nullptr;
    std::string database = "ace_game_demo2";
    std::string last_error;

    // mysql_real_escape_string：按当前连接的字符集转义 SQL 字符串里的特殊字符
    //（单引号、反斜杠、换行等），防止玩家名等用户输入造成 SQL 注入或语法错误。
    // 注意必须用"已连接"的 mysql 句柄调用，因为它依赖连接协商出的字符集。
    std::string escape(const std::string& value) {
        std::string out;
        out.resize(value.size() * 2 + 1);  // 最坏情况下每个字符转义成两个，留足空间
        const unsigned long n = mysql_real_escape_string(mysql, out.data(), value.data(), static_cast<unsigned long>(value.size()));
        out.resize(n);
        return out;
    }

    // mysql_query：把一段 SQL 文本发给 MySQL 服务器执行（同步阻塞，直到服务器返回结果）。
    // 成功返回 0；失败把 mysql_error() 的错误文案记到 last_error，返回 false。
    bool query(const std::string& sql) {
        if (mysql_query(mysql, sql.c_str()) != 0) {
            last_error = mysql_error(mysql);
            return false;
        }
        return true;
    }
};

MysqlStore::MysqlStore() : impl_(new Impl) {}

MysqlStore::~MysqlStore() {
    if (impl_->mysql != nullptr) {
        // mysql_close：断开与 MySQL 的连接，释放 libmysqlclient 在 MYSQL* 上分配的资源。
        mysql_close(impl_->mysql);
    }
}

bool MysqlStore::connect_from_env() {
    // 从环境变量读取连接参数（避免把账号密码写死在代码里）。
    const char* host = std::getenv("ACE_DEMO_MYSQL_HOST");
    const char* port = std::getenv("ACE_DEMO_MYSQL_PORT");
    const char* user = std::getenv("ACE_DEMO_MYSQL_USER");
    const char* pass = std::getenv("ACE_DEMO_MYSQL_PASSWORD");
    const char* db = std::getenv("ACE_DEMO_MYSQL_DATABASE");

    impl_->database = db != nullptr && *db != '\0' ? db : "ace_game_demo2";
    // mysql_init：分配并初始化一个 MYSQL 对象（此时尚未连接服务器）。
    impl_->mysql = mysql_init(nullptr);
    if (impl_->mysql == nullptr) {
        impl_->last_error = "mysql_init failed";
        return false;
    }

    // mysql_options：在 connect 之前设置连接选项；这里把连接超时设为 3 秒，
    // 避免 MySQL 不可达时 mysql_real_connect 长时间卡住。
    const unsigned int timeout = 3;
    mysql_options(impl_->mysql, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);

    // mysql_real_connect：真正建立 TCP 连接到 MySQL 服务器并完成握手/鉴权。
    // 参数依次是：句柄、host、user、pass、db(此处传 nullptr，稍后用 USE 切换)、
    // port、unix_socket(nullptr=用 TCP)、client_flag(0)。
    // 返回 nullptr 表示连接失败，用 mysql_error() 取原因。
    if (mysql_real_connect(
            impl_->mysql,
            host != nullptr && *host != '\0' ? host : "127.0.0.1",
            user != nullptr && *user != '\0' ? user : "root",
            pass != nullptr ? pass : "",
            nullptr,
            static_cast<unsigned int>(parse_int(port, 3308)),
            nullptr,
            0) == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return false;
    }
    return true;
}

bool MysqlStore::is_connected() const {
    return impl_->mysql != nullptr;
}

std::string MysqlStore::last_error() const {
    return impl_->last_error;
}

bool MysqlStore::ensure_schema() {
    // 创建数据库（若不存在）。mysql_query 执行一条 DDL，CREATE DATABASE IF NOT EXISTS 幂等。
    if (!impl_->query("CREATE DATABASE IF NOT EXISTS `" + impl_->database + "`")) {
        return false;
    }
    // 切换到目标库（相当于 SQL 里的 USE dbname）。
    if (!impl_->query("USE `" + impl_->database + "`")) {
        return false;
    }
    // 创建 players 表：name 为主键，level/exp 整型，updated_at 自动维护更新时间。InnoDB 引擎支持事务。
    if (!impl_->query(
        "CREATE TABLE IF NOT EXISTS players ("
        "name VARCHAR(64) NOT NULL PRIMARY KEY,"
        "level INT NOT NULL DEFAULT 1,"
        "exp INT NOT NULL DEFAULT 0,"
        "updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP"
        ") ENGINE=InnoDB")) {
        return false;
    }
    // 创建 friendships 表：用 (player_name, friend_name) 复合主键表达双向好友中的"一条边"，
    // 并在 friend_name 上建索引，方便"反向查我是谁的好友"。
    if (!impl_->query(
        "CREATE TABLE IF NOT EXISTS friendships ("
        "player_name VARCHAR(64) NOT NULL,"
        "friend_name VARCHAR(64) NOT NULL,"
        "created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,"
        "PRIMARY KEY(player_name, friend_name),"
        "INDEX idx_friend_name(friend_name)"
        ") ENGINE=InnoDB")) {
        return false;
    }

    // 预置 30 个 demo 玩家，方便客户端 Discover 功能直接看到数据。
    for (int i = 1; i <= 30; ++i) {
        std::ostringstream name;
        name << "demo_" << (i < 10 ? "0" : "") << i;
        PlayerRecord player;
        player.name = name.str();
        player.level = 1 + (i % 12);
        player.exp = (i * 7) % 100;
        if (!save_player(player)) {
            return false;
        }
    }

    return true;
}

bool MysqlStore::load_or_create_player(const std::string& name, PlayerRecord& out) {
    // 用 escape 转义玩家名后再拼进 SQL，防止特殊字符破坏语句。
    const std::string escaped = impl_->escape(name);
    const std::string sql = "SELECT name, level, exp FROM players WHERE name='" + escaped + "' LIMIT 1";
    if (!impl_->query(sql)) {
        return false;
    }

    // mysql_store_result：把上一条 SELECT 的完整结果集从服务器拉到本地内存。
    // 返回 MYSQL_RES*（结果集句柄）；返回 nullptr 表示出错（无结果集）。
    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return false;
    }
    // mysql_fetch_row：逐行从结果集取一行，返回 MYSQL_ROW（char* 数组，每列一个字符串）。
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row != nullptr) {
        out.name = row[0] != nullptr ? row[0] : name;
        out.level = row[1] != nullptr ? std::atoi(row[1]) : 1;
        out.exp = row[2] != nullptr ? std::atoi(row[2]) : 0;
        // mysql_free_result：释放结果集内存，必须调用，否则内存泄漏。
        mysql_free_result(res);
        return true;
    }
    mysql_free_result(res);

    // 查不到就新建一个默认玩家（level=1, exp=0）并落库。
    out.name = name;
    out.level = 1;
    out.exp = 0;
    return save_player(out);
}

int MysqlStore::list_players(int offset, int limit, std::vector<PlayerRecord>& out) {
    out.clear();
    if (limit <= 0) {
        return 0;
    }
    std::ostringstream sql;
    sql << "SELECT name, level, exp FROM players ORDER BY name ASC LIMIT "
        << limit << " OFFSET " << std::max(0, offset);
    if (!impl_->query(sql.str())) {
        return 0;
    }

    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return 0;
    }

    int count = 0;
    MYSQL_ROW row;
    // 循环 mysql_fetch_row 把每一行转成 PlayerRecord 塞进 out。
    while ((row = mysql_fetch_row(res)) != nullptr) {
        PlayerRecord player;
        player.name = row[0] != nullptr ? row[0] : "";
        player.level = row[1] != nullptr ? std::atoi(row[1]) : 1;
        player.exp = row[2] != nullptr ? std::atoi(row[2]) : 0;
        if (!player.name.empty()) {
            out.push_back(std::move(player));
            ++count;
        }
    }
    mysql_free_result(res);
    return count;
}

bool MysqlStore::player_exists(const std::string& name) {
    const std::string escaped = impl_->escape(name);
    const std::string sql = "SELECT 1 FROM players WHERE name='" + escaped + "' LIMIT 1";
    if (!impl_->query(sql)) {
        return false;
    }

    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return false;
    }
    // 只要能 fetch 到一行就说明存在。
    const bool exists = mysql_fetch_row(res) != nullptr;
    mysql_free_result(res);
    return exists;
}

bool MysqlStore::save_player(const PlayerRecord& player) {
    const std::string escaped = impl_->escape(player.name);
    std::ostringstream sql;
    // INSERT ... ON DUPLICATE KEY UPDATE：若 name 已存在则改为更新 level/exp，
    // 不存在则插入，一条语句兼顾"新建/覆盖"，依赖 name 主键去重。VALUES(level) 引用本次插入的值。
    sql << "INSERT INTO players(name, level, exp) VALUES('"
        << escaped << "'," << player.level << "," << player.exp << ") "
        << "ON DUPLICATE KEY UPDATE level=VALUES(level), exp=VALUES(exp)";
    return impl_->query(sql.str());
}

bool MysqlStore::add_friendship(const std::string& player, const std::string& target) {
    if (player.empty() || target.empty() || player == target) {
        impl_->last_error = "invalid friendship";
        return false;
    }

    const std::string player_escaped = impl_->escape(player);
    const std::string target_escaped = impl_->escape(target);

    // 用事务保证"双向两条好友边"要么同时成功、要么都回滚（避免只写一半导致数据不一致）。
    if (!impl_->query("START TRANSACTION")) {
        return false;
    }

    std::ostringstream first;
    first << "INSERT IGNORE INTO friendships(player_name, friend_name) VALUES('"
          << player_escaped << "','" << target_escaped << "')";
    if (!impl_->query(first.str())) {
        impl_->query("ROLLBACK");  // 第一条失败，撤销已开始的（虽还没写）事务
        return false;
    }

    std::ostringstream second;
    second << "INSERT IGNORE INTO friendships(player_name, friend_name) VALUES('"
          << target_escaped << "','" << player_escaped << "')";
    if (!impl_->query(second.str())) {
        impl_->query("ROLLBACK");  // 第二条失败，回滚第一条的插入
        return false;
    }

    // 两条都成功才提交事务。
    return impl_->query("COMMIT");
}

bool MysqlStore::are_friends(const std::string& player, const std::string& target) {
    const std::string player_escaped = impl_->escape(player);
    const std::string target_escaped = impl_->escape(target);
    const std::string sql =
        "SELECT 1 FROM friendships WHERE player_name='" + player_escaped +
        "' AND friend_name='" + target_escaped + "' LIMIT 1";
    if (!impl_->query(sql)) {
        return false;
    }

    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return false;
    }
    const bool exists = mysql_fetch_row(res) != nullptr;
    mysql_free_result(res);
    return exists;
}

int MysqlStore::list_friends(const std::string& player, std::vector<std::string>& out) {
    out.clear();
    const std::string player_escaped = impl_->escape(player);
    const std::string sql =
        "SELECT friend_name FROM friendships WHERE player_name='" + player_escaped +
        "' ORDER BY friend_name ASC";
    if (!impl_->query(sql)) {
        return 0;
    }

    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return 0;
    }

    int count = 0;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(res)) != nullptr) {
        const std::string name = row[0] != nullptr ? row[0] : "";
        if (!name.empty()) {
            out.push_back(name);
            ++count;
        }
    }
    mysql_free_result(res);
    return count;
}

}  // namespace demo
