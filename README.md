# 西部牛仔（Cowboy Showdown）

一个由 **C++17 权威服务器 + 原生 HTML/CSS/JavaScript 客户端 + MySQL 8.x** 构成的 Web 实时对战游戏。支持双人三局两胜、3–10 人多人乱斗、双人随机匹配与直接人机、多人一键练习局、4 位房间码、人机、断线接管、观战和四类胜场榜。

> 开发者/维护者请先阅读 [`P8优化方案.md`](P8优化方案.md) **§0 游戏模式总览**：其中定义了双人与多人模式的最终语义、开局路径与硬规则，是避免理解偏差的关键。P8-1～P8-4 已于 2026-12-25/26 全部实施，多人随机匹配已移除。

## 1. 运行架构

- 同一 Linux C++ 进程监听：
  - HTTP `8080`：托管 `web/` 静态文件，并把 `GET /ws` 的 WebSocket 升级请求透传到本机 `8888`；
  - WebSocket `8888`：传输文档 §8 的 JSON 协议（仍可直接连接，测试使用）。
- 浏览器默认连接同源 `ws(s)://<当前访问域名>/ws`，因此只需对外暴露 `8080` 一个端口。
- 浏览器只负责输入和展示。动作有效性、弹药、死亡、比分、击杀和胜负全部由服务器计算。
- `io_context` 使用多线程；每连接、每房间分别使用 strand。
- 每连接使用发送队列，同一时间仅一个 `async_write`；消息上限 64 KiB。
- 服务器每 5 秒发送 WebSocket Ping，10 秒未收到 Pong 判定离线。
- MySQL 和 PBKDF2 在独立工作线程池执行，不阻塞网络 IO。

## 2. 依赖

建议 Ubuntu/Debian Linux：

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config \
  libboost-dev libmysqlclient-dev libssl-dev nlohmann-json3-dev \
  mysql-server python3
```

要求：

- CMake ≥ 3.16；
- 支持 C++17 的 GCC/Clang；
- Boost ≥ 1.74（Asio、Beast）；
- MySQL C API 或兼容 MariaDB Connector/C；
- OpenSSL；
- nlohmann/json；
- Python 3 仅用于测试脚本，不是服务器运行依赖。

## 3. 初始化 MySQL

### 方式 A：项目开发脚本

脚本会创建数据库、表和应用账号，并生成仅本机使用的 `env.dev.sh`：

```bash
COWBOY_DB_PASSWORD='请替换为独立开发密码' sudo -E bash sql/init_dev.sh
source env.dev.sh
```

`env.dev.sh` 含数据库密码，不应提交版本库或发送到公开位置。

### 方式 B：手工导入

```bash
mysql -u root -p < sql/schema.sql
export MYSQL_HOST=127.0.0.1
export MYSQL_PORT=3306
export MYSQL_USER=cowboy
export MYSQL_PASSWORD='你的密码'
export MYSQL_DB=cowboy
```

MySQL 是硬依赖。服务器启动会检查连接以及 `users`、`leaderboard_wins` 两张表；不可用或缺表时打印错误并以非零状态退出，不会降级运行。

## 4. 构建与启动（最简单的方式）

在项目根目录执行一条命令：

```bash
./start.sh
```

脚本会依次完成：读取 `env.dev.sh` → 缺少可执行文件时自动构建 → 检查 8080/8888 是否被占用、MySQL 是否可连 → 打印访问地址 → 启动服务器。按 `Ctrl+C` 停止。

首次运行若提示找不到 `env.dev.sh`，先执行一次初始化：

```bash
COWBOY_DB_PASSWORD='自定义密码' sudo -E bash sql/init_dev.sh
```

需要强制重新编译时：

```bash
./start.sh --rebuild
```

### 手动构建与启动（可选）

```bash
source env.dev.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/cowboy_server
```

启动日志出现 `ready` 后访问：

- 游戏：`http://127.0.0.1:8080`
- 协议自检：`http://127.0.0.1:8080/selftest.html`

局域网手机访问时，将 `127.0.0.1` 换成服务器局域网 IP，并放行 TCP 8080/8888。当前课程版本不带 TLS 证书，直连仍是 HTTP/WS。

### 内网穿透（单 URL 隧道）

游戏页面与 WebSocket 同源走 `/ws`，所以用 cloudflared / cpolar / natapp / ngrok 等单 URL 隧道时**只需映射 HTTP 端口 8080**，无需暴露 8888：

```bash
# 示例：cloudflared 快速隧道（其他工具映射 http://127.0.0.1:8080 即可）
cloudflared tunnel --url http://127.0.0.1:8080
```

公网为 HTTPS 时，页面自动改用 `wss://<公网域名>/ws`；隧道边缘提供 TLS，浏览器到隧道为加密连接。手机/外网直接用公网地址打开游戏页即可。

