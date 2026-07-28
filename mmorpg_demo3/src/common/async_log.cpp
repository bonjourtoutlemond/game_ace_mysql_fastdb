#include "async_log.h"

#include "common.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <queue>
#include <sstream>
#include <thread>
#include <utility>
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

const char* short_file_name(const char* file) {
    if (file == nullptr || *file == '\0') {
        return nullptr;
    }

    const char* last = file;
    for (const char* p = file; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            last = p + 1;
        }
    }
    return last;
}

std::string make_line(demo::LogPriority priority,
                      const char* service,
                      const char* file,
                      int line,
                      const char* function,
                      const std::string& message) {
    std::ostringstream os;
    os << "[" << demo::now_text() << "][" << priority_text(priority) << "]["
       << (service != nullptr && *service != '\0' ? service : "demo") << "]";

    const char* display_file = short_file_name(file);
    if (display_file != nullptr && line > 0) {
        os << "[" << display_file << ":" << line;
        if (function != nullptr && *function != '\0') {
            os << " " << function << "()";
        }
        os << "]";
    }

    os << " " << message << "\n";
    return os.str();
}

#if defined(DEMO_LOG_USE_KFIFO)
#ifndef DEMO_LOG_KFIFO_CAPACITY
#define DEMO_LOG_KFIFO_CAPACITY 8192
#endif

class LogQueue {
public:
    LogQueue()
        : ring_(DEMO_LOG_KFIFO_CAPACITY > 0 ? DEMO_LOG_KFIFO_CAPACITY : 8192) {}

    bool push(std::string line) {
        if (count_ == ring_.size()) {
            // kfifo 风格队列是固定容量 ring buffer。队列满时不扩容，也不阻塞业务线程；
            // 返回 false 后外层会同步写 stdout 兜底。这样可以避免日志洪峰把内存撑大，
            // 代价是极端情况下日志输出顺序可能和异步队列中的旧日志交错。
            return false;
        }

        ring_[tail_] = std::move(line);
        tail_ = (tail_ + 1) % ring_.size();
        ++count_;
        return true;
    }

    bool pop(std::string& line) {
        if (count_ == 0) {
            return false;
        }

        line = std::move(ring_[head_]);
        ring_[head_].clear();
        head_ = (head_ + 1) % ring_.size();
        --count_;
        return true;
    }

    bool empty() const {
        return count_ == 0;
    }

private:
    // 这是用户态的 kfifo 风格实现：固定数组 + head/tail/count。
    // 它借鉴 Linux kfifo 的循环队列思想，但没有直接使用内核 kfifo；
    // 日志线程场景只需要进程内生产者/消费者队列，用 mutex 保护即可。
    std::vector<std::string> ring_;
    size_t head_ = 0;
    size_t tail_ = 0;
    size_t count_ = 0;
};
#else
class LogQueue {
public:
    bool push(std::string line) {
        queue_.push(std::move(line));
        return true;
    }

    bool pop(std::string& line) {
        if (queue_.empty()) {
            return false;
        }
        line = std::move(queue_.front());
        queue_.pop();
        return true;
    }

    bool empty() const {
        return queue_.empty();
    }

private:
    std::queue<std::string> queue_;
};
#endif

#ifndef DEMO_LOG_FLUSH_INTERVAL_MS
#define DEMO_LOG_FLUSH_INTERVAL_MS 1000
#endif

class AsyncLogger {
public:
    void start() {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true)) {
            return;
        }
        worker_ = std::thread([this]() { run(); });
    }

    void stop() {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) {
            return;
        }
        cv_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    bool enqueue(std::string line) {
        if (!running_.load()) {
            start();
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!queue_.push(std::move(line))) {
                return false;
            }
        }
        if (DEMO_LOG_FLUSH_INTERVAL_MS <= 0) {
            cv_.notify_one();
        }
        return true;
    }

    ~AsyncLogger() {
        stop();
    }

private:
    void run() {
        for (;;) {
            std::unique_lock<std::mutex> lock(mutex_);
            wait_for_flush_time(lock);

            if (!running_.load() && queue_.empty()) {
                break;
            }

            std::string batch;
            std::string line;
            while (queue_.pop(line)) {
                batch += line;
                line.clear();
            }

            lock.unlock();
            if (!batch.empty()) {
                // 批量输出：把这一轮攒到的日志合并成一次 stdout 写入，并且只 fflush 一次。
                // 好处是减少系统调用、stdio 内部锁竞争和控制台刷新次数；代价是日志会最多延迟
                // DEMO_LOG_FLUSH_INTERVAL_MS 毫秒。stop() 会唤醒线程并刷掉剩余日志。
                std::fprintf(stdout, "%s", batch.c_str());
                std::fflush(stdout);
            }
        }
    }

    void wait_for_flush_time(std::unique_lock<std::mutex>& lock) 
    {
        if (DEMO_LOG_FLUSH_INTERVAL_MS <= 0) 
        {
            // 低延迟模式：每次有日志入队就唤醒日志线程，行为接近原来的“来一条刷一条”，
            // 但同一次唤醒里仍会把已经排队的多条日志合并输出。
            cv_.wait(lock, [this]() { return !running_.load() || !queue_.empty(); });
            return;
        }

        if (!queue_.empty()) {
            return;
        }

        // 批量模式：没有日志时等待一个刷出周期。enqueue() 不主动唤醒，日志会自然攒到
        // 下一次周期再统一输出；stop() 会 notify_all 立即打断等待，保证退出前刷干净。
        cv_.wait_for(
            lock,
            std::chrono::milliseconds(DEMO_LOG_FLUSH_INTERVAL_MS),
            [this]() { return !running_.load(); });
    }

    std::atomic<bool> running_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    LogQueue queue_;
    std::thread worker_;
};

AsyncLogger& logger() {
    static AsyncLogger instance;
    return instance;
}

}  // namespace

namespace demo {

void start_async_log() {
    logger().start();
}

void stop_async_log() {
    logger().stop();
}

void log_message(LogPriority priority, const char* service, const std::string& message) {
    log_message_at(priority, service, nullptr, 0, nullptr, message);
}

void log_message_at(LogPriority priority,
                    const char* service,
                    const char* file,
                    int line,
                    const char* function,
                    const std::string& message) {
    const std::string formatted = make_line(priority, service, file, line, function, message);
    if (!logger().enqueue(formatted)) {
        std::fprintf(stdout, "%s", formatted.c_str());
        std::fflush(stdout);
    }
}

void log_printf(LogPriority priority, const char* service, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(priority, service, fmt, ap);
    va_end(ap);
}

void log_printf_at(LogPriority priority,
                   const char* service,
                   const char* file,
                   int line,
                   const char* function,
                   const char* fmt,
                   ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf_at(priority, service, file, line, function, fmt, ap);
    va_end(ap);
}

void log_vprintf(LogPriority priority, const char* service, const char* fmt, va_list ap) {
    log_vprintf_at(priority, service, nullptr, 0, nullptr, fmt, ap);
}

void log_vprintf_at(LogPriority priority,
                    const char* service,
                    const char* file,
                    int line,
                    const char* function,
                    const char* fmt,
                    va_list ap) {
    log_message_at(priority, service, file, line, function, format_message(fmt, ap));
}

}  // namespace demo
