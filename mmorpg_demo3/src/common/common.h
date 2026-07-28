#pragma once

#include "async_log.h"

// Boost.Asio 是 demo3 的网络事件库入口。这个总头包含 io_context、tcp::socket、
// tcp::acceptor、resolver、steady_timer、buffer、post/dispatch 等常用类型和函数。
// 生产项目可以按需拆成更小的头；demo 为了教学和迁移可读性，统一从这里引入。
//
// demo3 当前没有使用 io_uring：
//   默认配置下，CMake 没有定义 BOOST_ASIO_HAS_IO_URING / ASIO_HAS_IO_URING，
//   也没有链接 liburing，Linux 下 Asio 因此仍使用 epoll reactor 等待 socket 可读/可写。
//   如果你想试验 io_uring，可以在 Linux 上用 -DDEMO_ENABLE_IO_URING=ON 开启；
//   CMake 会检查 liburing，并定义 BOOST_ASIO_HAS_IO_URING_AS_DEFAULT / ASIO_HAS_IO_URING_AS_DEFAULT。
//
// 使用 io_uring 的主要风险：
//   1. 部署门槛更高：需要较新的 Linux 内核、liburing 头文件和运行库，老发行版可能直接编译或启动失败。
//   2. 行为差异：epoll 是“就绪通知”，io_uring 更偏“提交/完成队列”，错误码、取消、关闭 socket 时机可能暴露不同边界。
//   3. 调试复杂：问题可能出现在 SQ/CQ、内核能力、liburing、Asio 后端适配之间，比 epoll 路径更难定位。
//   4. 收益不一定稳定：demo3 主要是 TCP 小包和业务逻辑，瓶颈可能在业务/锁/数据库，而不在 epoll 系统调用本身。
//   5. 可移植性下降：Windows、macOS、旧 Linux 仍要走其它后端，所以业务代码不能依赖 io_uring 特有语义。
//
// io_uring 与 kfifo 的关系：
//   io_uring 对外暴露两组用户态/内核共享的环形队列：SQ（提交队列）和 CQ（完成队列）。
//   它们和 Linux 内核里的 kfifo 都是“环形缓冲区/循环队列”思想：用 head/tail 在固定数组上推进，
//   避免频繁分配内存和搬移数据。但 io_uring 不是直接等同于 kfifo；它有专门的 SQE/CQE 格式、
//   内核提交/完成协议、内存映射和同步规则。可以把 kfifo 理解为通用环形队列工具，把 io_uring
//   理解为基于环形队列思想设计出来的一套异步 IO 系统调用接口。
#include <boost/asio.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace demo {

// Boost.Asio 的 TCP 类型集合，里面包含 endpoint、socket、acceptor、resolver 等常用类型。
// demo 里统一通过这个别名表达“IPv4/IPv6 TCP 通信”，避免业务代码到处写长命名空间。
using Tcp = boost::asio::ip::tcp;

struct Endpoint {
    std::string host = "127.0.0.1";
    uint16_t port = 0;
};

// 同步版 Asio 操作也需要一个 io_context 作为执行上下文。
// 这里用一个进程内共享的 io_context，供短连接 RPC、同步 accept/connect/read/write 使用。
boost::asio::io_context& sync_io_context();

// Reactor 内置时间轮。
//
// Boost.Asio 自带 steady_timer/deadline_timer，可以精确注册很多单个定时器；但是 MMORPG 服务里常见的
// 心跳、会话超时、定期落库、脏数据刷盘这类任务数量可能很多，并且大多数只需要“几十毫秒到几百毫秒”
// 级别的近似触发。时间轮把时间切成固定 tick，再把任务放进环形槽位里：
//   1. tick_interval 表示时间轮每隔多久向前走一格。
//   2. slot_count 表示轮子有多少个槽，走到末尾后回到 0。
//   3. delay 会被换算成 ticks，任务进入对应槽位；超过一圈的任务记录 remaining_rounds。
//   4. 每次 tick 只扫描当前槽位，不需要遍历全部任务，适合大量定时任务。
//
// 注意：时间轮是“近似定时器”，触发时间会向上取整到下一个 tick；如果 Reactor 线程被长耗时回调阻塞，
// 定时任务也会跟着延迟。因此回调里只适合做轻量逻辑，耗时工作应该投递给工作线程或拆成异步流程。
class CTimerWheel {
public:
    using TimerId = uint64_t;
    using Callback = std::function<void()>;

    static constexpr TimerId invalid_timer_id = 0;

    explicit CTimerWheel(boost::asio::io_context& io,
                         std::chrono::milliseconds tick_interval = std::chrono::milliseconds(100),
                         size_t slot_count = 512);

    CTimerWheel(const CTimerWheel&) = delete;
    CTimerWheel& operator=(const CTimerWheel&) = delete;

    // 启动时间轮。内部只使用一个 Asio steady_timer 做“节拍器”，每次超时后移动一格槽位。
    // start() 可以在 Reactor::run() 前调用；真正的回调会在 io_context::run() 进入事件循环后执行。
    void start();

