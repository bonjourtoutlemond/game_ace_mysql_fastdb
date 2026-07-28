# ACE Reactor 与 Boost.Asio Reactor 实现差异

本文对比 `mmorpg_demo_online` 中 ACE/旧框架风格 Reactor，与 `mmorpg_demo3` 中 Boost.Asio Reactor 的实现差异。重点不是单纯比较库 API，而是说明迁移时哪些职责由 Boost.Asio 接管，哪些能力需要我们自己补齐。

## 1. 当前项目里的两套实现

### ACE/旧框架侧

相关文件：

- `mmorpg_demo_online/engine/framework/net/reactor/reactor.cpp`
- `mmorpg_demo_online/engine/framework/net/reactor/timerreactor/timerreactor.cpp`
- `mmorpg_demo_online/engine/framework/net/reactor/acetimerreactor/acetimerreactor.cpp`
- `mmorpg_demo_online/engine/framework/timerqueue/*.h/.cpp`

核心结构：

- `CReactor` 是对外门面，内部持有 `CReactorImpl`。
- 默认实现是 `CTimerReactorImpl`。
- `CTimerReactorImpl` 主要负责定时器事件循环，不直接处理 socket IO。
- `CAceTimerReactorImpl` 在 `CDE_USED_ACE` 下使用，循环里手动把网络 IO、定时器、消息队列串起来。
- 定时器底层可以切换 `CTimerQueueImpl`、`CTimerQueueFastImpl`、`CTimerPriorityQueueImpl`，现在又增加了 `CTimerQueueWheelImpl`。

典型循环：

```cpp
while (!_stop)
{
    time = _timeQueue->calculateTimeout(maxTime);
    _event.wait(time);
    _timeQueue->expireTimers();
}
```

ACE 版本里更像“一个总循环手动调度多个子系统”：

```cpp
while (!_stop)
{
    CProactor::instance()->runProactorEventLoop(time); // 网络 IO
    _timeQueue->expireTimers();                        // 定时器
    _messageQueue->distributeMessage();                // 消息队列
}
```

### Boost.Asio 侧

相关文件：

- `mmorpg_demo3/src/common/common.h`
- `mmorpg_demo3/src/common/common.cpp`
- `mmorpg_demo3/src/game/game_main.cpp`
- `mmorpg_demo3/src/inter/inter_main.cpp`
- `mmorpg_demo3/src/dbcache/dbcache_main.cpp`

核心结构：

- `CDemoBoostAsioReactor` 封装 `boost::asio::io_context`。
- `TcpAcceptor`、`Tcp::socket`、`boost::asio::steady_timer` 都挂在同一个 `io_context` 上。
- `AsyncLineConnection` 用 `async_read_until` 和 `async_write` 注册异步读写。
- `CTimerWheel` 用一个 `steady_timer` 做 tick 节拍器，再自己实现时间轮。
- `reactor.run()` 本质是进入 `io_context::run()`，由 Asio 分发 accept/read/write/timer handler。

典型循环：

```cpp
timer_wheel_.start();
io_.run();
```

业务侧注册异步事件：

```cpp
acceptor.acceptor().async_accept(...);
boost::asio::async_read_until(socket_, read_buffer_, '\n', ...);
boost::asio::async_write(socket_, buffer, ...);
```

## 2. 核心模型差异

| 对比项 | ACE/旧框架 Reactor | Boost.Asio Reactor |
|---|---|---|
| 事件中心 | `CReactorImpl` 自己定义接口，底层可接 ACE/Proactor/TimerQueue | `boost::asio::io_context` 是事件中心 |
| 事件注册 | 旧框架用 `IEventHandler` 回调接口 | Asio 用 handler/lambda/functor |
| 网络 IO | ACE/Proactor 或项目自封装网络层负责 | `async_accept`、`async_read_until`、`async_write` 直接注册到 `io_context` |
| 定时器 | 项目自有 `CTimerQueue` 体系 | Asio 自带 `steady_timer`；大量近似定时器用自研 `CTimerWheel` |
| 唤醒机制 | `_event.notify()` 手动唤醒 Reactor 线程 | `io_context` 内部唤醒；跨线程用 `boost::asio::post` |
| 线程安全 | 主要靠 `CLightLock` 保护队列 | Asio 对象绑定 executor；共享状态可用 `strand` 串行化 |
| 生命周期 | 多数对象裸指针和项目自研引用计数 | RAII、`shared_ptr`、移动语义更常见 |
| 错误处理 | 返回 `int`，异常由宏或外层捕获 | handler 收到 `boost::system::error_code` |
| 退出 | `_stop = true` + notify/end loop | `work_guard_.reset()` + `io_.stop()` |

## 3. Reactor 事件分发差异

