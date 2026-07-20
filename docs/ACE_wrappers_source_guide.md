# ACE_wrappers 源码导读：从小白到能读懂网络服务器骨架

这份文档面向刚开始学习 ACE 的读者。目标不是把 `ACE_wrappers` 每个文件都讲完，而是帮你建立一张地图：

- ACE 是什么
- `ACE_wrappers` 目录怎么看
- 网络连接、事件循环、线程队列、消息块分别在哪里
- 读源码时应该从哪几条主线切进去
- 你的 `game/inter/dbcache` demo 和 ACE 源码如何对应

文档里的图使用 Mermaid。如果在 GitHub 上看，部分 Mermaid 图可以直接渲染。

---

## 1. 先给 ACE 一个直觉

ACE，全称 Adaptive Communication Environment。你可以先把它理解成：

> 一个用 C++ 封装操作系统网络、线程、定时器、事件循环、动态服务加载的基础库。

它不是游戏引擎，也不是业务框架。它更像一套“服务器底座工具箱”。

### 小白类比

| 你熟悉的概念 | ACE 里大概对应什么 |
|---|---|
| TCP 监听端口 | `ACE_SOCK_Acceptor` |
| TCP 已连接 socket | `ACE_SOCK_Stream` |
| 地址 IP:Port | `ACE_INET_Addr` |
| epoll/select 事件循环 | `ACE_Reactor` |
| 事件回调对象 | `ACE_Event_Handler` |
| 工作线程 / 主动对象 | `ACE_Task` |
| 消息队列里的消息 | `ACE_Message_Block` |
| 插件式服务配置 | `ACE_Service_Config` |

---

## 2. ACE_wrappers 顶层目录地图

你当前下载的是 ACE 8.0.6，目录大概是这样：

```mermaid
flowchart TD
    Root["ACE_wrappers/"] --> Ace["ace/ 核心 C++ 库"]
    Root --> Examples["examples/ 示例代码"]
    Root --> Tests["tests/ 测试代码"]
    Root --> Docs["docs/ 文档"]
    Root --> Html["html/ 生成的 API 文档"]
    Root --> MPC["MPC/ 工程生成工具"]
    Root --> ACEXML["ACEXML/ XML 相关库"]
    Root --> ASNMP["ASNMP/ SNMP 相关库"]
    Root --> Apps["apps/ 工具程序"]
    Root --> Lib["lib/ 编译产物 ACE.dll/ACE.lib"]
```

### 初学者优先看哪些目录

| 优先级 | 目录 | 原因 |
|---|---|---|
| 1 | `ace/` | ACE 的核心源码都在这里 |
| 2 | `examples/APG/` | 适合学习模式和用法 |
| 3 | `tests/` | 适合查某个类怎么被调用 |
| 4 | `docs/` | 看设计思想 |
| 5 | `html/` | 生成文档，查 API 可以，读源码不用从这里开始 |

---

## 3. ACE 核心分层图

ACE 的核心思想是“把 OS API 包一层，再在上面构建可组合的 C++ 抽象”。

```mermaid
flowchart BT
    OS["操作系统 API\nsocket/select/thread/mutex/time"] --> OS_NS["ACE_OS / ACE_OS_NS_xxx\n跨平台适配层"]
    OS_NS --> IPC["ACE_IPC_SAP / ACE_SOCK\n句柄和 socket 基类"]
    IPC --> Socket["ACE_SOCK_Acceptor\nACE_SOCK_Connector\nACE_SOCK_Stream"]
    OS_NS --> Sync["ACE_Thread_Mutex\nACE_Thread_Manager\nACE_Condition"]
    Sync --> Task["ACE_Task\nACE_Message_Queue"]
    OS_NS --> ReactorImpl["ACE_Reactor_Impl\nSelect/WFMO/TP 等实现"]
    ReactorImpl --> Reactor["ACE_Reactor\n事件循环门面"]
    Reactor --> Handler["ACE_Event_Handler\n业务回调对象"]
    Task --> App["你的服务器业务代码"]
    Socket --> App
    Handler --> App
```

