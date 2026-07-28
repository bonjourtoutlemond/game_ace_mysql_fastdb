# Boost.Asio 学习文档

本文面向 `mmorpg_demo3` 的代码结构整理 Boost.Asio 学习路线。目标不是把 Asio 所有 API 列一遍，而是让你能看懂 demo3 为什么这样写、迁移 ACE 时该怎么对应、以后继续扩展网络层时该注意什么。

## 1. Boost.Asio 是什么

Boost.Asio 是 C++ 的异步 IO 库，主要解决这些问题：

- 跨平台封装 socket、timer、resolver 等 IO 对象。
- 用 `io_context` 统一等待和分发事件。
- 用 handler/lambda 表达“事件完成后做什么”。
- 支持同步 API，也支持异步 API。
- 支持多线程事件循环，并提供 `strand` 串行化共享状态。

在 demo3 里，它主要替代 ACE 的：

- Reactor/Proactor 事件循环。
- TCP accept/connect/read/write。
- 定时器基础能力。
- 事件循环唤醒和跨线程投递。

## 2. 最核心的五个概念

### io_context

`io_context` 是 Asio 的事件中心。所有 socket、acceptor、timer 都要绑定到某个 `io_context` 或 executor。

在 demo3 中：

```cpp
boost::asio::io_context io_;
io_.run();
```

可以把它理解成：

- 事件队列。
- 底层 IO 等待器。
- handler 分发器。

`async_accept`、`async_read_until`、`async_write`、`steady_timer::async_wait` 注册的事件，最终都由 `io_context::run()` 调用对应回调。

### executor

executor 表示“这个 handler 应该在哪个执行上下文中运行”。大多数时候你不需要直接操作 executor，但要知道：

```cpp
socket.get_executor()
```

表示这个 socket 绑定的执行器。demo3 的 `AsyncLineConnection::send_line()` 会用：

```cpp
boost::asio::post(socket_.get_executor(), ...);
```

这样即使业务线程调用 `send_line()`，写队列修改和真正 `async_write` 也会回到 socket 所在 Reactor 上下文执行。

### work_guard

`io_context::run()` 在没有任务时会返回。服务器通常希望事件循环常驻，因此需要：

```cpp
boost::asio::executor_work_guard<...> work_guard_;
```

demo3 中 `CDemoBoostAsioReactor` 构造时创建 work guard，`stop()` 时 reset。它的语义是：

- guard 存在：即使暂时没有任务，`run()` 也继续等。
- guard reset：没有任务后 `run()` 可以结束。

### handler

handler 是异步操作完成后的回调。可以是函数、lambda、函数对象。

例子：

```cpp
acceptor.async_accept(socket, [](const boost::system::error_code& ec) {
    if (!ec) {
        // 连接成功
    }
});
```

Asio 的重要思维方式是：异步函数本身通常只是“登记操作”，真正业务逻辑发生在 handler 里。

### strand

多个线程同时执行 `io_context::run()` 时，不同 handler 可能并发执行。`strand` 用来保证同一组 handler 串行执行。

demo3 的 `CTimerWheel` 使用：

```cpp
boost::asio::strand<boost::asio::io_context::executor_type> strand_;
```

它保证时间轮内部的 buckets、timers、cancel、tick 扫描不会并发修改。

## 3. 同步 API 与异步 API

### 同步 API

同步 API 会阻塞当前线程直到完成或失败：

```cpp
boost::asio::connect(socket, resolver.resolve(host, port));
boost::asio::write(socket, boost::asio::buffer(data));
socket.read_some(boost::asio::buffer(buf), ec);
```

demo3 在这些地方使用同步 API：

- `game_client` 简单客户端。
- 内部短连接 RPC。
- hiredis 缺失时 Redis RESP fallback。

同步 API 好处是简单，坏处是当前线程会等待。

### 异步 API

异步 API 立即返回，完成后由 `io_context::run()` 调用 handler：

