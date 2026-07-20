#include "mysql_store.h"

#include "common.h"

#include <mysql.h>

#include <algorithm>

#include <cstdlib>
#include <sstream>

namespace demo {

struct MysqlStore::Impl {
    MYSQL* mysql = nullptr;
    std::string database = "ace_game_demo";
    std::string last_error;

    std::string escape(const std::string& value) {
        std::string out;
        out.resize(value.size() * 2 + 1);
        const unsigned long n = mysql_real_escape_string(mysql, out.data(), value.data(), static_cast<unsigned long>(value.size()));
        out.resize(n);
        return out;
    }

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
        mysql_close(impl_->mysql);
    }
}

bool MysqlStore::connect_from_env() {
    const char* host = std::getenv("ACE_DEMO_MYSQL_HOST");
    const char* port = std::getenv("ACE_DEMO_MYSQL_PORT");
    const char* user = std::getenv("ACE_DEMO_MYSQL_USER");
    const char* pass = std::getenv("ACE_DEMO_MYSQL_PASSWORD");
    const char* db = std::getenv("ACE_DEMO_MYSQL_DATABASE");

    impl_->database = db != nullptr && *db != '\0' ? db : "ace_game_demo";
    impl_->mysql = mysql_init(nullptr);
    if (impl_->mysql == nullptr) {
        impl_->last_error = "mysql_init failed";
        return false;
    }

    const unsigned int timeout = 3;
    mysql_options(impl_->mysql, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);

    if (mysql_real_connect(
            impl_->mysql,
            host != nullptr && *host != '\0' ? host : "127.0.0.1",
            user != nullptr && *user != '\0' ? user : "root",
            pass != nullptr ? pass : "",
            nullptr,
            static_cast<unsigned int>(parse_int(port, 3307)),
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
    if (!impl_->query("CREATE DATABASE IF NOT EXISTS `" + impl_->database + "`")) {
        return false;
    }
    if (!impl_->query("USE `" + impl_->database + "`")) {
        return false;
    }
    if (!impl_->query(
        "CREATE TABLE IF NOT EXISTS players ("
        "name VARCHAR(64) NOT NULL PRIMARY KEY,"
        "level INT NOT NULL DEFAULT 1,"
        "exp INT NOT NULL DEFAULT 0,"
        "updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP"
        ") ENGINE=InnoDB")) {
        return false;
    }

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
    const std::string escaped = impl_->escape(name);
    const std::string sql = "SELECT name, level, exp FROM players WHERE name='" + escaped + "' LIMIT 1";
    if (!impl_->query(sql)) {
        return false;
    }

    MYSQL_RES* res = mysql_store_result(impl_->mysql);
    if (res == nullptr) {
        impl_->last_error = mysql_error(impl_->mysql);
        return false;
    }
    MYSQL_ROW row = mysql_fetch_row(res);
    if (row != nullptr) {
        out.name = row[0] != nullptr ? row[0] : name;
        out.level = row[1] != nullptr ? std::atoi(row[1]) : 1;
        out.exp = row[2] != nullptr ? std::atoi(row[2]) : 0;
        mysql_free_result(res);
        return true;
    }
    mysql_free_result(res);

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
    const bool exists = mysql_fetch_row(res) != nullptr;
    mysql_free_result(res);
    return exists;
}

bool MysqlStore::save_player(const PlayerRecord& player) {
    const std::string escaped = impl_->escape(player.name);
    std::ostringstream sql;
    sql << "INSERT INTO players(name, level, exp) VALUES('"
        << escaped << "'," << player.level << "," << player.exp << ") "
        << "ON DUPLICATE KEY UPDATE level=VALUES(level), exp=VALUES(exp)";
    return impl_->query(sql.str());
}

}  // namespace demo