从源码角度看：

| 层 | 代表文件 |
|---|---|
| OS 适配 | `ace/OS_NS_*.h`, `ace/OS_NS_*.cpp`, `ace/os_include/` |
| Socket 基类 | `ace/SOCK.h`, `ace/SOCK_IO.h`, `ace/IPC_SAP.h` |
| TCP 接入 | `ace/SOCK_Acceptor.h`, `ace/SOCK_Connector.h`, `ace/SOCK_Stream.h` |
| 事件循环 | `ace/Reactor.h`, `ace/Reactor.cpp`, `ace/Select_Reactor*.h/cpp` |
| 回调接口 | `ace/Event_Handler.h`, `ace/Event_Handler.cpp` |
| 线程任务 | `ace/Task.h`, `ace/Task_T.h`, `ace/Thread_Manager.h` |
| 消息块 | `ace/Message_Block.h`, `ace/Data_Block.h`, `ace/Message_Queue*.h` |
| 服务配置 | `ace/Service_Config.h`, `ace/Service_Gestalt.h` |

---

## 4. 一次 TCP 连接在 ACE 里发生了什么

你在 demo 里写过类似逻辑：

```cpp
ACE_INET_Addr listen_addr(port);
ACE_SOCK_Acceptor acceptor;
acceptor.open(listen_addr, 1);

ACE_SOCK_Stream stream;
acceptor.accept(stream);
```

这背后大概是：

```mermaid
sequenceDiagram
    participant App as 你的服务器代码
    participant Addr as ACE_INET_Addr
    participant Acceptor as ACE_SOCK_Acceptor
    participant OS as ACE_OS / 系统 socket API
    participant Stream as ACE_SOCK_Stream
    participant Client as 客户端

    App->>Addr: 构造 IP:Port
    App->>Acceptor: open(addr)
    Acceptor->>OS: socket()
    Acceptor->>OS: bind()
    Acceptor->>OS: listen()
    Client->>OS: connect()
    App->>Acceptor: accept(stream)
    Acceptor->>OS: accept()
    OS-->>Acceptor: 新连接句柄
    Acceptor->>Stream: 设置 handle
    App->>Stream: send_n / recv
```

### 关键类关系

```mermaid
classDiagram
    class ACE_Addr {
        <<abstract-ish>>
        address abstraction
    }
    class ACE_INET_Addr {
        IP + port
    }
    class ACE_IPC_SAP {
        ACE_HANDLE handle
    }
    class ACE_SOCK {
        socket wrapper base
    }
    class ACE_SOCK_Acceptor {
        open()
        accept()
        close()
    }
    class ACE_SOCK_IO {
        send()
        recv()
    }
    class ACE_SOCK_Stream {
        send_n()
        recv_n()
        close()
    }

    ACE_Addr <|-- ACE_INET_Addr
    ACE_IPC_SAP <|-- ACE_SOCK
    ACE_SOCK <|-- ACE_SOCK_Acceptor
    ACE_SOCK <|-- ACE_SOCK_IO
    ACE_SOCK_IO <|-- ACE_SOCK_Stream
```

### 推荐阅读文件

先读头文件，再读 `.cpp`：

1. `ace/INET_Addr.h`
2. `ace/SOCK_Acceptor.h`
3. `ace/SOCK_Acceptor.cpp`
4. `ace/SOCK_Stream.h`
5. `ace/SOCK_Stream.cpp`
6. `ace/SOCK_IO.h`
7. `ace/SOCK_IO.cpp`

你可以从 `ACE_SOCK_Acceptor::open()` 和 `ACE_SOCK_Acceptor::accept()` 开始。它们是 TCP 服务器最容易理解的入口。

---

## 5. 阻塞模型：你当前 demo 使用的方式

你现在的 `game_server/inter_server/dbcache_server` demo 用的是“每个连接一个线程/短连接处理”的简单模型。

