#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEMO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
CLIENT="$DEMO_ROOT/bin/plain_json_client"
GAME1_CLIENT_PORT="${GAME1_CLIENT_PORT:-5001}"
GAME2_CLIENT_PORT="${GAME2_CLIENT_PORT:-5002}"
CLIENT_HOST="${CLIENT_HOST:-127.0.0.1}"

if [[ ! -x "$CLIENT" ]]; then
    echo "[test-linux] Missing executable: $CLIENT. Run ./build_linux.sh first." >&2
    exit 1
fi

# 使用 JSON 客户端分别连接两个 game_server 的玩家端口，验证登录和玩家列表查询。
"$CLIENT" --host "$CLIENT_HOST" --port "$GAME1_CLIENT_PORT" --login alice --list --quit-after-script
"$CLIENT" --host "$CLIENT_HOST" --port "$GAME2_CLIENT_PORT" --login bob --list --quit-after-script

echo "[test-linux] Basic JSON client smoke test completed."