`./start.sh` 默认会自动启动本机 natapp（默认路径 `~/natapp/natapp`，可用 `NATAPP_DIR`/`NATAPP_BIN`/`NATAPP_LOG`/`NATAPP_AUTHTOKEN` 覆盖，`--no-natapp` 跳过）。natapp 免费隧道地址每次启动可能变化，脚本启动后最多等待 10 秒从 natapp 日志动态解析实际 `forwarding`/`Tunnel established at` 地址并打印，不再读取 `tunnels.json` 中可能过期的静态地址；脚本退出时会一并清理 natapp 与游戏服务器。

### 常见问题：`Connection field is missing the upgrade token`

看到这句话说明**用浏览器直接打开了 8888 端口**。8888 只接收 WebSocket（游戏页面经由 8080 的 `/ws` 自动转发到它），游戏页面请访问 **8080**。该提示不影响服务器运行，也不必修改代码。

可用环境变量：

| 变量 | 默认值 |
|---|---|
| `COWBOY_HTTP_PORT` | `8080` |
| `COWBOY_WS_PORT` | `8888` |
| `COWBOY_WEB_ROOT` | `web` |
| `MYSQL_HOST` | `127.0.0.1` |
| `MYSQL_PORT` | `3306` |
| `MYSQL_USER` | `root` |
| `MYSQL_PASSWORD` | 空 |
| `MYSQL_DB` | `cowboy` |

按 `Ctrl+C` 或发送 SIGTERM，服务器会停止监听、取消房间/匹配/心跳定时器并关闭活动连接。

## 5. 测试

配置好 MySQL 环境变量后运行：

```bash
ctest --test-dir build --output-on-failure
```

测试层次：

| 测试 | 内容 |
|---|---|
| `rules_test` | 5×5 判定表、弹药、双亡、多人互射判定、炸弹、同时结算和击杀归属 |
| `auth_test` | PBKDF2、随机盐、Base64、用户名/密码/昵称规则 |
| `db_test` | 用户仓储、胜场 upsert、日榜/总榜、排序和并列 |
| `protocol_test` | JSON 对象、消息类型、必填字段、ACK 与错误结构 |
| `bot_test` | 不同弹药下 Bot 动作与目标合法性 |
| `ws_protocol_integration.py` | 真实 WebSocket 帧、非法输入、64 KiB、Ping/Pong、10 连接、SIGTERM |
| `ws_game_integration.py` | 账号、房间、BO3、双亡、多人互射、观战、断线 AI、AI_LAST、计榜 |
| `ws_match_integration.py` | 双人 30 秒人机、双人直接人机、匹配中转人机、多人一键练习局、房间人机增删、满房替换与僵尸房间 |
| `ws_concurrency_integration.py` | 四个双人房同时完整 BO3，检查隔离和重复结算 |
| `http_security_integration.py` | 静态路径边界、Content-Type、HEAD、方法限制和空闲连接退出 |

测试客户端只使用 Python 标准库。数据库不可用时，需要数据库的 CTest 以 77 标记跳过；正式验收必须在 MySQL 可用时实际执行，不能把 SKIP 当作 PASS。

也可单独运行：

```bash
python3 tests/ws_game_integration.py ./build/cowboy_server .
python3 tests/ws_match_integration.py ./build/cowboy_server .
python3 tests/ws_concurrency_integration.py ./build/cowboy_server .
```

## 6. 玩法摘要

动作：`RELOAD`、`GUN`、`SHIELD`、`BOMB`、`SHIELD_BOMB`。

