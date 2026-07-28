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
void log_printf(LogPriority priority, const char* service, const char* fmt, ...);
void log_vprintf(LogPriority priority, const char* service, const char* fmt, va_list ap);

}  // namespace demo

#if defined(DEBUG) || defined(_DEBUG)
#define LOG_DBG(fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::debug, "demo", (fmt), ##__VA_ARGS__); \
    } while (0)
#define LOG_SVC_DBG(service, fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::debug, (service), (fmt), ##__VA_ARGS__); \
    } while (0)
#else
#define LOG_DBG(fmt, ...) \
    do { \
    } while (0)
#define LOG_SVC_DBG(service, fmt, ...) \
    do { \
    } while (0)
#endif

#define LOG_ERR(fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::error, "demo", (fmt), ##__VA_ARGS__); \
    } while (0)

#define LOG_SVC_ERR(service, fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::error, (service), (fmt), ##__VA_ARGS__); \
    } while (0)

#define LOG_INF(fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::info, "demo", (fmt), ##__VA_ARGS__); \
    } while (0)

#define LOG_SVC_INF(service, fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::info, (service), (fmt), ##__VA_ARGS__); \
    } while (0)

#define LOG_ACE(fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::info, "ACE", (fmt), ##__VA_ARGS__); \
    } while (0)

#if defined(DEBUG) || defined(_DEBUG)
#define LOG_ACE_DBG(fmt, ...) \
    do { \
        demo::log_printf(demo::LogPriority::debug, "ACE", (fmt), ##__VA_ARGS__); \
    } while (0)
#else
#define LOG_ACE_DBG(fmt, ...) \
    do { \
    } while (0)
#endif
