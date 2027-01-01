#include "db/UserRepository.h"

#include <cstring>

#include "db/Statement.h"

namespace cowboy::db {
namespace {

constexpr unsigned int kErDupEntry = 1062;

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

}  // namespace

UserWrite UserRepository::create(MYSQL* conn, const std::string& username,
                                 const std::string& display_name,
                                 const std::string& password_hash) {
  UserWrite result;
  Statement stmt(conn,
                 "INSERT INTO users (username, password_hash, display_name) "
                 "VALUES (?, ?, ?)");
  if (!stmt.ok()) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  MYSQL_BIND params[3];
  unsigned long username_len = 0;
  unsigned long hash_len = 0;
  unsigned long name_len = 0;
  bind_string(params[0], username, username_len);
  bind_string(params[1], password_hash, hash_len);
  bind_string(params[2], display_name, name_len);

  if (!stmt.bind_params(params, 3) || !stmt.execute()) {
    result.error = (stmt.error_number() == kErDupEntry) ? UserError::kDuplicateUsername
                                                        : UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  result.error = UserError::kOk;
  result.id = static_cast<int64_t>(mysql_stmt_insert_id(stmt.raw()));
  return result;
}

UserLookup UserRepository::find_by_username(MYSQL* conn, const std::string& username) {
  UserLookup result;
  Statement stmt(
      conn,
      "SELECT id, username, display_name, password_hash FROM users WHERE username = ?");
  if (!stmt.ok()) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  MYSQL_BIND params[1];
  unsigned long username_len = 0;
  bind_string(params[0], username, username_len);
  if (!stmt.bind_params(params, 1) || !stmt.execute()) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  long long id = 0;
  char username_buf[64] = {0};
  unsigned long username_buf_len = 0;
  char display_buf[256] = {0};
  unsigned long display_buf_len = 0;
  char hash_buf[256] = {0};
  unsigned long hash_buf_len = 0;
  bool is_null = false;
  bool is_error = false;

  MYSQL_BIND columns[4];
  std::memset(columns, 0, sizeof(columns));
  columns[0].buffer_type = MYSQL_TYPE_LONGLONG;
  columns[0].buffer = &id;
  columns[0].is_null = &is_null;
  columns[0].error = &is_error;

  columns[1].buffer_type = MYSQL_TYPE_STRING;
  columns[1].buffer = username_buf;
  columns[1].buffer_length = sizeof(username_buf);
  columns[1].length = &username_buf_len;
  columns[1].is_null = &is_null;
  columns[1].error = &is_error;

  columns[2].buffer_type = MYSQL_TYPE_STRING;
  columns[2].buffer = display_buf;
  columns[2].buffer_length = sizeof(display_buf);
  columns[2].length = &display_buf_len;
  columns[2].is_null = &is_null;
  columns[2].error = &is_error;

  columns[3].buffer_type = MYSQL_TYPE_STRING;
  columns[3].buffer = hash_buf;
  columns[3].buffer_length = sizeof(hash_buf);
  columns[3].length = &hash_buf_len;
  columns[3].is_null = &is_null;
  columns[3].error = &is_error;

  if (!stmt.bind_result(columns)) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  const int fetched = stmt.fetch();
  if (fetched == MYSQL_NO_DATA) {
    result.error = UserError::kOk;
    result.found = false;
    return result;
  }
  if (fetched != 0) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  result.found = true;
  result.user.id = static_cast<int64_t>(id);
  result.user.username.assign(username_buf, username_buf_len);
  result.user.display_name.assign(display_buf, display_buf_len);
  result.user.password_hash.assign(hash_buf, hash_buf_len);
  return result;
}

UserWrite UserRepository::update_display_name(MYSQL* conn, int64_t user_id,
                                              const std::string& display_name) {
  UserWrite result;
  Statement stmt(conn, "UPDATE users SET display_name = ? WHERE id = ?");
  if (!stmt.ok()) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  MYSQL_BIND params[2];
  unsigned long name_len = 0;
  bind_string(params[0], display_name, name_len);
  bind_int64(params[1], user_id);

  if (!stmt.bind_params(params, 2) || !stmt.execute()) {
    result.error = UserError::kDbError;
    result.message = stmt.error();
    return result;
  }

  result.error = UserError::kOk;
  result.id = user_id;
  return result;
}

}  // namespace cowboy::db
