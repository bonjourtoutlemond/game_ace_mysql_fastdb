#!/usr/bin/env bash
set -euo pipefail

###############################################################################
# mmorpg_demo3 Linux 一键部署脚本
#
# 覆盖内容：
#   1. Git clone / pull 代码
#   2. 安装或提示 Linux 编译依赖
#   3. 编译 mmorpg_demo3
#   4. 启动 / 停止 / 查看服务端进程
#   5. 给出远程客户端连接配置
#
# 典型用法：
#   chmod +x deploy_linux.sh
#   ./deploy_linux.sh all --install-deps --mysql-user root --mysql-password '你的密码'
#
# 如果已经在 mmorpg_demo3 目录里：
#   ./deploy_linux.sh build
#   ./deploy_linux.sh start --mysql-port 3306
#   ./deploy_linux.sh client-info --server-ip 你的服务器公网IP
###############################################################################

# 默认仓库地址。脚本不强依赖当前目录：如果当前机器还没有代码，会 clone 到 INSTALL_DIR。
REPO_URL="${REPO_URL:-https://github.com/bonjourtoutlemond/game_ace_mysql_fastdb.git}"

# 默认安装目录是用户 HOME 下的 ace。clone 后项目路径会是：$INSTALL_DIR/mmorpg_demo3。
INSTALL_DIR="${INSTALL_DIR:-$HOME/ace}"

# 默认分支。和仓库当前 git.bat 保持一致。
BRANCH="${BRANCH:-main}"

# Linux 常见 MySQL/MariaDB 默认端口是 3306；原 demo Windows 脚本默认 3308。
# 这里用 3306 更适合 Linux 部署，也可以通过 --mysql-port 或环境变量覆盖。
MYSQL_HOST="${MYSQL_HOST:-127.0.0.1}"
MYSQL_PORT="${MYSQL_PORT:-3306}"
MYSQL_USER="${MYSQL_USER:-root}"
MYSQL_PASSWORD="${MYSQL_PASSWORD:-}"
MYSQL_DATABASE="${MYSQL_DATABASE:-asio_game_demo3}"

# Redis 默认监听本机 6379。demo 的 Redis 客户端当前不处理密码认证，建议 Redis 只绑定内网/本机。
REDIS_HOST="${REDIS_HOST:-127.0.0.1}"
REDIS_PORT="${REDIS_PORT:-6379}"
REDIS_PREFIX="${REDIS_PREFIX:-asio:mmorpg3:}"

# 对外玩家端口。远程客户端只需要连这两个端口之一。
GAME1_CLIENT_PORT="${GAME1_CLIENT_PORT:-5001}"
GAME2_CLIENT_PORT="${GAME2_CLIENT_PORT:-5002}"

# 内部服务端口。单机部署时保持 127.0.0.1 访问即可，不建议暴露到公网。
GAME1_INTRA_PORT="${GAME1_INTRA_PORT:-6001}"
GAME2_INTRA_PORT="${GAME2_INTRA_PORT:-6002}"
INTER_PORT="${INTER_PORT:-7000}"
DBCACHE_PORT="${DBCACHE_PORT:-9000}"

# 编译选项。
BUILD_TYPE="${BUILD_TYPE:-Release}"
CLEAN_BUILD=0
INSTALL_DEPS=0
SKIP_PULL=0
SERVER_IP="${SERVER_IP:-}"
MYSQL_ROOT="${MYSQL_ROOT:-}"
DEMO_ENABLE_IO_URING="${DEMO_ENABLE_IO_URING:-OFF}"
DEMO_LOG_USE_KFIFO="${DEMO_LOG_USE_KFIFO:-OFF}"
DEMO_LOG_KFIFO_CAPACITY="${DEMO_LOG_KFIFO_CAPACITY:-8192}"
DEMO_LOG_FLUSH_INTERVAL_MS="${DEMO_LOG_FLUSH_INTERVAL_MS:-1000}"

