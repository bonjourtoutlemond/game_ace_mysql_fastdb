#pragma once

// 兼容入口：项目源码统一 include <boost/asio.hpp> 并使用 boost::asio 命名空间。
// 如果机器没有安装完整 Boost，CMake 会把 third_party 放进 include path，
// 于是会命中这个文件。这里启用 standalone Asio，再把 ::asio 映射到 boost::asio，
// 让业务代码保持 Boost.Asio 风格，不需要散落条件编译。
#ifndef ASIO_STANDALONE
#define ASIO_STANDALONE 1
#endif

// 注意：这个兼容头只是把 standalone Asio 映射成 boost::asio 命名空间，
// 并不会自动开启 io_uring。standalone Asio 的 io_uring 后端需要显式定义
// ASIO_HAS_IO_URING，并在 Linux 上准备对应内核头/系统调用支持；如果还使用
// liburing 辅助库，也要在 CMake 中显式链接。demo3 当前没有定义该宏，所以
// Linux 下仍走 Asio 默认的 epoll reactor 路径。
#include <system_error>
#include <asio.hpp>

namespace boost {
// standalone Asio 的真实命名空间是 ::asio；这里给它起别名为 boost::asio。
namespace asio = ::asio;
namespace system {
// demo 只用到 error_code 类型；standalone Asio 使用 std::error_code，
// 因此这里补一个 boost::system::error_code 兼容别名。
using error_code = std::error_code;
}  // namespace system
}  // namespace boost
