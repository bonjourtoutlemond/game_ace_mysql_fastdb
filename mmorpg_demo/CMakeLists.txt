cmake_minimum_required(VERSION 3.15)
project(ace_mysql_fastdb_mmorpg_demo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ACE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../ACE_wrappers" CACHE PATH "ACE root")
set(FASTDB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../third_party/fastdb" CACHE PATH "FastDB root")
set(MYSQL_ROOT "C:/Program Files/MySQL/MySQL Server 8.4" CACHE PATH "MySQL Server root")

set(DEMO_BIN_DIR "${CMAKE_CURRENT_LIST_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${DEMO_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${DEMO_BIN_DIR}")

add_library(demo_common
    src/common.cpp
)

target_include_directories(demo_common PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/src"
    "${ACE_ROOT}"
)

target_compile_definitions(demo_common PUBLIC
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    ACE_HAS_DLL=1
    ACE_AS_STATIC_LIBS=0
)

target_link_directories(demo_common PUBLIC
    "${ACE_ROOT}/lib"
)

target_link_libraries(demo_common PUBLIC
    ACE
    ws2_32
    advapi32
)

add_executable(inter_server
    src/inter_main.cpp
)
target_link_libraries(inter_server PRIVATE demo_common)

add_executable(game_server
    src/game_main.cpp
)
target_link_libraries(game_server PRIVATE demo_common)

add_executable(game_client
    src/client_main.cpp
)
target_link_libraries(game_client PRIVATE demo_common)

add_executable(dbcache_server
    src/dbcache_main.cpp
    src/fastdb_cache.cpp
    src/mysql_store.cpp
)
target_include_directories(dbcache_server PRIVATE
    "${FASTDB_ROOT}/inc"
    "${MYSQL_ROOT}/include"
)
target_link_directories(dbcache_server PRIVATE
    "${FASTDB_ROOT}"
    "${MYSQL_ROOT}/lib"
)
target_link_libraries(dbcache_server PRIVATE
    demo_common
    fastdb
    libmysql
)

foreach(target inter_server game_server game_client dbcache_server)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ACE_ROOT}/lib/ACE.dll"
            "$<TARGET_FILE_DIR:${target}>/ACE.dll"
    )
endforeach()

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
