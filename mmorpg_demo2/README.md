# ACE + MySQL + Redis MMORPG Reactor Demo 2

This is a small learning demo with three server process types and one simple
client:

- `game_server`: accepts game clients with `ACE_Reactor` instead of one worker
  thread per player.
- `inter_server`: stores online routing state and global friend relations.
- `dbcache_server`: caches player rows in Redis and flushes dirty records to MySQL.
- `game_client`: Win32 GUI client with login, player discovery, friends, and chat.
- `plain_json_client`: plain socket console client. It does not use ACE and
  talks to `game_server` with JSON lines.

Social messages intentionally route through `inter_server`, even when two
players are on the same `game_server`:

```text
client1 -> game1 -> inter -> game2 -> client2
client1 -> game1 -> inter -> game1 -> client2
```

That keeps chat/team/guild ownership, audit, fan-out, and later cross-server
behavior in one place. A production server can add a local fast path after
`inter` has made the routing decision.

## Build on Windows

Recommended:

```powershell
cd /d E:\ace\mmorpg_demo2
.\build.bat --clean
```

`build.bat` loads the local MSVC environment automatically when needed, then
chooses Ninja if available, otherwise NMake/Visual Studio based on the machine.

Manual CMake build from a Visual Studio Developer PowerShell:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Outputs are written to:

```text
E:\ace\mmorpg_demo2\bin
```

## Build on Linux