```mermaid
flowchart TD
    Listen["ACE_SOCK_Acceptor 监听端口"] --> Accept["accept 一个连接"]
    Accept --> Spawn["ACE_Thread_Manager::spawn 创建线程"]
    Spawn --> Read["线程里 recv_line 读取一行协议"]
    Read --> Logic["处理 LOGIN / ROUTE_CHAT / ADD_EXP"]
    Logic --> Write["send_line 返回结果"]
    Write --> Close["关闭连接"]
    Close --> Listen
```

优点：

- 简单
- 好调试
- 很适合学习协议和多进程关系

缺点：

- 连接多了线程会爆
- 长连接玩家多时不可扩展
- 后续最好迁移到 Reactor 或线程池模型

---

## 6. Reactor：ACE 最重要的网络模式

`ACE_Reactor` 是 ACE 最经典的模式之一。

它解决的问题是：

> 不要为每个连接开一个线程，而是让一个事件循环监听很多 socket。哪个 socket 有事件，就回调对应对象。

### Reactor 模型总览

```mermaid
flowchart TD
    App["应用启动"] --> Create["创建 ACE_Reactor"]
    Create --> Register["注册 ACE_Event_Handler"]
    Register --> Loop["run_reactor_event_loop()"]
    Loop --> Wait["底层 select / poll / WFMO 等待事件"]
    Wait --> Ready{"有事件?"}
    Ready -->|监听 socket 可读| AcceptCb["Acceptor::handle_input()"]
    Ready -->|连接 socket 可读| ClientCb["Client::handle_input()"]
    Ready -->|定时器到期| TimerCb["handle_timeout()"]
    Ready -->|信号| SignalCb["handle_signal()"]
    AcceptCb --> Loop
    ClientCb --> Loop
    TimerCb --> Loop
    SignalCb --> Loop
```

### Reactor 里的两个主角

```mermaid
classDiagram
    class ACE_Reactor {
        instance()
        register_handler()
        remove_handler()
        schedule_timer()
        run_reactor_event_loop()
        handle_events()
    }

    class ACE_Event_Handler {
        get_handle()
        handle_input()
        handle_output()
        handle_timeout()
        handle_close()
        handle_signal()
    }

    class YourAcceptorHandler {
        ACE_SOCK_Acceptor acceptor
        handle_input()
    }

    class YourClientHandler {
        ACE_SOCK_Stream stream
        handle_input()
        handle_close()
    }

    ACE_Event_Handler <|-- YourAcceptorHandler
    ACE_Event_Handler <|-- YourClientHandler
    ACE_Reactor --> ACE_Event_Handler : dispatch callback
```

### 注册和回调流程

```mermaid
sequenceDiagram
    participant App as 应用
    participant Reactor as ACE_Reactor
    participant Handler as ACE_Event_Handler 子类
    participant OS as select/poll/Windows wait

    App->>Handler: 创建 handler
    App->>Reactor: register_handler(handler, READ_MASK)
    App->>Reactor: run_reactor_event_loop()
    Reactor->>OS: 等待 fd 事件
    OS-->>Reactor: fd 可读
    Reactor->>Handler: handle_input(fd)
    Handler-->>Reactor: 0 表示继续，-1 表示关闭
    Reactor->>Handler: handle_close(fd, mask)
```

### 关键源码入口

| 你要理解的点 | 文件 |
|---|---|
| Reactor 门面类 | `ace/Reactor.h`, `ace/Reactor.cpp` |
| Reactor 抽象实现 | `ace/Reactor_Impl.h` |
| select 版本实现 | `ace/Select_Reactor.h`, `ace/Select_Reactor_Base.cpp` |
| Windows WaitForMultipleObjects 版本 | `ace/WFMO_Reactor.h`, `ace/WFMO_Reactor.cpp` |
| 回调接口 | `ace/Event_Handler.h`, `ace/Event_Handler.cpp` |

### 初学者读法

先不要钻进所有平台实现。建议顺序：

1. 读 `ACE_Event_Handler` 的虚函数：`handle_input`, `handle_output`, `handle_timeout`, `handle_close`
2. 读 `ACE_Reactor::register_handler`
3. 读 `ACE_Reactor::run_reactor_event_loop`
4. 再看 `Select_Reactor` 如何把 socket 事件分发给 handler

