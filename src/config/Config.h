#pragma once

#include <string>

namespace cowboy {

// 全部来自环境变量，见开发文档 §3.3。
struct Config {
  unsigned short http_port = 8080;
  unsigned short ws_port = 8888;
  std::string web_root = "web";

  std::string mysql_host = "127.0.0.1";
  unsigned short mysql_port = 3306;
  std::string mysql_user = "root";
  std::string mysql_password;
  std::string mysql_db = "cowboy";

  // 读取环境变量；出错时返回 false 并填充 err。
  static bool from_env(Config& out, std::string& err);

  // 用于日志输出，绝不包含密码。
  std::string describe() const;
};

}  // namespace cowboy
