# ACE + MySQL + FastDB MMORPG Process Demo

This is a small learning demo with three server process types and one simple
client:

- `game_server`: accepts game clients and owns live client connections.
- `inter_server`: stores online routing state and global friend relations.
- `dbcache_server`: caches player rows in FastDB and flushes dirty records to MySQL.
- `game_client`: Win32 GUI client with login, player discovery, friends, and chat.
- `plain_json_client`: plain WinSock console client. It does not use ACE and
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

## Build

Recommended:

```powershell
cd /d E:\ace\mmorpg_demo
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
E:\ace\mmorpg_demo\bin
```

## Run

```powershell
Set-ExecutionPolicy -Scope Process Bypass
E:\ace\mmorpg_demo\scripts\start_demo.ps1
E:\ace\mmorpg_demo\scripts\scripted_test.ps1
E:\ace\mmorpg_demo\scripts\stop_demo.ps1
```

Double-click friendly wrappers:

```bat
E:\ace\mmorpg_demo\scripts\start_demo.bat
E:\ace\mmorpg_demo\scripts\stop_demo.bat
```

By default, `start_demo` opens one visible terminal window per server process
and writes the same output to persistent logs:

```text
E:\ace\mmorpg_demo\data\logs\dbcache.log
E:\ace\mmorpg_demo\data\logs\inter.log
E:\ace\mmorpg_demo\data\logs\game1.log
E:\ace\mmorpg_demo\data\logs\game2.log
E:\ace\mmorpg_demo\data\logs\mysql.log
```

Each GUI client also writes a per-process log:

```text
E:\ace\mmorpg_demo\data\logs\client_<pid>.log
```

The client log records startup arguments, the game/dbcache target addresses,
connect errors, socket error codes, sent commands, received server lines, and
player discovery requests.

For hidden-window behavior:

```powershell
E:\ace\mmorpg_demo\scripts\start_demo.ps1 -Hidden
```

Interactive clients:

```powershell
E:\ace\mmorpg_demo\bin\game_client.exe --port 5001 --login alice
E:\ace\mmorpg_demo\bin\game_client.exe --port 5002 --login bob
```

Plain JSON client without ACE:

```powershell
E:\ace\mmorpg_demo\bin\plain_json_client.exe --port 5001 --login alice --list
```

JSON protocol and Unity example:

```text
E:\ace\mmorpg_demo\docs\json_protocol.md
E:\ace\mmorpg_demo\docs\unity\UnityJsonTcpClientExample.cs
```

Open multiple client windows:

```powershell
E:\ace\mmorpg_demo\scripts\start_clients.ps1 -Game1Clients 2 -Game2Clients 2
```

Or from cmd:

```bat
E:\ace\mmorpg_demo\scripts\start_clients.bat -Game1Clients 2 -Game2Clients 2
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

- cache miss: load or create player from MySQL, then insert into FastDB.
- player mutation: update FastDB and mark record dirty.
- periodic flush: every few seconds write dirty records back to MySQL and clear dirty flag.
- manual flush: send `FLUSH` to `dbcache_server` port `9000`.
- friend persistence: `inter_server` calls `dbcache_server`, and `dbcache_server`
  stores bidirectional friend rows in MySQL.

The MySQL schema currently contains:

```text
ace_game_demo.players
ace_game_demo.friendships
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
