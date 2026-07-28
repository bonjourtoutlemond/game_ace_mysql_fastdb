# Boost.Asio + MySQL + Redis MMORPG Demo 3

This demo is the Boost.Asio version of `mmorpg_demo2`. It keeps the same rough
MMORPG topology and text/JSON protocols, but removes the old networking library
entirely:

- `dbcache_server`: MySQL persistence plus Redis hot-cache/write-back layer.
- `inter_server`: game-process registration, player routing, and friend lookup.
- `game_server`: player connections, JSON/text command handling, and inter-game delivery.
- `game_client`: small console client for manual text-protocol testing.
- `plain_json_client`: raw socket JSON client that can be used by scripts or external tools.

## Build on Windows

```bat
cd /d E:\ace\mmorpg_demo3
build.bat --clean
```

If MySQL is installed somewhere else:

```bat
build.bat --mysql-root "C:\Path\To\MySQL Server"
```

If CMake reports that `find_path(MYSQL_INCLUDE_DIR mysql.h)` cannot find
`mysql.h`, copy the MySQL/MariaDB client files into the project-local bundle:

```powershell
cd /d E:\ace\mmorpg_demo3
powershell -ExecutionPolicy Bypass -File scripts\install_mysql_client_third_party.ps1 `
  -MysqlRoot "C:\Program Files\MySQL\MySQL Server 8.4" `
  -Force
build.bat --clean
```

The expected bundle layout is:

```text
third_party/mysql/include/mysql.h
third_party/mysql/lib/libmysql.lib
third_party/mysql/bin/libmysql.dll
```

MariaDB Connector/C is also supported:

```text
third_party/mysql/include/mariadb/mysql.h
third_party/mysql/lib/libmariadb.lib
third_party/mysql/bin/libmariadb.dll
```

The binaries are written to:

```text
E:\ace\mmorpg_demo3\bin
```

## Build on Linux

Install Boost headers plus a MySQL/MariaDB client development package, then run:

```bash
cd /path/to/project/mmorpg_demo3
./build_linux.sh --clean
```

If the MySQL/MariaDB client is in a custom directory:

```bash
MYSQL_ROOT=/opt/mysql ./build_linux.sh --clean
```

You can also copy the system client package into `third_party/mysql` and build
without passing `MYSQL_ROOT`:

```bash
cd /path/to/project/mmorpg_demo3
./scripts/install_mysql_client_third_party.sh --mysql-root /usr --force
./build_linux.sh --clean
```

## Redis Client Library

`RedisCache` can use the hiredis Redis client library. If hiredis is found, the
manual RESP-over-TCP fallback is not used.

Windows:

```powershell
cd /d E:\ace\mmorpg_demo3
powershell -ExecutionPolicy Bypass -File scripts\install_hiredis_third_party.ps1 -Force
build.bat --clean
```

Linux:

```bash
cd /path/to/project/mmorpg_demo3
./scripts/install_hiredis_third_party.sh --force
./build_linux.sh --clean
```

Expected project-local layout:

```text
third_party/hiredis/
third_party/hiredis_install/include/hiredis/hiredis.h
third_party/hiredis_install/lib/libhiredis.*
```

CMake checks `third_party/hiredis_install` and `third_party/hiredis` before
falling back to system hiredis paths. If hiredis is still not found, the build
continues with the built-in RESP fallback and prints a warning.

## Run

Windows:

```powershell
E:\ace\mmorpg_demo3\scripts\start_demo.ps1
E:\ace\mmorpg_demo3\scripts\scripted_test.ps1
E:\ace\mmorpg_demo3\scripts\stop_demo.ps1
```

Linux:

```bash
./scripts/start_demo_linux.sh
./scripts/scripted_test_linux.sh
./scripts/stop_demo_linux.sh
```

Default ports:

- `game1` player port: `5001`
- `game2` player port: `5002`
- `game1` inter delivery port: `6001`
- `game2` inter delivery port: `6002`
- `inter_server`: `7000`
- `dbcache_server`: `9000`
- MySQL: `3308`
- Redis: `6379`

## Data

By default the scripts use:

- MySQL database: `asio_game_demo3`
- Redis key prefix: `asio:mmorpg3:`
- MySQL environment prefix: `ASIO_DEMO_MYSQL_`

The server creates the schema and demo players automatically.

## Clients

Text client:

```bat
E:\ace\mmorpg_demo3\bin\game_client.exe --port 5001 --login alice
```

JSON client:

```bat
E:\ace\mmorpg_demo3\bin\plain_json_client.exe --port 5001 --login alice --list
```

## Implementation Notes

`demo_common` owns a small Boost.Asio socket wrapper and a standard-library
asynchronous logger. Short internal RPCs use `demo::request_line(...)`, which
opens a TCP connection, writes one newline-delimited request, optionally reads
one newline-delimited response, and closes the socket.

`demo_common` also provides a small Reactor wrapper around `boost::asio::io_context`.
The server-side accept/read/write path now uses asynchronous `async_accept`,
`async_read_until`, and `async_write` callbacks instead of blocking accept loops
and per-connection reader threads.

`dbcache_server` and `inter_server` run one Reactor each for their short internal
RPC sockets. `game_server` runs two Reactors: one for external player
connections and one for internal inter-game delivery. Keeping those two event
loops separate avoids a self-deadlock where a player command waits for
`inter_server` while `inter_server` is trying to deliver a message back into the
same `game_server`.
