#pragma once

#include <cstdarg>
#include <string>

namespace demo {

enum class LogPriority {
    debug,
    info,
    error
};

void start_async_log();
void stop_async_log();

void log_message(LogPriority priority, const char* service, const std::string& message);
void log_message_at(LogPriority priority,
                    const char* service,
                    const char* file,
                    int line,
                    const char* function,
                    const std::string& message);

void log_printf(LogPriority priority, const char* service, const char* fmt, ...);
void log_printf_at(LogPriority priority,
                   const char* service,
                   const char* file,
                   int line,
                   const char* function,
                   const char* fmt,
                   ...);

void log_vprintf(LogPriority priority, const char* service, const char* fmt, va_list ap);
void log_vprintf_at(LogPriority priority,
                    const char* service,
                    const char* file,
                    int line,
                    const char* function,
                    const char* fmt,
                    va_list ap);

}  // namespace demo

#if defined(DEBUG) || defined(_DEBUG)
#define LOG_DBG(fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::debug, "demo", __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)
#define LOG_SVC_DBG(service, fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::debug, (service), __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)
#else
#define LOG_DBG(fmt, ...) do {} while (0)
#define LOG_SVC_DBG(service, fmt, ...) do {} while (0)
#endif

#define LOG_ERR(fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::error, "demo", __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)

#define LOG_SVC_ERR(service, fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::error, (service), __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)

#define LOG_INF(fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::info, "demo", __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)

#define LOG_SVC_INF(service, fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::info, (service), __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)

#define LOG_ASIO(fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::info, "asio", __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)

#if defined(DEBUG) || defined(_DEBUG)
#define LOG_ASIO_DBG(fmt, ...) \
    do { demo::log_printf_at(demo::LogPriority::debug, "asio", __FILE__, __LINE__, __func__, (fmt), ##__VA_ARGS__); } while (0)
#else
#define LOG_ASIO_DBG(fmt, ...) do {} while (0)
#endif
