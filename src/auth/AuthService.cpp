#include "auth/AuthService.h"

#include <cctype>

#include "db/UserRepository.h"
#include "util/Crypto.h"

namespace cowboy::auth {
namespace {

AuthResult make_error(AuthError error, std::string message) {
  AuthResult result;
  result.error = error;
  result.message = std::move(message);
  return result;
}

}  // namespace

std::size_t utf8_code_point_count(const std::string& text) {
  std::size_t count = 0;
  for (unsigned char c : text) {
    if ((c & 0xC0) != 0x80) ++count;  // 跳过续字节
  }
  return count;
}

bool valid_username(const std::string& username) {
  if (username.size() < 3 || username.size() > 20) return false;
  for (unsigned char c : username) {
    const bool ok = std::isalnum(c) != 0 || c == '_';
    if (!ok) return false;
  }
  return true;
}

bool valid_password(const std::string& password) { return password.size() >= 6; }

bool valid_display_name(const std::string& name) {
  const std::size_t count = utf8_code_point_count(name);
  return count >= 1 && count <= 20;
}

void AuthService::register_user(boost::asio::any_io_executor executor,
                                std::string username, std::string password,
                                std::string display_name,
                                std::function<void(AuthResult)> done) {
  if (!valid_username(username)) {
    db::deliver(executor, std::move(done),
                make_error(AuthError::kInvalidUsername, "用户名需为 3-20 位字母/数字/下划线"));
    return;
  }
  if (!valid_password(password)) {
    db::deliver(executor, std::move(done),
                make_error(AuthError::kInvalidPassword, "密码至少 6 位"));
    return;
  }
  if (display_name.empty()) display_name = username;
  if (!valid_display_name(display_name)) {
    db::deliver(executor, std::move(done),
                make_error(AuthError::kInvalidName, "昵称需为 1-20 个字符"));
    return;
  }

  db_.post([executor, username = std::move(username), password = std::move(password),
            display_name = std::move(display_name), done = std::move(done)](
               MYSQL* conn) mutable {
    // PBKDF2 在 DB 工作线程执行，绝不占用 io_context 线程。
    const std::string hash = crypto::make_password_hash(password);
    if (hash.empty()) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kDbError, "密码哈希计算失败"));
      return;
    }

    const db::UserWrite write =
        db::UserRepository::create(conn, username, display_name, hash);
    if (write.error == db::UserError::kDuplicateUsername) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kDuplicateUsername, "用户名已存在"));
      return;
    }
    if (write.error != db::UserError::kOk) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kDbError, "注册失败: " + write.message));
      return;
    }

    AuthResult result;
    result.pid = write.id;
    result.name = display_name;
    db::deliver(executor, std::move(done), std::move(result));
  });
}

void AuthService::login(boost::asio::any_io_executor executor, std::string username,
                        std::string password, std::function<void(AuthResult)> done) {
  if (username.empty() || password.empty()) {
    db::deliver(executor, std::move(done),
                make_error(AuthError::kBadCredentials, "用户名或密码错误"));
    return;
  }

  db_.post([executor, username = std::move(username), password = std::move(password),
            done = std::move(done)](MYSQL* conn) mutable {
    const db::UserLookup lookup = db::UserRepository::find_by_username(conn, username);
    if (lookup.error != db::UserError::kOk) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kDbError, "登录失败: " + lookup.message));
      return;
    }
    if (!lookup.found || !crypto::verify_password(password, lookup.user.password_hash)) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kBadCredentials, "用户名或密码错误"));
      return;
    }

    AuthResult result;
    result.pid = lookup.user.id;
    result.name = lookup.user.display_name;
    db::deliver(executor, std::move(done), std::move(result));
  });
}

void AuthService::rename(boost::asio::any_io_executor executor, int64_t pid,
                         std::string name, std::function<void(AuthResult)> done) {
  if (!valid_display_name(name)) {
    db::deliver(executor, std::move(done),
                make_error(AuthError::kInvalidName, "昵称需为 1-20 个字符"));
    return;
  }

  db_.post([executor, pid, name = std::move(name),
            done = std::move(done)](MYSQL* conn) mutable {
    const db::UserWrite write = db::UserRepository::update_display_name(conn, pid, name);
    if (write.error != db::UserError::kOk) {
      db::deliver(executor, std::move(done),
                  make_error(AuthError::kDbError, "改名失败: " + write.message));
      return;
    }

    AuthResult result;
    result.pid = pid;
    result.name = name;
    db::deliver(executor, std::move(done), std::move(result));
  });
}

}  // namespace cowboy::auth
