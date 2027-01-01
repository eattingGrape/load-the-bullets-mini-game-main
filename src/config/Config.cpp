#include "config/Config.h"

#include <cstdlib>
#include <string>

namespace cowboy {
namespace {

std::string env_string(const char* key, const std::string& fallback) {
  const char* raw = std::getenv(key);
  if (raw == nullptr || *raw == '\0') return fallback;
  return std::string(raw);
}

bool env_port(const char* key, unsigned short fallback, unsigned short& out,
              std::string& err) {
  const char* raw = std::getenv(key);
  if (raw == nullptr || *raw == '\0') {
    out = fallback;
    return true;
  }
  try {
    const long value = std::stol(raw);
    if (value < 1 || value > 65535) {
      err = std::string(key) + " 超出合法端口范围 1-65535";
      return false;
    }
    out = static_cast<unsigned short>(value);
    return true;
  } catch (const std::exception&) {
    err = std::string(key) + " 不是合法整数: " + raw;
    return false;
  }
}

}  // namespace

bool Config::from_env(Config& out, std::string& err) {
  out = Config{};
  if (!env_port("COWBOY_HTTP_PORT", 8080, out.http_port, err)) return false;
  if (!env_port("COWBOY_WS_PORT", 8888, out.ws_port, err)) return false;
  if (!env_port("MYSQL_PORT", 3306, out.mysql_port, err)) return false;

  out.web_root = env_string("COWBOY_WEB_ROOT", "web");
  out.mysql_host = env_string("MYSQL_HOST", "127.0.0.1");
  out.mysql_user = env_string("MYSQL_USER", "root");
  out.mysql_password = env_string("MYSQL_PASSWORD", "");
  out.mysql_db = env_string("MYSQL_DB", "cowboy");

  if (out.http_port == out.ws_port) {
    err = "COWBOY_HTTP_PORT 与 COWBOY_WS_PORT 不能相同";
    return false;
  }
  return true;
}

std::string Config::describe() const {
  return "http_port=" + std::to_string(http_port) +
         " ws_port=" + std::to_string(ws_port) + " web_root=" + web_root +
         " mysql=" + mysql_user + "@" + mysql_host + ":" +
         std::to_string(mysql_port) + "/" + mysql_db;
}

}  // namespace cowboy
