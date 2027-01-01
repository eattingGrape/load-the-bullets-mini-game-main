#include "util/Time.h"

#include <cstdio>
#include <ctime>

namespace cowboy {
namespace {

constexpr int64_t kShanghaiOffsetSeconds = 8 * 3600;

std::tm shanghai_tm(int64_t epoch_ms_value) {
  std::time_t seconds =
      static_cast<std::time_t>(epoch_ms_value / 1000) + kShanghaiOffsetSeconds;
  std::tm out{};
  gmtime_r(&seconds, &out);  // 先搬到固定偏移后的 UTC，再按 UTC 读字段
  return out;
}

}  // namespace

int64_t epoch_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string shanghai_date(int64_t epoch_ms_value) {
  std::tm tm = shanghai_tm(epoch_ms_value);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday);
  return std::string(buf);
}

std::string format_local(int64_t epoch_ms_value) {
  std::tm tm = shanghai_tm(epoch_ms_value);
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                tm.tm_min, tm.tm_sec);
  return std::string(buf);
}

}  // namespace cowboy
