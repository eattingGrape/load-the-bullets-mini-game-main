#!/usr/bin/env bash
# 开发环境数据库初始化（幂等，可重复执行）。
#
# 用法：
#   sudo bash sql/init_dev.sh
#   COWBOY_DB_PASSWORD='你的密码' sudo -E bash sql/init_dev.sh
#
# Ubuntu 上 MySQL 的 root 走 auth_socket，因此本脚本必须以 sudo 运行。
# 脚本会同时生成 env.dev.sh（已加入 .gitignore），供后续 source 使用。
set -euo pipefail

DB_NAME="${COWBOY_DB_NAME:-cowboy}"
DB_USER="${COWBOY_DB_USER:-cowboy}"
DB_PASSWORD="${COWBOY_DB_PASSWORD:-Cowboy#Dev2026}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
ENV_FILE="${PROJECT_DIR}/env.dev.sh"

if [ "$(id -u)" -ne 0 ]; then
  echo "请用 sudo 运行：sudo bash sql/init_dev.sh" >&2
  exit 1
fi

if [ "${DB_PASSWORD}" = "Cowboy#Dev2026" ]; then
  echo "提示：正在使用脚手架默认密码。演示前请用 COWBOY_DB_PASSWORD 指定自己的密码。" >&2
fi

echo "==> 1/4 创建数据库 ${DB_NAME}"
mysql -e "CREATE DATABASE IF NOT EXISTS \`${DB_NAME}\` CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;"

echo "==> 2/4 导入表结构"
mysql "${DB_NAME}" < "${SCRIPT_DIR}/schema.sql"

echo "==> 3/4 创建应用账号 ${DB_USER}"
# 连接 127.0.0.1 时 MySQL 会反解成 localhost，因此账号 host 用 localhost。
mysql -e "CREATE USER IF NOT EXISTS '${DB_USER}'@'localhost' IDENTIFIED BY '${DB_PASSWORD}';"
mysql -e "ALTER USER '${DB_USER}'@'localhost' IDENTIFIED BY '${DB_PASSWORD}';"
mysql -e "GRANT ALL PRIVILEGES ON \`${DB_NAME}\`.* TO '${DB_USER}'@'localhost';"
mysql -e "FLUSH PRIVILEGES;"

echo "==> 4/4 校验"
mysql -e "SELECT user, host, plugin FROM mysql.user WHERE user='${DB_USER}';"
mysql "${DB_NAME}" -e "SHOW TABLES;"

# env.dev.sh 里有密码，加入 .gitignore，不进版本库。
cat > "${ENV_FILE}" <<EOF
export MYSQL_HOST=127.0.0.1
export MYSQL_PORT=3306
export MYSQL_USER=${DB_USER}
export MYSQL_PASSWORD='${DB_PASSWORD}'
export MYSQL_DB=${DB_NAME}
export COWBOY_HTTP_PORT=8080
export COWBOY_WS_PORT=8888
export COWBOY_WEB_ROOT=web
EOF
chown "${SUDO_USER:-root}":"${SUDO_USER:-root}" "${ENV_FILE}" 2>/dev/null || true
chmod 600 "${ENV_FILE}"

echo
echo "完成。以下两种方式启动服务器："
echo "  source ${ENV_FILE} && ./build/cowboy_server"
echo "  或直接：mysql -h 127.0.0.1 -u ${DB_USER} -p'${DB_PASSWORD}' -e 'USE ${DB_NAME}; SHOW TABLES;'"
