#include "common/common.h"

// ACE 在这个文件里主要承担三类职责：
// 1. socket 封装：ACE_INET_Addr / ACE_SOCK_Acceptor / ACE_SOCK_Stream
//    分别对应“地址”“监听 socket”“已连接 socket”。
// 2. 线程与同步：ACE_Thread_Manager 负责创建工作线程，
//    ACE_Thread_Mutex + ACE_Guard 负责保护共享状态。
// 3. 跨平台小工具：ACE_OS::sleep 这类函数屏蔽 Windows/Linux API 差异。
#include <ace/Guard_T.h>
#include <ace/OS_NS_unistd.h>
#include <ace/Thread_Manager.h>
#include <ace/Thread_Mutex.h>

#include <map>
#include <memory>
#include <cctype>
#include <sstream>
#include <vector>

namespace {

struct Session {
    // ACE_SOCK_Stream 是“已经建立连接的 TCP socket”对象。
    // 每个客户端连接对应一个 Session，也就对应一个独立的 stream。
    // 后续 demo::send_line / demo::recv_line 都是在这个 stream 上收发文本行。
    ACE_SOCK_Stream stream;

    // 每个客户端连接会被两个方向写入：
    // - client_thread 处理客户端请求时会回复；
    // - inter_connection_thread 收到跨服投递时，也可能给这个玩家推送消息。
    // ACE_SOCK_Stream 本身不保证多线程写入的应用层消息边界，所以用每个
    // Session 自己的互斥锁串行化写操作，避免两条消息交错写到同一 socket。
    ACE_Thread_Mutex write_mutex;
    std::string player;
    bool json_mode = false;
};

struct State {
    std::string game_id = "game1";
    std::string public_host = "127.0.0.1";
    uint16_t client_port = 5001;
    uint16_t intra_port = 6001;
    demo::Endpoint inter{"127.0.0.1", 7000};
    demo::Endpoint dbcache{"127.0.0.1", 9000};

    // sessions 是“玩家名 -> 在线连接”的全局路由表。
    // 每个客户端连接在独立 ACE 线程中运行，同时 inter 投递线程也会查这个表，
    // 因此所有读写都必须用 ACE_Thread_Mutex 保护。
    ACE_Thread_Mutex sessions_mutex;
    std::map<std::string, std::shared_ptr<Session>> sessions;
};

bool safe_send(const std::shared_ptr<Session>& session, const std::string& line) {
    // ACE_Guard 是 ACE 的 RAII 锁封装：构造时 lock，离开作用域自动 unlock。
    // 这里的好处是即使 demo::send_line 中途返回 false，也不会忘记释放 mutex。
    ACE_Guard<ACE_Thread_Mutex> guard(session->write_mutex);
    return demo::send_line(session->stream, line);
}

std::string json_escape(const std::string& value) {
    std::string out;
    for (const char ch : value) {
        switch (ch) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20) {
                    out += ' ';
                } else {
                    out += ch;
                }
                break;
        }
    }
    return out;
}

std::string json_string(const std::string& value) {
    return "\"" + json_escape(value) + "\"";
}

std::string json_error(const std::string& message) {
    return "{\"type\":\"error\",\"ok\":false,\"message\":" + json_string(message) + "}";
}

std::string json_ack(const std::string& type, const std::string& message) {
    return "{\"type\":" + json_string(type) + ",\"ok\":true,\"message\":" + json_string(message) + "}";
}

void skip_json_ws(const std::string& text, size_t& pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
}

bool parse_json_string_value(const std::string& text, size_t& pos, std::string& out) {
    skip_json_ws(text, pos);
    if (pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < text.size()) {
        const char ch = text[pos++];
        if (ch == '"') {
            return true;
        }
        if (ch == '\\' && pos < text.size()) {
            const char esc = text[pos++];
            switch (esc) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                default: out += esc; break;
            }
        } else {
            out += ch;
        }
    }
    return false;
}

bool parse_json_bare_value(const std::string& text, size_t& pos, std::string& out) {
    skip_json_ws(text, pos);
    const size_t begin = pos;
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}') {
        ++pos;
    }
    out = demo::trim(text.substr(begin, pos - begin));
    return !out.empty();
}