```cpp
acceptor.async_accept(socket, handler);
boost::asio::async_read_until(socket, buffer, '\n', handler);
boost::asio::async_write(socket, buffer, handler);
timer.async_wait(handler);
```

demo3 的服务器入口都使用异步 API：

- `inter_server`
- `dbcache_server`
- `game_server` 玩家端口
- `game_server` 内部投递端口

## 4. TCP 服务器基本流程

Asio TCP 服务器通常有四步：

1. 创建 `io_context`。
2. 创建 `tcp::acceptor`，open/bind/listen。
3. 调用 `async_accept` 登记一次接收连接。
4. 调用 `io_context::run()` 进入事件循环。

demo3 中封装为：

```cpp
demo::CDemoBoostAsioReactor reactor;
demo::TcpAcceptor acceptor(reactor.io());
acceptor.open(port, 64);
start_accept(acceptor, state);
reactor.run();
```

注意：一次 `async_accept` 只接收一个连接。要持续接收连接，必须在 accept 回调末尾再次调用 `start_accept()`。

## 5. TCP 是字节流，不是消息流

TCP 没有“包”的概念，只有连续字节流。一次 read 可能读到：

- 半条消息。
- 一条消息。
- 多条消息。
- 一条半消息。

demo3 协议用 `\n` 作为消息边界，所以使用：

```cpp
boost::asio::async_read_until(socket_, read_buffer_, '\n', handler);
```

`async_read_until` 会一直读，直到缓冲区里出现 `\n`。如果一次读到了多行，多余字节会留在 `streambuf` 里，下一次 `getline` 继续消费。

## 6. async_write 的 buffer 生命周期

这是 Asio 最常见坑之一。

```cpp
boost::asio::async_write(socket, boost::asio::buffer(str), handler);
```

`boost::asio::buffer(str)` 不复制 `str` 内容，它只保存指针和长度。因此 `str` 必须活到写完成回调执行。

错误写法：

```cpp
void send() {
    std::string s = "hello\n";
    boost::asio::async_write(socket, boost::asio::buffer(s), handler);
} // s 析构，异步写还没完成，buffer 悬空
```

demo3 的正确做法：

- 把待发送字符串放入 `write_queue_`。
- 只写队首。
- 写完成回调里再 `pop_front()`。
- 队列为空前，字符串内存一直有效。

## 7. 连接对象生命周期

异步函数返回后，回调还没执行。如果连接对象提前析构，handler 会访问失效 socket/buffer。

demo3 使用：

```cpp
class AsyncLineConnection : public std::enable_shared_from_this<AsyncLineConnection>
```

每次读写前：

```cpp
auto self = shared_from_this();
```

handler 捕获 `self`：

```cpp
[self](const boost::system::error_code& ec, size_t) {
    ...
}
```

这保证回调结束前连接对象不会被释放。

## 8. post 与 dispatch

### post

`post` 永远把任务排队，稍后由 executor 执行。

适合：

- 从业务线程投递回 Reactor 线程。
- 避免在当前调用栈里重入执行。
- 修改 socket 写队列、时间轮任务表等共享状态。

### dispatch

`dispatch` 如果发现当前线程已经在目标 executor/strand 中，可能立即执行；否则排队。

适合：

- 控制类操作。
- 已经在 Reactor 线程内时减少一次排队。

demo3 中：

- `CTimerWheel::schedule_after()` 使用 `post`。
- `CTimerWheel::start()/stop()` 使用 `dispatch`。

## 9. steady_timer 与时间轮

Asio 自带 `steady_timer`：

```cpp
timer.expires_after(std::chrono::seconds(1));
timer.async_wait(handler);
```

`steady_timer` 使用单调时钟，适合超时和间隔计时，不受系统时间调整影响。

demo3 又实现了 `CTimerWheel`，原因是 MMORPG 服务可能有大量近似周期任务：

- 心跳。
- 会话超时。
- 定时刷缓存。
- 定期保存。