# 根据脚本所在位置判断：脚本可能在 mmorpg_demo3 目录里，也可能被单独复制出去运行。
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
if [[ -f "$SCRIPT_DIR/CMakeLists.txt" && -d "$SCRIPT_DIR/src" ]]; then
    DEMO_DIR="$SCRIPT_DIR"
    REPO_DIR="$(cd -- "$DEMO_DIR/.." && pwd)"
else
    REPO_DIR="$INSTALL_DIR"
    DEMO_DIR="$REPO_DIR/mmorpg_demo3"
fi

ACTION="all"

usage() {
    cat <<'USAGE'
用法：
  ./deploy_linux.sh [动作] [选项]

动作：
  all          clone/pull -> 可选安装依赖 -> 编译 -> 可选准备数据库 -> 启动 -> 打印客户端配置
  deps         安装 Linux 依赖包
  clone        clone 仓库；如果已存在则执行 git pull --ff-only
  build        编译 mmorpg_demo3
  start        启动 dbcache/inter/game1/game2
  stop         停止 demo 进程
  restart      stop 后 start
  status       查看进程、端口和日志位置
  test         使用 plain_json_client 做本机冒烟测试
  client-info  打印远程客户端连接配置
  help         显示帮助

常用选项：
  --repo-url URL             Git 仓库地址
  --install-dir PATH         clone 到哪个目录，默认 $HOME/ace
  --branch NAME              Git 分支，默认 main
  --install-deps             all 动作中也安装依赖
  --skip-pull                已有仓库时不执行 git pull
  --clean                    重新生成 build 目录
  --debug                    Debug 编译
  --mysql-root PATH          自定义 MySQL/MariaDB client 根目录，传给 CMake
  --io-uring                 启用 Boost.Asio io_uring 后端，需要 Linux 5.10+ 和 liburing-dev
  --log-kfifo                日志线程使用固定容量 kfifo 风格环形队列
  --log-kfifo-capacity N     日志 kfifo 队列容量，默认 8192
  --log-flush-ms N           日志批量刷新间隔，默认 1000 毫秒；0 表示每条日志唤醒
  --mysql-host HOST          MySQL/MariaDB 地址，默认 127.0.0.1
  --mysql-port PORT          MySQL/MariaDB 端口，Linux 默认 3306
  --mysql-user USER          MySQL/MariaDB 用户，默认 root
  --mysql-password PASS      MySQL/MariaDB 密码
  --mysql-database DB        demo 数据库名，默认 asio_game_demo3
  --redis-host HOST          Redis 地址，默认 127.0.0.1
  --redis-port PORT          Redis 端口，默认 6379
  --redis-prefix PREFIX      Redis key 前缀，默认 asio:mmorpg3:
  --server-ip IP             打印远程客户端配置时使用的服务器公网/内网 IP

示例：
  ./deploy_linux.sh all --install-deps --mysql-user root --mysql-password 'pass'
  ./deploy_linux.sh build --clean
  ./deploy_linux.sh start --mysql-port 3306
  ./deploy_linux.sh client-info --server-ip 203.0.113.10
  ./deploy_linux.sh test
USAGE
}

log() {
    printf '[deploy-demo3] %s\n' "$*"
}

die() {
    printf '[deploy-demo3][ERROR] %s\n' "$*" >&2
    exit 1
}

need_cmd() {
    command -v "$1" >/dev/null 2>&1 || die "缺少命令：$1"
}