bool parse_json_object(const std::string& text, std::map<std::string, std::string>& out) {
    out.clear();
    size_t pos = 0;
    skip_json_ws(text, pos);
    if (pos >= text.size() || text[pos] != '{') {
        return false;
    }
    ++pos;

    while (pos < text.size()) {
        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }

        std::string key;
        if (!parse_json_string_value(text, pos, key)) {
            return false;
        }
        skip_json_ws(text, pos);
        if (pos >= text.size() || text[pos] != ':') {
            return false;
        }
        ++pos;

        std::string value;
        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == '"') {
            if (!parse_json_string_value(text, pos, value)) {
                return false;
            }
        } else if (!parse_json_bare_value(text, pos, value)) {
            return false;
        }
        out[key] = value;

        skip_json_ws(text, pos);
        if (pos < text.size() && text[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }
    }
    return false;
}

std::string json_field(const std::map<std::string, std::string>& object, const std::string& name) {
    const auto it = object.find(name);
    return it == object.end() ? std::string{} : it->second;
}

void publish_online(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_ONLINE " + player + " " + state.game_id, &response);
}

void publish_offline(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_OFFLINE " + player, &response);
}

bool login_player(State& state, const std::shared_ptr<Session>& session, const std::string& player) {
    std::string response;
    if (!demo::request_line(state.dbcache, "LOGIN " + player, &response)) {
        safe_send(session, "ERR dbcache offline");
        return false;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        safe_send(session, "ERR login failed: " + response);
        return false;
    }

    {
        // 登录会修改全局在线表。这个表被客户端线程和 inter 投递线程共同访问，
        // 所以用 ACE_Guard 保护整个“删除旧玩家名、设置新玩家名、插入新映射”
        // 的临界区，保证路由表始终处于一致状态。
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        if (!session->player.empty()) {
            state.sessions.erase(session->player);
        }
        session->player = player;
        state.sessions[player] = session;
    }
    publish_online(state, player);

    std::ostringstream os;
    os << "OK login " << player << " level=" << parts[3] << " exp=" << parts[4]
       << " game=" << state.game_id;
    safe_send(session, os.str());
    return true;
}

bool check_friend(State& state, const std::string& player, const std::string& target, std::string& error) {
    std::string response;
    if (!demo::request_line(state.inter, "IS_FRIEND " + player + " " + target, &response)) {
        error = "ERR inter offline";
        return false;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() >= 3 && parts[0] == "OK" && parts[1] == "FRIEND" && parts[2] == "YES") {
        return true;
    }

    error = "ERR not friend with " + target + ", add friend first";
    return false;
}