Install the usual build and client-library dependencies first. For example on
Ubuntu/Debian:

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build default-libmysqlclient-dev redis-server mysql-server
```

MariaDB client development packages also work:

```bash
sudo apt install libmariadb-dev
```

Build ACE first if `../ACE_wrappers/lib/libACE.so` is not already present:

```bash
cd /path/to/ace/mmorpg_demo2
chmod +x build_linux.sh scripts/*_linux.sh
./build_linux.sh --build-ace --clean
```

If ACE and MySQL/MariaDB client libraries are already installed in custom
locations:

```bash
ACE_ROOT=/opt/ACE_wrappers MYSQL_ROOT=/opt/mysql ./build_linux.sh --clean
```

Linux outputs are written to:

```text
/path/to/ace/mmorpg_demo2/bin
```

## Run on Windows

Start a local Redis first, or pass `-RedisHost` / `-RedisPort` to
`scripts\start_demo.ps1`.

```powershell
Set-ExecutionPolicy -Scope Process Bypass
E:\ace\mmorpg_demo2\scripts\start_demo.ps1
E:\ace\mmorpg_demo2\scripts\scripted_test.ps1
E:\ace\mmorpg_demo2\scripts\stop_demo.ps1
```

Double-click friendly wrappers:

```bat
E:\ace\mmorpg_demo2\scripts\start_demo.bat
E:\ace\mmorpg_demo2\scripts\stop_demo.bat
```

By default, `start_demo` opens one visible terminal window per server process
and writes the same output to persistent logs:

```text
E:\ace\mmorpg_demo2\data\logs\dbcache.log
E:\ace\mmorpg_demo2\data\logs\inter.log
E:\ace\mmorpg_demo2\data\logs\game1.log
E:\ace\mmorpg_demo2\data\logs\game2.log
E:\ace\mmorpg_demo2\data\logs\mysql.log
```

Each GUI client also writes a per-process log:

```text
E:\ace\mmorpg_demo2\data\logs\client_<pid>.log
```

The client log records startup arguments, the game/dbcache target addresses,
connect errors, socket error codes, sent commands, received server lines, and
player discovery requests.

For hidden-window behavior:

```powershell
E:\ace\mmorpg_demo2\scripts\start_demo.ps1 -Hidden
```

## Run on Linux

Start MySQL/MariaDB and Redis first. The demo expects TCP access to both.

```bash
sudo systemctl start mysql redis-server
```

If your distro uses MariaDB service names:

```bash
sudo systemctl start mariadb redis
```

Create or allow the MySQL user you want the demo to use, then start the demo.
The server creates the `ace_game_demo2` schema and tables automatically.

```bash
cd /path/to/ace/mmorpg_demo2
export MYSQL_HOST=127.0.0.1
export MYSQL_PORT=3306
export MYSQL_USER=root
export MYSQL_PASSWORD=''
export MYSQL_DATABASE=ace_game_demo2
export REDIS_HOST=127.0.0.1
export REDIS_PORT=6379
./scripts/start_demo_linux.sh
```

Stop it with:

```bash
./scripts/stop_demo_linux.sh
```

Run a plain JSON smoke test:

```bash
./scripts/scripted_test_linux.sh
```

If ACE or MySQL client libraries are in non-standard locations, keep
`ACE_ROOT`, `MYSQL_ROOT`, or `LD_LIBRARY_PATH` exported when starting the demo.

Interactive clients:

```powershell
E:\ace\mmorpg_demo2\bin\game_client.exe --port 5001 --login alice
E:\ace\mmorpg_demo2\bin\game_client.exe --port 5002 --login bob
```

Plain JSON client without ACE:

```powershell
E:\ace\mmorpg_demo2\bin\plain_json_client.exe --port 5001 --login alice --list
```

On Linux:

```bash
./bin/plain_json_client --port 5001 --login alice --list
```

JSON protocol and Unity example:

```text
E:\ace\mmorpg_demo2\docs\json_protocol.md
E:\ace\mmorpg_demo2\docs\unity\UnityJsonTcpClientExample.cs
```

Open multiple client windows:

```powershell
E:\ace\mmorpg_demo2\scripts\start_clients.ps1 -Game1Clients 2 -Game2Clients 2
```

Or from cmd:

```bat
E:\ace\mmorpg_demo2\scripts\start_clients.bat -Game1Clients 2 -Game2Clients 2
```

Manual client ports:

- `game1`: `127.0.0.1:5001`
- `game2`: `127.0.0.1:5002`

Client command line options:

```text
--host <ip>          game_server address (default 127.0.0.1)
--port <port>        game_server port (default 5001)
--dbcache-port <p>   dbcache port used to list server players (default 9000)
--login <name>       auto login on startup
```

## Client Workflow

After logging in:

- Click **Discover** to open the player discovery window. It pulls 10
  server-wide players on open.
- Click **Next 10** to fetch another batch of 10 players.
- Select a player and click **Add Friend**, or double-click the player, to add
  them as a friend.
- Click **Friends** on the main window to refresh the friend list manually.
- Double-click a friend in the left friend list to set them as the chat target,
  then type a message and click **Send** to chat.

Chat is only allowed between friends. `game_server` rejects `say` with
`ERR not friend with ...` until a friend relation exists.

The underlying text protocol still supports:

```text
login alice
friend add bob
friend list
say bob hello
team bob join?
guild bob guild-message
exp 125
quit
```

The JSON line protocol is also supported by `game_server`:

```json
{"cmd":"login","name":"alice"}
{"cmd":"list_players","offset":0,"limit":10}
{"cmd":"friend_add","target":"bob"}
{"cmd":"friend_list"}
{"cmd":"say","target":"bob","message":"hello"}
```

## Persistence Strategy

`dbcache_server` handles:

- cache miss: load or create player from MySQL, then write the player hash to Redis.
- player mutation: update Redis and add the player name to a Redis dirty set.
- periodic flush: every few seconds write dirty records back to MySQL and clear dirty flag.
- manual flush: send `FLUSH` to `dbcache_server` port `9000`.
- friend persistence: `inter_server` calls `dbcache_server`, and `dbcache_server`
  stores bidirectional friend rows in MySQL.

The MySQL schema currently contains:

```text
ace_game_demo2.players
ace_game_demo2.friendships
```

`friendships` stores both directions:

```text
alice -> bob
bob   -> alice
```

Friend flow:

```text
friend add:
client -> game_server -> inter_server -> dbcache_server -> MySQL friendships

friend list:
client -> game_server -> inter_server -> dbcache_server -> MySQL friendships

chat check:
client -> game_server -> inter_server memory cache
                              |
                              +-> dbcache_server -> MySQL on cache miss
```

This is a learning pattern, not the final production pattern. For real game
money/items/trading, write critical transactions synchronously to MySQL or
through a durable queue before acknowledging the client.

## Reactor and Pool Notes

`game_server` uses one `ACE_Reactor` loop for the public player port and the
internal inter-server delivery port. Player connections are `ACE_Event_Handler`
objects allocated from a fixed-size pool (`--pool-size`, default `2048`), so
accepting and disconnecting players reuses existing `PlayerSession` storage.

On Linux, the pool storage is allocated with ACE's mmap shared-memory allocator
(`ACE_Malloc<ACE_MMAP_MEMORY_POOL, ACE_Process_Mutex>`). On Windows, the same
pool interface falls back to ordinary preallocated process memory so the demo
can still be built and run locally.

## Async Logging

`demo_common` owns an ACE_Task-based asynchronous logger. `demo::log(...)`
keeps the old call shape but now enqueues log lines to the logger task instead
of writing synchronously from the caller thread.

Macro examples:

```cpp
LOG_DBG("player %s moved to %d,%d", name.c_str(), x, y);
LOG_ERR("redis command failed: %s", err.c_str());
LOG_SVC_ERR("dbcache", "listen failed on port %u", port);
```

`LOG_DBG` and `LOG_SVC_DBG` are compiled out unless `DEBUG` or `_DEBUG` is
defined. `LOG_ERR`, `LOG_INF`, and their `LOG_SVC_*` variants are always
enabled.

The demo also provides `LOG_ACE(...)` and `LOG_ACE_DBG(...)` for ACE-specific
trace points. The current code logs, in Chinese, what the major ACE building
blocks are doing: `ACE_Task` starts the async logging thread, `ACE_Message_Block`
carries queued log lines, `ACE_INET_Addr` wraps host/port pairs,
`ACE_SOCK_Connector` opens short TCP connections, `ACE_SOCK_Acceptor` listens
and accepts sockets, `ACE_Reactor` dispatches readable/acceptable events, and
the Linux player pool uses `ACE_Malloc<ACE_MMAP_MEMORY_POOL, ACE_Process_Mutex>`.

`fflush(stdout)` is still called by the logger thread after each emitted line.
On common C runtimes and POSIX stdio this locks the `FILE*` internally, but the
demo does not rely on that for log ordering: only the single ACE_Task logging
thread writes to `stdout`; worker/reactor threads only enqueue messages.