ACE/旧框架侧的事件循环更显式。代码自己决定每轮循环先处理网络、再处理定时器、再处理消息队列。因此它的优点是流程直观，缺点是每个子系统的阻塞时间和唤醒策略都要自己控制。

Boost.Asio 侧把事件分发交给 `io_context`。业务代码只负责注册异步操作，真正等待 fd 可读、可写、定时器到期，以及唤醒事件循环，都由 Asio 内部完成。Linux 下通常映射到 epoll，Windows 下通常映射到 IOCP 或相关异步机制。业务层看到的是统一的 handler 回调。

迁移后的变化：

- 不再手写 `select/poll/epoll` 循环。
- 不再每轮主动问 socket 是否可读。
- 不再用一个总循环手动轮询所有子系统。
- 每个异步操作完成后，由 Asio 自动调用对应 handler。

## 4. 定时器差异

### ACE/旧框架

旧框架已有 `CTimerQueue` 抽象：

- `schedule(handler, act, futureTime, interval)`
- `cancel(handler, act)`
- `cancelAll(handler)`
- `expireTimers()`
- `calculateTimeout(maxWait)`

这些接口以 `IEventHandler::handleTimeout(currentTime, act)` 为核心。实现上原来有：

- `CTimerQueueImpl`：普通链表。
- `CTimerQueueFastImpl`：`std::map<时间, 桶>`，同一时间到期的 timer 放进同一个桶。
- `CTimerPriorityQueueImpl`：优先队列。
- `CTimerQueueWheelImpl`：新增时间轮，适合大量近似周期定时器。

### Boost.Asio

Asio 自带定时器：

- `boost::asio::steady_timer`
- `expires_after`
- `async_wait`

单个精确定时任务直接用 `steady_timer` 很合适。但 MMORPG 场景里有大量心跳、会话超时、缓存刷盘，这些任务数量多、时间精度要求不高。如果每个任务都创建独立 `steady_timer`，管理和取消成本会变高。

因此 demo3 里增加了 `CTimerWheel`：

- 用一个 `steady_timer` 做固定 tick。
- 每个 tick 推进一个槽位。
- 任务按 delay 换算成 ticks 后进入槽位。
- 超过一圈的任务记录 `remaining_rounds`。
- 用 `strand` 保证多线程 `io_context::run()` 下时间轮内部状态串行安全。

## 5. 线程模型差异

ACE/旧框架侧通常是“一个服务线程跑事件循环”，线程安全靠锁保护共享结构。例如 timer queue 使用 `CLightLock`，schedule/cancel/expire 都要注意锁粒度。

Boost.Asio 侧可以一个或多个线程同时执行 `io_context::run()`：

```cpp
reactor.run(1); // 单线程 Reactor
reactor.run(n); // 多线程 Reactor
```

多线程时，同一个 `io_context` 上的 handler 可能并发执行。需要串行访问的共享状态，应使用：

- `boost::asio::strand`
- `boost::asio::post`
- 业务锁
- 单 Reactor 单线程约束

demo3 的 `CTimerWheel` 使用 `strand`，所以 buckets、timers、cancel、tick 扫描不会并发执行。

## 6. 回调风格差异

旧框架回调是继承式接口：

```cpp
class IEventHandler {
public:
    virtual int handleTimeout(const CDateTime& currentTime, const void* act);
    virtual int handleInput(CDF_HANDLE fd);
};
```

Asio 回调是函数对象：

```cpp
socket.async_read_some(buffer, [](const boost::system::error_code& ec, size_t n) {
    ...
});
```

差异影响：

- 旧框架更依赖对象继承和 `act` 指针传上下文。
- Asio 更依赖 lambda 捕获、`shared_from_this()` 保活、移动语义。
- 迁移时要特别注意连接对象生命周期，不能让 socket 或 connection 在 handler 执行前析构。

demo3 的做法是 `AsyncLineConnection : enable_shared_from_this`，每次异步读写 handler 捕获 `self`，保证连接在回调结束前存活。

## 7. 资源管理差异

ACE/旧框架里常见：

- 裸指针：`new CTimerQueueFastImpl()`、`delete _timeQueue`
- 自研句柄：`CHandle<T>`
- 自研引用计数：`CRefShared`
- 手动 close/end loop

Boost.Asio/demo3 里常见：

- `std::shared_ptr`
- RAII 析构自动清理
- socket 通过对象成员持有
- `executor_work_guard` 保持 `io_context` 不因暂无任务而退出

迁移时要把“谁负责 delete”改成“谁持有 shared_ptr/unique_ptr”，否则异步回调很容易访问已释放对象。

## 8. 错误处理差异

旧框架多使用：

- `int` 返回值表示成功/失败。
- 宏包装异常。
- 日志记录错误。

Asio 多使用：

