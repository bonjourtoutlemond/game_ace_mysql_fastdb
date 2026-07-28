#include "common.h"

#include <chrono>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <istream>
#include <sstream>
#include <utility>

namespace demo {

boost::asio::io_context& sync_io_context() {
    // io_context 是 Asio 的“事件/执行上下文”。即便使用同步 API，socket、resolver、
    // acceptor 这些对象也必须挂在某个 io_context 上，Asio 用它保存平台相关状态。
    // 当前 demo 不调用 io.run()，因为所有网络操作都走阻塞式 connect/read/write/accept。
    static boost::asio::io_context io;
    return io;
}

CTimerWheel::CTimerWheel(boost::asio::io_context& io,
                         std::chrono::milliseconds tick_interval,
                         size_t slot_count)
    : io_(io),
      // strand_ 绑定到同一个 io_context，但它会给时间轮内部 handler 加一层“串行执行”约束。
      // 多线程 run() 时，普通 handler 可能同时在不同线程执行；strand 上的 handler 不会互相并发。
      strand_(io.get_executor()),
      // steady_timer 使用单调时钟，不受系统时间被手动调整、NTP 校时等影响，适合做超时和间隔计时。
      // 这里把 timer 绑定到 strand，让 async_wait 的回调也在时间轮串行域内执行。
      tick_timer_(strand_),
      tick_interval_(tick_interval.count() > 0 ? tick_interval : std::chrono::milliseconds(1)),
      slot_count_(slot_count == 0 ? 1 : slot_count),
      buckets_(slot_count_) {}

void CTimerWheel::start() {
    // 所有状态变更都丢到 strand 上执行，保证 start/stop/schedule/cancel 与 tick 回调不会并发改同一份数据。
    // dispatch 的特点是：如果当前线程已经在 strand 里，可以立刻执行；否则会排队到 strand。
    // start/stop 这种控制函数用 dispatch，可以减少 Reactor 线程内调用时的一次额外排队。
    boost::asio::dispatch(strand_, [this]() 
    {
        if (running_) {
            return;
        }
        running_ = true;
        arm_next_tick();
    });
}

void CTimerWheel::stop() 
{
    boost::asio::dispatch(strand_, [this]() 
    {
        running_ = false;

        boost::system::error_code ignored;
        // cancel 只负责让当前等待中的 steady_timer 立即返回 operation_aborted；
        // 真正的任务表和槽位也要清空，否则 Reactor 再次 run() 时可能触发旧任务。
        tick_timer_.cancel(ignored);
        timers_.clear();
        for (auto& bucket : buckets_) {
            bucket.clear();
        }
    });
}

CTimerWheel::TimerId CTimerWheel::schedule_after(std::chrono::milliseconds delay, Callback callback) {
    if (!callback) {
        return invalid_timer_id;
    }

    const TimerId id = next_timer_id_.fetch_add(1, std::memory_order_relaxed);
    // post 永远是“排队稍后执行”，不会在调用点直接进入 add_timer。
    // 这样外部线程 schedule_after() 时不会和 tick 扫描重入，也不会在业务调用栈里触发复杂状态修改。
    boost::asio::post(strand_, [this, id, delay, callback = std::move(callback)]() mutable {
        add_timer(id, delay, std::move(callback), false);
    });
    return id;
}

CTimerWheel::TimerId CTimerWheel::schedule_every(std::chrono::milliseconds interval, Callback callback) {
    if (!callback) {
        return invalid_timer_id;
    }

    const TimerId id = next_timer_id_.fetch_add(1, std::memory_order_relaxed);
    boost::asio::post(strand_, [this, id, interval, callback = std::move(callback)]() mutable {
        add_timer(id, interval, std::move(callback), true);
    });
    return id;
}

void CTimerWheel::cancel(TimerId id) 
{
    if (id == invalid_timer_id) {
        return;
    }

    boost::asio::post(strand_, [this, id]() {
        // 这里只从任务表删除，不主动去槽位 vector 里线性查找并擦除。
        // 槽位中残留的 id 会在未来 tick 扫描时发现 timers_ 已无记录并跳过；
        // 这样 cancel 是 O(1)，更符合时间轮处理大量定时任务的目的。
        timers_.erase(id);
    });
}

uint64_t CTimerWheel::delay_to_ticks(std::chrono::milliseconds delay) const {
    const uint64_t tick_ms = static_cast<uint64_t>(tick_interval_.count());
    const uint64_t delay_ms = delay.count() <= 0 ? 1 : static_cast<uint64_t>(delay.count());

    // 向上取整：例如 tick=100ms，delay=250ms 会变成 3 个 tick，也就是大约 300ms 后触发。
    return (delay_ms + tick_ms - 1) / tick_ms;
}

void CTimerWheel::add_timer(TimerId id, std::chrono::milliseconds delay, Callback callback, bool repeat) {
    TimerNode node;
    node.callback = std::move(callback);
    node.repeat = repeat;
    node.interval_ticks = delay_to_ticks(delay);
    const uint64_t ticks = node.interval_ticks;
    insert_timer(id, std::move(node), ticks);
}

void CTimerWheel::insert_timer(TimerId id, TimerNode node, uint64_t ticks) {
    if (ticks == 0) {
        ticks = 1;
    }

    // current_slot_ 表示“当前已经处理过/正在处理的槽”。任务应放到未来第 ticks 次 tick 会走到的槽位。
    // ticks 正好等于一整圈时，slot 会回到 current_slot_，但 remaining_rounds 为 0，
    // 表示下一次转回这个槽时就触发，而不是再多等一圈。
    const size_t offset = static_cast<size_t>(ticks % slot_count_);
    node.slot = (current_slot_ + offset) % slot_count_;
    node.remaining_rounds = (ticks - 1) / slot_count_;

    timers_[id] = std::move(node);
    buckets_[timers_[id].slot].push_back(id);
}

void CTimerWheel::arm_next_tick() {
    if (!running_) {
        return;
    }

    tick_timer_.expires_after(tick_interval_);
    // async_wait 只登记“timer 到期后调用 on_tick”，不会阻塞当前线程。
    // 如果 stop() 里 cancel 了 timer，handler 会带 operation_aborted 错误码回来，on_tick 会直接忽略。
    tick_timer_.async_wait([this](const boost::system::error_code& ec) {
        on_tick(ec);
    });
}

void CTimerWheel::on_tick(const boost::system::error_code& ec) {
    if (!running_) {
        return;
    }
    if (ec == boost::asio::error::operation_aborted) {
        return;
    }
    if (ec) {
        LOG_SVC_ERR("timer", "time wheel tick failed: %s", ec.message().c_str());
        arm_next_tick();
        return;
    }

    current_slot_ = (current_slot_ + 1) % slot_count_;

    // 只取出当前槽位的任务 id。当前槽位随后会被清空；未到圈数的任务再放回同一槽位，
    // 等下一整圈回来继续检查 remaining_rounds。
    std::vector<TimerId> due_ids;
    due_ids.swap(buckets_[current_slot_]);

    for (const TimerId id : due_ids) {
        auto it = timers_.find(id);
        if (it == timers_.end()) {
            continue;
        }

        TimerNode& node = it->second;
        if (node.slot != current_slot_) {
            continue;
        }

        if (node.remaining_rounds > 0) {
            --node.remaining_rounds;
            buckets_[current_slot_].push_back(id);
            continue;
        }

        Callback callback = node.callback;
        const bool repeat = node.repeat;
        const uint64_t interval_ticks = node.interval_ticks;
        timers_.erase(it);

        try {
            callback();
        } catch (const std::exception& ex) {
            LOG_SVC_ERR("timer", "time wheel callback exception: %s", ex.what());
        } catch (...) {
            LOG_SVC_ERR("timer", "time wheel callback unknown exception");
        }

        if (repeat && running_) {
            TimerNode next_node;
            next_node.callback = std::move(callback);
            next_node.repeat = true;
            next_node.interval_ticks = interval_ticks;
            insert_timer(id, std::move(next_node), interval_ticks);
        }
    }

    arm_next_tick();
}

CDemoBoostAsioReactor::CDemoBoostAsioReactor()
    // make_work_guard 让 io_context::run() 在没有即时事件时继续等待。
    // 这相当于老 Reactor 里的“事件循环常驻”语义。
    : work_guard_(boost::asio::make_work_guard(io_)),
      timer_wheel_(io_) {}

CDemoBoostAsioReactor::~CDemoBoostAsioReactor() {
    stop();
}

boost::asio::io_context& CDemoBoostAsioReactor::io() {
    return io_;
}

CTimerWheel& CDemoBoostAsioReactor::timer_wheel() {
    return timer_wheel_;
}

void CDemoBoostAsioReactor::run(size_t thread_count) 
{
    if (thread_count == 0) 
    {
        thread_count = 1;
    }

    timer_wheel_.start();

    for (size_t i = 1; i < thread_count; ++i) 
    {
        threads_.emplace_back([this]() {
            // io_context::run() 是 Reactor 的事件分发循环：
            // 没有网络事件时线程睡眠；有 accept/read/write 完成时调用对应 handler。
            // 如果多个线程同时 run()，Asio 会把不同 handler 分发到这些线程上并发执行；
            // 因此共享业务状态要么加锁，要么通过 strand/post 串行化。
            io_.run();
        });
    }
    // 当前线程也参与事件循环，因此 server main() 会像传统 Reactor 一样阻塞在这里。
    io_.run();
    for (auto& thread : threads_) 
    {
        if (thread.joinable()) 
        {
            // std::thread::join() 是 C++11 标准库中用于‌同步等待线程执行结束并回收资源的关键成员函数‌。它的核心作用是阻塞调用线程（通常是主线程），直到目标线程完成其任务，从而确保程序的正确性和资源的有序释放。
            thread.join();
        }
    }
    threads_.clear();
}

void CDemoBoostAsioReactor::stop() {
    timer_wheel_.stop();
    work_guard_.reset();
    io_.stop();
    for (auto& thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    threads_.clear();
}

TcpStream::TcpStream() : socket_(sync_io_context()) {}

TcpStream::TcpStream(boost::asio::io_context& io) : socket_(io) {}

TcpStream::TcpStream(Tcp::socket socket) : socket_(std::move(socket)) {}

Tcp::socket& TcpStream::socket() {
    return socket_;
}

const Tcp::socket& TcpStream::socket() const {
    return socket_;
}

bool TcpStream::is_open() const {
    return socket_.is_open();
}

void TcpStream::close() {
    boost::system::error_code ignored;
    // shutdown 会向 TCP 对端发送 FIN，表达“我不再收发数据”；如果连接已经断开，
    // Asio 会把错误写进 ignored，而不是抛异常，清理流程可以继续执行 close。
    socket_.shutdown(Tcp::socket::shutdown_both, ignored);
    // close 释放本进程持有的 socket 句柄。这里同样忽略错误，避免析构/异常路径二次失败。
    socket_.close(ignored);
}

void TcpStream::non_blocking(bool value) {
    boost::system::error_code ignored;
    // 切换底层 socket 的阻塞模式。阻塞模式下 read_some/write/connect 会等到完成或失败；
    // 非阻塞模式下如果暂时不能读写，Asio 会通过 error_code 返回 would_block。
    socket_.non_blocking(value, ignored);
}

std::ptrdiff_t TcpStream::recv_some(void* data, size_t size) {
    boost::system::error_code ec;
    // read_some 对应“从 TCP 流里尽量读一段当前可读数据”，不保证填满 buffer。
    // 所以 recv_line/read_bulk 这类上层函数会循环调用，直到遇到协议边界或读满指定长度。
    const size_t n = socket_.read_some(boost::asio::buffer(data, size), ec);
    if (ec) {
        // 读到 EOF、连接重置或其它错误时返回 -1；如果错误前已经读到部分字节，则先交给上层处理。
        return n == 0 ? -1 : static_cast<std::ptrdiff_t>(n);
    }
    return static_cast<std::ptrdiff_t>(n);
}

bool TcpStream::send_all(const void* data, size_t size) {
    boost::system::error_code ec;
    // boost::asio::write 是组合操作：内部会反复调用 socket.write_some，
    // 直到 buffer 全部写完或发生错误，避免普通 send/write 只写出半包。
    boost::asio::write(socket_, boost::asio::buffer(data, size), ec);
    return !ec;
}

TcpAcceptor::TcpAcceptor() : TcpAcceptor(sync_io_context()) {}

TcpAcceptor::TcpAcceptor(boost::asio::io_context& io) : io_(io), acceptor_(io) {}

bool TcpAcceptor::open(uint16_t port, int backlog) {
    boost::system::error_code ec;
    // endpoint(Tcp::v4(), port) 表示监听本机所有 IPv4 网卡的指定端口，也就是 0.0.0.0:port。
    Tcp::endpoint endpoint(Tcp::v4(), port);
    // open 只创建监听 socket 句柄，并指定协议族；此时还没有绑定端口。
    acceptor_.open(endpoint.protocol(), ec);
    if (ec) {
        return false;
    }
    // reuse_address 允许服务重启后较快重新 bind 同一个端口，减少 TIME_WAIT 带来的演示干扰。
    acceptor_.set_option(boost::asio::socket_base::reuse_address(true), ec);
    // bind 把监听 socket 绑定到具体本地地址和端口。
    acceptor_.bind(endpoint, ec);
    if (ec) {
        return false;
    }
    // listen 让 socket 进入被动监听状态；backlog 是内核 pending 连接队列大小。
    acceptor_.listen(backlog, ec);
    return !ec;
}

bool TcpAcceptor::accept(TcpStream& stream) {
    boost::system::error_code ec;
    // 每次 accept 前给 TcpStream 换一个新的未连接 socket，避免复用旧连接状态。
    stream.socket() = Tcp::socket(io_);
    // 阻塞等待客户端连接；成功后 stream.socket() 就变成已连接 TCP 通道。
    acceptor_.accept(stream.socket(), ec);
    return !ec;
}

Tcp::acceptor& TcpAcceptor::acceptor() {
    return acceptor_;
}

AsyncLineConnection::AsyncLineConnection(Tcp::socket socket) : socket_(std::move(socket)) {}

void AsyncLineConnection::start(LineHandler on_line, CloseHandler on_close) {
    on_line_ = std::move(on_line);
    on_close_ = std::move(on_close);
    do_read();
}

void AsyncLineConnection::send_line(const std::string& line) {
    enqueue_write(line, false);
}

void AsyncLineConnection::send_line_and_close(const std::string& line) {
    enqueue_write(line, true);
}

void AsyncLineConnection::close() {
    auto self = shared_from_this();
    boost::asio::post(socket_.get_executor(), [self]() {
        self->close_now();
    });
}

Tcp::socket& AsyncLineConnection::socket() {
    return socket_;
}

bool AsyncLineConnection::is_open() const {
    return socket_.is_open();
}

void AsyncLineConnection::do_read() {
    auto self = shared_from_this();
    // 捕获 self 是 Asio 异步代码的生命周期关键点：
    // async_read_until 返回后函数栈已经结束，如果没有 shared_ptr 持有连接对象，
    // socket_/read_buffer_ 可能在回调触发前被析构。
    // async_read_until 把“等待 socket 可读 + 读取字节 + 找到换行符”注册到 Asio。
    // Linux 下底层通常由 epoll 等 Reactor 机制唤醒；业务线程不会阻塞在 read() 上。
    boost::asio::async_read_until(socket_, read_buffer_, '\n',
        [self](const boost::system::error_code& ec, size_t) {
            if (ec) {
                self->close_now();
                return;
            }

            std::istream input(&self->read_buffer_);
            std::string line;
            std::getline(input, line);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            bool keep_reading = true;
            if (self->on_line_) {
                keep_reading = self->on_line_(self, line);
            }

            if (keep_reading && !self->closed_) {
                self->do_read();
            } else if (!self->closed_) {
                self->close_now();
            }
        });
}

void AsyncLineConnection::enqueue_write(std::string line, bool close_after) {
    line += "\n";
    auto self = shared_from_this();
    // send_line() 可能从业务线程调用，而 socket 的读写状态属于它绑定的 executor。
    // post 回 socket executor 后，写队列修改和 async_write 启动都在同一个 Reactor 上下文中发生。
    boost::asio::post(socket_.get_executor(), [self, line = std::move(line), close_after]() mutable {
        if (self->closed_) {
            return;
        }
        const bool already_writing = !self->write_queue_.empty();
        self->write_queue_.push_back({std::move(line), close_after});
        if (!already_writing) {
            self->do_write();
        }
    });
}

void AsyncLineConnection::do_write() {
    if (write_queue_.empty() || closed_) {
        return;
    }

    auto self = shared_from_this();
    auto& pending = write_queue_.front();
    // async_write 是组合异步写：如果底层一次只能写出部分数据，Asio 会继续等待可写事件并补齐。
    // boost::asio::buffer(pending.data) 不复制字符串内容，只保存指针和长度；
    // 所以 pending 必须留在 write_queue_ 里，直到这个回调确认写完成后才能 pop_front。
    boost::asio::async_write(socket_, boost::asio::buffer(pending.data),
        [self](const boost::system::error_code& ec, size_t) {
            if (ec) {
                self->close_now();
                return;
            }

            const bool close_after = self->write_queue_.front().close_after;
            self->write_queue_.pop_front();
            if (close_after) {
                self->close_now();
                return;
            }
            self->do_write();
        });
}

void AsyncLineConnection::close_now() {
    if (closed_) {
        notify_close();
        return;
    }

    closed_ = true;
    boost::system::error_code ignored;
    socket_.shutdown(Tcp::socket::shutdown_both, ignored);
    socket_.close(ignored);
    write_queue_.clear();
    notify_close();
}

void AsyncLineConnection::notify_close() {
    if (close_notified_) {
        return;
    }
    close_notified_ = true;
    if (on_close_) {
        on_close_(shared_from_this());
    }
}

std::string trim(const std::string& value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::vector<std::string> split_ws(const std::string& line, size_t max_parts) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) {
            ++pos;
        }
        if (pos >= line.size()) {
            break;
        }
        if (max_parts != 0 && out.size() + 1 == max_parts) {
            out.push_back(trim(line.substr(pos)));
            break;
        }
        size_t end = pos;
        while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end]))) {
            ++end;
        }
        out.push_back(line.substr(pos, end - pos));
        pos = end;
    }
    return out;
}

