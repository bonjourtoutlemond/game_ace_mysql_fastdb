cmake_minimum_required(VERSION 3.15)
project(ace_mysql_redis_mmorpg_demo2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (MSVC)
    add_compile_options(/utf-8)
endif()

set(ACE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../ACE_wrappers" CACHE PATH "ACE root")
if (WIN32)
    set(MYSQL_ROOT "C:/Program Files/MySQL/MySQL Server 8.4" CACHE PATH "MySQL Server root")
else()
    set(MYSQL_ROOT "" CACHE PATH "Optional MySQL/MariaDB client root")
endif()

set(DEMO_BIN_DIR "${CMAKE_CURRENT_LIST_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEMO_BIN_DIR}")

set(DEMO_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}/src")

find_package(Threads REQUIRED)

find_library(ACE_LIBRARY
    NAMES ACE
    PATHS "${ACE_ROOT}/lib" /usr/local/lib /usr/lib /usr/lib64
)
if (NOT ACE_LIBRARY)
    message(FATAL_ERROR "ACE library not found. Build ACE first or pass -DACE_ROOT=/path/to/ACE_wrappers.")
endif()

if (WIN32)
    set(MYSQL_INCLUDE_DIR "${MYSQL_ROOT}/include")
    find_library(MYSQL_CLIENT_LIBRARY
        NAMES libmysql mysqlclient
        PATHS "${MYSQL_ROOT}/lib"
        NO_DEFAULT_PATH
    )
else()
    if (MYSQL_ROOT)
        find_path(MYSQL_INCLUDE_DIR mysql.h
            PATHS "${MYSQL_ROOT}/include" "${MYSQL_ROOT}/include/mysql" "${MYSQL_ROOT}/include/mariadb"
            NO_DEFAULT_PATH
        )
        find_library(MYSQL_CLIENT_LIBRARY
            NAMES mysqlclient mariadb
            PATHS "${MYSQL_ROOT}/lib" "${MYSQL_ROOT}/lib64"
            NO_DEFAULT_PATH
        )
    endif()

    if (NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIBRARY)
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
        find_path(MYSQL_INCLUDE_DIR mysql.h
            PATHS /usr/include/mysql /usr/include/mariadb /usr/local/include/mysql /usr/local/include/mariadb
        )
    endif()
    if (NOT MYSQL_CLIENT_LIBRARY)
        find_library(MYSQL_CLIENT_LIBRARY NAMES mysqlclient mariadb)
    endif()
endif()

if (NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIBRARY)
    message(FATAL_ERROR "MySQL/MariaDB client headers or library not found. Install libmysqlclient-dev/default-libmysqlclient-dev/libmariadb-dev, or pass -DMYSQL_ROOT=/path.")
endif()

add_library(demo_common
    src/common/async_log.cpp
    src/common/common.cpp
)

target_include_directories(demo_common PUBLIC
    "${DEMO_SRC_DIR}"
    "${DEMO_SRC_DIR}/common"
    "${ACE_ROOT}"
)

target_link_directories(demo_common PUBLIC
    "${ACE_ROOT}/lib"
)

target_link_libraries(demo_common PUBLIC
    "${ACE_LIBRARY}"
    Threads::Threads
)

if (WIN32)
    target_compile_definitions(demo_common PUBLIC
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        ACE_HAS_DLL=1
        ACE_AS_STATIC_LIBS=0
    )
    target_link_libraries(demo_common PUBLIC
        ws2_32
        advapi32
    )
elseif (UNIX)
    target_link_libraries(demo_common PUBLIC dl rt)
endif()

add_executable(inter_server
    src/inter/inter_main.cpp
)
target_include_directories(inter_server PRIVATE "${DEMO_SRC_DIR}")
target_link_libraries(inter_server PRIVATE demo_common)

add_executable(game_server
    src/game/game_main.cpp
)
target_include_directories(game_server PRIVATE "${DEMO_SRC_DIR}")
target_link_libraries(game_server PRIVATE demo_common)

set(DEMO_DLL_TARGETS inter_server game_server dbcache_server)

if (WIN32)
    add_executable(game_client
        src/client/client_main.cpp
    )
    target_include_directories(game_client PRIVATE "${DEMO_SRC_DIR}")
    target_link_libraries(game_client PRIVATE demo_common user32 gdi32 comctl32)
    list(APPEND DEMO_DLL_TARGETS game_client)
    if (MSVC)
        target_link_options(game_client PRIVATE "/SUBSYSTEM:WINDOWS")
    endif()
endif()

add_executable(plain_json_client
    src/plain_client/plain_json_client.cpp
)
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

if (WIN32)
    foreach(target ${DEMO_DLL_TARGETS})
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ACE_ROOT}/lib/ACE.dll"
                "$<TARGET_FILE_DIR:${target}>/ACE.dll"
        )
    endforeach()
endif()

if (WIN32)
    add_custom_command(TARGET dbcache_server POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${MYSQL_ROOT}/lib/libmysql.dll"
            "$<TARGET_FILE_DIR:dbcache_server>/libmysql.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${MYSQL_ROOT}/bin/libssl-3-x64.dll"
            "$<TARGET_FILE_DIR:dbcache_server>/libssl-3-x64.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${MYSQL_ROOT}/bin/libcrypto-3-x64.dll"
            "$<TARGET_FILE_DIR:dbcache_server>/libcrypto-3-x64.dll"
    )
endif()
