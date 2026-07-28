#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEMO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
BIN="$DEMO_ROOT/bin"
LOG_DIR="$DEMO_ROOT/data/logs"
PID_FILE="$DEMO_ROOT/data/demo.pids"

MYSQL_HOST="${MYSQL_HOST:-127.0.0.1}"
MYSQL_PORT="${MYSQL_PORT:-3308}"
MYSQL_USER="${MYSQL_USER:-root}"
MYSQL_PASSWORD="${MYSQL_PASSWORD:-}"
MYSQL_DATABASE="${MYSQL_DATABASE:-asio_game_demo3}"
REDIS_HOST="${REDIS_HOST:-127.0.0.1}"
REDIS_PORT="${REDIS_PORT:-6379}"
REDIS_PREFIX="${REDIS_PREFIX:-asio:mmorpg3:}"
GAME1_CLIENT_PORT="${GAME1_CLIENT_PORT:-5001}"
GAME2_CLIENT_PORT="${GAME2_CLIENT_PORT:-5002}"
GAME1_INTRA_PORT="${GAME1_INTRA_PORT:-6001}"
GAME2_INTRA_PORT="${GAME2_INTRA_PORT:-6002}"
INTER_PORT="${INTER_PORT:-7000}"
DBCACHE_PORT="${DBCACHE_PORT:-9000}"

mkdir -p "$LOG_DIR"
: > "$PID_FILE"

export ASIO_DEMO_MYSQL_HOST="$MYSQL_HOST"
export ASIO_DEMO_MYSQL_PORT="$MYSQL_PORT"
export ASIO_DEMO_MYSQL_USER="$MYSQL_USER"
export ASIO_DEMO_MYSQL_PASSWORD="$MYSQL_PASSWORD"
export ASIO_DEMO_MYSQL_DATABASE="$MYSQL_DATABASE"

start_one() {
    local name="$1"
    shift
    echo "[start-demo] $name: $*"
    ("$@" >"$LOG_DIR/$name.log" 2>&1 & echo "$name=$!" >> "$PID_FILE")
    sleep 0.3
}

cd "$DEMO_ROOT"
# dbcache_server 负责访问 MySQL/Redis，并在 DBCACHE_PORT 上接收 game/inter 的内部短连接请求。
start_one dbcache "$BIN/dbcache_server" --port "$DBCACHE_PORT" --redis-host "$REDIS_HOST" --redis-port "$REDIS_PORT" --redis-prefix "$REDIS_PREFIX" --flush-sec 3
# inter_server 负责 game 进程注册、玩家路由和好友关系查询；它通过 dbcache 内部端口访问数据。
start_one inter "$BIN/inter_server" --port "$INTER_PORT" --db-port "$DBCACHE_PORT"
# game1/game2 的 client-port 是玩家客户端远程连接端口；intra-port 是内部跨 game 投递端口。
start_one game1 "$BIN/game_server" --id game1 --client-port "$GAME1_CLIENT_PORT" --intra-port "$GAME1_INTRA_PORT" --inter-port "$INTER_PORT" --db-port "$DBCACHE_PORT"
start_one game2 "$BIN/game_server" --id game2 --client-port "$GAME2_CLIENT_PORT" --intra-port "$GAME2_INTRA_PORT" --inter-port "$INTER_PORT" --db-port "$DBCACHE_PORT"

echo "[start-demo] started. PIDs: $PID_FILE"