---

## 7. 如果把你的 game_server 改成 Reactor，会长什么样

你现在的 game 服务大致是：

```mermaid
flowchart TD
    A["acceptor.accept() 阻塞等待"] --> B["每个连接 spawn 一个线程"]
    B --> C["线程里循环 recv_line"]
    C --> D["处理玩家命令"]
```

Reactor 版本会变成：

```mermaid
flowchart TD
    A["GameAcceptor : ACE_Event_Handler"] --> B["注册监听 fd 到 Reactor"]
    B --> C["Reactor 事件循环"]
    C --> D{"哪个 fd 可读?"}
    D -->|监听 fd| E["GameAcceptor::handle_input\naccept 新玩家"]
    D -->|玩家 fd| F["PlayerHandler::handle_input\n读取玩家命令"]
    E --> G["创建 PlayerHandler"]
    G --> H["注册玩家 fd 到 Reactor"]
    F --> I["处理 login/say/team/guild/exp"]
    I --> C
```

这样可以用少量线程处理大量连接。后续你学习 ACE 网络服务器，Reactor 是很值得改造的一步。

---

## 8. ACE_Task：线程 + 消息队列

`ACE_Task` 是 ACE 里做“主动对象”的核心工具。

你可以理解成：

> 一个对象自己带一个消息队列，还能启动线程跑 `svc()` 循环处理消息。

### ACE_Task 的基本结构

```mermaid
classDiagram
    class ACE_Task_Base {
        open()
        close()
        put()
        svc()
        activate()
        wait()
    }

    class ACE_Task {
        msg_queue()
        putq()
        getq()
        put_next()
        next()
    }

    class ACE_Message_Queue {
        enqueue
        dequeue
        watermarks
    }

    class ACE_Message_Block {
        rd_ptr
        wr_ptr
        data_block
        cont
        next
    }

    ACE_Task_Base <|-- ACE_Task
    ACE_Task --> ACE_Message_Queue
    ACE_Message_Queue --> ACE_Message_Block
```

### 典型使用流程

```mermaid
sequenceDiagram
    participant Main as 主线程
    participant Task as ACE_Task 子类
    participant Queue as ACE_Message_Queue
    participant Worker as svc 工作线程

    Main->>Task: activate()
    Task->>Worker: 启动线程并进入 svc()
    Main->>Task: putq(message)
    Task->>Queue: 入队 ACE_Message_Block
    Worker->>Queue: getq()
    Queue-->>Worker: message
    Worker->>Worker: 处理业务
    Main->>Task: putq(stop message)
    Worker->>Worker: 收到停止消息，退出 svc()
```

### 和游戏服务器的对应

你可以把它用在这些地方：

| 场景 | 用法 |
|---|---|
| DB 写入线程 | `DBTask` 持有消息队列，游戏服投递落库请求 |
| 日志线程 | `LogTask` 异步写文件 |
| 跨服消息处理 | `InterTask` 接收 route 消息并转发 |
| AI/战斗计算池 | 多个 `ACE_Task` 或 `activate(n_threads)` |

### 推荐阅读文件

1. `ace/Task.h`
2. `ace/Task_T.h`
3. `ace/Message_Queue.h`
4. `examples/APG/ThreadManagement/`
5. `examples/APG/ThreadPools/`
6. `examples/APG/Streams/BasicTask.h`

---

## 9. ACE_Message_Block：为什么不用普通 string

`ACE_Message_Block` 是 ACE 里很基础但很重要的结构。

它解决的问题是：

- 避免频繁拷贝大块数据
- 支持一条消息分成多个片段
- 支持队列、链表、引用计数
- 方便网络 I/O、线程队列、流模块之间传递

### 内存结构图

```mermaid
flowchart LR
    MB["ACE_Message_Block"] --> DB["ACE_Data_Block"]
    DB --> Buffer["真实数据缓冲区"]
    MB --> Rd["rd_ptr 读指针"]
    MB --> Wr["wr_ptr 写指针"]
    MB --> Cont["cont 指向下一片消息"]
    MB --> Next["next/prev 用于队列"]
```

