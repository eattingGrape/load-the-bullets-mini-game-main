

#!/usr/bin/env bash
# 西部牛仔一键启动脚本：载入数据库配置 → 需要时构建 → 检查端口 → 启动服务器与 natapp 内网穿透。
#
# 用法：
#   ./start.sh              正常启动（缺少可执行文件时自动构建，并启动 natapp 内网穿透）
#   ./start.sh --rebuild    强制重新构建后启动
#   ./start.sh --no-natapp  不启动 natapp 内网穿透
#   ./start.sh --help       查看说明
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

REBUILD=0
NATAPP_ENABLED=1
for arg in "$@"; do
  case "${arg}" in
    --rebuild) REBUILD=1 ;;
    --no-natapp) NATAPP_ENABLED=0 ;;
    -h|--help)
      sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "未知参数：${arg}（可用：--rebuild、--no-natapp、--help）" >&2
      exit 1
      ;;
  esac
done

step() { printf '\n\033[1;33m[%s]\033[0m %s\n' "$1" "$2"; }
ok() { printf '  \033[32m✓\033[0m %s\n' "$1"; }
bad() { printf '  \033[31m✗\033[0m %s\n' "$1" >&2; }

# ---------- 1. 数据库配置 ----------
step 1/4 "读取数据库配置"
if [ -f env.dev.sh ]; then
  # shellcheck disable=SC1091
  set -a
  . ./env.dev.sh
  set +a
  ok "已载入 env.dev.sh"
elif [ -n "${MYSQL_PASSWORD:-}" ]; then
  ok "使用当前终端里的 MYSQL_* 环境变量"
else
  bad "找不到 env.dev.sh，也没有 MYSQL_PASSWORD 环境变量"
  cat >&2 <<'EOF'

首次运行请先初始化数据库（只需一次，需要 sudo）：

    COWBOY_DB_PASSWORD='自定义密码' sudo -E bash sql/init_dev.sh

它会创建 cowboy 库、表和应用账号，并生成 env.dev.sh。
之后再执行 ./start.sh 即可。
EOF
  exit 1
fi

HTTP_PORT="${COWBOY_HTTP_PORT:-8080}"
WS_PORT="${COWBOY_WS_PORT:-8888}"
MYSQL_HOST="${MYSQL_HOST:-127.0.0.1}"
MYSQL_PORT="${MYSQL_PORT:-3306}"
export COWBOY_HTTP_PORT="${HTTP_PORT}"
export COWBOY_WS_PORT="${WS_PORT}"
export COWBOY_WEB_ROOT="${COWBOY_WEB_ROOT:-web}"

# ---------- 2. 构建 ----------
step 2/4 "检查可执行文件"
if [ "${REBUILD}" = 1 ] || [ ! -x build/cowboy_server ]; then
  echo "  正在构建（首次构建需要一两分钟）……"
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build -j"$(nproc)"
  ok "构建完成：build/cowboy_server"
else
  ok "已存在 build/cowboy_server（加 --rebuild 可强制重建）"
fi

# ---------- 3. 依赖检查 ----------
step 3/4 "检查端口与 MySQL"
port_open() { (exec 3<>"/dev/tcp/$1/$2") >/dev/null 2>&1; }

for port in "${HTTP_PORT}" "${WS_PORT}"; do
  if port_open 127.0.0.1 "${port}"; then
    bad "端口 ${port} 已被占用，先关掉占用它的进程再启动"
    command -v ss >/dev/null 2>&1 && ss -ltnp 2>/dev/null | grep -E ":${port}\b" || true
    exit 1
  fi
done
ok "HTTP ${HTTP_PORT} 与 WebSocket ${WS_PORT} 均空闲"

if ! port_open "${MYSQL_HOST}" "${MYSQL_PORT}"; then
  bad "${MYSQL_HOST}:${MYSQL_PORT} 连不上 MySQL"
  echo "  请启动数据库后重试：sudo systemctl start mysql" >&2
  exit 1
fi
ok "MySQL 可连接（${MYSQL_HOST}:${MYSQL_PORT}/${MYSQL_DB:-cowboy}）"

# ---------- 4. 启动 ----------
step 4/4 "启动服务器与内网穿透"
LAN_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
echo "  本机游戏页面：   http://127.0.0.1:${HTTP_PORT}"
if [ -n "${LAN_IP}" ]; then
  echo "  局域网/手机：    http://${LAN_IP}:${HTTP_PORT}"
