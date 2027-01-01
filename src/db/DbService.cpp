#include "db/DbService.h"

#include <memory>
#include <mutex>

#include "util/Log.h"

namespace cowboy::db {
namespace {

struct MysqlCloser {
  void operator()(MYSQL* handle) const {
    if (handle != nullptr) mysql_close(handle);
  }
};

using MysqlPtr = std::unique_ptr<MYSQL, MysqlCloser>;

// mysql_library_init 必须在使用任何 C API 之前调用一次。
void ensure_library_initialized() {
  static std::once_flag flag;
  std::call_once(flag, []() {
    if (mysql_library_init(0, nullptr, nullptr) != 0) {
      log_error("mysql_library_init 失败");
    }
  });
}

MYSQL* connect_and_select(const Config& cfg, std::string& err) {
  MysqlPtr conn(mysql_init(nullptr));
  if (!conn) {
    err = "mysql_init 失败（内存不足？）";
    return nullptr;
  }

  unsigned int timeout_sec = 5;
  mysql_options(conn.get(), MYSQL_OPT_CONNECT_TIMEOUT, &timeout_sec);
  mysql_options(conn.get(), MYSQL_SET_CHARSET_NAME, "utf8mb4");

  if (mysql_real_connect(conn.get(), cfg.mysql_host.c_str(), cfg.mysql_user.c_str(),
                         cfg.mysql_password.c_str(), cfg.mysql_db.c_str(), cfg.mysql_port,
                         nullptr, 0) == nullptr) {
    err = "连接 MySQL 失败: " + std::string(mysql_error(conn.get()));
    return nullptr;
  }
  return conn.release();
}

bool table_exists(MYSQL* conn, const std::string& table, std::string& err) {
  const std::string query = "SELECT 1 FROM `" + table + "` LIMIT 1";
  if (mysql_real_query(conn, query.c_str(), query.size()) != 0) {
    err = "查询表 " + table + " 失败: " + mysql_error(conn);
    return false;
  }
  MYSQL_RES* res = mysql_store_result(conn);
  if (res != nullptr) mysql_free_result(res);
  return true;
}

}  // namespace

bool check_ready(const Config& cfg, std::string& err) {
  ensure_library_initialized();

  MysqlPtr conn(connect_and_select(cfg, err));
  if (!conn) return false;
  if (!table_exists(conn.get(), "users", err)) return false;
  if (!table_exists(conn.get(), "leaderboard_wins", err)) return false;
  return true;
}

DbService::DbService(const Config& cfg, std::size_t worker_count)
    : cfg_(cfg), worker_count_(worker_count == 0 ? 1 : worker_count) {}

DbService::~DbService() { stop(); }

MYSQL* DbService::open_connection(std::string& err) const {
  return connect_and_select(cfg_, err);
}

bool DbService::start(std::string& err) {
  ensure_library_initialized();
  if (!workers_.empty()) return true;

  // 连接先建好，失败可以在启动阶段干净地报错退出。
  connections_.assign(worker_count_, nullptr);
  for (std::size_t i = 0; i < worker_count_; ++i) {
    connections_[i] = open_connection(err);
    if (connections_[i] == nullptr) {
      for (MYSQL* conn : connections_) {
        if (conn != nullptr) mysql_close(conn);
      }
      connections_.clear();
      return false;
    }
  }

  stopping_ = false;
  workers_.reserve(worker_count_);
  for (std::size_t i = 0; i < worker_count_; ++i) {
    workers_.emplace_back([this, i]() { worker_loop(i); });
  }
  log_info("数据库工作线程池已启动: " + std::to_string(worker_count_) + " 线程");
  return true;
}

void DbService::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    stopping_ = true;
    queue_.clear();
  }
  cv_.notify_all();
  for (auto& worker : workers_) {
    if (worker.joinable()) worker.join();
  }
  workers_.clear();

  for (MYSQL* conn : connections_) {
    if (conn != nullptr) mysql_close(conn);
  }
  connections_.clear();
}

void DbService::post(Task task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {
      // 已关闭时静默丢弃会让等待回调的调用方永久挂起，必须留下痕迹。
      log_warn("数据库已关闭，任务被丢弃");
      return;
    }
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
}

void DbService::worker_loop(std::size_t index) {
  mysql_thread_init();
  MYSQL* conn = connections_[index];

  while (true) {
    Task task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_ && queue_.empty()) break;
      task = std::move(queue_.front());
      queue_.pop_front();
    }

    try {
      task(conn);
    } catch (const std::exception& ex) {
      log_error(std::string("数据库任务异常: ") + ex.what());
    } catch (...) {
      log_error("数据库任务抛出未知异常");
    }
  }

  mysql_thread_end();
}

}  // namespace cowboy::db