### 读写指针直觉

```mermaid
flowchart LR
    subgraph Buffer["buffer"]
        A["已读区域"] --> B["可读数据 rd_ptr -> wr_ptr"] --> C["可写空间"]
    end
```

如果你写一个网络协议解析器，经常会遇到：

- socket 这次只收到半包
- 下次又收到半包加下一条消息的一部分
- 你不想每次都 `memmove`

`ACE_Message_Block` 就是为这类场景准备的。

### 推荐阅读文件

1. `ace/Message_Block.h`
2. `ace/Message_Block.cpp`
3. `ace/Data_Block.h`
4. `ace/Message_Queue.h`

---

## 10. Service_Config：插件式服务配置

`ACE_Service_Config` 对新手来说不是第一优先级，但它体现了 ACE 的“可配置服务器”思想。

它大概解决：

> 服务进程启动后，通过配置文件加载/初始化服务对象，而不是所有逻辑都写死在 main 里。

```mermaid
flowchart TD
    Main["main()"] --> Init["ACE_Service_Config::open()"]
    Init --> Conf["读取 svc.conf"]
    Conf --> Load["加载静态/动态服务"]
    Load --> ServiceObj["ACE_Service_Object 子类"]
    ServiceObj --> Reactor["可注册到 ACE_Reactor"]
    ServiceObj --> Task["也可作为 ACE_Task 运行"]
```

推荐先看示例：

- `examples/APG/Svc_Config/`
- `ace/Service_Config.h`
- `ace/Service_Object.h`
- `ace/Service_Gestalt.h`

---

## 11. ACE 的设计模式地图

ACE 源码里有很多经典模式。先认识名字，不用一开始就全背。

```mermaid
mindmap
  root((ACE Patterns))
    Wrapper Facade
      SOCK_Stream
      Thread_Mutex
      Time_Value
    Reactor
      Event_Handler
      Reactor_Impl
      Select_Reactor
    Acceptor-Connector
      SOCK_Acceptor
      SOCK_Connector
      ACE_Acceptor template
    Active Object
      ACE_Task
      svc()
      Message_Queue
    Service Configurator
      Service_Config
      Service_Object
      svc.conf
    Component Configurator
      dynamic service
      static service
```

### 小白版解释

| 模式 | 一句话 |
|---|---|
| Wrapper Facade | 把难用的 OS API 包成 C++ 类 |
| Reactor | 一个循环监听很多事件，然后回调对象 |
| Acceptor-Connector | 把“接入连接”和“业务处理”分开 |
| Active Object | 对象自己有线程和队列 |
| Service Configurator | 用配置决定加载哪些服务 |

---

## 12. 用你的 demo 对照 ACE 源码

你的 demo 当前结构：

```mermaid
flowchart LR
    Client1["client1"] --> Game1["game1\nACE_SOCK_Acceptor\nACE_SOCK_Stream"]
    Client2["client2"] --> Game2["game2\nACE_SOCK_Acceptor\nACE_SOCK_Stream"]
    Game1 --> Inter["inter\nroute social messages"]
    Game2 --> Inter
    Game1 --> DBCache["dbcache\nFastDB cache + MySQL flush"]
    Game2 --> DBCache
    DBCache --> FastDB["FastDB"]
    DBCache --> MySQL["MySQL"]
```

当前 demo 用到的 ACE 能力：

| demo 文件 | ACE 点 |
|---|---|
| `mmorpg_demo/src/common.cpp` | `ACE_INET_Addr`, `ACE_SOCK_Connector`, `ACE_SOCK_Stream` |
| `mmorpg_demo/src/game_main.cpp` | `ACE_SOCK_Acceptor`, `ACE_Thread_Manager`, `ACE_Thread_Mutex` |
| `mmorpg_demo/src/inter_main.cpp` | 短连接路由，线程处理请求 |
| `mmorpg_demo/src/dbcache_main.cpp` | 监听请求，线程处理缓存操作 |
| `mmorpg_demo/src/client_main.cpp` | 客户端连接和接收线程 |

