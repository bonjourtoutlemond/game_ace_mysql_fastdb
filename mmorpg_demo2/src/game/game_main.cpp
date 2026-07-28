#include "common/common.h"

// game_server 用到的 ACE 高级组件：
//   - ACE_Event_Handler.h ：事件处理器基类；把"socket 可读/可接收"等事件回调成成员函数
//   - ACE_Reactor.h       ：事件多路复用器（类似 libevent/libuv），单线程跑事件循环
//   - ACE_OS_NS_unistd.h  ：跨平台 sleep
#if defined(__linux__)
// 以下三个只在 Linux 下启用：用共享内存池做 PlayerSession 对象池，
// 跨进程共享同一块 mmap 内存，并用进程级互斥量保护分配。
#include <ace/Malloc_T.h>        // ACE_Malloc：基于内存池的 malloc/free
#include <ace/MMAP_Memory_Pool.h>// 把内存池建在 mmap 文件上（共享内存）
#include <ace/Process_Mutex.h>   // 跨进程的互斥锁，配合共享内存池使用
#endif

#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct State;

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
                out += static_cast<unsigned char>(ch) < 0x20 ? ' ' : ch;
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

// PlayerSession：代表"一个已登录/在连的玩家"。它继承 ACE_Event_Handler，
// 以便把自己注册到 ACE_Reactor，由 Reactor 在 socket 可读时回调 handle_input。
class PlayerSession : public ACE_Event_Handler {
public:
    // ACE_SOCK_Stream：与该玩家的 TCP 连接通道（由 ClientAcceptor 在 accept 后塞进来）。
    ACE_SOCK_Stream stream;
    State* state = nullptr;
    std::string read_buffer;
    std::string player;
    bool json_mode = false;   // 该连接是否走 JSON 协议（客户端可切换）
    bool closing = false;

    // ACE_Event_Handler 要求的接口：返回被监听的句柄（这里就是玩家 socket 的 fd），
    // Reactor 据此把可读事件分发回本对象。
    ACE_HANDLE get_handle() const override {
        return stream.get_handle();
    }

    void reset(State* new_state) {
        state = new_state;
        read_buffer.clear();
        player.clear();
        json_mode = false;
        closing = false;
    }

    bool send_text(const std::string& line) {
        return demo::send_line(stream, line);
    }

    int handle_input(ACE_HANDLE fd = ACE_INVALID_HANDLE) override;
    int handle_close(ACE_HANDLE handle, ACE_Reactor_Mask close_mask) override;

private:
    bool handle_line(const std::string& line);
    bool login_player(const std::string& name);
    bool route_social(const std::string& verb, const std::vector<std::string>& parts);
    bool add_exp(const std::vector<std::string>& parts);
    bool friend_add(const std::vector<std::string>& parts);
    bool friend_list();
    bool handle_json_command(const std::string& line);
};

class PlayerSessionPool {
public:
    bool open(size_t capacity) {
        capacity_ = capacity == 0 ? 1024 : capacity;
#if defined(__linux__)
        LOG_ACE("Linux 下玩家对象池使用 ACE_Malloc<ACE_MMAP_MEMORY_POOL, ACE_Process_Mutex>；对象内存来自 mmap 共享内存池，锁使用进程级互斥量");
        allocator_ = std::make_unique<SharedAllocator>("mmorpg_demo2_player_pool");
#else
        LOG_ACE("当前平台玩家对象池使用普通预分配内存；接口与 Linux ACE 共享内存池保持一致");
#endif
        LOG_ACE("开始预分配 PlayerSession 对象池，容量=%zu；后续玩家连接只 acquire/release，不频繁 new/delete", capacity_);
        for (size_t i = 0; i < capacity_; ++i) {
            void* raw = allocate_raw();
            if (raw == nullptr) {
                LOG_SVC_ERR("ACE", "玩家对象池分配失败，已分配=%zu，目标容量=%zu", i, capacity_);
                return false;
            }
            auto* session = new (raw) PlayerSession();
            all_.push_back(session);
            free_.push_back(session);
        }
        LOG_ACE("PlayerSession 对象池预分配完成，可用对象=%zu", free_.size());
        return true;
    }

