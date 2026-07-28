#include "common/common.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct State;
class PlayerSession;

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
        }
    }
    return false;
}

std::string json_field(const std::map<std::string, std::string>& object, const std::string& name) {
    const auto it = object.find(name);
    return it == object.end() ? std::string{} : it->second;
}

class PlayerSession : public std::enable_shared_from_this<PlayerSession> {
public:
    PlayerSession(State& state, demo::AsyncLineConnection::Ptr conn)
        : state_(state), conn_(std::move(conn)) {}

    void start();
    bool send_text(const std::string& line);
    bool json_mode() const;

private:
    State& state_;
    demo::AsyncLineConnection::Ptr conn_;
    mutable std::mutex lifecycle_mutex_;
    std::string player_;
    std::atomic<bool> json_mode_{false};
    bool closed_ = false;

    bool handle_line(const std::string& line);
    bool handle_json_command(const std::string& line);
    bool login_player(const std::string& name);
    bool route_social(const std::string& verb, const std::vector<std::string>& parts);
    bool add_exp(const std::vector<std::string>& parts);
    bool friend_add(const std::vector<std::string>& parts);
    bool friend_list();
    void send_text_and_close(const std::string& line);
    void close_and_publish();
};

struct State {
    std::string game_id = "game1";
    std::string public_host = "127.0.0.1";
    uint16_t client_port = 5001;
    uint16_t intra_port = 6001;
    demo::Endpoint inter{"127.0.0.1", 7000};
    demo::Endpoint dbcache{"127.0.0.1", 9000};
    std::mutex sessions_mutex;
    std::map<std::string, std::weak_ptr<PlayerSession>> sessions;
    std::atomic<size_t> active_sessions{0};
    size_t pool_size = 2048;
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

bool PlayerSession::send_text(const std::string& line) {
    std::lock_guard<std::mutex> guard(lifecycle_mutex_);
    if (!conn_ || closed_) {
        return false;
    }
    // send_line 只把数据排入异步写队列；实际写 socket 由玩家入口 Reactor 线程完成。
    conn_->send_line(line);
    return true;
}

void PlayerSession::send_text_and_close(const std::string& line) {
    std::lock_guard<std::mutex> guard(lifecycle_mutex_);
    if (!conn_ || closed_) {
        return;
    }
    conn_->send_line_and_close(line);
}

bool PlayerSession::json_mode() const {
    return json_mode_.load();
}

bool PlayerSession::login_player(const std::string& name) {
    std::string response;
    if (!demo::request_line(state_.dbcache, "LOGIN " + name, &response)) {
        return send_text("ERR dbcache offline");
    }

    const auto parts = demo::split_ws(response);
    if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
        return send_text("ERR login failed: " + response);
    }

    {
        std::lock_guard<std::mutex> guard(state_.sessions_mutex);
        if (!player_.empty()) {
            state_.sessions.erase(player_);
        }
        player_ = name;
        state_.sessions[name] = shared_from_this();
    }
    publish_online(state_, name);

    std::ostringstream os;
    os << "OK login " << name << " level=" << parts[3] << " exp=" << parts[4]
       << " game=" << state_.game_id;
    return send_text(os.str());
}

