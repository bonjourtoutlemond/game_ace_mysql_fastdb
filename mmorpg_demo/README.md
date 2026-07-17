# ACE + MySQL + FastDB MMORPG Process Demo

This is a small learning demo with three server process types:

- `game_server`: accepts game clients and owns live client connections.
- `inter_server`: routes social messages between game processes.
- `dbcache_server`: caches player rows in FastDB and flushes dirty records to MySQL.

The demo intentionally routes social messages through `inter_server`, even when two players are on the same `game_server`. That keeps chat/team/guild ownership, audit, fan-out, and later cross-server behavior in one place. A production server can add a local fast path after `inter` has made the routing decision.

## Build

Run from a Visual Studio Developer PowerShell or let the command call `vcvars64.bat`:

```powershell
cmd.exe /c '"C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" && cd /d E:\ace\mmorpg_demo && cmake -S . -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release && cmake --build build'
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

Interactive clients:

```powershell
E:\ace\mmorpg_demo\bin\game_client.exe --port 5001 --login alice
E:\ace\mmorpg_demo\bin\game_client.exe --port 5002 --login bob
```

Manual client ports:

- `game1`: `127.0.0.1:5001`
- `game2`: `127.0.0.1:5002`

Client commands:

```text
login alice
say bob hello
team bob join?
guild bob guild-message
exp 125
quit
```

## Persistence Strategy

`dbcache_server` handles:

- cache miss: load or create player from MySQL, then insert into FastDB.
- player mutation: update FastDB and mark record dirty.
- periodic flush: every few seconds write dirty records back to MySQL and clear dirty flag.
- manual flush: send `FLUSH` to `dbcache_server` port `9000`.

This is a learning pattern, not the final production pattern. For real game money/items/trading, write critical transactions synchronously to MySQL or through a durable queue before acknowledging the client.