    ~PlayerSessionPool() {
        LOG_ACE("PlayerSessionPool 析构：逐个调用 PlayerSession 析构函数，并释放/移除底层池资源");
        for (auto* session : all_) {
            session->~PlayerSession();
#if !defined(__linux__)
            ::operator delete(session);
#endif
        }
#if defined(__linux__)
        if (allocator_) {
            allocator_->remove();
        }
#endif
    }

    // 从空闲链表取一个 PlayerSession 复用；池空则拒绝新连接（防止无上限分配）。
    PlayerSession* acquire(State* state) {
        if (free_.empty()) {
            LOG_SVC_ERR("ACE", "PlayerSessionPool::acquire 失败：对象池已空，无法接收新玩家连接");
            return nullptr;
        }
        PlayerSession* session = free_.back();
        free_.pop_back();
        session->reset(state);
        LOG_ACE_DBG("PlayerSessionPool::acquire 取出一个玩家对象，剩余可用=%zu", free_.size());
        return session;
    }

    // 玩家断开后归还对象到空闲链表，等待下个连接复用（避免频繁 new/delete）。
    void release(PlayerSession* session) {
        if (session == nullptr) {
            return;
        }
        session->stream.close();
        session->reset(nullptr);
        free_.push_back(session);
        LOG_ACE_DBG("PlayerSessionPool::release 归还一个玩家对象，可用对象=%zu", free_.size());
    }

    size_t available() const {
        return free_.size();
    }

private:
#if defined(__linux__)
    using SharedAllocator = ACE_Malloc<ACE_MMAP_MEMORY_POOL, ACE_Process_Mutex>;
    std::unique_ptr<SharedAllocator> allocator_;
#endif
    size_t capacity_ = 0;
    std::vector<PlayerSession*> all_;
    std::vector<PlayerSession*> free_;

    void* allocate_raw() {
#if defined(__linux__)
        LOG_ACE_DBG("ACE_Malloc::malloc 从 mmap 共享内存池分配 %zu 字节给 PlayerSession", sizeof(PlayerSession));
        return allocator_->malloc(sizeof(PlayerSession));
#else
        return ::operator new(sizeof(PlayerSession));
#endif
    }
};

struct State {
    std::string game_id = "game1";
    std::string public_host = "127.0.0.1";
    uint16_t client_port = 5001;
    uint16_t intra_port = 6001;
    demo::Endpoint inter{"127.0.0.1", 7000};
    demo::Endpoint dbcache{"127.0.0.1", 9000};
    std::map<std::string, PlayerSession*> sessions;
    PlayerSessionPool player_pool;
};

void publish_online(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_ONLINE " + player + " " + state.game_id, &response);
}