std::string join_from(const std::vector<std::string>& parts, size_t begin) {
    std::string out;
    for (size_t i = begin; i < parts.size(); ++i) {
        if (!out.empty()) {
            out += ' ';
        }
        out += parts[i];
    }
    return out;
}

std::string now_text() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S")
       << "." << std::setw(3) << std::setfill('0') << ms.count();
    return os.str();
}

void log(const std::string& service, const std::string& message) {
    log_message(LogPriority::info, service.c_str(), message);
}

bool send_line(TcpStream& stream, const std::string& line) {
    std::string wire = line;
    wire += "\n";
    LOG_ASIO_DBG("tcp write line bytes=%zu", wire.size());
    // demo 协议以换行作为消息边界，这里把文本和 '\n' 一起完整写入 TCP 流。
    const bool ok = stream.send_all(wire.data(), wire.size());
    if (!ok) {
        LOG_SVC_ERR("asio", "tcp write failed");
    }
    return ok;
}

bool recv_line(TcpStream& stream, std::string& line, size_t max_len) {
    line.clear();
    char ch = 0;
    while (line.size() < max_len) {
        // TCP 是字节流，没有天然“消息包”边界；这里按字节读取，直到遇到 '\n' 拼出一条协议消息。
        const std::ptrdiff_t n = stream.recv_some(&ch, 1);
        if (n <= 0) {
            return !line.empty();
        }
        if (ch == '\n') {
            return true;
        }
        if (ch != '\r') {
            line.push_back(ch);
        }
    }
    return true;
}

bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response) {
    try {
        TcpStream stream;
        // resolver 把 host/port 文本解析成一个或多个可连接 endpoint。
        // host 可以是 127.0.0.1，也可以扩展为域名；port 传字符串是 Asio resolver 的接口要求。
        Tcp::resolver resolver(sync_io_context());
        // boost::asio::connect 会遍历 resolver 返回的 endpoint 列表，直到某个地址连接成功。
        // 成功后 stream.socket() 持有一条已建立的 TCP 短连接。
        boost::asio::connect(
            stream.socket(),
            resolver.resolve(endpoint.host, std::to_string(endpoint.port)));

        if (!send_line(stream, request)) {
            stream.close();
            return false;
        }
        if (response != nullptr) {
            // 内部 RPC 约定是一请求一响应；因此发完一行后只读取一行响应。
            recv_line(stream, *response);
        }
        stream.close();
        return true;
    } catch (const std::exception& ex) {
        LOG_SVC_ERR("asio", "request %s:%u failed: %s",
                    endpoint.host.c_str(), static_cast<unsigned>(endpoint.port), ex.what());
        return false;
    }
}

int parse_int(const char* value, int fallback) {
    if (value == nullptr || *value == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    return end != value ? static_cast<int>(parsed) : fallback;
}

Endpoint parse_endpoint(const std::string& host, const char* port_text, uint16_t fallback_port) {
    Endpoint ep;
    ep.host = host.empty() ? "127.0.0.1" : host;
    ep.port = static_cast<uint16_t>(parse_int(port_text, fallback_port));
    return ep;
}

}  // namespace demo
