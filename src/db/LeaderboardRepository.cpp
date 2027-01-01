#include "db/LeaderboardRepository.h"

#include <cstring>

#include "db/Statement.h"

namespace cowboy::db {
namespace {

void bind_string(MYSQL_BIND& bind, const std::string& value, unsigned long& length) {
  std::memset(&bind, 0, sizeof(bind));
  length = static_cast<unsigned long>(value.size());
  bind.buffer_type = MYSQL_TYPE_STRING;
  bind.buffer = const_cast<char*>(value.data());
  bind.buffer_length = length;
  bind.length = &length;
}

// 必须绑定调用方变量的地址：绑到形参局部变量会在函数返回后悬垂。
void bind_int64(MYSQL_BIND& bind, int64_t& value) {
  std::memset(&bind, 0, sizeof(bind));
  bind.buffer_type = MYSQL_TYPE_LONGLONG;
  bind.buffer = &value;
  bind.is_unsigned = false;
}

// 同胜场同名次，后续名次跳过（1,1,3…），§6.2。
void assign_ranks(std::vector<LeaderboardEntry>& entries) {
  long long previous_wins = 0;
  int previous_rank = 0;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (i > 0 && entries[i].wins == previous_wins) {
      entries[i].rank = previous_rank;
    } else {
      entries[i].rank = static_cast<int>(i) + 1;
      previous_rank = entries[i].rank;
    }
    previous_wins = entries[i].wins;
  }
}

}  // namespace

WinWrite LeaderboardRepository::add_win(MYSQL* conn, int64_t user_id, GameMode mode,
                                        const std::string& win_date) {
  WinWrite result;
  Statement stmt(conn,
                 "INSERT INTO leaderboard_wins (user_id, mode, win_date, wins) "
                 "VALUES (?, ?, ?, 1) "
                 "ON DUPLICATE KEY UPDATE wins = wins + 1");
  if (!stmt.ok()) {
    result.ok = false;
    result.message = stmt.error();
    return result;
  }

  const std::string mode_text = mode_name(mode);
  MYSQL_BIND params[3];
  unsigned long mode_len = 0;
  unsigned long date_len = 0;
  bind_int64(params[0], user_id);
  bind_string(params[1], mode_text, mode_len);
  bind_string(params[2], win_date, date_len);

  if (!stmt.bind_params(params, 3) || !stmt.execute()) {
    result.ok = false;
    result.message = stmt.error();
    return result;
  }

  result.ok = true;
  return result;
}

LeaderboardResult LeaderboardRepository::query(MYSQL* conn, GameMode mode, Period period,
                                               const std::string& win_date) {
  LeaderboardResult result;
  const std::string mode_text = mode_name(mode);

  const char* sql =
      period == Period::kDaily
          ? "SELECT lw.user_id, u.display_name, lw.wins AS wins "
            "FROM leaderboard_wins lw JOIN users u ON u.id = lw.user_id "
            "WHERE lw.mode = ? AND lw.win_date = ? "
            "ORDER BY wins DESC, lw.user_id ASC LIMIT 10"
          : "SELECT lw.user_id, u.display_name, SUM(lw.wins) AS wins "
            "FROM leaderboard_wins lw JOIN users u ON u.id = lw.user_id "
            "WHERE lw.mode = ? "
            "GROUP BY lw.user_id, u.display_name "
            "ORDER BY wins DESC, lw.user_id ASC LIMIT 10";

  Statement stmt(conn, sql);
  if (!stmt.ok()) {
    result.ok = false;
    result.message = stmt.error();
    return result;
  }

  MYSQL_BIND params[2];
  unsigned long mode_len = 0;
  unsigned long date_len = 0;
  bind_string(params[0], mode_text, mode_len);
  bind_string(params[1], win_date, date_len);
  const unsigned long param_count = (period == Period::kDaily) ? 2 : 1;

  if (!stmt.bind_params(params, param_count) || !stmt.execute()) {
    result.ok = false;
    result.message = stmt.error();
    return result;
  }

  long long user_id = 0;
  char name_buf[256] = {0};
  unsigned long name_len = 0;
  long long wins = 0;
  bool is_null = false;
  bool is_error = false;

  MYSQL_BIND columns[3];
  std::memset(columns, 0, sizeof(columns));
  columns[0].buffer_type = MYSQL_TYPE_LONGLONG;
  columns[0].buffer = &user_id;
  columns[0].is_null = &is_null;
  columns[0].error = &is_error;

  columns[1].buffer_type = MYSQL_TYPE_STRING;
  columns[1].buffer = name_buf;
  columns[1].buffer_length = sizeof(name_buf);
  columns[1].length = &name_len;
  columns[1].is_null = &is_null;
  columns[1].error = &is_error;

  columns[2].buffer_type = MYSQL_TYPE_LONGLONG;
  columns[2].buffer = &wins;
  columns[2].is_null = &is_null;
  columns[2].error = &is_error;

  if (!stmt.bind_result(columns)) {
    result.ok = false;
    result.message = stmt.error();
    return result;
  }

  while (true) {
    const int fetched = stmt.fetch();
    if (fetched == MYSQL_NO_DATA) break;
    if (fetched != 0) {
      result.ok = false;
      result.message = stmt.error();
      return result;
    }
    LeaderboardEntry entry;
    entry.user_id = static_cast<int64_t>(user_id);
    entry.name.assign(name_buf, name_len);
    entry.wins = wins;
    result.entries.push_back(std::move(entry));
  }

  assign_ranks(result.entries);
  result.ok = true;
  result.date = (period == Period::kDaily) ? win_date : std::string();
  return result;
}

}  // namespace cowboy::db
