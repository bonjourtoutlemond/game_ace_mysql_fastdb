#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEMO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
BIN_DIR="$DEMO_ROOT/bin"
DATA_DIR="$DEMO_ROOT/data"
LOG_DIR="$DATA_DIR/logs"
PID_FILE="$DATA_DIR/demo.pids"

ACE_ROOT="${ACE_ROOT:-"$DEMO_ROOT/../ACE_wrappers"}"
MYSQL_ROOT="${MYSQL_ROOT:-}"
MYSQL_HOST="${MYSQL_HOST:-127.0.0.1}"
MYSQL_PORT="${MYSQL_PORT:-3306}"
MYSQL_USER="${MYSQL_USER:-root}"
MYSQL_PASSWORD="${MYSQL_PASSWORD:-}"
MYSQL_DATABASE="${MYSQL_DATABASE:-ace_game_demo2}"
REDIS_HOST="${REDIS_HOST:-127.0.0.1}"
REDIS_PORT="${REDIS_PORT:-6379}"
REDIS_PREFIX="${REDIS_PREFIX:-ace:mmorpg2:}"
FLUSH_SEC="${FLUSH_SEC:-3}"
POOL_SIZE="${POOL_SIZE:-2048}"

mkdir -p "$LOG_DIR"
: > "$PID_FILE"

if [[ -d "$ACE_ROOT/lib" ]]; then
    export LD_LIBRARY_PATH="$ACE_ROOT/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
if [[ -n "$MYSQL_ROOT" ]]; then
    for libdir in "$MYSQL_ROOT/lib" "$MYSQL_ROOT/lib64"; do
        if [[ -d "$libdir" ]]; then
            export LD_LIBRARY_PATH="$libdir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        fi
    done
fi

export ACE_DEMO_MYSQL_HOST="$MYSQL_HOST"
export ACE_DEMO_MYSQL_PORT="$MYSQL_PORT"
export ACE_DEMO_MYSQL_USER="$MYSQL_USER"
export ACE_DEMO_MYSQL_PASSWORD="$MYSQL_PASSWORD"
export ACE_DEMO_MYSQL_DATABASE="$MYSQL_DATABASE"

check_binary() {
    local path="$1"
    if [[ ! -x "$path" ]]; then
        echo "[start-linux] Missing executable: $path. Run ./build_linux.sh first." >&2
        exit 1
    fi
}

check_binary "$BIN_DIR/dbcache_server"
check_binary "$BIN_DIR/inter_server"
check_binary "$BIN_DIR/game_server"

if command -v redis-cli >/dev/null 2>&1; then
    if ! redis-cli -h "$REDIS_HOST" -p "$REDIS_PORT" PING >/dev/null 2>&1; then
        echo "[start-linux] Redis is not reachable at $REDIS_HOST:$REDIS_PORT" >&2
        exit 1
    fi
else
    echo "[start-linux] redis-cli not found; skipping Redis preflight."
fi

if command -v mysqladmin >/dev/null 2>&1; then
    mysqladmin_args=(--protocol=tcp --host="$MYSQL_HOST" --port="$MYSQL_PORT" --user="$MYSQL_USER")
    if [[ -n "$MYSQL_PASSWORD" ]]; then
        mysqladmin_args+=(--password="$MYSQL_PASSWORD")
    fi
    mysqladmin "${mysqladmin_args[@]}" ping --silent >/dev/null 2>&1 || {
        echo "[start-linux] MySQL is not reachable at $MYSQL_HOST:$MYSQL_PORT for user $MYSQL_USER" >&2
        exit 1
    }
else
    echo "[start-linux] mysqladmin not found; skipping MySQL preflight."
fi

start_process() {
    local name="$1"
    shift
    local log="$LOG_DIR/$name.log"
    echo "[start-linux] starting $name -> $log"
    (
        cd "$DEMO_ROOT"
        exec "$@"
    ) >"$log" 2>&1 &
    local pid=$!
    echo "$name=$pid" >> "$PID_FILE"
}

start_process dbcache "$BIN_DIR/dbcache_server" --port 9000 --redis-host "$REDIS_HOST" --redis-port "$REDIS_PORT" --redis-prefix "$REDIS_PREFIX" --flush-sec "$FLUSH_SEC"
sleep 0.5
start_process inter "$BIN_DIR/inter_server" --port 7000 --db-port 9000
sleep 0.5
start_process game1 "$BIN_DIR/game_server" --id game1 --client-port 5001 --intra-port 6001 --inter-port 7000 --db-port 9000 --pool-size "$POOL_SIZE"
start_process game2 "$BIN_DIR/game_server" --id game2 --client-port 5002 --intra-port 6002 --inter-port 7000 --db-port 9000 --pool-size "$POOL_SIZE"

cat <<EOF
[start-linux] Demo started.
  game1: 127.0.0.1:5001
  game2: 127.0.0.1:5002
  logs:  $LOG_DIR
  stop:  $SCRIPT_DIR/stop_demo_linux.sh
EOF
