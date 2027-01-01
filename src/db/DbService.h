#pragma once

#include <mysql/mysql.h>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/post.hpp>

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "config/Config.h"

namespace cowboy::db {

// 启动门禁（§3.4 / AC-19）：连接 MySQL 并确认 users / leaderboard_wins 存在。
// 任何一步失败都返回 false，调用方必须终止进程并返回非零退出码。
bool check_ready(const Config& cfg, std::string& err);

// 把耗时操作（SQL、PBKDF2）放到独立工作线程池执行，结果 post 回调用方执行器，
// 避免阻塞 io_context（§9.3）。
class DbService {
 public:
  // 任务在工作线程执行，参数是本线程独占的 MySQL 连接。
  // 纯 CPU 任务（例如密码哈希）可以忽略该参数。
  using Task = std::function<void(MYSQL*)>;

  DbService(const Config& cfg, std::size_t worker_count = 2);
  ~DbService();

  DbService(const DbService&) = delete;
  DbService& operator=(const DbService&) = delete;

  bool start(std::string& err);
  void stop();

  void post(Task task);

 private:
  void worker_loop(std::size_t index);
  MYSQL* open_connection(std::string& err) const;

  Config cfg_;
  std::size_t worker_count_;
  std::vector<std::thread> workers_;
  std::vector<MYSQL*> connections_;
  std::deque<Task> queue_;
  std::mutex mutex_;
  std::condition_variable cv_;
  bool stopping_{false};
};

// 把结果投递回调用方执行器（通常是连接的 strand）。
template <typename Handler, typename Result>
void deliver(boost::asio::any_io_executor executor, Handler handler, Result result) {
  boost::asio::post(
      executor,
      [handler = std::move(handler), result = std::move(result)]() mutable {
        handler(std::move(result));
      });
}

}  // namespace cowboy::db