void route_social(State& state, const std::shared_ptr<Session>& session, const std::string& verb, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }
    if (parts.size() < 3) {
        safe_send(session, "ERR usage: say|team|guild <target> <message>");
        return;
    }

    const std::string target = parts[1];
    const std::string body = demo::join_from(parts, 2);

    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(state, session->player, target, error)) {
            safe_send(session, error);
            return;
        }
    }

    std::string response;
    const std::string request = "ROUTE_" + verb + " " + session->player + " " + target + " " + body;
    if (!demo::request_line(state.inter, request, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

void add_exp(State& state, const std::shared_ptr<Session>& session, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }

    const int amount = parts.size() >= 2 ? demo::parse_int(parts[1].c_str(), 10) : 10;
    std::string response;
    if (!demo::request_line(state.dbcache, "ADD_EXP " + session->player + " " + std::to_string(amount), &response)) {
        safe_send(session, "ERR dbcache offline");
        return;
    }
    safe_send(session, response);
}

void friend_add(State& state, const std::shared_ptr<Session>& session, const std::vector<std::string>& parts) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }
    if (parts.size() < 3) {
        safe_send(session, "ERR usage: friend add <target>");
        return;
    }

    const std::string target = parts[2];
    if (target == session->player) {
        safe_send(session, "ERR cannot add yourself");
        return;
    }

    std::string exist_resp;
    if (!demo::request_line(state.dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        safe_send(session, "ERR dbcache offline");
        return;
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        safe_send(session, "ERR player not found: " + target);
        return;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_ADD " + session->player + " " + target, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

void friend_list(State& state, const std::shared_ptr<Session>& session) {
    if (session->player.empty()) {
        safe_send(session, "ERR please login first");
        return;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_LIST " + session->player, &response)) {
        safe_send(session, "ERR inter offline");
        return;
    }
    safe_send(session, response);
}

bool json_login(State& state, const std::shared_ptr<Session>& session, const std::string& player) {
    if (player.empty()) {
        safe_send(session, json_error("missing field: name"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "LOGIN " + player, &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        safe_send(session, json_error("login failed: " + response));
        return true;
    }

    {
        // JSON 登录路径和普通文本登录路径一样，也要在锁内更新全局在线表。
        // ACE_Thread_Mutex 是平台无关的互斥量；在 Windows 下底层会映射到
        // 对应的原生同步机制。
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        if (!session->player.empty()) {
            state.sessions.erase(session->player);
        }
        session->player = player;
        state.sessions[player] = session;
    }
    publish_online(state, player);

    std::ostringstream os;
    os << "{\"type\":\"login\",\"ok\":true,\"name\":" << json_string(player)
       << ",\"level\":" << parts[3]
       << ",\"exp\":" << parts[4]
       << ",\"game\":" << json_string(state.game_id) << "}";
    safe_send(session, os.str());
    return true;
}

bool json_friend_add(State& state, const std::shared_ptr<Session>& session, const std::string& target) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }
    if (target.empty()) {
        safe_send(session, json_error("missing field: target"));
        return true;
    }
    if (target == session->player) {
        safe_send(session, json_error("cannot add yourself"));
        return true;
    }

    std::string exist_resp;
    if (!demo::request_line(state.dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        safe_send(session, json_error("player not found: " + target));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_ADD " + session->player + " " + target, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }
    safe_send(session, "{\"type\":\"friend_added\",\"ok\":true,\"target\":" + json_string(target) + "}");
    return true;
}

bool json_friend_list(State& state, const std::shared_ptr<Session>& session) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.inter, "FRIEND_LIST " + session->player, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "FRIENDS") {
        safe_send(session, json_error("friend list failed: " + response));
        return true;
    }

    const int count = demo::parse_int(parts[2].c_str(), 0);
    std::ostringstream os;
    os << "{\"type\":\"friend_list\",\"ok\":true,\"friends\":[";
    for (int i = 0; i < count; ++i) {
        const size_t index = static_cast<size_t>(3 + i);
        if (index >= parts.size()) {
            break;
        }
        if (i > 0) {
            os << ",";
        }
        os << json_string(parts[index]);
    }
    os << "]}";
    safe_send(session, os.str());
    return true;
}

bool json_list_players(State& state, const std::shared_ptr<Session>& session, int offset, int limit) {
    if (limit <= 0 || limit > 50) {
        limit = 10;
    }
    if (offset < 0) {
        offset = 0;
    }

    std::string response;
    const std::string request = "LIST_PLAYERS " + std::to_string(offset) + " " + std::to_string(limit);
    if (!demo::request_line(state.dbcache, request, &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "LIST") {
        safe_send(session, json_error("list players failed: " + response));
        return true;
    }

    const int count = demo::parse_int(parts[2].c_str(), 0);
    std::ostringstream os;
    os << "{\"type\":\"player_list\",\"ok\":true,\"offset\":" << offset << ",\"players\":[";
    for (int i = 0; i < count; ++i) {
        const size_t base = static_cast<size_t>(3 + i * 2);
        if (base + 1 >= parts.size()) {
            break;
        }
        if (i > 0) {
            os << ",";
        }
        os << "{\"name\":" << json_string(parts[base]) << ",\"level\":" << parts[base + 1] << "}";
    }
    os << "]}";
    safe_send(session, os.str());
    return true;
}

bool json_social(State& state, const std::shared_ptr<Session>& session, const std::string& verb, const std::string& target, const std::string& body) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }
    if (target.empty()) {
        safe_send(session, json_error("missing field: target"));
        return true;
    }
    if (body.empty()) {
        safe_send(session, json_error("missing field: message"));
        return true;
    }

    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(state, session->player, target, error)) {
            safe_send(session, json_error(error));
            return true;
        }
    }

    std::string response;
    const std::string request = "ROUTE_" + verb + " " + session->player + " " + target + " " + body;
    if (!demo::request_line(state.inter, request, &response)) {
        safe_send(session, json_error("inter offline"));
        return true;
    }
    safe_send(session, json_ack("route", response));
    return true;
}

