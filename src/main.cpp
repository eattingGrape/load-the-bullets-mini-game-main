#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "app/Application.h"
#include "config/Config.h"
#include "db/DbService.h"
#include "net/HttpServer.h"
#include "net/WsServer.h"
#include "util/Log.h"
#include "util/Time.h"

namespace {

namespace asio = boost::asio;

constexpr std::size_t kMaxMessageBytes = 64 * 1024;
constexpr const char* kBindAddress = "0.0.0.0";

std::string resolve_web_root(const std::string& configured) {
  std::error_code ec;
  const std::filesystem::path root =
      std::filesystem::weakly_canonical(std::filesystem::absolute(configured, ec), ec);
  if (ec) return {};
  if (!std::filesystem::is_directory(root, ec)) return {};
  if (!std::filesystem::exists(root / "index.html", ec)) return {};
  return root.string();
}

}  // namespace

int main() {
  using namespace cowboy;

  Config cfg;
  std::string err;
  if (!Config::from_env(cfg, err)) {
    log_error("配置错误: " + err);
    return 1;
  }
  log_info("配置: " + cfg.describe());

  const std::string web_root = resolve_web_root(cfg.web_root);
  if (web_root.empty()) {
    log_error("COWBOY_WEB_ROOT 无效或缺少 index.html: " + cfg.web_root);
    return 1;
  }
  log_info("静态目录: " + web_root);

  if (!db::check_ready(cfg, err)) {
    log_error("MySQL 启动检查失败: " + err);
    log_error("请确认 MySQL 已启动、数据库与表已按 sql/schema.sql 初始化。");
    return 1;
  }

  asio::io_context ioc;
  db::DbService db(cfg, 2);
  if (!db.start(err)) {
    log_error("数据库工作线程启动失败: " + err);
    return 1;
  }

  std::shared_ptr<net::HttpServer> http;
  std::shared_ptr<net::WsServer> ws;
  std::shared_ptr<app::Application> application;
  try {
    application = std::make_shared<app::Application>(ioc, db);
    http = std::make_shared<net::HttpServer>(ioc, kBindAddress, cfg.http_port, cfg.ws_port,
                                             web_root);
    ws = std::make_shared<net::WsServer>(ioc, kBindAddress, cfg.ws_port, kMaxMessageBytes);
  } catch (const std::exception& ex) {
    log_error(std::string("监听失败: ") + ex.what());
    db.stop();
    return 1;
  }

  std::weak_ptr<app::Application> weak_app = application;
  ws->set_message_handler([weak_app](net::WsSession& session, std::string text) {
    if (auto app = weak_app.lock()) {
      app->handle_message(session.shared_from_this(), std::move(text));
    }
  });
  ws->set_close_handler([weak_app](net::WsSession::Ptr session, std::string reason) {
    if (auto app = weak_app.lock()) app->handle_close(std::move(session), std::move(reason));
  });

  std::string start_err;
  if (!http->start(start_err)) {
    log_error("HTTP 启动失败: " + start_err);
    db.stop();
    return 1;
  }
  ws->start();

  asio::signal_set signals(ioc, SIGINT, SIGTERM);
  signals.async_wait([http, ws, application, &ioc](const boost::system::error_code& ec, int signo) {
    if (ec) return;
    log_info("收到信号 " + std::to_string(signo) + "，正在关闭");
    application->stop();
    http->stop();
    ws->stop();
    // 空闲 HTTP 半连接没有业务定时器，stop 保证其不能让进程永久挂起。
    ioc.stop();
  });

  const unsigned int thread_count =
      std::max<unsigned int>(4, std::thread::hardware_concurrency());
  std::vector<std::thread> threads;
  threads.reserve(thread_count);
  for (unsigned int i = 0; i < thread_count; ++i) {
    threads.emplace_back([&ioc]() { ioc.run(); });
  }

  log_info("ready http=0.0.0.0:" + std::to_string(cfg.http_port) + " ws=0.0.0.0:" +
           std::to_string(cfg.ws_port) + " threads=" + std::to_string(thread_count));

  for (auto& thread : threads) thread.join();
  application.reset();
  ws.reset();
  http.reset();
  db.stop();
  log_info("已退出");
  return 0;
}
