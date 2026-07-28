cmake_minimum_required(VERSION 3.15)
project(boost_asio_mysql_redis_mmorpg_demo3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (MSVC)
    add_compile_options(/utf-8)
endif()

option(DEMO_ENABLE_IO_URING "Use Boost.Asio/standalone Asio io_uring backend on Linux" OFF)
option(DEMO_LOG_USE_KFIFO "Use a bounded kfifo-style ring queue for async logs" OFF)
set(DEMO_LOG_KFIFO_CAPACITY "8192" CACHE STRING "Async log kfifo queue capacity when DEMO_LOG_USE_KFIFO is ON")
set(DEMO_LOG_FLUSH_INTERVAL_MS "1000" CACHE STRING "Async log batch flush interval in milliseconds; 0 means wake on every log")

if (WIN32)
    set(MYSQL_ROOT "C:/Program Files/MySQL/MySQL Server 8.4" CACHE PATH "MySQL Server root")
else()
    set(MYSQL_ROOT "" CACHE PATH "Optional MySQL/MariaDB client root")
endif()
set(MYSQL_BUNDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/third_party/mysql" CACHE PATH "Project-local MySQL/MariaDB client bundle")
set(HIREDIS_BUNDLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/third_party/hiredis_install" CACHE PATH "Project-local hiredis install bundle")
set(HIREDIS_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/third_party/hiredis" CACHE PATH "Project-local hiredis source/build tree")

set(DEMO_BIN_DIR "${CMAKE_CURRENT_LIST_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEMO_BIN_DIR}")

set(DEMO_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}/src")

find_package(Threads REQUIRED)
find_package(Boost QUIET)
# io_uring 说明：
#   demo3 默认没有启用 Boost.Asio/standalone Asio 的 io_uring 后端，也没有链接 liburing。
#   Linux 下 Asio 默认会优先使用 epoll reactor；只有在显式定义
#   BOOST_ASIO_HAS_IO_URING（系统 Boost）或 ASIO_HAS_IO_URING（standalone Asio），
#   并且准备好 Linux 5.10+ 内核头与 liburing 链接时，才会进入 io_uring service。
#   因此只有 DEMO_ENABLE_IO_URING=ON 时，CMake 才查找 liburing 并把 uring 加入 target_link_libraries。
set(DEMO_URING_LIBRARY "")
set(DEMO_URING_INCLUDE_DIR "")
if (DEMO_ENABLE_IO_URING)
    if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "DEMO_ENABLE_IO_URING is only supported on Linux.")
    endif()

    find_path(DEMO_URING_INCLUDE_DIR NAMES liburing.h)
    find_library(DEMO_URING_LIBRARY NAMES uring liburing)
    if (NOT DEMO_URING_INCLUDE_DIR OR NOT DEMO_URING_LIBRARY)
        message(FATAL_ERROR
            "DEMO_ENABLE_IO_URING=ON requires liburing development files.\n"
            "Install liburing-dev/liburing-devel, or disable it with -DDEMO_ENABLE_IO_URING=OFF."
        )
    endif()

    message(STATUS "io_uring backend: ON")
    message(STATUS "liburing include dir: ${DEMO_URING_INCLUDE_DIR}")
    message(STATUS "liburing library: ${DEMO_URING_LIBRARY}")
else()
    message(STATUS "io_uring backend: OFF, Asio will use the default epoll reactor on Linux")
endif()

if (Boost_FOUND AND NOT DEMO_ENABLE_IO_URING)
    set(DEMO_ASIO_INCLUDE_DIRS ${Boost_INCLUDE_DIRS})
    message(STATUS "Using Boost.Asio from Boost: ${Boost_INCLUDE_DIRS}")
else()
    set(DEMO_STANDALONE_ASIO_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/asio-asio-1-30-2/asio/include")
    set(DEMO_BOOST_COMPAT_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party")
    if (NOT EXISTS "${DEMO_STANDALONE_ASIO_DIR}/asio.hpp")
        message(FATAL_ERROR "Bundled standalone Asio fallback is missing.")
    endif()
    set(DEMO_ASIO_INCLUDE_DIRS "${DEMO_BOOST_COMPAT_DIR}" "${DEMO_STANDALONE_ASIO_DIR}")
    if (DEMO_ENABLE_IO_URING)
        message(STATUS "io_uring enabled; using bundled standalone Asio compatibility headers for a known io_uring-capable backend")
    else()
        message(STATUS "Boost not found; using bundled standalone Asio compatibility headers")
    endif()
endif()

set(MYSQL_SEARCH_ROOTS)
if (MYSQL_BUNDLE_ROOT)
    list(APPEND MYSQL_SEARCH_ROOTS "${MYSQL_BUNDLE_ROOT}")
endif()
if (MYSQL_ROOT)
    list(APPEND MYSQL_SEARCH_ROOTS "${MYSQL_ROOT}")
endif()

find_path(MYSQL_INCLUDE_DIR
    NAMES mysql.h
    PATHS ${MYSQL_SEARCH_ROOTS}
    PATH_SUFFIXES include include/mysql include/mariadb
    NO_DEFAULT_PATH
)

find_library(MYSQL_CLIENT_LIBRARY
    NAMES libmysql mysqlclient libmariadb mariadb mariadbclient
    PATHS ${MYSQL_SEARCH_ROOTS}
    PATH_SUFFIXES lib lib64 lib/mariadb
    NO_DEFAULT_PATH
)

if (NOT WIN32 AND (NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIBRARY))
    find_program(MYSQL_CONFIG_EXECUTABLE NAMES mysql_config mariadb_config)
    if (MYSQL_CONFIG_EXECUTABLE)
        execute_process(
            COMMAND "${MYSQL_CONFIG_EXECUTABLE}" --include
            OUTPUT_VARIABLE MYSQL_CONFIG_INCLUDE
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        execute_process(
            COMMAND "${MYSQL_CONFIG_EXECUTABLE}" --libs
            OUTPUT_VARIABLE MYSQL_CONFIG_LIBS
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        separate_arguments(MYSQL_CONFIG_INCLUDE_LIST UNIX_COMMAND "${MYSQL_CONFIG_INCLUDE}")
        separate_arguments(MYSQL_CONFIG_LIBS_LIST UNIX_COMMAND "${MYSQL_CONFIG_LIBS}")
        foreach(flag ${MYSQL_CONFIG_INCLUDE_LIST})
            if (flag MATCHES "^-I(.+)")
                set(MYSQL_INCLUDE_DIR "${CMAKE_MATCH_1}")
            endif()
        endforeach()
        set(MYSQL_CLIENT_LIBRARY ${MYSQL_CONFIG_LIBS_LIST})
    endif()
endif()

if (NOT MYSQL_INCLUDE_DIR)
    find_path(MYSQL_INCLUDE_DIR
        NAMES mysql.h
        PATH_SUFFIXES mysql mariadb
    )
endif()
if (NOT MYSQL_CLIENT_LIBRARY)
    find_library(MYSQL_CLIENT_LIBRARY NAMES libmysql mysqlclient libmariadb mariadb mariadbclient)
endif()

if (NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIBRARY)
    message(FATAL_ERROR
        "MySQL/MariaDB client headers or library not found.\n"
        "Checked project bundle: ${MYSQL_BUNDLE_ROOT}\n"
        "Fix options:\n"
        "  1. Put client files under third_party/mysql with include/mysql.h and lib/*.lib|*.a|*.so.\n"
        "  2. Run scripts/install_mysql_client_third_party.ps1 --mysql-root \"C:/Path/To/MySQL Or MariaDB\" on Windows.\n"
        "  3. Install libmysqlclient-dev/default-libmysqlclient-dev/libmariadb-dev on Linux.\n"
        "  4. Or pass -DMYSQL_ROOT=/path/to/mysql-client."
    )
endif()

message(STATUS "MySQL include dir: ${MYSQL_INCLUDE_DIR}")
message(STATUS "MySQL client library: ${MYSQL_CLIENT_LIBRARY}")

set(HIREDIS_SEARCH_ROOTS)
if (HIREDIS_BUNDLE_ROOT)
    list(APPEND HIREDIS_SEARCH_ROOTS "${HIREDIS_BUNDLE_ROOT}")
endif()
if (HIREDIS_SOURCE_ROOT)
    list(APPEND HIREDIS_SEARCH_ROOTS "${HIREDIS_SOURCE_ROOT}")
endif()

find_path(HIREDIS_INCLUDE_DIR
    NAMES hiredis/hiredis.h hiredis.h
    PATHS ${HIREDIS_SEARCH_ROOTS}
    PATH_SUFFIXES include include/hiredis . hiredis
    NO_DEFAULT_PATH
)

find_library(HIREDIS_LIBRARY
    NAMES hiredis libhiredis
    PATHS ${HIREDIS_SEARCH_ROOTS}
    PATH_SUFFIXES lib lib64 build build/Release build/Debug
    NO_DEFAULT_PATH
)

if (NOT HIREDIS_INCLUDE_DIR)
    find_path(HIREDIS_INCLUDE_DIR NAMES hiredis/hiredis.h hiredis.h PATH_SUFFIXES hiredis)
endif()
if (NOT HIREDIS_LIBRARY)
    find_library(HIREDIS_LIBRARY NAMES hiredis libhiredis)
endif()

if (HIREDIS_INCLUDE_DIR AND HIREDIS_LIBRARY)
    set(DEMO_USE_HIREDIS TRUE)
    message(STATUS "Redis client: hiredis")
    message(STATUS "hiredis include dir: ${HIREDIS_INCLUDE_DIR}")
    message(STATUS "hiredis library: ${HIREDIS_LIBRARY}")
else()
    set(DEMO_USE_HIREDIS FALSE)
    message(WARNING
        "hiredis was not found; RedisCache will use the built-in RESP TCP fallback.\n"
        "To use hiredis, run scripts/install_hiredis_third_party.ps1 on Windows or scripts/install_hiredis_third_party.sh on Linux."
    )
endif()

add_library(demo_common
    src/common/async_log.cpp
    src/common/common.cpp
)

target_include_directories(demo_common PUBLIC
    "${DEMO_SRC_DIR}"
    "${DEMO_SRC_DIR}/common"
    ${DEMO_ASIO_INCLUDE_DIRS}
)

target_link_libraries(demo_common PUBLIC
    Threads::Threads
)

if (DEMO_ENABLE_IO_URING)
    target_include_directories(demo_common PUBLIC "${DEMO_URING_INCLUDE_DIR}")
    target_compile_definitions(demo_common PUBLIC
        BOOST_ASIO_HAS_IO_URING
        BOOST_ASIO_HAS_IO_URING_AS_DEFAULT
        ASIO_HAS_IO_URING
        ASIO_HAS_IO_URING_AS_DEFAULT
    )
    target_link_libraries(demo_common PUBLIC "${DEMO_URING_LIBRARY}")
endif()

if (DEMO_LOG_USE_KFIFO)
    target_compile_definitions(demo_common PUBLIC
        DEMO_LOG_USE_KFIFO=1
        DEMO_LOG_KFIFO_CAPACITY=${DEMO_LOG_KFIFO_CAPACITY}
        DEMO_LOG_FLUSH_INTERVAL_MS=${DEMO_LOG_FLUSH_INTERVAL_MS}
    )
    message(STATUS "Async log queue: kfifo-style ring, capacity=${DEMO_LOG_KFIFO_CAPACITY}, flush_interval_ms=${DEMO_LOG_FLUSH_INTERVAL_MS}")
else()
    target_compile_definitions(demo_common PUBLIC
        DEMO_LOG_FLUSH_INTERVAL_MS=${DEMO_LOG_FLUSH_INTERVAL_MS}
    )
    message(STATUS "Async log queue: std::queue, flush_interval_ms=${DEMO_LOG_FLUSH_INTERVAL_MS}")
endif()

if (WIN32)
    target_compile_definitions(demo_common PUBLIC
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        _WIN32_WINNT=0x0601
    )
    target_link_libraries(demo_common PUBLIC ws2_32)
endif()

add_executable(inter_server src/inter/inter_main.cpp)
target_include_directories(inter_server PRIVATE "${DEMO_SRC_DIR}")
target_link_libraries(inter_server PRIVATE demo_common)

add_executable(game_server src/game/game_main.cpp)
target_include_directories(game_server PRIVATE "${DEMO_SRC_DIR}")
target_link_libraries(game_server PRIVATE demo_common)

add_executable(game_client src/client/client_main.cpp)
target_include_directories(game_client PRIVATE "${DEMO_SRC_DIR}")
target_link_libraries(game_client PRIVATE demo_common)

add_executable(plain_json_client src/plain_client/plain_json_client.cpp)
if (WIN32)
    target_compile_definitions(plain_json_client PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
    target_link_libraries(plain_json_client PRIVATE ws2_32)
endif()

add_executable(dbcache_server
    src/dbcache/dbcache_main.cpp
    src/dbcache/redis_cache.cpp
    src/dbcache/mysql_store.cpp
)
target_include_directories(dbcache_server PRIVATE
    "${DEMO_SRC_DIR}/dbcache"
    "${MYSQL_INCLUDE_DIR}"
)
target_link_libraries(dbcache_server PRIVATE
    demo_common
    ${MYSQL_CLIENT_LIBRARY}
)
if (DEMO_USE_HIREDIS)
    target_compile_definitions(dbcache_server PRIVATE DEMO_USE_HIREDIS=1)
    target_include_directories(dbcache_server PRIVATE "${HIREDIS_INCLUDE_DIR}")
    target_link_libraries(dbcache_server PRIVATE ${HIREDIS_LIBRARY})
endif()

if (WIN32)
    find_file(MYSQL_RUNTIME_DLL
        NAMES libmysql.dll libmariadb.dll
        PATHS ${MYSQL_SEARCH_ROOTS}
        PATH_SUFFIXES bin lib
        NO_DEFAULT_PATH
    )
    find_file(MYSQL_SSL_DLL
        NAMES libssl-3-x64.dll libssl-3.dll libssl-1_1-x64.dll libssl-1_1.dll
        PATHS ${MYSQL_SEARCH_ROOTS}
        PATH_SUFFIXES bin lib
        NO_DEFAULT_PATH
    )
    find_file(MYSQL_CRYPTO_DLL
        NAMES libcrypto-3-x64.dll libcrypto-3.dll libcrypto-1_1-x64.dll libcrypto-1_1.dll
        PATHS ${MYSQL_SEARCH_ROOTS}
        PATH_SUFFIXES bin lib
        NO_DEFAULT_PATH
    )
    if (NOT MYSQL_RUNTIME_DLL)
        message(WARNING "MySQL/MariaDB runtime DLL was not found. dbcache_server.exe may need libmysql.dll or libmariadb.dll in PATH/bin.")
    endif()
    if (DEMO_USE_HIREDIS)
        find_file(HIREDIS_RUNTIME_DLL
            NAMES hiredis.dll libhiredis.dll
            PATHS ${HIREDIS_SEARCH_ROOTS}
            PATH_SUFFIXES bin lib build build/Release build/Debug
            NO_DEFAULT_PATH
        )
        if (NOT HIREDIS_RUNTIME_DLL)
            message(WARNING "hiredis runtime DLL was not found. dbcache_server.exe may need hiredis.dll in PATH/bin.")
        endif()
    endif()
    add_custom_command(TARGET dbcache_server POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E echo "Copying MySQL/MariaDB/hiredis runtime DLLs if present"
    )
    if (MYSQL_RUNTIME_DLL)
        add_custom_command(TARGET dbcache_server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MYSQL_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:dbcache_server>"
        )
    endif()
    if (MYSQL_SSL_DLL)
        add_custom_command(TARGET dbcache_server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MYSQL_SSL_DLL}"
                "$<TARGET_FILE_DIR:dbcache_server>"
        )
    endif()
    if (MYSQL_CRYPTO_DLL)
        add_custom_command(TARGET dbcache_server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MYSQL_CRYPTO_DLL}"
                "$<TARGET_FILE_DIR:dbcache_server>"
        )
    endif()
    if (DEMO_USE_HIREDIS AND HIREDIS_RUNTIME_DLL)
        add_custom_command(TARGET dbcache_server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${HIREDIS_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:dbcache_server>"
        )
    endif()
endif()