parse_args() {
    if [[ $# -gt 0 && "$1" != --* ]]; then
        ACTION="$1"
        shift
    fi

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --repo-url)
                REPO_URL="$2"
                shift 2
                ;;
            --install-dir)
                INSTALL_DIR="$2"
                REPO_DIR="$INSTALL_DIR"
                DEMO_DIR="$REPO_DIR/mmorpg_demo3"
                shift 2
                ;;
            --branch)
                BRANCH="$2"
                shift 2
                ;;
            --install-deps)
                INSTALL_DEPS=1
                shift
                ;;
            --skip-pull)
                SKIP_PULL=1
                shift
                ;;
            --clean)
                CLEAN_BUILD=1
                shift
                ;;
            --debug)
                BUILD_TYPE=Debug
                shift
                ;;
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
            --mysql-host)
                MYSQL_HOST="$2"
                shift 2
                ;;
            --mysql-port)
                MYSQL_PORT="$2"
                shift 2
                ;;
            --mysql-user)
                MYSQL_USER="$2"
                shift 2
                ;;
            --mysql-password)
                MYSQL_PASSWORD="$2"
                shift 2
                ;;
            --mysql-database)
                MYSQL_DATABASE="$2"
                shift 2
                ;;
            --redis-host)
                REDIS_HOST="$2"
                shift 2
                ;;
            --redis-port)
                REDIS_PORT="$2"
                shift 2
                ;;
            --redis-prefix)
                REDIS_PREFIX="$2"
                shift 2
                ;;
            --server-ip)
                SERVER_IP="$2"
                shift 2
                ;;
            -h|--help)
                ACTION="help"
                shift
                ;;
            *)
                die "未知参数：$1。使用 ./deploy_linux.sh help 查看用法。"
                ;;
        esac
    done
}

sudo_cmd() {
    # 依赖安装、systemctl、firewall-cmd 这类操作通常需要 root。
    # 如果当前已经是 root，直接执行；否则通过 sudo 执行。
    if [[ "$(id -u)" == "0" ]]; then
        "$@"
    else
        sudo "$@"
    fi
}

install_deps() {
    log "安装 Linux 编译/运行依赖。"
    log "会安装：git、cmake、C++ 编译器、Boost 头文件、MySQL/MariaDB client 开发包、Redis、MySQL/MariaDB 服务端。"

    if command -v apt-get >/dev/null 2>&1; then
        sudo_cmd apt-get update
        sudo_cmd apt-get install -y \
            git cmake build-essential pkg-config \
            libboost-dev liburing-dev default-libmysqlclient-dev libmariadb-dev \
            mariadb-server mariadb-client redis-server
    elif command -v dnf >/dev/null 2>&1; then
        sudo_cmd dnf install -y \
            git cmake gcc-c++ make pkgconf-pkg-config \
            boost-devel liburing-devel mariadb-devel mariadb-server redis
    elif command -v yum >/dev/null 2>&1; then
        sudo_cmd yum install -y \
            git cmake gcc-c++ make pkgconfig \
            boost-devel liburing-devel mariadb-devel mariadb-server redis
    elif command -v pacman >/dev/null 2>&1; then
        sudo_cmd pacman -Sy --needed --noconfirm \
            git cmake base-devel pkgconf boost liburing mariadb-libs mariadb redis
    else
        die "未识别包管理器，请手动安装 git/cmake/g++/boost/mysql 或 mariadb client dev/redis。"
    fi

    # 尝试启动本机 MySQL/MariaDB 和 Redis。不同发行版服务名不同，所以逐个尝试。
    if command -v systemctl >/dev/null 2>&1; then
        sudo_cmd systemctl enable --now mariadb >/dev/null 2>&1 || true
        sudo_cmd systemctl enable --now mysql >/dev/null 2>&1 || true
        sudo_cmd systemctl enable --now redis-server >/dev/null 2>&1 || true
        sudo_cmd systemctl enable --now redis >/dev/null 2>&1 || true
    fi
}

clone_or_update_repo() {
    need_cmd git

    if [[ -d "$REPO_DIR/.git" ]]; then
        log "发现已有 Git 仓库：$REPO_DIR"
        if [[ "$SKIP_PULL" == "1" ]]; then
            log "已指定 --skip-pull，跳过 git pull。"
        else
            log "执行 git fetch + git pull --ff-only，避免产生自动合并提交。"
            git -C "$REPO_DIR" fetch origin "$BRANCH"
            git -C "$REPO_DIR" checkout "$BRANCH"
            git -C "$REPO_DIR" pull --ff-only origin "$BRANCH"
        fi
    else
        log "clone 仓库到：$REPO_DIR"
        mkdir -p "$(dirname -- "$REPO_DIR")"
        git clone --branch "$BRANCH" "$REPO_URL" "$REPO_DIR"
    fi

    [[ -d "$DEMO_DIR" ]] || die "没有找到 mmorpg_demo3 目录：$DEMO_DIR"
}

