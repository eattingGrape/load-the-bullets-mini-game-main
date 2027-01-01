#pragma once

#include <boost/asio/any_io_executor.hpp>

#include <cstdint>
#include <functional>
#include <string>

#include "db/DbService.h"

namespace cowboy::auth {

enum class AuthError {
  kOk,
  kInvalidUsername,
  kInvalidPassword,
  kInvalidName,
  kDuplicateUsername,
  kBadCredentials,
  kDbError,
};

struct AuthResult {
  AuthError error = AuthError::kOk;
  std::string message;
  int64_t pid = 0;
  std::string name;
};

// §6.1 输入规则，导出以便单测与协议层复用。
bool valid_username(const std::string& username);
bool valid_password(const std::string& password);
bool valid_display_name(const std::string& name);  // 1-20 个 UTF-8 码点
std::size_t utf8_code_point_count(const std::string& text);

// 注册/登录/改名。PBKDF2 在工作线程执行，回调投递回调用方执行器（§9.3）。
// “同一账号只能一个活跃连接”由会话层负责，不在这里。
class AuthService {
 public:
  explicit AuthService(db::DbService& db) : db_(db) {}

  void register_user(boost::asio::any_io_executor executor, std::string username,
                     std::string password, std::string display_name,
                     std::function<void(AuthResult)> done);

  void login(boost::asio::any_io_executor executor, std::string username,
             std::string password, std::function<void(AuthResult)> done);

  void rename(boost::asio::any_io_executor executor, int64_t pid, std::string name,
              std::function<void(AuthResult)> done);

 private:
  db::DbService& db_;
};

}  // namespace cowboy::auth
