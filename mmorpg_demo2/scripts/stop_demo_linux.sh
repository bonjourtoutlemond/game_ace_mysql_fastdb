#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEMO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PID_FILE="$DEMO_ROOT/data/demo.pids"

if [[ ! -f "$PID_FILE" ]]; then
    echo "[stop-linux] No pid file: $PID_FILE"
    exit 0
fi

while IFS='=' read -r name pid; do
    [[ -z "${name:-}" || -z "${pid:-}" ]] && continue
    if kill -0 "$pid" >/dev/null 2>&1; then
        kill "$pid" >/dev/null 2>&1 || true
        echo "[stop-linux] stopped $name pid=$pid"
    fi
done < "$PID_FILE"

rm -f "$PID_FILE"