build_demo() {
    need_cmd cmake
    need_cmd git

    [[ -d "$DEMO_DIR" ]] || clone_or_update_repo

    log "开始编译 mmorpg_demo3，目录：$DEMO_DIR"
    local args=()
    if [[ "$CLEAN_BUILD" == "1" ]]; then
        args+=(--clean)
    fi
    if [[ "$BUILD_TYPE" == "Debug" ]]; then
        args+=(--debug)
    fi
    if [[ -n "$MYSQL_ROOT" ]]; then
        args+=(--mysql-root "$MYSQL_ROOT")
    fi
    if [[ "$DEMO_ENABLE_IO_URING" == "ON" ]]; then
        args+=(--io-uring)
    fi
    if [[ "$DEMO_LOG_USE_KFIFO" == "ON" ]]; then
        args+=(--log-kfifo --log-kfifo-capacity "$DEMO_LOG_KFIFO_CAPACITY")
    fi
    args+=(--log-flush-ms "$DEMO_LOG_FLUSH_INTERVAL_MS")

    # build_linux.sh 内部会调用 cmake -S/-B，并把可执行文件输出到 mmorpg_demo3/bin。
    chmod +x "$DEMO_DIR/build_linux.sh"
    (cd "$DEMO_DIR" && ./build_linux.sh "${args[@]}")

    for exe in dbcache_server inter_server game_server game_client plain_json_client; do
        [[ -x "$DEMO_DIR/bin/$exe" ]] || die "编译后缺少可执行文件：$DEMO_DIR/bin/$exe"
    done
}

mysql_cli_base() {
    local args=(-h "$MYSQL_HOST" -P "$MYSQL_PORT" -u "$MYSQL_USER")
    if [[ -n "$MYSQL_PASSWORD" ]]; then
        args+=("-p$MYSQL_PASSWORD")
    fi
    printf '%q ' mysql "${args[@]}"
}

check_runtime_services() {
    log "检查 MySQL/MariaDB 连接：$MYSQL_HOST:$MYSQL_PORT user=$MYSQL_USER"
    if command -v mysql >/dev/null 2>&1; then
        local mysql_args=(-h "$MYSQL_HOST" -P "$MYSQL_PORT" -u "$MYSQL_USER")
        if [[ -n "$MYSQL_PASSWORD" ]]; then
            mysql_args+=("-p$MYSQL_PASSWORD")
        fi
        if mysql "${mysql_args[@]}" -e "SELECT 1;" >/dev/null 2>&1; then
            log "MySQL/MariaDB 连接正常。"
            # dbcache_server 会 CREATE DATABASE IF NOT EXISTS，这里提前做一次可以更早暴露权限问题。
            mysql "${mysql_args[@]}" -e "CREATE DATABASE IF NOT EXISTS \`$MYSQL_DATABASE\`;" >/dev/null
            log "数据库已确认存在：$MYSQL_DATABASE"
        else
            log "MySQL/MariaDB 连接失败。请确认服务、端口、账号和密码。"
            log "可手动测试：$(mysql_cli_base)-e 'SELECT 1;'"
            die "数据库不可用，dbcache_server 无法启动。"
        fi
    else
        log "未找到 mysql 命令，跳过数据库预检查；dbcache_server 启动时仍会尝试连接。"
    fi

    log "检查 Redis 连接：$REDIS_HOST:$REDIS_PORT"
    if command -v redis-cli >/dev/null 2>&1; then
        if redis-cli -h "$REDIS_HOST" -p "$REDIS_PORT" ping | grep -q PONG; then
            log "Redis 连接正常。"
        else
            die "Redis 不可用。请确认 redis-server 已启动，且当前 demo 不支持 Redis 密码认证。"
        fi
    else
        log "未找到 redis-cli，跳过 Redis 预检查；dbcache_server 启动时仍会尝试连接。"
    fi
}