void publish_offline(State& state, const std::string& player) {
    std::string response;
    demo::request_line(state.inter, "PLAYER_OFFLINE " + player, &response);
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

bool PlayerSession::login_player(const std::string& name) {
    std::string response;
    if (!demo::request_line(state->dbcache, "LOGIN " + name, &response)) {
        return send_text("ERR dbcache offline");
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        return send_text("ERR login failed: " + response);
    }

    if (!player.empty()) {
        state->sessions.erase(player);
    }
    player = name;
    state->sessions[name] = this;
    publish_online(*state, name);

    std::ostringstream os;
    os << "OK login " << name << " level=" << parts[3] << " exp=" << parts[4]
       << " game=" << state->game_id;
    return send_text(os.str());
}

bool PlayerSession::route_social(const std::string& verb, const std::vector<std::string>& parts) {
    if (player.empty()) {
        return send_text("ERR please login first");
    }
    if (parts.size() < 3) {
        return send_text("ERR usage: say|team|guild <target> <message>");
    }

    const std::string target = parts[1];
    const std::string body = demo::join_from(parts, 2);
    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(*state, player, target, error)) {
            return send_text(error);
        }
    }

    std::string response;
    const std::string request = "ROUTE_" + verb + " " + player + " " + target + " " + body;
    if (!demo::request_line(state->inter, request, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::add_exp(const std::vector<std::string>& parts) {
    if (player.empty()) {
        return send_text("ERR please login first");
    }

    const int amount = parts.size() >= 2 ? demo::parse_int(parts[1].c_str(), 10) : 10;
    std::string response;
    if (!demo::request_line(state->dbcache, "ADD_EXP " + player + " " + std::to_string(amount), &response)) {
        return send_text("ERR dbcache offline");
    }
    return send_text(response);
}

bool PlayerSession::friend_add(const std::vector<std::string>& parts) {
    if (player.empty()) {
        return send_text("ERR please login first");
    }
    if (parts.size() < 3) {
        return send_text("ERR usage: friend add <target>");
    }

    const std::string target = parts[2];
    if (target == player) {
        return send_text("ERR cannot add yourself");
    }

    std::string exist_resp;
    if (!demo::request_line(state->dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        return send_text("ERR dbcache offline");
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        return send_text("ERR player not found: " + target);
    }

    std::string response;
    if (!demo::request_line(state->inter, "FRIEND_ADD " + player + " " + target, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::friend_list() {
    if (player.empty()) {
        return send_text("ERR please login first");
    }

    std::string response;
    if (!demo::request_line(state->inter, "FRIEND_LIST " + player, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::handle_json_command(const std::string& line) {
    json_mode = true;
    std::map<std::string, std::string> object;
    if (!parse_json_object(line, object)) {
        return send_text(json_error("bad json object"));
    }

    const std::string cmd = json_field(object, "cmd");
    if (cmd == "quit") {
        send_text("{\"type\":\"bye\",\"ok\":true}");
        return false;
    }
    if (cmd == "login") {
        const std::string name = json_field(object, "name");
        if (name.empty()) {
            return send_text(json_error("missing field: name"));
        }
        std::string response;
        if (!demo::request_line(state->dbcache, "LOGIN " + name, &response)) {
            return send_text(json_error("dbcache offline"));
        }
        const auto parts = demo::split_ws(response);
        if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
            return send_text(json_error("login failed: " + response));
        }
        if (!player.empty()) {
            state->sessions.erase(player);
        }
        player = name;
        state->sessions[name] = this;
        publish_online(*state, name);

        std::ostringstream os;
        os << "{\"type\":\"login\",\"ok\":true,\"name\":" << json_string(name)
           << ",\"level\":" << parts[3]
           << ",\"exp\":" << parts[4]
           << ",\"game\":" << json_string(state->game_id) << "}";
        return send_text(os.str());
    }
    if (cmd == "friend_add") {
        return friend_add({"friend", "add", json_field(object, "target")});
    }
    if (cmd == "friend_list") {
        std::string response;
        if (player.empty()) {
            return send_text(json_error("please login first"));
        }
        if (!demo::request_line(state->inter, "FRIEND_LIST " + player, &response)) {
            return send_text(json_error("inter offline"));
        }
        const auto parts = demo::split_ws(response);
        if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "FRIENDS") {
            return send_text(json_error("friend list failed: " + response));
        }
        const int count = demo::parse_int(parts[2].c_str(), 0);
        std::ostringstream os;
        os << "{\"type\":\"friend_list\",\"ok\":true,\"friends\":[";
        for (int i = 0; i < count; ++i) {
            const size_t index = static_cast<size_t>(3 + i);
            if (index >= parts.size()) {
                break;
            }
            os << (i > 0 ? "," : "") << json_string(parts[index]);
        }
        os << "]}";
        return send_text(os.str());
    }
    if (cmd == "list_players") {
        int offset = demo::parse_int(json_field(object, "offset").c_str(), 0);
        int limit = demo::parse_int(json_field(object, "limit").c_str(), 10);
        if (offset < 0) {
            offset = 0;
        }
        if (limit <= 0 || limit > 50) {
            limit = 10;
        }
        std::string response;
        if (!demo::request_line(state->dbcache, "LIST_PLAYERS " + std::to_string(offset) + " " + std::to_string(limit), &response)) {
            return send_text(json_error("dbcache offline"));
        }
        const auto parts = demo::split_ws(response);
        if (parts.size() < 3 || parts[0] != "OK" || parts[1] != "LIST") {
            return send_text(json_error("list players failed: " + response));
        }
        const int count = demo::parse_int(parts[2].c_str(), 0);
        std::ostringstream os;
        os << "{\"type\":\"player_list\",\"ok\":true,\"offset\":" << offset << ",\"players\":[";
        for (int i = 0; i < count; ++i) {
            const size_t base = static_cast<size_t>(3 + i * 2);
            if (base + 1 >= parts.size()) {
                break;
            }
            os << (i > 0 ? "," : "") << "{\"name\":" << json_string(parts[base]) << ",\"level\":" << parts[base + 1] << "}";
        }
        os << "]}";
        return send_text(os.str());
    }
    if (cmd == "say" || cmd == "team" || cmd == "guild") {
        if (player.empty()) {
            return send_text(json_error("please login first"));
        }
        const std::string target = json_field(object, "target");
        const std::string body = json_field(object, "message");
        if (target.empty()) {
            return send_text(json_error("missing field: target"));
        }
        if (body.empty()) {
            return send_text(json_error("missing field: message"));
        }
        const std::string verb = cmd == "say" ? "CHAT" : (cmd == "team" ? "TEAM" : "GUILD");
        if (verb == "CHAT") {
            std::string error;
            if (!check_friend(*state, player, target, error)) {
                return send_text(json_error(error));
            }
        }
        std::string response;
        if (!demo::request_line(state->inter, "ROUTE_" + verb + " " + player + " " + target + " " + body, &response)) {
            return send_text(json_error("inter offline"));
        }
        return send_text(json_ack("route", response));
    }
    if (cmd == "exp") {
        if (player.empty()) {
            return send_text(json_error("please login first"));
        }
        const int amount = demo::parse_int(json_field(object, "amount").c_str(), 10);
        std::string response;
        if (!demo::request_line(state->dbcache, "ADD_EXP " + player + " " + std::to_string(amount), &response)) {
            return send_text(json_error("dbcache offline"));
        }
        const auto parts = demo::split_ws(response);
        if (parts.size() >= 5 && parts[0] == "OK" && parts[1] == "PLAYER") {
            std::ostringstream os;
            os << "{\"type\":\"player\",\"ok\":true,\"name\":" << json_string(parts[2])
               << ",\"level\":" << parts[3] << ",\"exp\":" << parts[4] << "}";
            return send_text(os.str());
        }
        return send_text(json_ack("player", response));
    }

    return send_text(json_error("unknown cmd: " + cmd));
}

bool PlayerSession::handle_line(const std::string& raw_line) {
    const std::string line = demo::trim(raw_line);
    if (line.empty()) {
        return true;
    }
    if (line.front() == '{') {
        return handle_json_command(line);
    }

    const auto parts = demo::split_ws(line, 4);
    if (parts.empty()) {
        return true;
    }
    if (parts[0] == "quit") {
        send_text("bye");
        return false;
    }
    if (parts[0] == "login" && parts.size() >= 2) {
        return login_player(parts[1]);
    }
    if (parts[0] == "say") {
        return route_social("CHAT", parts);
    }
    if (parts[0] == "team") {
        return route_social("TEAM", parts);
    }
    if (parts[0] == "guild") {
        return route_social("GUILD", parts);
    }
    if (parts[0] == "exp") {
        return add_exp(parts);
    }
    if (parts[0] == "friend" && parts.size() >= 2) {
        if (parts[1] == "add") {
            return friend_add(parts);
        }
        if (parts[1] == "list") {
            return friend_list();
        }
        return send_text("ERR usage: friend add <target> | friend list");
    }
    return send_text("ERR unknown command");
}

// ACE_Reactor 事件回调：当本 PlayerSession 注册的 socket 变为"可读"时被 Reactor 调用。
// 返回 -1 告诉 Reactor 移除该 handler 并触发 handle_close；返回 0 表示继续关注该事件。
int PlayerSession::handle_input(ACE_HANDLE) {
    LOG_ACE_DBG("ACE_Reactor 回调 PlayerSession::handle_input；说明玩家 socket 可读，开始从 ACE_SOCK_Stream::recv 读取数据");
    char buffer[4096];
    // ACE_SOCK_Stream::recv：从玩家 socket 读取一批数据（非阻塞，因为连接已 enable ACE_NONBLOCK）。
    const ssize_t n = stream.recv(buffer, sizeof(buffer));
    if (n <= 0) {
        // 读返回 0/负：对端关闭或出错。返回 -1 让 Reactor 移除 handler 并回调 handle_close。
        LOG_ACE_DBG("玩家连接 recv 返回 n=%zd；通知 Reactor 移除 handler 并触发 handle_close", n);
        return -1;
    }

    read_buffer.append(buffer, static_cast<size_t>(n));
    if (read_buffer.size() > 8192) {
        send_text("ERR line too long");
        return -1;
    }

    // 按 '\n' 切分完整行并逐条处理（粘包/拆包处理：可能一次读到多行或半个行）。
    size_t pos = 0;
    while ((pos = read_buffer.find('\n')) != std::string::npos) {
        std::string line = read_buffer.substr(0, pos);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        read_buffer.erase(0, pos + 1);
        if (!handle_line(line)) {
            return -1;  // handle_line 返回 false 表示应关闭连接（如收到 quit）
        }
    }
    return 0;
}

// ACE_Reactor 事件回调：当 handler 被移除（handle_input 返回 -1 或主动 remove）时调用，
// 用于清理资源：从在线表摘除、发布离线、关闭 socket、归还对象池。
int PlayerSession::handle_close(ACE_HANDLE, ACE_Reactor_Mask) {
    if (closing) {
        return 0;  // 防止重入
    }
    closing = true;

    std::string old_player = player;
    if (!old_player.empty()) {
        const auto it = state->sessions.find(old_player);
        if (it != state->sessions.end() && it->second == this) {
            state->sessions.erase(it);
        }
        player.clear();
    }
    if (!old_player.empty()) {
        publish_offline(*state, old_player);
    }

    State* old_state = state;
    LOG_ACE_DBG("ACE_Reactor 调用 PlayerSession::handle_close；关闭 ACE_SOCK_Stream 并把 PlayerSession 归还对象池");
    stream.close();
    old_state->player_pool.release(this);
    return 0;
}

class ClientAcceptor : public ACE_Event_Handler {
public:
    explicit ClientAcceptor(State& state) : state_(state) {}

    bool open() {
        LOG_ACE("ACE_INET_Addr 封装玩家监听端口 %u；ACE_SOCK_Acceptor 将用它执行 bind/listen",
                static_cast<unsigned>(state_.client_port));
        // ACE_INET_Addr：封装玩家监听端口。
        ACE_INET_Addr listen_addr(state_.client_port);
        // acceptor_.open：bind + listen（backlog=1）。
        if (acceptor_.open(listen_addr, 1) != 0) {
            return false;
        }
        LOG_ACE("ACE_SOCK_Acceptor::open 已监听玩家端口 %u；注册到 ACE_Reactor 的 ACCEPT_MASK，后续有新连接时回调 handle_input",
                static_cast<unsigned>(state_.client_port));
        // 把本 acceptor 注册到全局 Reactor 的 ACCEPT_MASK：监听 socket 可 accept 时回调 handle_input。
        return ACE_Reactor::instance()->register_handler(this, ACE_Event_Handler::ACCEPT_MASK) == 0;
    }

    // 返回监听 socket 的句柄，Reactor 据此分发 ACCEPT 事件。
    ACE_HANDLE get_handle() const override {
        return acceptor_.get_handle();
    }

    // Reactor 回调：监听 socket 有新的玩家连接待 accept。
    int handle_input(ACE_HANDLE) override {
        LOG_ACE("ACE_Reactor 通知玩家监听 socket 可 accept；从 PlayerSessionPool 获取连接对象");
        // 从预分配的对象池取一个 PlayerSession（避免每次连接都 new）。
        PlayerSession* session = state_.player_pool.acquire(&state_);
        if (session == nullptr) {
            // 池满：accept 掉连接并直接回拒，防止连接堆积。
            ACE_SOCK_Stream rejected;
            if (acceptor_.accept(rejected) == 0) {
                LOG_SVC_ERR("ACE", "ACE_SOCK_Acceptor::accept 已接入连接，但对象池满，发送 server full 后关闭");
                demo::send_line(rejected, "ERR server full");
                rejected.close();
            }
            return 0;
        }

        // acceptor_.accept：接受新连接，已连接的 socket 写入 session->stream。
        if (acceptor_.accept(session->stream) != 0) {
            LOG_SVC_ERR("ACE", "ACE_SOCK_Acceptor::accept 玩家连接失败，归还 PlayerSession 对象");
            state_.player_pool.release(session);
            return 0;
        }
        LOG_ACE("ACE_SOCK_Acceptor::accept 接入玩家连接；ACE_SOCK_Stream 持有已连接 socket");
        // enable(ACE_NONBLOCK)：把玩家 socket 设为非阻塞，配合 Reactor 单线程事件循环，
        // 避免某个玩家读写出错时阻塞整个事件循环。
        session->stream.enable(ACE_NONBLOCK);
        LOG_ACE("ACE_SOCK_Stream::enable(ACE_NONBLOCK) 已设置玩家 socket 为非阻塞；避免 Reactor 事件循环被单个玩家卡住");
        // 把玩家 session 注册到 Reactor 的 READ_MASK：socket 有数据可读时回调 PlayerSession::handle_input。
        if (ACE_Reactor::instance()->register_handler(session, ACE_Event_Handler::READ_MASK) != 0) {
            LOG_SVC_ERR("ACE", "ACE_Reactor::register_handler 注册玩家 READ_MASK 失败，关闭并回收连接对象");
            state_.player_pool.release(session);
            return 0;
        }
        LOG_ACE("ACE_Reactor::register_handler 已注册玩家连接 READ_MASK；后续收到数据会回调 PlayerSession::handle_input");
        session->send_text("hello from " + state_.game_id + ". commands: login <name>, say <target> <msg>, friend add <name>, friend list, exp [n], quit");
        return 0;
    }

private:
    State& state_;
    ACE_SOCK_Acceptor acceptor_;
};

class InterConnection : public ACE_Event_Handler {
public:
    InterConnection(State& state, ACE_SOCK_Stream stream) : state_(state), stream_(stream) {}

    ACE_HANDLE get_handle() const override {
        return stream_.get_handle();
    }

    // Reactor 回调：inter_server 通过短连接投递过来的跨服消息到达时被调用。
    int handle_input(ACE_HANDLE) override {
        LOG_ACE_DBG("ACE_Reactor 回调 InterConnection::handle_input；开始读取 inter_server 投递过来的短连接消息");
        char buffer[2048];
        const ssize_t n = stream_.recv(buffer, sizeof(buffer));
        if (n <= 0) {
            return -1;  // 读失败/对端关闭，触发 handle_close
        }
        read_buffer_.append(buffer, static_cast<size_t>(n));
        const size_t pos = read_buffer_.find('\n');
        if (pos == std::string::npos) {
            // 还没收到完整行：超出 8KB 视为异常断开，否则继续等待。
            return read_buffer_.size() > 8192 ? -1 : 0;
        }

        std::string line = read_buffer_.substr(0, pos);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        // 处理完这一条投递消息后直接返回 -1：inter 投递是"一来一回"的短连接，
        // 处理完即关闭，所以这里故意触发 Reactor 移除并 delete 本 handler。
        deliver(demo::trim(line));
        return -1;
    }

    // Reactor 回调：handler 被移除时关闭 socket 并 delete 自己（短连接自我管理生命周期）。
    int handle_close(ACE_HANDLE, ACE_Reactor_Mask) override {
        LOG_ACE_DBG("InterConnection::handle_close：关闭 ACE_SOCK_Stream 并 delete 这个短连接 handler");
        stream_.close();
        delete this;
        return 0;
    }

private:
    State& state_;
    ACE_SOCK_Stream stream_;
    std::string read_buffer_;

    void deliver(const std::string& line) {
        const auto parts = demo::split_ws(line, 4);
        if (parts.size() < 4) {
            demo::send_line(stream_, "ERR bad delivery");
            return;
        }

        const std::string& verb = parts[0];
        const std::string& from = parts[1];
        const std::string& to = parts[2];
        const std::string& body = parts[3];

        const auto it = state_.sessions.find(to);
        if (it == state_.sessions.end()) {
            demo::send_line(stream_, "ERR player not on this game");
            return;
        }

        PlayerSession* target = it->second;
        if (target->json_mode) {
            const char* type = "message";
            if (verb == "DELIVER_CHAT") {
                type = "chat";
            } else if (verb == "DELIVER_TEAM") {
                type = "team";
            } else if (verb == "DELIVER_GUILD") {
                type = "guild";
            }
            target->send_text("{\"type\":\"" + std::string(type) + "\",\"from\":" +
                              json_string(from) + ",\"message\":" + json_string(body) + "}");
        } else if (verb == "DELIVER_CHAT") {
            target->send_text("[chat] " + from + ": " + body);
        } else if (verb == "DELIVER_TEAM") {
            target->send_text("[team] invite from " + from + ": " + body);
        } else if (verb == "DELIVER_GUILD") {
            target->send_text("[guild] " + from + ": " + body);
        } else {
            target->send_text("[inter] " + from + ": " + body);
        }

        demo::send_line(stream_, "OK DELIVERED");
    }
};

class InterAcceptor : public ACE_Event_Handler {
public:
    explicit InterAcceptor(State& state) : state_(state) {}

    bool open() {
        LOG_ACE("ACE_INET_Addr 封装 inter 投递监听端口 %u；ACE_SOCK_Acceptor 将用它监听跨服投递连接",
                static_cast<unsigned>(state_.intra_port));
        // ACE_INET_Addr：封装 inter 跨服投递监听端口。
        ACE_INET_Addr listen_addr(state_.intra_port);
        // acceptor_.open：bind + listen。
        if (acceptor_.open(listen_addr, 1) != 0) {
            return false;
        }
        LOG_ACE("ACE_SOCK_Acceptor::open 已监听 inter 投递端口 %u；注册 ACCEPT_MASK 到 ACE_Reactor",
                static_cast<unsigned>(state_.intra_port));
        // 注册 ACCEPT_MASK：inter_server 主动连过来时被 Reactor 回调 handle_input。
        return ACE_Reactor::instance()->register_handler(this, ACE_Event_Handler::ACCEPT_MASK) == 0;
    }

    ACE_HANDLE get_handle() const override {
        return acceptor_.get_handle();
    }

    // Reactor 回调：inter_server 连入一条投递短连接。
    int handle_input(ACE_HANDLE) override {
        LOG_ACE_DBG("ACE_Reactor 通知 inter 投递监听 socket 可 accept；准备接入一条 inter_server 短连接");
        // ACE_SOCK_Stream：用于承载这条 inter 短连接。
        ACE_SOCK_Stream stream;
        if (acceptor_.accept(stream) != 0) {
            LOG_SVC_ERR("ACE", "ACE_SOCK_Acceptor::accept inter 投递连接失败");
            return 0;
        }
        stream.enable(ACE_NONBLOCK);
        LOG_ACE_DBG("inter 投递连接已设置 ACE_NONBLOCK，并创建 InterConnection handler 管理该短连接");
        // 为这条短连接创建一个 InterConnection handler，并注册 READ_MASK 到 Reactor。
        auto* connection = new InterConnection(state_, stream);
        if (ACE_Reactor::instance()->register_handler(connection, ACE_Event_Handler::READ_MASK) != 0) {
            LOG_SVC_ERR("ACE", "ACE_Reactor::register_handler 注册 inter READ_MASK 失败，关闭短连接");
            stream.close();
            delete connection;
        }
        LOG_ACE_DBG("ACE_Reactor::register_handler 已注册 inter 短连接 READ_MASK");
        return 0;
    }

private:
    State& state_;
    ACE_SOCK_Acceptor acceptor_;
};

}  // namespace

int main(int argc, char* argv[]) {
    State state;
    size_t pool_size = 2048;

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
        } else if (arg == "--pool-size" && i + 1 < argc) {
            pool_size = static_cast<size_t>(demo::parse_int(argv[++i], static_cast<int>(pool_size)));
        }
    }

    if (!state.player_pool.open(pool_size)) {
        LOG_SVC_ERR(state.game_id.c_str(), "player session pool init failed");
        return 2;
    }

    InterAcceptor inter_acceptor(state);
    if (!inter_acceptor.open()) {
        LOG_SVC_ERR(state.game_id.c_str(), "inter-listen failed on port %u", static_cast<unsigned>(state.intra_port));
        return 3;
    }
    demo::log(state.game_id, "inter-listening on " + std::to_string(state.intra_port));

    // ACE_OS::sleep(1)：跨平台休眠 1 秒，给 inter_server 一点启动时间，提高首连成功率。
    ACE_OS::sleep(1);
    std::string response;
    const std::string register_cmd = "GAME_REGISTER " + state.game_id + " " + state.public_host + " " + std::to_string(state.intra_port);
    if (!demo::request_line(state.inter, register_cmd, &response)) {
        demo::log(state.game_id, "warning: inter register failed, start inter_server first");
    } else {
        demo::log(state.game_id, "registered to inter: " + response);
    }

    ClientAcceptor client_acceptor(state);
    if (!client_acceptor.open()) {
        LOG_SVC_ERR(state.game_id.c_str(), "client-listen failed on port %u", static_cast<unsigned>(state.client_port));
        return 4;
    }
    demo::log(state.game_id, "client-listening on 127.0.0.1:" + std::to_string(state.client_port));
    demo::log(state.game_id, "reactor loop started, player pool available=" + std::to_string(state.player_pool.available()));

    LOG_ACE("ACE_Reactor::run_reactor_event_loop 开始事件循环；同一线程统一处理玩家连接和 inter 投递连接");
    // ACE_Reactor::run_reactor_event_loop：进入单线程事件循环，阻塞在此。
    // 它内部用 select/poll/epoll（平台相关）监听所有已注册 handler 的 socket，
    // 哪个可读/可接收就回调对应的 handle_input；这是 game_server 的"主心跳"。
    ACE_Reactor::instance()->run_reactor_event_loop();
    return 0;
}
