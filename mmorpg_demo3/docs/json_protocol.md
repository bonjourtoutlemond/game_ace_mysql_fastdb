# JSON Line Client Protocol

The TCP framing is one JSON object per line:

```text
{"cmd":"login","name":"alice"}\n
```

The client does not need a framework-specific runtime. Any TCP client can connect to `game_server` and
send these JSON lines.

## Requests

Login:

```json
{"cmd":"login","name":"alice"}
```

List server-wide players through `game_server -> dbcache_server`:

```json
{"cmd":"list_players","offset":0,"limit":10}
```

Add a friend:

```json
{"cmd":"friend_add","target":"bob"}
```

List friends:

```json
{"cmd":"friend_list"}
```

Friend chat:

```json
{"cmd":"say","target":"bob","message":"hello from json"}
```

Team and guild messages:

```json
{"cmd":"team","target":"bob","message":"join my team"}
{"cmd":"guild","target":"bob","message":"guild notice"}
```

Add exp:

```json
{"cmd":"exp","amount":25}
```

Quit:

```json
{"cmd":"quit"}
```

## Responses

Login success:

```json
{"type":"login","ok":true,"name":"alice","level":1,"exp":0,"game":"game1"}
```

Player list:

```json
{
  "type": "player_list",
  "ok": true,
  "offset": 0,
  "players": [
    {"name":"alice","level":1},
    {"name":"bob","level":1}
  ]
}
```

Friend added:

```json
{"type":"friend_added","ok":true,"target":"bob"}
```

Friend list:

```json
{"type":"friend_list","ok":true,"friends":["bob"]}
```

Route ack:

```json
{"type":"route","ok":true,"message":"OK ROUTED game2 OK DELIVERED"}
```

Incoming chat push:

```json
{"type":"chat","from":"alice","message":"hello from json"}
```

Error:

```json
{"type":"error","ok":false,"message":"please login first"}
```

## Plain WinSock Demo Client

Build:

```powershell
cd /d E:\ace\mmorpg_demo
.\build.bat
```

Run:

```powershell
.\bin\plain_json_client.exe --port 5001 --login alice --list
```

Script mode:

```powershell
.\bin\plain_json_client.exe --port 5001 --login alice --add bob --say bob "hello via json" --quit-after-script
```

Interactive commands:

```text
/login alice
/players 0 10
/add bob
/friends
/say bob hello
/exp 25
/raw {"cmd":"friend_list"}
/quit
```