    // 停止时间轮并清空所有未触发任务。stop() 会取消底层 steady_timer，已进入执行中的回调不会被中断。
    void stop();

    // 注册一次性定时任务。delay 小于等于 0 时按 1 个 tick 处理，避免任务在注册点同步递归执行。
    // 函数可以从任意线程调用；真正修改槽位的动作会投递到 strand，保证多线程 Reactor 下仍然串行安全。
    TimerId schedule_after(std::chrono::milliseconds delay, Callback callback);

    // 注册循环定时任务。每次触发后会按照 interval 重新放回时间轮，直到 cancel(id) 或 stop()。
    // interval 同样会向上取整到 tick，因此它适合心跳/超时检查，不适合高精度物理帧同步。
    TimerId schedule_every(std::chrono::milliseconds interval, Callback callback);

    // 取消指定定时任务。取消是异步投递到 Reactor 线程上的；如果回调已经开始执行，cancel 不会打断它。
    void cancel(TimerId id);

private:
    struct TimerNode {
        Callback callback;
        uint64_t interval_ticks = 0;
        uint64_t remaining_rounds = 0;
        size_t slot = 0;
        bool repeat = false;
    };

    uint64_t delay_to_ticks(std::chrono::milliseconds delay) const;
    void add_timer(TimerId id, std::chrono::milliseconds delay, Callback callback, bool repeat);
    void insert_timer(TimerId id, TimerNode node, uint64_t ticks);
    void arm_next_tick();
    void on_tick(const boost::system::error_code& ec);

    boost::asio::io_context& io_;

    // strand 是 Asio 提供的串行执行器。即使 io_context 被多个线程 run()，同一个 strand 上的 handler
    // 也不会并发执行；时间轮的 buckets_/timers_ 因此不需要额外加锁。
    boost::asio::strand<boost::asio::io_context::executor_type> strand_;
    boost::asio::steady_timer tick_timer_;

    std::chrono::milliseconds tick_interval_;
    size_t slot_count_ = 0;
    size_t current_slot_ = 0;
    std::atomic<TimerId> next_timer_id_{1};
    bool running_ = false;
    std::vector<std::vector<TimerId>> buckets_;
    std::unordered_map<TimerId, TimerNode> timers_;
};

class CDemoBoostAsioReactor {
public:
    CDemoBoostAsioReactor();
    ~CDemoBoostAsioReactor();

    CDemoBoostAsioReactor(const CDemoBoostAsioReactor&) = delete;
    CDemoBoostAsioReactor& operator=(const CDemoBoostAsioReactor&) = delete;

    // 返回 Boost.Asio 的事件循环对象。监听器、socket、timer 都挂在这个 io_context 上。
    boost::asio::io_context& io();

    // 返回 Reactor 内置时间轮。业务层可以把心跳、超时、周期保存等任务挂到这里，
    // 避免到处创建零散 steady_timer，也方便后续统一观察和调优定时任务。
    CTimerWheel& timer_wheel();

    // 启动 Reactor 事件循环。线程会阻塞在 io_context::run()，等待 accept/read/write 等事件完成。
    void run(size_t thread_count = 1);

    // 请求 Reactor 退出：取消 work_guard，通知 io_context 停止分发后续事件，并等待线程结束。
    void stop();

private:
    // io_context 是 Asio 的“事件队列 + 事件分发器”。
    // async_accept/async_read/async_write/steady_timer 都会把待完成事件登记到它上面；
    // run() 负责等待底层 IO 完成并调用对应 handler。
    // 默认构建下这里是 Asio 的 epoll reactor：底层等待 fd 就绪，之后在 run() 线程里分发回调。
    // 如果 CMake 打开 DEMO_ENABLE_IO_URING，Asio 会把 Linux 后端切到 io_uring service，
    // 由 SQ/CQ ring 负责提交和完成通知；业务层仍然只看到 async_read/async_write handler。
    boost::asio::io_context io_;

    // work_guard 的作用是告诉 io_context：“即使当前暂时没有异步任务，也不要让 run() 返回”。
    // 没有它时，如果 run() 早于 async_accept 等任务注册，事件循环可能直接退出。
    // stop() 中 reset guard 后，io_context 才允许在任务耗尽后自然结束。
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_guard_;
    CTimerWheel timer_wheel_;
    std::vector<std::thread> threads_;
};

class TcpStream {
public:
    // 默认构造会把 socket 绑定到共享 io_context，适合短连接或阻塞式 accept 的场景。
    TcpStream();
    // 允许外部传入 io_context，方便后续如果要拆成多个网络线程/上下文。
    explicit TcpStream(boost::asio::io_context& io);
    // accept/connect 已经拿到 socket 时，用移动构造把底层 socket 所有权交给 TcpStream。
    explicit TcpStream(Tcp::socket socket);