bool PlayerSession::route_social(const std::string& verb, const std::vector<std::string>& parts) {
    if (player_.empty()) {
        return send_text("ERR please login first");
    }
    if (parts.size() < 3) {
        return send_text("ERR usage: say|team|guild <target> <message>");
    }

    const std::string target = parts[1];
    const std::string body = demo::join_from(parts, 2);
    if (verb == "CHAT") {
        std::string error;
        if (!check_friend(state_, player_, target, error)) {
            return send_text(error);
        }
    }

    std::string response;
    const std::string request = "ROUTE_" + verb + " " + player_ + " " + target + " " + body;
    if (!demo::request_line(state_.inter, request, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::add_exp(const std::vector<std::string>& parts) {
    if (player_.empty()) {
        return send_text("ERR please login first");
    }

    const int amount = parts.size() >= 2 ? demo::parse_int(parts[1].c_str(), 10) : 10;
    std::string response;
    if (!demo::request_line(state_.dbcache, "ADD_EXP " + player_ + " " + std::to_string(amount), &response)) {
        return send_text("ERR dbcache offline");
    }
    return send_text(response);
}

bool PlayerSession::friend_add(const std::vector<std::string>& parts) {
    if (player_.empty()) {
        return send_text("ERR please login first");
    }
    if (parts.size() < 3) {
        return send_text("ERR usage: friend add <target>");
    }

    const std::string target = parts[2];
    if (target == player_) {
        return send_text("ERR cannot add yourself");
    }

    std::string exist_resp;
    if (!demo::request_line(state_.dbcache, "PLAYER_EXISTS " + target, &exist_resp)) {
        return send_text("ERR dbcache offline");
    }
    const auto exist_parts = demo::split_ws(exist_resp);
    if (exist_parts.size() < 3 || exist_parts[0] != "OK" || exist_parts[1] != "EXISTS" || exist_parts[2] != "1") {
        return send_text("ERR player not found: " + target);
    }

    std::string response;
    if (!demo::request_line(state_.inter, "FRIEND_ADD " + player_ + " " + target, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::friend_list() {
    if (player_.empty()) {
        return send_text("ERR please login first");
    }

    std::string response;
    if (!demo::request_line(state_.inter, "FRIEND_LIST " + player_, &response)) {
        return send_text("ERR inter offline");
    }
    return send_text(response);
}

bool PlayerSession::handle_json_command(const std::string& line) {
    json_mode_.store(true);
    std::map<std::string, std::string> object;
    if (!parse_json_object(line, object)) {
        return send_text(json_error("bad json object"));
    }

    const std::string cmd = json_field(object, "cmd");
    if (cmd == "quit") {
        send_text_and_close("{\"type\":\"bye\",\"ok\":true}");
        return true;
    }
    if (cmd == "login") {
        const std::string name = json_field(object, "name");
        if (name.empty()) {
            return send_text(json_error("missing field: name"));
        }
        std::string response;
        if (!demo::request_line(state_.dbcache, "LOGIN " + name, &response)) {
            return send_text(json_error("dbcache offline"));
        }
        const auto parts = demo::split_ws(response);
        if (parts.size() < 5 || parts[0] != "OK" || parts[1] != "PLAYER") {
            return send_text(json_error("login failed: " + response));
        }
        {
            std::lock_guard<std::mutex> guard(state_.sessions_mutex);
            if (!player_.empty()) {
                state_.sessions.erase(player_);
            }
            player_ = name;
            state_.sessions[name] = shared_from_this();
        }
        publish_online(state_, name);

        std::ostringstream os;
        os << "{\"type\":\"login\",\"ok\":true,\"name\":" << json_string(name)
           << ",\"level\":" << parts[3]
           << ",\"exp\":" << parts[4]
           << ",\"game\":" << json_string(state_.game_id) << "}";
        return send_text(os.str());
    }
    if (cmd == "friend_add") {
        return friend_add({"friend", "add", json_field(object, "target")});
    }
    if (cmd == "friend_list") {
        if (player_.empty()) {
            return send_text(json_error("please login first"));
        }
        std::string response;
        if (!demo::request_line(state_.inter, "FRIEND_LIST " + player_, &response)) {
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
        offset = std::max(0, offset);
        if (limit <= 0 || limit > 50) {
            limit = 10;
        }
        std::string response;
        if (!demo::request_line(state_.dbcache, "LIST_PLAYERS " + std::to_string(offset) + " " + std::to_string(limit), &response)) {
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
        if (player_.empty()) {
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
            if (!check_friend(state_, player_, target, error)) {
                return send_text(json_error(error));
            }
        }
        std::string response;
        if (!demo::request_line(state_.inter, "ROUTE_" + verb + " " + player_ + " " + target + " " + body, &response)) {
            return send_text(json_error("inter offline"));
        }
        return send_text(json_ack("route", response));
    }
    if (cmd == "exp") {
        if (player_.empty()) {
            return send_text(json_error("please login first"));
        }
        const int amount = demo::parse_int(json_field(object, "amount").c_str(), 10);
        std::string response;
        if (!demo::request_line(state_.dbcache, "ADD_EXP " + player_ + " " + std::to_string(amount), &response)) {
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
        send_text_and_close("bye");
        return true;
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

void PlayerSession::close_and_publish() {
    std::string old_player;
    {
        std::lock_guard<std::mutex> lifecycle_guard(lifecycle_mutex_);
        if (closed_) {
            return;
        }
        closed_ = true;
        old_player = player_;
        conn_.reset();
    }

    {
        std::lock_guard<std::mutex> guard(state_.sessions_mutex);
        if (!old_player.empty()) {
            const auto it = state_.sessions.find(old_player);
            if (it != state_.sessions.end()) {
                state_.sessions.erase(it);
            }
            player_.clear();
        }
    }
    if (!old_player.empty()) {
        publish_offline(state_, old_player);
    }
    state_.active_sessions.fetch_sub(1);
}

void PlayerSession::start() {
    auto self = shared_from_this();
    send_text("hello from " + state_.game_id + ". commands: login <name>, say <target> <msg>, friend add <name>, friend list, exp [n], quit");

    // start 注册异步读回调。之后玩家发来的每一行命令都会由玩家入口 Reactor 调用 handle_line。
    conn_->start(
        [self](const demo::AsyncLineConnection::Ptr&, const std::string& line) {
            return self->handle_line(line);
        },
        [self](const demo::AsyncLineConnection::Ptr&) {
            self->close_and_publish();
        });
}

std::shared_ptr<PlayerSession> find_session(State& state, const std::string& player) {
    std::lock_guard<std::mutex> guard(state.sessions_mutex);
    const auto it = state.sessions.find(player);
    if (it == state.sessions.end()) {
        return nullptr;
    }
    auto session = it->second.lock();
    if (!session) {
        state.sessions.erase(it);
    }
    return session;
}

std::string handle_delivery(State& state, const std::string& line) {
    const auto parts = demo::split_ws(demo::trim(line), 4);
    if (parts.size() < 4) {
        return "ERR bad delivery";
    }

    const std::string& verb = parts[0];
    const std::string& from = parts[1];
    const std::string& to = parts[2];
    const std::string& body = parts[3];

    const auto target = find_session(state, to);
    if (!target) {
        return "ERR player not on this game";
    }

    if (target->json_mode()) {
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

    return "OK DELIVERED";
}

void start_client_accept(demo::TcpAcceptor& acceptor, State& state) {
    // 每次 async_accept 都需要一个“待填充”的 socket。
    // 使用 shared_ptr 是为了让这个 socket 活到 accept 回调执行；成功后再 move 给连接对象。
    auto socket = std::make_shared<demo::Tcp::socket>(acceptor.acceptor().get_executor());
    // 玩家入口使用 Reactor 异步接收长连接，不再为每个玩家创建一个阻塞读线程。
    acceptor.acceptor().async_accept(*socket, [&acceptor, &state, socket](const boost::system::error_code& ec) {
        if (!ec) {
            auto conn = std::make_shared<demo::AsyncLineConnection>(std::move(*socket));
            if (state.active_sessions.load() >= state.pool_size) {
                conn->send_line_and_close("ERR server full");
            } else {
                state.active_sessions.fetch_add(1);
                auto session = std::make_shared<PlayerSession>(state, conn);
                session->start();
            }
        } else {
            LOG_SVC_ERR("asio", "client async_accept failed: %s", ec.message().c_str());
        }
        // 一个 async_accept 只完成一次连接。回调末尾重新注册下一次 accept，服务器才能继续接新玩家。
        start_client_accept(acceptor, state);
    });
}

void start_intra_accept(demo::TcpAcceptor& acceptor, State& state) {
    // intra 端口同样为每次 accept 单独准备 socket。
    // 这样玩家入口 Reactor 和内部投递 Reactor 可以各自拥有自己的 socket/executor。
    auto socket = std::make_shared<demo::Tcp::socket>(acceptor.acceptor().get_executor());
    // 内部投递端口单独使用一个 Reactor。这样玩家命令同步等待 inter_server 时，
    // inter_server 仍然可以回连本 game 的 intra-port 投递消息，避免同一事件循环互相等待。
    acceptor.acceptor().async_accept(*socket, [&acceptor, &state, socket](const boost::system::error_code& ec) {
        if (!ec) {
            auto conn = std::make_shared<demo::AsyncLineConnection>(std::move(*socket));
            conn->start([&state](const demo::AsyncLineConnection::Ptr& c, const std::string& line) {
                c->send_line_and_close(handle_delivery(state, line));
                return true;
            });
        } else {
            LOG_SVC_ERR("asio", "intra async_accept failed: %s", ec.message().c_str());
        }
        // 重新登记下一次内部连接投递。这里同样只是注册异步操作，不会在当前调用栈里阻塞等待。
        start_intra_accept(acceptor, state);
    });
}

}  // namespace

int main(int argc, char* argv[]) 
{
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
        } else if (arg == "--pool-size" && i + 1 < argc) {
            state.pool_size = static_cast<size_t>(demo::parse_int(argv[++i], static_cast<int>(state.pool_size)));
        }
    }

    demo::CDemoBoostAsioReactor intra_reactor;
    demo::TcpAcceptor intra_acceptor(intra_reactor.io());
    if (!intra_acceptor.open(state.intra_port, 128)) {
        LOG_SVC_ERR(state.game_id.c_str(), "intra reactor listen failed on port %u", static_cast<unsigned>(state.intra_port));
        return 2;
    }
    LOG_SVC_INF(state.game_id.c_str(), "intra reactor listening on 0.0.0.0:%u", static_cast<unsigned>(state.intra_port));
    start_intra_accept(intra_acceptor, state);

    std::thread intra_thread([&intra_reactor]() {
        intra_reactor.run();
    });

    std::this_thread::sleep_for(std::chrono::seconds(1));
    std::string response;
    const std::string register_cmd = "GAME_REGISTER " + state.game_id + " " + state.public_host + " " + std::to_string(state.intra_port);
    if (!demo::request_line(state.inter, register_cmd, &response)) {
        LOG_SVC_INF(state.game_id.c_str(), "warning: inter register failed, start inter_server first");
    } else {
        LOG_SVC_INF(state.game_id.c_str(), "registered to inter: %s", response.c_str());
    }

    demo::CDemoBoostAsioReactor client_reactor;
    demo::TcpAcceptor client_acceptor(client_reactor.io());
    if (!client_acceptor.open(state.client_port, 128)) {
        LOG_SVC_ERR(state.game_id.c_str(), "client reactor listen failed on port %u", static_cast<unsigned>(state.client_port));
        intra_reactor.stop();
        if (intra_thread.joinable()) {
            intra_thread.join();
        }
        return 3;
    }
    LOG_SVC_INF(state.game_id.c_str(), "client reactor listening on 0.0.0.0:%u", static_cast<unsigned>(state.client_port));
    start_client_accept(client_acceptor, state);

    client_reactor.run();
    intra_reactor.stop();
    if (intra_thread.joinable()) {
        intra_thread.join();
    }
    return 0;
}
