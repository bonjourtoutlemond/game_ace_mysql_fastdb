#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
BUILD_TYPE="${BUILD_TYPE:-Release}"
MYSQL_ROOT="${MYSQL_ROOT:-}"
DEMO_ENABLE_IO_URING="${DEMO_ENABLE_IO_URING:-OFF}"
DEMO_LOG_USE_KFIFO="${DEMO_LOG_USE_KFIFO:-OFF}"
DEMO_LOG_KFIFO_CAPACITY="${DEMO_LOG_KFIFO_CAPACITY:-8192}"
DEMO_LOG_FLUSH_INTERVAL_MS="${DEMO_LOG_FLUSH_INTERVAL_MS:-1000}"
CLEAN=0

usage() {
    cat <<USAGE
Usage: ./build_linux.sh [options]
Options:
  --mysql-root PATH     MySQL/MariaDB client root, or use mysql_config/mariadb_config
                        If omitted, CMake also checks third_party/mysql first
  --io-uring            Enable Boost.Asio io_uring backend, requires Linux 5.10+ and liburing-dev
  --log-kfifo           Use bounded kfifo-style ring queue for async logs
  --log-kfifo-capacity N
                        Queue capacity for --log-kfifo, default 8192
  --log-flush-ms N      Batch log flush interval in milliseconds, default 1000; 0 wakes on every log
  --debug               Build Debug instead of Release
  --clean               Remove build directory before configure
  -h, --help            Show this help

Redis client:
  To use hiredis instead of the built-in RESP fallback:
    ./scripts/install_hiredis_third_party.sh --force
    ./build_linux.sh --clean
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --mysql-root)
            MYSQL_ROOT="$2"
            shift 2
            ;;
        --io-uring)
            DEMO_ENABLE_IO_URING=ON
            shift
            ;;
        --log-kfifo)
            DEMO_LOG_USE_KFIFO=ON
            shift
            ;;
        --log-kfifo-capacity)
            DEMO_LOG_KFIFO_CAPACITY="$2"
            shift 2
            ;;
        --log-flush-ms)
            DEMO_LOG_FLUSH_INTERVAL_MS="$2"
            shift 2
            ;;
        --debug)
            BUILD_TYPE=Debug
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

if [[ "$CLEAN" == "1" ]]; then
    rm -rf "$BUILD_DIR"
fi
mkdir -p "$BUILD_DIR"

cmake_args=(
    -S "$ROOT_DIR"
    -B "$BUILD_DIR"
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    -DDEMO_ENABLE_IO_URING="$DEMO_ENABLE_IO_URING"
    -DDEMO_LOG_USE_KFIFO="$DEMO_LOG_USE_KFIFO"
    -DDEMO_LOG_KFIFO_CAPACITY="$DEMO_LOG_KFIFO_CAPACITY"
    -DDEMO_LOG_FLUSH_INTERVAL_MS="$DEMO_LOG_FLUSH_INTERVAL_MS"
)
if [[ -n "$MYSQL_ROOT" ]]; then
    cmake_args+=(-DMYSQL_ROOT="$MYSQL_ROOT")
fi

cmake "${cmake_args[@]}"
cmake --build "$BUILD_DIR" -j"$(getconf _NPROCESSORS_ONLN)"

echo "[build-linux] Done. Binaries are in: $ROOT_DIR/bin"