start_demo() {
    [[ -x "$DEMO_DIR/bin/dbcache_server" ]] || build_demo
    check_runtime_services

    mkdir -p "$DEMO_DIR/data/logs"

    # 先停掉上一次 demo，避免端口占用。stop 脚本只会读取 demo 自己的 pid 文件。
    if [[ -x "$DEMO_DIR/scripts/stop_demo_linux.sh" ]]; then
        (cd "$DEMO_DIR" && ./scripts/stop_demo_linux.sh) || true
    fi

    log "启动服务端进程：dbcache -> inter -> game1 -> game2"
    log "玩家远程连接端口：game1=$GAME1_CLIENT_PORT, game2=$GAME2_CLIENT_PORT"

    chmod +x "$DEMO_DIR/scripts/start_demo_linux.sh"
    (
        cd "$DEMO_DIR"
        MYSQL_HOST="$MYSQL_HOST" \
        MYSQL_PORT="$MYSQL_PORT" \
        MYSQL_USER="$MYSQL_USER" \
        MYSQL_PASSWORD="$MYSQL_PASSWORD" \
        MYSQL_DATABASE="$MYSQL_DATABASE" \
        REDIS_HOST="$REDIS_HOST" \
        REDIS_PORT="$REDIS_PORT" \
        REDIS_PREFIX="$REDIS_PREFIX" \
        GAME1_CLIENT_PORT="$GAME1_CLIENT_PORT" \
        GAME2_CLIENT_PORT="$GAME2_CLIENT_PORT" \
        GAME1_INTRA_PORT="$GAME1_INTRA_PORT" \
        GAME2_INTRA_PORT="$GAME2_INTRA_PORT" \
        INTER_PORT="$INTER_PORT" \
        DBCACHE_PORT="$DBCACHE_PORT" \
        ./scripts/start_demo_linux.sh
    )

    status_demo
    print_client_info
}

stop_demo() {
    if [[ -x "$DEMO_DIR/scripts/stop_demo_linux.sh" ]]; then
        log "停止 demo 进程。"
        (cd "$DEMO_DIR" && ./scripts/stop_demo_linux.sh)
    else
        log "未找到 stop_demo_linux.sh：$DEMO_DIR/scripts/stop_demo_linux.sh"
    fi
}

status_demo() {
    log "demo 目录：$DEMO_DIR"
    log "日志目录：$DEMO_DIR/data/logs"
    log "PID 文件：$DEMO_DIR/data/demo.pids"

    if [[ -f "$DEMO_DIR/data/demo.pids" ]]; then
        while IFS='=' read -r name pid; do
            [[ -z "${name:-}" || -z "${pid:-}" ]] && continue
            if kill -0 "$pid" >/dev/null 2>&1; then
                log "进程存活：$name pid=$pid"
            else
                log "进程已退出：$name pid=$pid"
            fi
        done < "$DEMO_DIR/data/demo.pids"
    else
        log "没有 PID 文件，demo 可能未启动。"
    fi

    # ss 比 netstat 新，优先使用；没有 ss 时只跳过端口展示。
    if command -v ss >/dev/null 2>&1; then
        log "监听端口："
        ss -ltnp 2>/dev/null | grep -E ":($GAME1_CLIENT_PORT|$GAME2_CLIENT_PORT|$GAME1_INTRA_PORT|$GAME2_INTRA_PORT|$INTER_PORT|$DBCACHE_PORT)\b" || true
    fi
}

run_test() {
    [[ -x "$DEMO_DIR/bin/plain_json_client" ]] || build_demo
    chmod +x "$DEMO_DIR/scripts/scripted_test_linux.sh"
    log "运行本机 JSON 客户端冒烟测试。"
    (
        cd "$DEMO_DIR"
        CLIENT_HOST=127.0.0.1 \
        GAME1_CLIENT_PORT="$GAME1_CLIENT_PORT" \
        GAME2_CLIENT_PORT="$GAME2_CLIENT_PORT" \
        ./scripts/scripted_test_linux.sh
    )
}

