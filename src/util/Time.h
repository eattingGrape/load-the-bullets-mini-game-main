#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace cowboy {

using SteadyClock = std::chrono::steady_clock;

// 服务器 epoch 毫秒（UTC 绝对时间），用于下发 deadline_ms / server_time_ms。
int64_t epoch_ms();

// 把 epoch 毫秒格式化为 Asia/Shanghai 的 "YYYY-MM-DD"。
// 中国无夏令时，固定 +08:00，因此不依赖进程时区设置（满足 §6.2 "不依赖 MySQL 时区"）。
std::string shanghai_date(int64_t epoch_ms_value);

// 把 epoch 毫秒格式化为 Asia/Shanghai 的 "YYYY-MM-DD HH:MM:SS"，仅用于日志。
std::string format_local(int64_t epoch_ms_value);

}  // namespace cowboy