    TcpStream(const TcpStream&) = delete;
    TcpStream& operator=(const TcpStream&) = delete;
    TcpStream(TcpStream&&) noexcept = default;
    TcpStream& operator=(TcpStream&&) noexcept = default;

    // 暴露底层 socket 给 resolver/connect/acceptor 这类 Asio 原生函数使用。
    Tcp::socket& socket();
    const Tcp::socket& socket() const;
    bool is_open() const;
    // 先 shutdown 再 close，尽量通知对端连接结束；错误会被忽略，保证清理路径简单。
    void close();
    // 设置 socket 阻塞/非阻塞模式。当前 demo 主要使用阻塞模式，保留接口便于扩展。
    void non_blocking(bool value);
    // 从 socket 读“一小段可用数据”。这是对 boost::asio::ip::tcp::socket::read_some 的薄封装。
    std::ptrdiff_t recv_some(void* data, size_t size);
    // 把指定长度的数据完整写入 socket。内部使用 boost::asio::write，处理短写问题。
    bool send_all(const void* data, size_t size);

private:
    // socket 代表一条 TCP 连接。Asio socket 必须绑定到某个 io_context/executor，
    // 后续同步或异步读写都会通过这个执行上下文管理底层平台状态。
    Tcp::socket socket_;
};

class TcpAcceptor {
public:
    // 默认监听器使用共享 io_context，适合 demo 中的阻塞 accept loop。
    TcpAcceptor();
    explicit TcpAcceptor(boost::asio::io_context& io);

    // 创建监听 socket：open 协议、设置端口复用、bind 到 0.0.0.0:port、listen 进入监听状态。
    bool open(uint16_t port, int backlog = boost::asio::socket_base::max_listen_connections);
    // 阻塞等待一个新连接；成功后把已连接 socket 移入传入的 TcpStream。
    bool accept(TcpStream& stream);
    Tcp::acceptor& acceptor();

private:
    boost::asio::io_context& io_;
    // acceptor 是监听 socket 的封装。它只负责 bind/listen/accept；
    // 每次真正连接成功后，会产出一个新的 tcp::socket 交给连接对象管理。
    Tcp::acceptor acceptor_;
};

class AsyncLineConnection : public std::enable_shared_from_this<AsyncLineConnection> {
public:
    using Ptr = std::shared_ptr<AsyncLineConnection>;
    using LineHandler = std::function<bool(const Ptr&, const std::string&)>;
    using CloseHandler = std::function<void(const Ptr&)>;

    explicit AsyncLineConnection(Tcp::socket socket);

    AsyncLineConnection(const AsyncLineConnection&) = delete;
    AsyncLineConnection& operator=(const AsyncLineConnection&) = delete;

    // 开始把 TCP 字节流按 '\n' 拆成一行一行的业务消息。
    // on_line 返回 false 表示业务希望关闭连接；返回 true 表示继续等待下一行。
    void start(LineHandler on_line, CloseHandler on_close = {});

    // 异步发送一行文本。函数只把数据排入写队列，真正发送由 Reactor 线程完成。
    void send_line(const std::string& line);

    // 异步发送一行文本，发送完成后关闭连接，适合一请求一响应的内部 RPC。
    void send_line_and_close(const std::string& line);

    // 关闭 socket。可以从任意线程调用，内部会 post 回 socket 所属的 io_context。
    void close();

    Tcp::socket& socket();
    bool is_open() const;

private:
    struct PendingWrite {
        std::string data;
        bool close_after = false;
    };

    void do_read();
    void enqueue_write(std::string line, bool close_after);
    void do_write();
    void close_now();
    void notify_close();

    Tcp::socket socket_;

    // streambuf 是 Asio 提供的动态输入缓冲区。async_read_until 可能一次从 TCP 流里读到多行，
    // 已读但尚未被 getline 消费的字节会继续留在 read_buffer_ 中，供下一次 do_read() 使用。
    boost::asio::streambuf read_buffer_;

    // 写队列必须保存真实字符串数据，不能只保存临时 buffer。
    // 原因是 async_write 返回时数据还没有发送完成，buffer 必须一直存活到写完成回调被调用。
    // 这里用 deque 保持发送顺序：只有队首写完，才继续写下一条，避免多次 async_write 并发打乱协议文本。
    std::deque<PendingWrite> write_queue_;

    LineHandler on_line_;
    CloseHandler on_close_;
    bool closed_ = false;
    bool close_notified_ = false;
};

std::string trim(const std::string& value);
std::vector<std::string> split_ws(const std::string& line, size_t max_parts = 0);
std::string join_from(const std::vector<std::string>& parts, size_t begin);
std::string now_text();

void log(const std::string& service, const std::string& message);

bool send_line(TcpStream& stream, const std::string& line);
bool recv_line(TcpStream& stream, std::string& line, size_t max_len = 8192);
bool request_line(const Endpoint& endpoint, const std::string& request, std::string* response = nullptr);

int parse_int(const char* value, int fallback);
Endpoint parse_endpoint(const std::string& host, const char* port_text, uint16_t fallback_port);

}  // namespace demo