- handler 参数里的 `boost::system::error_code`。
- `operation_aborted` 表示异步操作被取消。
- 同步 API 也可以使用 error_code 版本避免异常。

例如：

```cpp
boost::asio::async_read_until(socket_, read_buffer_, '\n',
    [](const boost::system::error_code& ec, size_t) {
        if (ec) {
            close_now();
            return;
        }
    });
```

迁移时要把原来的“函数返回失败后马上处理”，改成“handler 被调用时检查 `ec` 后处理”。

## 9. 消息队列差异

`CAceTimerReactorImpl` 里把消息队列分发放进事件循环：

```cpp
if (_messageQueue)
{
    _messageQueue->distributeMessage();
}
```

Boost.Asio 没有内置业务消息队列。可选迁移方式：

- 用 `boost::asio::post(io, handler)` 替代轻量消息投递。
- 保留业务消息队列，但由一个 Asio timer 或专门线程驱动。
- 把消息队列消费者改成异步 handler，避免在 Reactor 线程里长时间处理业务。

demo3 当前主要使用 `boost::asio::post` 和异步 socket handler，未完整移植旧消息队列模型。

## 10. ACE 有但 Boost.Asio 没直接等价的能力

| ACE/旧框架能力 | Boost.Asio 替代方式 |
|---|---|
| `IEventHandler` 统一接口 | lambda / `std::function` / 自定义 connection 类 |
| `act` 上下文指针 | lambda 捕获 / shared state / request object |
| `CMessageQueueBase` | `boost::asio::post` 或自研业务队列 |
| `CTimerQueue` 多实现切换 | `steady_timer` + 自研 `CTimerWheel` |
| 全局 `CReactor::instance()` | 显式持有 Reactor 对象或服务上下文 |
| ACE Proactor 封装 | Asio async IO |
| ACE 日志/异常宏联动 | 项目日志宏 + error_code |

## 11. online 中其它 ACE 能力与 Asio 替代关系

`mmorpg_demo_online` 里 ACE 相关逻辑不止 Reactor/Timer。粗略按职责可以分成以下几类：

| ACE 相关能力 | online 中的典型位置 | Boost.Asio 是否覆盖 | 迁移建议 |
|---|---|---|---|
| Proactor 事件循环 | `framework/net/proactor/aceproactor`、`framework/net/proactor/proactor.cpp` | 基本覆盖 | 用 `io_context::run()` 替代 `ACE_Proactor::run_event_loop()` |
| 异步 accept | `framework/net/ace/acenetacceptorimpl.*`、`framework/net/ace_trb/acetrbnetacceptorimpl.*` | 覆盖 | 用 `tcp::acceptor::async_accept()` |
| 异步 connect | `framework/net/ace/acenetconnectorimpl.*`、`framework/net/ace_trb/acetrbnetconnectorimpl.*` | 覆盖 | 用 `tcp::socket::async_connect()` 或 `boost::asio::async_connect()` |
| 异步读写 | `framework/net/ace/acenetconnectionimpl.*`、`framework/net/proactor/asynchio.h` | 覆盖 | 用 `async_read`、`async_read_until`、`async_write` |
| 地址封装 | `ACE_INET_Addr`、`framework/net/netaddress.cpp` | 覆盖一部分 | 用 `tcp::endpoint`、`address::from_string`、resolver；项目自己的 `SInetAddress` 可保留为业务 DTO |
| socket 选项 | `TCP_NODELAY`、reuse address 等 | 覆盖 | 用 `socket.set_option()`、`acceptor.set_option()`；个别平台选项可能要 native_handle |
| 唤醒事件循环 | `proactor_post_wakeup_completions()`、`_event.notify()` | 覆盖 | 用 `boost::asio::post()` 投递空任务或业务任务 |
| ACE Message_Block | TProactor accept/read buffer 相关代码 | 不直接覆盖 | 用 `std::vector<char>`、`std::string`、`streambuf`、自定义 buffer pool |
| ACE_Message_Queue / 项目消息队列 | `framework/mq/messagequeue.*` | 不直接覆盖 | 轻量任务用 `post`；复杂业务消息队列继续自研或用线程安全队列 |
| ACE_Task 风格任务 | `CTask`、`cachedmanager`、`messagequeue` | 不直接覆盖 | 用 `std::thread`、线程池、Asio `thread_pool` 或保留项目 `CTask` |
| ACE_Time_Value | Proactor timeout、ACE timer adapter | 覆盖一部分 | 用 `std::chrono`、`steady_timer`、`system_timer` |
| ACE_OS 平台封装 | `ACE_OS::socket/close/last_error` 等 | 覆盖一部分 | 网络相关用 Asio；非网络 OS API 用标准库或少量平台封装 |
| ACE 日志宏 | `ACE_ERROR_RETURN`、`ACE_DEBUG` | 不覆盖 | 使用项目日志系统，比如 demo3 的 `async_log` |
| ACE 引用/handler 模式 | `ACE_Asynch_Acceptor<T>` 自动创建 handler | 不直接覆盖 | 用 `shared_ptr` connection + lambda handler，明确生命周期 |

