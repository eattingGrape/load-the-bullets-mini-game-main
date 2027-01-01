#pragma once

#include <string>

namespace cowboy {

enum class LogLevel { kDebug = 0, kInfo = 1, kWarn = 2, kError = 3 };

// 全局日志级别，默认 kInfo。低于该级别的日志不输出。
void set_log_level(LogLevel level);

void log_debug(const std::string& msg);
void log_info(const std::string& msg);
void log_warn(const std::string& msg);
void log_error(const std::string& msg);

}  // namespace cowboy