如果每个任务都建独立 timer，数量多时管理成本高。时间轮用一个 `steady_timer` 做 tick，每次只扫描当前槽位，更适合大量近似定时任务。

## 10. 多线程 run

`io_context` 可以被多个线程同时 run：

```cpp
reactor.run(4);
```

含义是 4 个线程共同处理 handler。好处是吞吐更高，风险是共享状态并发。

需要注意：

- 同一个 socket 上的写队列要串行化。
- 全局玩家表、房间表、缓存状态要加锁或固定到某个 strand。
- 时间轮内部状态要用 strand 或锁。
- 不要假设 handler 一定在同一个线程执行。

demo3 目前默认单线程 Reactor，时间轮已经用 strand 处理多线程安全。

## 11. 错误处理

Asio 异步 handler 通常第一个参数是：

```cpp
const boost::system::error_code& ec
```

常见情况：

- `!ec`：操作成功。
- `operation_aborted`：操作被取消，常见于 timer cancel 或 socket close。
- `eof`：对端正常关闭。
- `connection_reset`：对端异常断开。

不要把 `operation_aborted` 一律当业务错误，它通常表示“我们主动取消了操作”。

## 12. 与 ACE 的思维差异

ACE/旧框架常见写法：

- 继承 `IEventHandler`。
- 重写 `handleInput/handleOutput/handleTimeout`。
- 使用 `act` 传上下文。
- 一个总循环里手动调网络、定时器、消息队列。

Asio 常见写法：

- 创建对象持有 socket/buffer。
- 调用 async_xxx 注册操作。
- handler/lambda 里继续下一步。
- 用 `shared_ptr` 管生命周期。
- 用 `post/strand` 管线程边界。

一句话：ACE 更像“框架调用虚函数”，Asio 更像“你把下一步逻辑交给 io_context”。

## 13. demo3 源码学习顺序

推荐按这个顺序读：

1. `src/common/common.h`
   - 看 `Tcp`、`CDemoBoostAsioReactor`、`TcpStream`、`TcpAcceptor`、`AsyncLineConnection`。

2. `src/common/common.cpp`
   - 看 `io_context::run()`、`work_guard`、`async_read_until`、`async_write`、`post`。

3. `src/inter/inter_main.cpp`
   - 看最简单的异步 accept + 一请求一响应。

4. `src/dbcache/dbcache_main.cpp`
   - 看异步网络入口和串行访问 MySQL/Redis 状态。

5. `src/game/game_main.cpp`
   - 看玩家长连接、内部投递端口、两个 Reactor 避免互相等待。

6. `src/common/common.cpp` 的 `CTimerWheel`
   - 看 `steady_timer`、`strand`、时间轮 tick。

## 14. 常见坑清单

- 忘记调用 `io_context::run()`，异步操作永远不会执行。
- 没有 `work_guard`，`run()` 在任务注册前就返回。
- `async_write` 使用局部字符串，导致 buffer 悬空。
- 连接对象没有 `shared_ptr` 保活，回调访问已析构对象。
- 一次 `async_accept` 后没有重新注册下一次 accept。
- 在 Reactor 线程里执行长时间阻塞任务，导致所有网络事件和定时器延迟。
- 多线程 run 时没有保护共享状态。
- 把 TCP 当成消息包协议，忘记处理半包/粘包。
- 关闭 socket 后没有理解 `operation_aborted`，误判为异常错误。

## 15. 小结

学习 Boost.Asio 的关键不是背 API，而是建立事件模型：

1. 所有异步对象绑定到 `io_context`。
2. async_xxx 只登记操作，不代表操作已经完成。
3. `io_context::run()` 负责等待事件并调用 handler。
4. handler 里继续注册下一步异步操作。
5. buffer 和连接对象必须活到 handler 完成。
6. 多线程时用 strand、post、锁来管理共享状态。

掌握这六点，再看 demo3 的 Reactor、连接、定时器实现，就能比较顺地从 ACE 的 `handle_xxx` 模型迁移到 Asio 的 handler 模型。
