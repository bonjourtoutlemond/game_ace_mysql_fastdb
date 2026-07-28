#pragma once

#include "player_record.h"

// MySQL C API 客户端库（libmysqlclient / mysql.h）。
// 这里没有用更高层的 C++ 封装（如 mysqlpp），而是直接调用 libmysqlclient 的 C 接口：
//   - MYSQL*         ：一个已连接 MySQL 服务器的"连接句柄"（类似 socket fd）
//   - mysql_real_connect / mysql_query / mysql_store_result / mysql_fetch_row
//   等函数都来自 <mysql.h>，由 MySQL 官方提供的客户端库实现。
#include <mysql.h>

#include <memory>
#include <string>
#include <vector>

namespace demo {

// MysqlStore 封装对 MySQL 的所有访问，供 dbcache 进程用来做玩家/好友数据的持久化。
class MysqlStore {
public:
    // 构造时仅创建 pimpl 对象；真正的 MYSQL* 连接在 connect_from_env() 里建立。
    MysqlStore();
    // 析构时如果还有活跃连接，调用 mysql_close 释放 libmysqlclient 资源。
    ~MysqlStore();

    // 从环境变量读取 host/port/user/password/database 并建立 MySQL 连接。
    // 对应 libmysqlclient 的 mysql_init + mysql_options + mysql_real_connect。
    bool connect_from_env();
    // 返回当前是否持有有效连接（MYSQL* 非空）。
    bool is_connected() const;
    // 返回最近一次 MySQL 操作失败时 mysql_error() 给出的错误描述。
    std::string last_error() const;

    // 如果库/表不存在就创建，并预置 30 个 demo 玩家。
    // 依赖 <mysql.h> 的 mysql_query 执行 DDL。
    bool ensure_schema();
    // 从 MySQL 读取玩家；不存在则 INSERT 一条默认记录（level=1,exp=0）后返回。
    bool load_or_create_player(const std::string& name, PlayerRecord& out);
    // 写入或更新玩家等级/经验（INSERT ... ON DUPLICATE KEY UPDATE）。
    bool save_player(const PlayerRecord& player);
    // 判断玩家名是否存在（SELECT 1 ... LIMIT 1）。
    bool player_exists(const std::string& name);
    // 分页列举玩家（SELECT ... ORDER BY name LIMIT ? OFFSET ?）。
    int list_players(int offset, int limit, std::vector<PlayerRecord>& out);
    // 在 friendships 表里插入双向好友关系，整段用事务包裹（START/COMMIT/ROLLBACK）。
    bool add_friendship(const std::string& player, const std::string& target);
    // 判断两玩家是否为好友（SELECT 1 ... LIMIT 1）。
    bool are_friends(const std::string& player, const std::string& target);
    // 列举某玩家的所有好友名。
    int list_friends(const std::string& player, std::vector<std::string>& out);

private:
    // pimpl：把 libmysqlclient 的 MYSQL* 句柄和辅助函数藏进 .cpp，
    // 避免把 mysql.h 的细节透出到头文件，也减少编译依赖。
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace demo