下一步学习路线可以这样：

```mermaid
flowchart TD
    A["现在：阻塞 accept + 每连接线程"] --> B["第 1 步：理解 SOCK_Acceptor/SOCK_Stream"]
    B --> C["第 2 步：用 Reactor 改造 inter_server"]
    C --> D["第 3 步：用 Reactor 改造 game_server 长连接"]
    D --> E["第 4 步：用 ACE_Task 做 db/log 异步队列"]
    E --> F["第 5 步：Message_Block 做二进制协议缓冲"]
    F --> G["第 6 步：Service_Config 做可配置服务"]
```

---

## 13. 建议的源码阅读路线

### 路线 A：网络入门线

适合你现在最需要的方向。

```mermaid
flowchart TD
    A["ACE_INET_Addr.h"] --> B["SOCK_Acceptor.h/cpp"]
    B --> C["SOCK_Stream.h/cpp"]
    C --> D["SOCK_Connector.h/cpp"]
    D --> E["examples/APG/Sockets/Server.cpp"]
    E --> F["你的 game_client/game_server"]
```

### 路线 B：事件驱动线

等你理解 socket 后再看。

```mermaid
flowchart TD
    A["Event_Handler.h"] --> B["Reactor.h"]
    B --> C["Reactor.cpp"]
    C --> D["Select_Reactor.h/cpp"]
    D --> E["examples/APG/Reactor/HAStatus.cpp"]
    E --> F["把 game_server 改成 Reactor"]
```

### 路线 C：线程和消息队列线

适合之后优化 dbcache、日志、异步落库。

```mermaid
flowchart TD
    A["Thread_Manager.h"] --> B["Task.h"]
    B --> C["Task_T.h"]
    C --> D["Message_Queue.h"]
    D --> E["Message_Block.h"]
    E --> F["examples/APG/ThreadPools/"]
```

---

## 14. 读 ACE 源码时的技巧

### 1. 先读 `.h`，再读 `.cpp`

ACE 头文件注释写得比较多。先看类职责和 public API，不要一开始就掉进平台宏。

### 2. 看到宏先跳过

你会看到很多：

```cpp
ACE_BEGIN_VERSIONED_NAMESPACE_DECL
ACE_Export
ACE_ALLOC_HOOK_DECLARE
#if defined (...)
```

初学时可以先忽略。它们多半是跨平台、DLL 导出、命名空间版本控制、编译兼容。

### 3. 不要试图一次读完整个 ACE

ACE 是大型库。正确方式是按问题读：

- 我想知道 TCP accept 怎么封装：看 `SOCK_Acceptor`
- 我想知道事件循环怎么分发：看 `Reactor + Event_Handler`
- 我想知道线程池怎么做：看 `Task + Thread_Manager`
- 我想知道消息怎么排队：看 `Message_Block + Message_Queue`

### 4. 从 examples 反推源码

示例通常比源码更适合入门。建议你重点看：

| 示例目录 | 学什么 |
|---|---|
| `examples/APG/Sockets/` | 基础 socket |
| `examples/APG/Reactor/` | Reactor 事件模型 |
| `examples/APG/ThreadManagement/` | 线程管理 |
| `examples/APG/ThreadPools/` | 线程池 |
| `examples/APG/Streams/` | Task、Message_Block、Stream |
| `examples/APG/Svc_Config/` | 服务配置 |

---

## 15. 小白常见困惑

### Q1：ACE 和 Boost.Asio 像吗？

有些目标类似，都是网络/异步/跨平台基础库。但 ACE 更早，设计里有很多 POSA 模式、服务配置、主动对象、STREAMS 风格结构。Boost.Asio 更现代，偏 C++ 异步模型。

### Q2：为什么 ACE 类名都很长？

ACE 很强调模式和职责命名。比如：