bool json_add_exp(State& state, const std::shared_ptr<Session>& session, int amount) {
    if (session->player.empty()) {
        safe_send(session, json_error("please login first"));
        return true;
    }

    std::string response;
    if (!demo::request_line(state.dbcache, "ADD_EXP " + session->player + " " + std::to_string(amount), &response)) {
        safe_send(session, json_error("dbcache offline"));
        return true;
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() >= 5 && parts[0] == "OK" && parts[1] == "PLAYER") {
        std::ostringstream os;
        os << "{\"type\":\"player\",\"ok\":true,\"name\":" << json_string(parts[2])
           << ",\"level\":" << parts[3] << ",\"exp\":" << parts[4] << "}";
        safe_send(session, os.str());
    } else {
        safe_send(session, json_ack("player", response));
    }
    return true;
}

bool handle_json_command(State& state, const std::shared_ptr<Session>& session, const std::string& line) {
    session->json_mode = true;
    std::map<std::string, std::string> object;
    if (!parse_json_object(line, object)) {
        safe_send(session, json_error("bad json object"));
        return true;
    }

    const std::string cmd = json_field(object, "cmd");
    if (cmd == "quit") {
        safe_send(session, "{\"type\":\"bye\",\"ok\":true}");
        return false;
    }
    if (cmd == "login") {
        return json_login(state, session, json_field(object, "name"));
    }
    if (cmd == "friend_add") {
        return json_friend_add(state, session, json_field(object, "target"));
    }
    if (cmd == "friend_list") {
        return json_friend_list(state, session);
    }
    if (cmd == "list_players") {
        const int offset = demo::parse_int(json_field(object, "offset").c_str(), 0);
        const int limit = demo::parse_int(json_field(object, "limit").c_str(), 10);
        return json_list_players(state, session, offset, limit);
    }
    if (cmd == "say") {
        return json_social(state, session, "CHAT", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "team") {
        return json_social(state, session, "TEAM", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "guild") {
        return json_social(state, session, "GUILD", json_field(object, "target"), json_field(object, "message"));
    }
    if (cmd == "exp") {
        return json_add_exp(state, session, demo::parse_int(json_field(object, "amount").c_str(), 10));
    }

    safe_send(session, json_error("unknown cmd: " + cmd));
    return true;
}

void handle_client(State& state, const std::shared_ptr<Session>& session) {
    safe_send(session, "hello from " + state.game_id + ". commands: login <name>, say <target> <msg>, friend add <name>, friend list, exp [n], quit");

    std::string line;
    // exit 1.连接断开/读失败 时，退出循环 客户端断开、FIN/RST、或超时读不到
    while (demo::recv_line(session->stream, line)) {
        line = demo::trim(line);
        if (line.empty()) {
            continue;
        }
        if (!line.empty() && line.front() == '{') {
            if (!handle_json_command(state, session, line)) {
                // exit 2. JSON 命令解析失败也退出
                break;
            }
            continue;
        }

        const auto parts = demo::split_ws(line, 4);
        if (parts[0] == "quit") {
            // exit 3. 退出命令退出  客户端主动发 quit
            safe_send(session, "bye");
            break;
        } else if (parts[0] == "login" && parts.size() >= 2) {
            login_player(state, session, parts[1]);
        } else if (parts[0] == "say") {
            route_social(state, session, "CHAT", parts);
        } else if (parts[0] == "team") {
            route_social(state, session, "TEAM", parts);
        } else if (parts[0] == "guild") {
            route_social(state, session, "GUILD", parts);
        } else if (parts[0] == "exp") {
            add_exp(state, session, parts);
        } else if (parts[0] == "friend" && parts.size() >= 2) {
            if (parts[1] == "add") {
                friend_add(state, session, parts);
            } else if (parts[1] == "list") {
                friend_list(state, session);
            } else {
                safe_send(session, "ERR usage: friend add <target> | friend list");
            }
        } else {
            safe_send(session, "ERR unknown command");
        }
    }

    std::string old_player;
    {
        // 客户端断线或主动 quit 后，需要从在线表移除玩家。
        // 先在锁内拿到 old_player 并清理 sessions；锁外再通知 inter_server，
        // 避免持锁期间做网络请求，降低阻塞其它线程的时间。
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        old_player = session->player;
        if (!old_player.empty()) {
            state.sessions.erase(old_player);
            session->player.clear();
        }
    }
    if (!old_player.empty()) {
        publish_offline(state, old_player);
    }
    session->stream.close();
}

struct ClientArg {
    State* state;
    std::shared_ptr<Session> session;
};

// ACE_Thread_Manager::spawn 要求线程入口使用 ACE_THR_FUNC_RETURN 返回类型，
// 这样 ACE 可以在不同平台上统一线程函数签名。arg 是 spawn 传入的裸指针；
// 进入线程后立即交给 unique_ptr，确保线程结束时释放 ClientArg。
ACE_THR_FUNC_RETURN client_thread(void* arg) {
    std::unique_ptr<ClientArg> client(static_cast<ClientArg*>(arg));
    handle_client(*client->state, client->session);
    return 0;
}

void handle_inter_delivery(State& state, ACE_SOCK_Stream& stream) {
    std::string line;
    if (!demo::recv_line(stream, line)) {
        stream.close();
        return;
    }

    const auto parts = demo::split_ws(line, 4);
    if (parts.size() < 4) {
        demo::send_line(stream, "ERR bad delivery");
        stream.close();
        return;
    }

    const std::string verb = parts[0];
    const std::string from = parts[1];
    const std::string to = parts[2];
    const std::string body = parts[3];

    std::shared_ptr<Session> target;
    {
        // inter_server 投递消息时会根据目标玩家名查在线 Session。
        // 查表期间加锁，但真正 safe_send 在锁外进行，避免一个慢客户端阻塞
        // 其它玩家登录、下线或消息路由。
        ACE_Guard<ACE_Thread_Mutex> guard(state.sessions_mutex);
        const auto it = state.sessions.find(to);
        if (it != state.sessions.end()) {
            target = it->second;
        }
    }

    if (!target) {
        demo::send_line(stream, "ERR player not on this game");
        stream.close();
        return;
    }

    if (target->json_mode) {
        const char* type = "message";
        if (verb == "DELIVER_CHAT") {
            type = "chat";
        } else if (verb == "DELIVER_TEAM") {
            type = "team";
        } else if (verb == "DELIVER_GUILD") {
            type = "guild";
        }
        safe_send(target, "{\"type\":\"" + std::string(type) + "\",\"from\":" +
                          json_string(from) + ",\"message\":" + json_string(body) + "}");
    } else if (verb == "DELIVER_CHAT") {
        safe_send(target, "[chat] " + from + ": " + body);
    } else if (verb == "DELIVER_TEAM") {
        safe_send(target, "[team] invite from " + from + ": " + body);
    } else if (verb == "DELIVER_GUILD") {
        safe_send(target, "[guild] " + from + ": " + body);
    } else {
        safe_send(target, "[inter] " + from + ": " + body);
    }

    demo::send_line(stream, "OK DELIVERED");
    stream.close();
}

struct InterArg {
    State* state;

    // inter_listener_thread accept 到的是一条来自 inter_server 的短连接。
    // ACE_SOCK_Stream 可以 move/copy 到这个参数结构中，随后由工作线程独占处理。
    ACE_SOCK_Stream stream;
};

// 处理一条 inter_server -> game_server 的投递连接。
// 每个连接交给一个 ACE 线程，读取一行投递命令后转发给本地玩家。
ACE_THR_FUNC_RETURN inter_connection_thread(void* arg) {
    std::unique_ptr<InterArg> client(static_cast<InterArg*>(arg));
    handle_inter_delivery(*client->state, client->stream);
    return 0;
}

// game_server 除了面向玩家的 client_port，还会在 intra_port 上监听 inter_server。
// inter_server 通过这个端口把跨服聊天/队伍/公会消息投递回来。
ACE_THR_FUNC_RETURN inter_listener_thread(void* arg) {
    auto* state = static_cast<State*>(arg);

    // ACE_INET_Addr 封装 IP/端口。这里只传端口表示监听本机所有可用地址；
    // 这是 ACE socket API 里常见的地址对象，用于 open/connect/accept 等调用。
    ACE_INET_Addr listen_addr(state->intra_port);

    // ACE_SOCK_Acceptor 是监听 socket 的面向对象封装：
    // open() 负责 bind/listen，accept() 负责接收新连接并填充 ACE_SOCK_Stream。
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log(state->game_id, "inter-listen failed on port " + std::to_string(state->intra_port));
        return 0;
    }
    demo::log(state->game_id, "inter-listening on " + std::to_string(state->intra_port));

    while (true) {
        // 每次 accept 成功都会得到一个新的 ACE_SOCK_Stream，代表这条 inter 投递连接。
        // 这里为连接分配 InterArg，然后把连接交给独立线程处理；监听线程马上回到
        // accept，继续接收下一条投递连接。
        auto* client = new InterArg{state, ACE_SOCK_Stream{}};
        if (acceptor.accept(client->stream) == 0) {
            // ACE_Thread_Manager 是 ACE 的线程管理单例，spawn 会创建一个新线程执行
            // inter_connection_thread。后续也可以用它统一管理线程组/等待线程结束。
            ACE_Thread_Manager::instance()->spawn(inter_connection_thread, client);
        } else {
            delete client;
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    State state;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--id" && i + 1 < argc) {
            state.game_id = argv[++i];
        } else if (arg == "--client-port" && i + 1 < argc) {
            state.client_port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.client_port));
        } else if (arg == "--intra-port" && i + 1 < argc) {
            state.intra_port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.intra_port));
        } else if (arg == "--inter-port" && i + 1 < argc) {
            state.inter.port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.inter.port));
        } else if (arg == "--db-port" && i + 1 < argc) {
            state.dbcache.port = static_cast<uint16_t>(demo::parse_int(argv[++i], state.dbcache.port));
        }
    }

    // 先启动内部投递监听线程。注意这里传入的是 &state，它在 main 的整个生命周期
    // 内都有效；game_server 是常驻进程，所以这个指针不会在线程运行期间失效。
    ACE_Thread_Manager::instance()->spawn(inter_listener_thread, &state);

    // 简单等一下内部监听端口起来，再向 inter_server 注册本 game_server。
    // ACE_OS::sleep 是 ACE 的跨平台 sleep 包装，避免直接依赖 Windows Sleep
    // 或 POSIX sleep 的差异。
    ACE_OS::sleep(1);

    std::string response;
    const std::string register_cmd = "GAME_REGISTER " + state.game_id + " " + state.public_host + " " + std::to_string(state.intra_port);
    if (!demo::request_line(state.inter, register_cmd, &response)) {
        demo::log(state.game_id, "warning: inter register failed, start inter_server first");
    } else {
        demo::log(state.game_id, "registered to inter: " + response);
    }

    // 面向玩家客户端的监听地址。client_port 默认 game1=5001，可通过命令行覆盖。
    ACE_INET_Addr listen_addr(state.client_port);

    // 这里的 acceptor 是玩家客户端入口；和 intra_port 的 acceptor 分开，
    // 让“玩家连接”和“inter 投递连接”走两条独立监听通道。
    ACE_SOCK_Acceptor acceptor;
    if (acceptor.open(listen_addr, 1) != 0) {
        demo::log(state.game_id, "client-listen failed on port " + std::to_string(state.client_port));
        return 2;
    }

    demo::log(state.game_id, "client-listening on 127.0.0.1:" + std::to_string(state.client_port));
    while (true) {
        auto session = std::make_shared<Session>();

        // accept 成功后，ACE 会把新连接写入 session->stream。
        // 主线程只负责接入连接；真正的协议处理放到 client_thread 中，
        // 这样多个玩家可以并发收发，不会因为一个客户端阻塞整个监听循环。
        if (acceptor.accept(session->stream) == 0) {
            auto* arg = new ClientArg{&state, session};
            // 为每个玩家连接创建一个工作线程。ClientArg 在线程函数开头被 unique_ptr
            // 接管释放；Session 用 shared_ptr 共享给在线表和 inter 投递路径。
            ACE_Thread_Manager::instance()->spawn(client_thread, arg);
        }
    }
}