结论：Boost.Asio 能替代 ACE 里“网络异步 IO + 事件循环 + 定时器基础设施”的核心部分，但不能完整替代 ACE 作为一个大而全的 C++ 框架。ACE 还承担过线程任务、消息块、消息队列、日志宏、OS 兼容层等职责，这些迁移时要分别处理。

### 可以直接用 Boost.Asio 替代的部分

- `ACE_Proactor::run_event_loop()` -> `io_context::run()`
- `ACE_Asynch_Acceptor` -> `tcp::acceptor::async_accept`
- `ACE_Asynch_Connector` -> `async_connect`
- `ACE_Asynch_Read_Stream` -> `async_read` / `async_read_until`
- `ACE_Asynch_Write_Stream` -> `async_write`
- `ACE_Time_Value` 网络等待超时 -> `std::chrono` + `steady_timer`
- `ACE_INET_Addr` 网络 endpoint -> `tcp::endpoint` / resolver
- `proactor_post_wakeup_completions` -> `boost::asio::post`

### 需要自己补或保留项目实现的部分

- `ACE_Message_Block` 的 buffer 管理。
- `ACE_Message_Queue` 或项目 `CMessageQueueBase` 的业务消息分发。
- `ACE_Task` 风格的服务线程、任务生命周期和 `svc()` 模型。
- `ACE_OS` 中非网络相关的平台兼容函数。
- `ACE_DEBUG/ACE_ERROR` 这类日志宏。
- 原 `IEventHandler + act` 的统一回调对象模型。
- 引用计数、对象池、内存池等基础设施。

## 12. Boost.Asio 相比 ACE 的优势

- 跨平台异步 IO 抽象更现代。
- 不需要引入 ACE 大型依赖。
- C++ 标准库集成更自然。
- handler/lambda 写法更适合局部业务逻辑。
- `io_context`、executor、strand 使并发模型更明确。
- 与现代第三方库、CMake、Linux 部署更容易配合。

## 13. Boost.Asio 迁移后的注意点

- 异步回调不是立即执行，必须处理对象生命周期。
- `io_context::run()` 没有任务会退出，需要 `executor_work_guard`。
- 多线程 run 时 handler 可能并发，业务共享状态要加锁或用 strand。
- `async_write` 发送 buffer 必须保证 buffer 活到回调完成。
- `async_read_until` 基于流协议，仍要处理粘包、半包和最大长度限制。
- 定时器取消会产生 `operation_aborted`，这不是业务错误。
- Reactor 线程里不要做长时间阻塞任务，否则网络 IO 和定时器都会延迟。

## 14. demo3 当前映射关系

| 旧工程 | demo3 |
|---|---|
| `CReactor` | `CDemoBoostAsioReactor` |
| `CReactorImpl::runEventLoop()` | `CDemoBoostAsioReactor::run()` |
| `_event.notify()` | `boost::asio::post` / Asio 内部唤醒 |
| `CTimerQueue::schedule()` | `CTimerWheel::schedule_after()` / `schedule_every()` |
| `IEventHandler::handleTimeout()` | `std::function<void()>` timer callback |
| ACE/Proactor 网络循环 | `io_context::run()` |
| `handleInput/handleOutput` | `async_read_until` / `async_write` handler |
| `CMessageQueueBase` | 暂未完整移植，可用 `post` 或保留自研队列 |

## 15. 推荐迁移策略

1. 网络层优先迁移到 `io_context + async_accept + async_read/async_write`。
2. 连接对象统一使用 `shared_ptr` 保活，禁止异步 handler 捕获裸 this 后对象提前释放。
3. 原 `IEventHandler` 定时器逐步改为 lambda 或小型 callback 类。
4. 大量周期定时任务挂到时间轮，少量高精度定时任务直接用 `steady_timer`。
5. 消息队列先用 `boost::asio::post` 替代轻量投递，再评估是否保留独立业务队列。
6. 多线程 Reactor 场景下，连接内写队列、全局状态、时间轮都要明确串行化策略。

## 16. 一句话总结

ACE/旧框架的 Reactor 更像“项目自己写一个总调度器，再把 ACE/TimerQueue/MessageQueue 塞进去”；Boost.Asio 的 Reactor 更像“把 IO、timer、跨线程投递都注册给 `io_context`，由 Asio 统一等待和分发”。迁移后代码会更轻、更现代，但必须更严格地管理异步对象生命周期、handler 并发和业务队列边界。
