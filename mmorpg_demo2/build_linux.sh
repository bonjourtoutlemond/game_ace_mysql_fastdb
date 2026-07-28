#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$SCRIPT_DIR"
ACE_ROOT="${ACE_ROOT:-"$ROOT_DIR/../ACE_wrappers"}"
MYSQL_ROOT="${MYSQL_ROOT:-}"
BUILD_DIR="${BUILD_DIR:-"$ROOT_DIR/build-linux"}"
BUILD_TYPE="${BUILD_TYPE:-Release}"
BUILD_ACE=0
CLEAN=0

usage() {
    cat <<'EOF'
Usage: ./build_linux.sh [options]

Options:
  --build-ace           Build ../ACE_wrappers before configuring demo2
  --ace-root PATH       ACE root, default ../ACE_wrappers or $ACE_ROOT
  --mysql-root PATH     Optional MySQL/MariaDB client root
  --debug               Build Debug, default Release
  --clean               Remove build-linux before configure
  -h, --help            Show this help

Typical packages:
  Ubuntu/Debian: sudo apt install build-essential cmake ninja-build libmysqlclient-dev redis-server mysql-server
  MariaDB dev package is also supported: libmariadb-dev
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-ace)
            BUILD_ACE=1
            shift
            ;;
        --ace-root)
            ACE_ROOT="$2"
            shift 2
            ;;
        --mysql-root)
            MYSQL_ROOT="$2"
            shift 2
            ;;
        --debug)
            BUILD_TYPE="Debug"
            shift
            ;;
        --clean)
            CLEAN=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "[build-linux] Unknown argument: $1" >&2
            usage
            exit 1
            ;;
    esac
done

if [[ ! -d "$ACE_ROOT" ]]; then
    echo "[build-linux] ACE root not found: $ACE_ROOT" >&2
    exit 1
fi
ACE_ROOT="$(cd -- "$ACE_ROOT" && pwd)"
if [[ -n "$MYSQL_ROOT" && -d "$MYSQL_ROOT" ]]; then
    MYSQL_ROOT="$(cd -- "$MYSQL_ROOT" && pwd)"
fi

if [[ "$BUILD_ACE" == "1" ]]; then
    echo "[build-linux] Preparing ACE GNU make config under $ACE_ROOT"
    if [[ -f "$ACE_ROOT/ace/config.h" ]] && ! grep -q 'config-linux.h' "$ACE_ROOT/ace/config.h"; then
        cp "$ACE_ROOT/ace/config.h" "$ACE_ROOT/ace/config.h.before-linux-demo2"
        printf '#include "ace/config-linux.h"\n' > "$ACE_ROOT/ace/config.h"
        echo "[build-linux] Backed up existing ACE config.h to ace/config.h.before-linux-demo2"
    elif [[ ! -f "$ACE_ROOT/ace/config.h" ]]; then
        printf '#include "ace/config-linux.h"\n' > "$ACE_ROOT/ace/config.h"
    fi
    mkdir -p "$ACE_ROOT/include/makeinclude"
    if [[ ! -f "$ACE_ROOT/include/makeinclude/platform_macros.GNU" ]]; then
        printf 'include $(ACE_ROOT)/include/makeinclude/platform_linux.GNU\n' > "$ACE_ROOT/include/makeinclude/platform_macros.GNU"
    fi
    echo "[build-linux] Building ACE"
    ACE_ROOT="$ACE_ROOT" make -C "$ACE_ROOT" -j"$(getconf _NPROCESSORS_ONLN)"
fi

if [[ "$CLEAN" == "1" ]]; then
    echo "[build-linux] Cleaning $BUILD_DIR"
    rm -rf "$BUILD_DIR"
fi

cmake_args=(
    -S "$ROOT_DIR"
    -B "$BUILD_DIR"
    -G Ninja
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    -DACE_ROOT="$ACE_ROOT"
)
if [[ -n "$MYSQL_ROOT" ]]; then
    cmake_args+=(-DMYSQL_ROOT="$MYSQL_ROOT")
fi

echo "[build-linux] Configuring demo2"
cmake "${cmake_args[@]}"

echo "[build-linux] Building $BUILD_TYPE"
cmake --build "$BUILD_DIR" --config "$BUILD_TYPE"

cat <<EOF

[build-linux] Done. Binaries are in: $ROOT_DIR/bin
[build-linux] Start demo: ./scripts/start_demo_linux.sh
[build-linux] Plain client: ./bin/plain_json_client --port 5001 --login alice
EOF
