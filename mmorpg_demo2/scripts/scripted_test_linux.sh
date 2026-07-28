#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEMO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
CLIENT="$DEMO_ROOT/bin/plain_json_client"

if [[ ! -x "$CLIENT" ]]; then
    echo "[test-linux] Missing executable: $CLIENT. Run ./build_linux.sh first." >&2
    exit 1
fi

"$CLIENT" --port 5001 --login alice --list --quit-after-script
"$CLIENT" --port 5002 --login bob --list --quit-after-script

echo "[test-linux] Basic JSON client smoke test completed."
