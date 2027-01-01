#pragma once

#include <mysql/mysql.h>

#include <cstring>
#include <string>

namespace cowboy::db {

// 极简预处理语句包装：所有 SQL 都必须走这里，禁止字符串拼接参数（§9.5 防注入）。
class Statement {
 public:
  Statement(MYSQL* conn, const char* sql) : conn_(conn) {
    stmt_ = mysql_stmt_init(conn);
    if (stmt_ == nullptr) {
      error_ = "mysql_stmt_init 失败";
      return;
    }
    const auto length = static_cast<unsigned long>(std::strlen(sql));
    if (mysql_stmt_prepare(stmt_, sql, length) != 0) {
      error_ = mysql_stmt_error(stmt_);
      mysql_stmt_close(stmt_);
      stmt_ = nullptr;
    }
  }

  ~Statement() {
    if (stmt_ != nullptr) mysql_stmt_close(stmt_);
  }

  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  bool ok() const { return stmt_ != nullptr; }
  const std::string& error() const { return error_; }
  MYSQL_STMT* raw() const { return stmt_; }

  bool bind_params(MYSQL_BIND* params, unsigned long count) {
    if (stmt_ == nullptr) return false;
    if (mysql_stmt_bind_param(stmt_, params) != 0) {
      error_ = mysql_stmt_error(stmt_);
      return false;
    }
    (void)count;
    return true;
  }

  bool execute() {
    if (stmt_ == nullptr) return false;
    if (mysql_stmt_execute(stmt_) != 0) {
      error_ = mysql_stmt_error(stmt_);
      return false;
    }
    return true;
  }

  bool bind_result(MYSQL_BIND* result) {
    if (stmt_ == nullptr) return false;
    if (mysql_stmt_bind_result(stmt_, result) != 0) {
      error_ = mysql_stmt_error(stmt_);
      return false;
    }
    return true;
  }

  int fetch() {
    if (stmt_ == nullptr) return 1;
    return mysql_stmt_fetch(stmt_);
  }

  unsigned int error_number() const { return stmt_ == nullptr ? 0 : mysql_stmt_errno(stmt_); }

 private:
  MYSQL* conn_{nullptr};
  MYSQL_STMT* stmt_{nullptr};
  std::string error_;
};

}  // namespace cowboy::db
