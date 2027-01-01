#pragma once

#include <mysql/mysql.h>

#include <cstdint>
#include <string>
#include <vector>

#include "game/Mode.h"

namespace cowboy::db {

struct LeaderboardEntry {
  int rank = 0;
  int64_t user_id = 0;
  std::string name;
  long long wins = 0;
};

struct LeaderboardResult {
  bool ok = false;
  std::string message;
  std::string date;  // 日榜为 YYYY-MM-DD；总榜为空串
  std::vector<LeaderboardEntry> entries;
};

struct WinWrite {
  bool ok = false;
  std::string message;
};

// 同步 SQL，只允许在 DbService 工作线程上调用。
// 只存用户表与胜场，不存击杀/对局明细（§6.2）。
class LeaderboardRepository {
 public:
  static WinWrite add_win(MYSQL* conn, int64_t user_id, GameMode mode,
                          const std::string& win_date);

  // 前 10 名；胜场降序、user_id 升序；同胜场同名次（1,1,3…）。
  static LeaderboardResult query(MYSQL* conn, GameMode mode, Period period,
                                 const std::string& win_date);
};

}  // namespace cowboy::db
