#pragma once

#include <mysql/mysql.h>

#include <cstdint>
#include <string>

namespace cowboy::db {

enum class UserError {
  kOk,
  kDuplicateUsername,
  kNotFound,
  kDbError,
};

struct UserRecord {
  int64_t id = 0;
  std::string username;
  std::string display_name;
  std::string password_hash;
};

struct UserLookup {
  UserError error = UserError::kOk;
  std::string message;
  bool found = false;
  UserRecord user;
};

struct UserWrite {
  UserError error = UserError::kOk;
  std::string message;
  int64_t id = 0;
};

// 同步 SQL，只允许在 DbService 工作线程上调用（每线程独占一个连接）。
// 异步边界由调用方用 DbService::post + deliver 负责。
class UserRepository {
 public:
  static UserWrite create(MYSQL* conn, const std::string& username,
                          const std::string& display_name,
                          const std::string& password_hash);

  static UserLookup find_by_username(MYSQL* conn, const std::string& username);

  static UserWrite update_display_name(MYSQL* conn, int64_t user_id,
                                       const std::string& display_name);
};

}  // namespace cowboy::db