- 初始弹药 0，无上限；`RELOAD` 永远 +1。
- `GUN` 需至少 1 弹并消耗 1；`BOMB` 需至少 5 弹，释放后清空全部弹药。
- 无硬直。非法弹药动作兜底 `RELOAD`，非法目标兜底 `SHIELD`（不扣弹），均返回私密告警。
- 目标用 `pid` 标识：真人为正数，房间/练习局人机为负数（`-1,-2…`），双人匹配人机为 `0`；有无目标用独立标记判断，不按 `pid` 正负判断。
- 每轮 10 秒；首次提交锁定，超时未提交默认 `RELOAD`。
- `GUN→BOMB` 是 `BOTH`，`BOMB→GUN` 是 `KILL`。炸弹玩家只有被 `GUN` 瞄准时才因该交换死亡。
- 多人 `GUN` 只有**互射**（双方互为开枪目标）才双活；其余 `GUN` 命中即死。3 人及以上环形互射没有互射对 → 全死；`BOMB` 不参与互射判定。
- 双人 BO3 先胜 2 局；同轮双亡不计分，同 `set_no` 重打且弹药清零；一局结束后约 3 秒局间（居中卡片显示局号/双方昵称与比分/3 秒倒计时进度、弹药清空提示，顶部常驻比分与胜局点），普通轮次揭示持续 6 秒后进入下一轮。
- 每轮揭示会用逐条因果文案解释“谁对谁做了什么、结果如何、为什么死”（命中/被挡/互射/炸弹/同归于尽/兜底原因）；双人完整展示，多人默认只展示与你相关的结果、击杀摘要与炸弹全图结果（可展开查看本轮全部动作与目标）。
- 界面按“克制的西部电影感”统一：对战页四区（顶栏/决斗舞台/战报/动作 dock），双人左右对阵“你 / 对手”与弹丸点阵、多人自己置顶高亮；顶栏只保留一处局/轮与倒计时（最后 3 秒红色脉动），动作 dock 是自身弹药唯一文字读数；同一时刻只显示一条主提示（兜底告警 > 提交失败 > 已提交等待 > 预选提示 > 等待状态）；战报用纯 CSS 三段动效呈现并持续约 6 秒，支持 `prefers-reduced-motion` 降级；移动端每回合结算自动滚动到战报，新回合自动回到顶部。
- 多人乱斗中自己本轮阵亡时弹出「你已阵亡」通知，说明击杀者与死因（开枪命中 / 炸弹炸死 / 同归于尽）以及自己本轮动作与兜底原因；同局只弹一次，关闭后继续观战，若对局结束按钮显示「查看战果」。
- 回合揭示附带克制的本地音效（无外部网络请求）：仅播放与己方相关的装弹、开枪、炸弹、空防御、防到子弹、防御炸弹、被命中阵亡；`web/audio/` 中的七类本地样本（`音效/` 源文件 + 本地渲染固化的 `gun.wav`/`death.wav`/`block-bomb.wav`）优先播放，仅样本未加载或失败时用 WebAudio 合成兜底；己方阵亡时只播放阵亡音效（不叠加其他音效）；其余多个音效并发时全部保留并按优先级压低低优先级音量（开枪/炸弹/格挡 > 装弹 > 空防御）。
- 双人随机找到真人立即开始，30 秒无人进入人机三局两胜；也可直接点“直接对战人机”，或在等待页点“直接对战人机”。多人无随机匹配，只能建房、房间码加入或一键练习局（人数可选 3–10，人机数 = 人数 - 1）。
- 同一账号同一时间只允许一个活跃连接；新网页登录会顶掉旧连接并清理旧会话状态，旧页面回到登录页。
- 双人断线立即结束；多人断线后角色由人机接管，不能重连本局。
- 多人全灭或人机最后存活均无胜者，不写胜场。
- 没有再来一局；结算后返回大厅。

完整规则与协议以 [西部牛仔_最终开发文档.md](西部牛仔_最终开发文档.md) 为准。

## 7. 数据库与排行榜

只持久化：

1. `users`：用户名、展示昵称和 PBKDF2-HMAC-SHA256 密码哈希；
2. `leaderboard_wins`：用户、模式、Asia/Shanghai 自然日和整场胜场。

击杀、逐轮动作和对局历史不写 MySQL。密码不明文存储，SQL 使用预处理语句和参数绑定。

日榜按整场结束时应用计算的 Asia/Shanghai 日期统计；跨午夜以结束时刻为准。日榜和总榜均取前 10，胜场降序、`user_id` 升序显示；同胜场使用竞赛并列名次（如 `1,1,3`）。写入失败记录错误日志，不撤回已经发送的结算。

## 8. 目录

```text
src/app/        协议分发、在线账号、匹配与全局状态
src/game/       规则、房间、Bot、房间码和玩家状态
src/net/        HTTP、WebSocket、心跳与发送队列
src/protocol/   消息类型、JSON 校验与错误构造
src/auth/       注册、登录、改名
src/db/         MySQL 工作线程、用户和排行榜仓储
web/            原生 SPA、样式和协议自检页
sql/            schema 与开发数据库初始化脚本
tests/          C++ 单测和真实 WebSocket 集成测试
```

Web 客户端动态文本使用 `textContent`，不依赖外部 CDN，不提供对局重连或再来一局。

## 9. 浏览器验收与课程材料

可选 Playwright 验收会实际操作双浏览器 BO3、三浏览器多人目标/观战和精确 390×844 手机视口，并生成真实操作视频：

```bash
npm install --prefix /tmp/cowboy-webtest playwright
node /tmp/cowboy-webtest/node_modules/playwright/cli.js install chromium
NODE_PATH=/tmp/cowboy-webtest/node_modules node tests/ui_e2e.js
```

运行前需先启动游戏服务器。测试使用新账号，不修改服务器运行时代码；Playwright 原始临时视频位于 `/tmp/cowboy-ui-raw-video`。

课程材料位于 `deliverables/`：

- `西部牛仔_项目展示.pptx` / `西部牛仔_项目展示.pdf`：12 页 16:9，含每页演讲备注，覆盖应用背景、可解决问题、设计与实现、演示截图；
- `西部牛仔_项目演示.mp4` / `.webm`：1600×900、约 1 分 40 秒；含步骤字幕、WebSocket 实时帧侧栏、背景音乐与真实游戏音效同步；
- `showcase/`：最新界面截图；
- 历史材料：`西部牛仔_课程演示.pptx`、`双人BO3_真实操作演示.mp4/.webm`、`多人目标与观战_真实操作演示.mp4/.webm`、`手机端390px_真实操作演示.mp4/.webm`、`screenshots/`。

个人设计文档按课程要求由每名成员独立完成，不以团队 PPT 或共享开发文档替代。
