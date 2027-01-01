#include "util/Log.h"

#include <iostream>
#include <mutex>

#include "util/Time.h"

namespace cowboy {
namespace {

std::mutex g_mutex;
LogLevel g_level = LogLevel::kInfo;

const char* level_tag(LogLevel level) {
  switch (level) {
    case LogLevel::kDebug:
      return "DEBUG";
    case LogLevel::kInfo:
      return "INFO ";
    case LogLevel::kWarn:
      return "WARN ";
    case LogLevel::kError:
      return "ERROR";
  }
  return "?????";
}

void emit(LogLevel level, const std::string& msg) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (static_cast<int>(level) < static_cast<int>(g_level)) return;
  std::cout << format_local(epoch_ms()) << " [" << level_tag(level) << "] " << msg
            << std::endl;
}

}  // namespace

void set_log_level(LogLevel level) { g_level = level; }

void log_debug(const std::string& msg) { emit(LogLevel::kDebug, msg); }
void log_info(const std::string& msg) { emit(LogLevel::kInfo, msg); }
void log_warn(const std::string& msg) { emit(LogLevel::kWarn, msg); }
void log_error(const std::string& msg) { emit(LogLevel::kError, msg); }

}  // namespace cowboy