detect_server_ip() {
    if [[ -n "$SERVER_IP" ]]; then
        printf '%s\n' "$SERVER_IP"
        return
    fi

    # hostname -I 通常返回本机内网 IP；公网云服务器请优先手动传 --server-ip。
    if command -v hostname >/dev/null 2>&1; then
        hostname -I 2>/dev/null | awk '{print $1}'
        return
    fi

    printf '你的服务器IP\n'
}

print_firewall_hint() {
    cat <<EOF

防火墙/安全组：
  远程客户端只需要访问玩家端口：
    TCP $GAME1_CLIENT_PORT
    TCP $GAME2_CLIENT_PORT

  云服务器还需要在云厂商安全组里放行这两个 TCP 端口。
  如果本机使用 ufw，可执行：
    sudo ufw allow $GAME1_CLIENT_PORT/tcp
    sudo ufw allow $GAME2_CLIENT_PORT/tcp

  如果本机使用 firewalld，可执行：
    sudo firewall-cmd --permanent --add-port=$GAME1_CLIENT_PORT/tcp
    sudo firewall-cmd --permanent --add-port=$GAME2_CLIENT_PORT/tcp
    sudo firewall-cmd --reload

  不建议对公网开放内部端口：
    game intra: $GAME1_INTRA_PORT / $GAME2_INTRA_PORT
    inter_server: $INTER_PORT
    dbcache_server: $DBCACHE_PORT
    MySQL: $MYSQL_PORT
    Redis: $REDIS_PORT
EOF
}

print_client_info() {
    local ip
    ip="$(detect_server_ip)"
    [[ -n "$ip" ]] || ip="你的服务器IP"

    cat <<EOF

==================== 远程客户端连接配置 ====================

服务端监听：
  game1 玩家端口：0.0.0.0:$GAME1_CLIENT_PORT
  game2 玩家端口：0.0.0.0:$GAME2_CLIENT_PORT

远程客户端连接方式：
  文本客户端：
    ./bin/game_client --host $ip --port $GAME1_CLIENT_PORT --login alice
    ./bin/game_client --host $ip --port $GAME2_CLIENT_PORT --login bob

  JSON 客户端：
    ./bin/plain_json_client --host $ip --port $GAME1_CLIENT_PORT --login alice --list
    ./bin/plain_json_client --host $ip --port $GAME2_CLIENT_PORT --login bob --list

  Unity / 其他客户端：
    Host = $ip
    Port = $GAME1_CLIENT_PORT 或 $GAME2_CLIENT_PORT
    协议 = TCP，每条消息以换行符 \n 结尾

常用 JSON 登录包：
  {"cmd":"login","name":"alice"}

常用 JSON 查询玩家列表：
  {"cmd":"list_players","offset":0,"limit":10}

日志位置：
  $DEMO_DIR/data/logs/dbcache.log
  $DEMO_DIR/data/logs/inter.log
  $DEMO_DIR/data/logs/game1.log
  $DEMO_DIR/data/logs/game2.log

============================================================
EOF
    print_firewall_hint
}

main() {
    parse_args "$@"

    case "$ACTION" in
        help|-h|--help)
            usage
            ;;
        deps)
            install_deps
            ;;
        clone)
            clone_or_update_repo
            ;;
        build)
            build_demo
            ;;
        start)
            start_demo
            ;;
        stop)
            stop_demo
            ;;
        restart)
            stop_demo
            start_demo
            ;;
        status)
            status_demo
            ;;
        test)
            run_test
            ;;
        client-info)
            print_client_info
            ;;
        all)
            if [[ "$INSTALL_DEPS" == "1" ]]; then
                install_deps
            fi
            clone_or_update_repo
            build_demo
            start_demo
            ;;
        *)
            die "未知动作：$ACTION。使用 ./deploy_linux.sh help 查看用法。"
            ;;
    esac
}

main "$@"