fi
echo "  协议自检页面：   http://127.0.0.1:${HTTP_PORT}/selftest.html"
echo "  注意：${WS_PORT} 是 WebSocket 端口，用浏览器直接打开它会提示"
echo "        “Connection field is missing the upgrade token”，这是正常的。"

# ---------- natapp 内网穿透（随服务器启动，退出时清理） ----------
NATAPP_PID=""
SERVER_PID=""
cleanup() {
  if [ -n "${NATAPP_PID}" ] && kill -0 "${NATAPP_PID}" 2>/dev/null; then
    echo "  正在停止 natapp（PID ${NATAPP_PID}）…"
    kill "${NATAPP_PID}" 2>/dev/null || true
    wait "${NATAPP_PID}" 2>/dev/null || true
  fi
  NATAPP_PID=""
  if [ -n "${SERVER_PID}" ] && kill -0 "${SERVER_PID}" 2>/dev/null; then
    kill "${SERVER_PID}" 2>/dev/null || true
    wait "${SERVER_PID}" 2>/dev/null || true
  fi
  SERVER_PID=""
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

if [ "${NATAPP_ENABLED}" = 0 ]; then
  ok "已通过 --no-natapp 跳过内网穿透"
else
  NATAPP_DIR="${NATAPP_DIR:-$HOME/natapp}"
  NATAPP_BIN="${NATAPP_BIN:-${NATAPP_DIR}/natapp}"
  NATAPP_LOG="${NATAPP_LOG:-${NATAPP_DIR}/natapp.log}"
  natapp_url_from_log() {
    [ -f "${NATAPP_LOG}" ] || return 0
    local url
    url="$(sed -n 's/.*forwarding=\(https\?:\/\/[^[:space:]]*\).*/\1/p' "${NATAPP_LOG}" | tail -n 1)"
    if [ -z "${url}" ]; then
      url="$(sed -n 's/.*Tunnel established at \(https\?:\/\/[^[:space:]]*\).*/\1/p' "${NATAPP_LOG}" | tail -n 1)"
    fi
    printf '%s' "${url}"
  }
  if [ ! -x "${NATAPP_BIN}" ]; then
    bad "找不到可执行的 natapp：${NATAPP_BIN}，已跳过内网穿透"
  elif command -v pgrep >/dev/null 2>&1 && pgrep -x natapp >/dev/null 2>&1; then
    ok "检测到 natapp 已在运行，跳过启动"
    NATAPP_URL="$(natapp_url_from_log || true)"
    if [ -n "${NATAPP_URL}" ]; then
      echo "  公网地址：       ${NATAPP_URL}"
    fi
  else
    NATAPP_TOKEN="${NATAPP_AUTHTOKEN:-}"
    if [ -z "${NATAPP_TOKEN}" ] && [ -f "${NATAPP_DIR}/tunnels.json" ]; then
      NATAPP_TOKEN="$(sed -n 's/.*"authtoken"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "${NATAPP_DIR}/tunnels.json" | head -n 1)"
    fi
    if [ -z "${NATAPP_TOKEN}" ]; then
      bad "未找到 natapp authtoken（可设置 NATAPP_AUTHTOKEN 或检查 ${NATAPP_DIR}/tunnels.json），已跳过内网穿透"
    else
      "${NATAPP_BIN}" -authtoken="${NATAPP_TOKEN}" -log=stdout >"${NATAPP_LOG}" 2>&1 &
      NATAPP_PID=$!
      # 公网地址由 natapp 每次启动动态分配，等待日志出现后解析实际地址（tunnels.json 中的 forwarding 可能过期）
      NATAPP_URL=""
      for _ in {1..10}; do
        if ! kill -0 "${NATAPP_PID}" 2>/dev/null; then
          break
        fi
        NATAPP_URL="$(natapp_url_from_log || true)"
        if [ -n "${NATAPP_URL}" ]; then
          break
        fi
        sleep 1
      done
      if kill -0 "${NATAPP_PID}" 2>/dev/null; then
        ok "natapp 已启动（PID ${NATAPP_PID}，日志：${NATAPP_LOG}）"
        if [ -n "${NATAPP_URL}" ]; then
          echo "  公网地址：       ${NATAPP_URL}"
        else
          echo "  公网地址：       启动中，请稍后查看日志 ${NATAPP_LOG}"
        fi
      else
        bad "natapp 启动失败，最近日志："
        tail -n 10 "${NATAPP_LOG}" >&2 || true
        NATAPP_PID=""
      fi
    fi
  fi
fi

echo "  按 Ctrl+C 停止服务器与内网穿透。"
echo
./build/cowboy_server &
SERVER_PID=$!
wait "${SERVER_PID}"