- `ACE_SOCK_Acceptor`：socket 的被动接入器
- `ACE_SOCK_Connector`：socket 的主动连接器
- `ACE_Event_Handler`：事件回调处理器
- `ACE_Reactor`：事件反应器

名字长，但读熟后反而比较直白。

### Q3：为什么很多类有 `.inl`？

`.inl` 放 inline 函数实现。ACE 为了性能和跨平台编译，把一些短函数放在 `.inl` 里。

### Q4：Windows 下为什么有 `WFMO_Reactor`？

Windows 的等待模型和 Unix 的 `select/poll/epoll` 不完全一样。`WFMO` 指 WaitForMultipleObjects。ACE 会根据平台选择不同实现。

### Q5：我的 demo 现在是不是“标准 ACE 写法”？

它是入门友好的 ACE 写法，不是最终高并发写法。它用了 ACE 的 socket、线程、锁，但还没用 Reactor/Task 队列。后续改造方向很清楚：

1. 长连接从每连接线程改为 Reactor
2. dbcache 内部用 ACE_Task 做异步写队列
3. 网络协议从行协议升级成 Message_Block 缓冲解析

---

## 16. 推荐练习

### 练习 1：追踪 `ACE_SOCK_Acceptor::open`

目标：理解一个监听 socket 如何建立。

阅读：

1. `ace/SOCK_Acceptor.h`
2. `ace/SOCK_Acceptor.cpp`
3. `ace/SOCK.cpp`
4. `ace/OS_NS_sys_socket.cpp`

画出：

```text
open -> socket -> bind -> listen
```

### 练习 2：追踪 `ACE_SOCK_Stream::send_n`

目标：理解为什么 `send_n` 能尽量发送完整数据。

阅读：

1. `ace/SOCK_Stream.h`
2. `ace/SOCK_Stream.cpp`
3. `ace/SOCK_IO.cpp`

关注：

- 什么时候返回 `-1`
- 什么时候返回部分发送
- timeout 怎么传递

### 练习 3：读 `examples/APG/Reactor/HAStatus.cpp`

目标：理解 Reactor 服务器基本结构。

你要找：

- 哪个类继承 `ACE_Event_Handler`
- `get_handle()` 返回什么
- `handle_input()` 做了什么
- `register_handler()` 在哪里调用
- `run_reactor_event_loop()` 在哪里调用

### 练习 4：写一个 Reactor 版 echo server

最小目标：

```text
client 连接
client 发送一行
server 原样回显
client 断开
```

用到：

- `ACE_SOCK_Acceptor`
- `ACE_SOCK_Stream`
- `ACE_Reactor`
- `ACE_Event_Handler`

### 练习 5：用 ACE_Task 做异步日志

目标：

```text
主线程 putq 日志消息
LogTask::svc 从队列取消息
写入文件
收到 MB_STOP 后退出
```

用到：

- `ACE_Task<ACE_MT_SYNCH>`
- `ACE_Message_Block`
- `putq`
- `getq`
- `activate`
- `wait`

---

## 17. 这份源码的学习结论

如果你是为了网游服务器学习 ACE，建议优先掌握这四块：

```mermaid
flowchart LR
    A["Socket\nAcceptor/Stream/Connector"] --> B["Reactor\n事件驱动长连接"]
    B --> C["Task\n异步队列和线程池"]
    C --> D["Message_Block\n协议缓冲和消息传递"]
```

对应到你的项目：

| 当前模块 | 现在 | 后续 ACE 学习目标 |
|---|---|---|
| game_server | 阻塞 socket + 线程 | Reactor 长连接 |
| inter_server | 短连接路由 | Reactor + 消息队列 |
| dbcache_server | 线程处理请求 | ACE_Task 异步落库 |
| game_client | 简单 ACE socket 客户端 | 支持非阻塞/事件驱动客户端 |

学 ACE 最好的方式不是先背 API，而是不断把你的 demo 改造得更 ACE：

1. 先能跑
2. 再能看日志
3. 再能读懂 socket 封装
4. 再改 Reactor
5. 再引入 Task 和 Message_Block

这样学习会很稳。

