#include "async_log.h"

#include "common.h"

// ACE_Message_Block 是 ACE 消息队列体系里的基础消息节点：
// 这里每条日志会被拷贝进一个 Message_Block，再通过 ACE_Task::putq
// 投递到日志线程的队列中。业务线程不直接写 stdout。
#include <ace/Message_Block.h>
// ACE_OS_NS_stdio.h 提供 ACE_OS::fprintf / ACE_OS::fflush 这类跨平台包装，
// 在 Windows/Linux 下屏蔽 CRT/POSIX 细节。
#include <ace/OS_NS_stdio.h>
// ACE_Task 内置一个线程入口 svc() 和一个消息队列，适合实现“生产者入队、
// 后台线程消费”的异步日志模型。
#include <ace/Task.h>


/*
DEFAULT_HWM = 16 * 1024 只有可怜的16KB
注意：是按 cur_bytes_（所有消息的 length() 之和）算的，不是消息条数。 所以一条 1MB 的日志一进去就远超 16KB，而几千条小日志也能塞下。
满 16KB 后， 因为 timeout == NULL，not_full_cond_.wait(NULL) 会无限阻塞  所有调 log_message 的业务线程会被"卡"在 putq 上等待
有上限卡业务这个设计不好
*/


#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <vector>

namespace {

const char* priority_text(demo::LogPriority priority) {
    switch (priority) {
        case demo::LogPriority::debug:
            return "DEBUG";
        case demo::LogPriority::info:
            return "INFO";
        case demo::LogPriority::error:
            return "ERROR";
    }
    return "INFO";
}

std::string format_message(const char* fmt, va_list ap) {
    if (fmt == nullptr) {
        return {};
    }

    va_list measure;
    va_copy(measure, ap);
    const int needed = std::vsnprintf(nullptr, 0, fmt, measure);
    va_end(measure);

    if (needed <= 0) {
        return fmt;
    }

    std::vector<char> buffer(static_cast<size_t>(needed) + 1);
    va_list write;
    va_copy(write, ap);
    std::vsnprintf(buffer.data(), buffer.size(), fmt, write);
    va_end(write);
    return std::string(buffer.data(), static_cast<size_t>(needed));
}

std::string make_line(demo::LogPriority priority, const char* service, const std::string& message) {
    std::ostringstream os;
    os << "[" << demo::now_text() << "][" << priority_text(priority) << "]["
       << (service != nullptr && *service != '\0' ? service : "demo") << "] "
       << message << "\n";
    return os.str();
}

void direct_logger_note(const char* message) {
    ACE_OS::fprintf(stdout, "[%s][INFO][ACE] %s\n", demo::now_text().c_str(), message);
    ACE_OS::fflush(stdout);
}

class AsyncLogTask : public ACE_Task<ACE_MT_SYNCH> {
public:
    int open() {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true)) {
            return 0;
        }
        // activate 会创建 ACE 管理的工作线程，并在线程里调用本类 svc()。
        // THR_NEW_LWP 表示创建新的轻量级执行单元，THR_JOINABLE 允许 close_task
        // 里通过 wait() 等待日志线程干净退出。
        if (activate(THR_NEW_LWP | THR_JOINABLE, 1) != 0) {
            running_.store(false);
            return -1;
        }
        direct_logger_note("ACE_Task::activate 已启动异步日志线程；业务线程只负责 putq 入队，不直接写 stdout");
        return 0;
    }

    int close_task() {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) {
            return 0;
        }
        // 用 MB_HANGUP 作为“毒丸消息”：它和普通日志走同一个队列，
        // 可以保证关闭请求排在已经入队的日志之后被日志线程看到。
        auto* block = new ACE_Message_Block(0, ACE_Message_Block::MB_HANGUP);
        direct_logger_note("准备关闭异步日志：投递 ACE_Message_Block::MB_HANGUP，通知 svc() 退出并等待线程结束");
        putq(block);
        // wait 是 ACE_Task 提供的线程回收接口，会等待 activate 创建的线程结束。
        wait();
        return 0;
    }

    int enqueue(const std::string& line) {
        if (!running_.load() && open() != 0) {
            return -1;
        }

        // ACE_Message_Block：ACE 消息队列体系的基础节点，自带读写指针和引用计数。
        // 这里为一条日志分配一个 block，尺寸按日志文本长度 + 1（留 '\0'）。
        // ACE_Message_Block 内部维护读写指针。wr_ptr() 返回可写位置；
        // 拷贝日志文本后调用 wr_ptr(len) 推进写指针，svc() 里 length()
        // 才能得到这条日志的真实字节数。
        auto* block = new ACE_Message_Block(line.size() + 1);
        std::memcpy(block->wr_ptr(), line.c_str(), line.size());
        block->wr_ptr(line.size());
        // putq 是 ACE_Task 消息队列的生产者入口；多个业务线程同时调用时，
        // ACE_MT_SYNCH 会让队列内部用 ACE 同步原语保护并发入队（见上一轮讨论的 HWM 背压）。
        return putq(block);
    }

    int svc() override {
        direct_logger_note("异步日志线程进入 ACE_Task::svc；开始通过 getq 等待日志消息");
        ACE_Message_Block* block = nullptr;
        // getq 是消费者入口：队列为空时阻塞等待，队列有消息时取出一条。
        // 这让日志线程无需主动轮询，也不会空转占用 CPU。
        while (getq(block) != -1) {
            // ACE_Message_Block 使用引用计数释放模型，release() 会归还块及其缓冲。
            // 这里用 unique_ptr 包一层，保证异常或提前 continue 时也会释放。
            std::unique_ptr<ACE_Message_Block, void (*)(ACE_Message_Block*)> guard(
                block, [](ACE_Message_Block* mb) { mb->release(); });

            if (block->msg_type() == ACE_Message_Block::MB_HANGUP) {
                direct_logger_note("异步日志线程收到 MB_HANGUP；队列消费结束");
                break;
            }

            const size_t len = block->length();
            if (len > 0) {
                // stdio/ACE_OS::fflush 在常见运行库中会锁住 FILE*；这里仍由单个日志线程统一写，避免业务线程争用 stdout。
                // ACE_OS::fprintf/fflush 是 ACE 的跨平台封装，最终落到系统/CRT 的
                // stdout 写入。因为只有日志线程执行这里，业务线程不会在 stdout 上竞争。
                ACE_OS::fprintf(stdout, "%.*s", static_cast<int>(len), block->rd_ptr());
                ACE_OS::fflush(stdout);
            }
        }
        return 0;
    }

    ~AsyncLogTask() override {
        close_task();
    }

private:
    std::atomic<bool> running_{false};
};

AsyncLogTask& logger() {
    static AsyncLogTask task;
    return task;
}

}  // namespace

namespace demo {

void start_async_log() {
    logger().open();
}

void stop_async_log() {
    logger().close_task();
}

void log_message(LogPriority priority, const char* service, const std::string& message) {
    const std::string line = make_line(priority, service, message);
    if (logger().enqueue(line) != 0) {
        std::fprintf(stdout, "%s", line.c_str());
        std::fflush(stdout);
    }
}

void log_printf(LogPriority priority, const char* service, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(priority, service, fmt, ap);
    va_end(ap);
}

void log_vprintf(LogPriority priority, const char* service, const char* fmt, va_list ap) {
    log_message(priority, service, format_message(fmt, ap));
}

}  // namespace demo
