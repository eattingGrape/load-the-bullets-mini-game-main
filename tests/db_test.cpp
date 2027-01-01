// T2 数据库集成测试：用户仓储、排行榜仓储、AuthService 端到端。
// 需要可用的 MySQL；连不上时以退出码 77 结束，ctest 记为 SKIP。
#include <mysql/mysql.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "auth/AuthService.h"
#include "config/Config.h"
#include "db/DbService.h"
#include "db/LeaderboardRepository.h"
#include "db/UserRepository.h"
#include "util/Crypto.h"
#include "util/Time.h"

namespace {

constexpr auto kWaitTimeout = std::chrono::seconds(5);

int g_checks = 0;
int g_failed = 0;

void section(const std::string& name) { std::cout << "\n== " << name << " ==" << std::endl; }

void check(bool ok, const std::string& label) {
  ++g_checks;
  if (!ok) {
    ++g_failed;
    std::cout << "  [FAIL] " << label << "\n";
  }
}

// 一个长期运行的 io_context 线程，避免每次异步调用都重启 run()。
class AsyncRunner {
 public:
  AsyncRunner()
      : guard_(boost::asio::make_work_guard(ioc_)),
        thread_([this]() { ioc_.run(); }) {}

  ~AsyncRunner() {
    guard_.reset();
    ioc_.stop();
    if (thread_.joinable()) thread_.join();
  }

  boost::asio::any_io_executor executor() { return ioc_.get_executor(); }

 private:
  boost::asio::io_context ioc_;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_;
  std::thread thread_;
};

// 在 DB 工作线程上同步执行任务；超时返回 false，避免测试挂死。
template <typename Task>
bool run_sync(cowboy::db::DbService& db, Task task) {
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;
  db.post([&](MYSQL* conn) {
    task(conn);
    {
      std::lock_guard<std::mutex> lock(mutex);
      done = true;
    }
    cv.notify_one();
  });
  std::unique_lock<std::mutex> lock(mutex);
  return cv.wait_for(lock, kWaitTimeout, [&]() { return done; });
}

// 发起一次异步调用并等待其回调；超时返回 false。
template <typename Result, typename Starter>
bool await_result(AsyncRunner& runner, Starter starter, Result& out) {
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;
  starter([&](Result value) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      out = std::move(value);
      done = true;
    }
    cv.notify_one();
  });
  std::unique_lock<std::mutex> lock(mutex);
  return cv.wait_for(lock, kWaitTimeout, [&]() { return done; });
}

std::string unique_suffix() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::to_string(now % 100000000);
}

}  // namespace

int main() {
  using namespace cowboy;

  Config cfg;
  std::string err;
  if (!Config::from_env(cfg, err)) {
    std::cout << "SKIP: 配置读取失败: " << err << "\n";
    return 77;
  }
  if (!db::check_ready(cfg, err)) {
    std::cout << "SKIP: MySQL 不可用: " << err << "\n";
    return 77;
  }

  db::DbService service(cfg, 2);
  if (!service.start(err)) {
    std::cout << "SKIP: 工作线程池启动失败: " << err << "\n";
    return 77;
  }

  AsyncRunner runner;
  const std::string suffix = unique_suffix();
  const std::string user_a = "ta" + suffix;
  const std::string user_b = "tb" + suffix;
  const std::string user_c = "tc" + suffix;
  const std::string today = shanghai_date(epoch_ms());

  int64_t id_a = 0;
  int64_t id_b = 0;
  int64_t id_c = 0;
  long long target_a = 1;
  long long target_b = 2;
  long long target_multi = 1;

  section("UserRepository 注册与查询");
  {
    const std::string hash = crypto::make_password_hash("pw_a_123456");
    check(hash.find("pw_a_123456") == std::string::npos, "哈希不含明文");

    db::UserWrite write;
    check(run_sync(service,
                   [&](MYSQL* conn) {
                     write = db::UserRepository::create(conn, user_a, "牛仔A", hash);
                   }),
          "创建用户任务在 5 秒内完成");
    check(write.error == db::UserError::kOk, "创建用户成功");
    check(write.id > 0, "返回自增 id");
    id_a = write.id;

    db::UserWrite duplicate;
    run_sync(service, [&](MYSQL* conn) {
      duplicate = db::UserRepository::create(conn, user_a, "重复", hash);
    });
    check(duplicate.error == db::UserError::kDuplicateUsername, "用户名唯一：重复注册被拒绝");

    db::UserLookup lookup;
    run_sync(service, [&](MYSQL* conn) {
      lookup = db::UserRepository::find_by_username(conn, user_a);
    });
    check(lookup.found, "按用户名查到记录");
    check(lookup.user.display_name == "牛仔A", "昵称正确（UTF-8）");
    check(lookup.user.password_hash == hash, "哈希按原样存取");

    db::UserLookup missing;
    run_sync(service, [&](MYSQL* conn) {
      missing = db::UserRepository::find_by_username(conn, "nobody_" + suffix);
    });
    check(missing.error == db::UserError::kOk && !missing.found, "查不到时 found=false 且无错误");
  }

  section("AuthService 注册/登录/改名");
  auth::AuthService auth(service);
  {
    auth::AuthResult result;
    const bool delivered = await_result<auth::AuthResult>(
        runner,
        [&](auto done) {
          auth.register_user(runner.executor(), user_b, "pw_b_123456", "牛仔B", done);
        },
        result);
    check(delivered, "注册回调通过执行器投递");
    check(result.error == auth::AuthError::kOk, "注册成功");
    check(result.pid > 0, "注册返回 pid");
    id_b = result.pid;
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner,
        [&](auto done) {
          auth.register_user(runner.executor(), user_b, "pw_b_123456", "牛仔B", done);
        },
        result);
    check(result.error == auth::AuthError::kDuplicateUsername, "重复用户名注册失败");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner,
        [&](auto done) { auth.login(runner.executor(), user_b, "pw_b_123456", done); },
        result);
    check(result.error == auth::AuthError::kOk, "正确密码登录成功");
    check(result.pid == id_b, "登录返回正确 pid");
    check(result.name == "牛仔B", "登录返回昵称");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner,
        [&](auto done) { auth.login(runner.executor(), user_b, "wrong_password", done); },
        result);
    check(result.error == auth::AuthError::kBadCredentials, "错误密码登录失败");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner,
        [&](auto done) {
          auth.login(runner.executor(), "ghost_" + suffix, "pw_b_123456", done);
        },
        result);
    check(result.error == auth::AuthError::kBadCredentials, "不存在的用户登录失败");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner, [&](auto done) { auth.rename(runner.executor(), id_b, "新昵称B", done); },
        result);
    check(result.error == auth::AuthError::kOk && result.name == "新昵称B", "改名成功");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner,
        [&](auto done) {
          auth.rename(runner.executor(), id_b, std::string(21, 'x'), done);
        },
        result);
    check(result.error == auth::AuthError::kInvalidName, "超长昵称被拒绝");
  }
  {
    auth::AuthResult result;
    await_result<auth::AuthResult>(
        runner, [&](auto done) { auth.rename(runner.executor(), id_b, "牛仔A", done); },
        result);
    check(result.error == auth::AuthError::kOk, "昵称可重名");
  }

  section("LeaderboardRepository 写入与查询");
  // 开发库可能已有其他真实用户。以当前榜首为基线，保证测试用户不依赖空库也能进入前10。
  {
    db::LeaderboardResult daily_before;
    db::LeaderboardResult total_before;
    db::LeaderboardResult multi_before;
    run_sync(service, [&](MYSQL* conn) {
      daily_before = db::LeaderboardRepository::query(conn, GameMode::kDuel, Period::kDaily, today);
      total_before = db::LeaderboardRepository::query(conn, GameMode::kDuel, Period::kTotal, "");
      multi_before = db::LeaderboardRepository::query(conn, GameMode::kMulti, Period::kDaily, today);
    });
    long long ceiling = 0;
    for (const auto& entry : daily_before.entries) ceiling = std::max(ceiling, entry.wins);
    for (const auto& entry : total_before.entries) ceiling = std::max(ceiling, entry.wins);
    target_a = ceiling + 1;
    target_b = ceiling + 2;
    long long multi_ceiling = 0;
    for (const auto& entry : multi_before.entries) multi_ceiling = std::max(multi_ceiling, entry.wins);
    target_multi = multi_ceiling + 1;
  }
  {
    db::WinWrite first;
    db::WinWrite second;
    db::WinWrite write_a;
    db::WinWrite write_multi;
    check(run_sync(service,
                   [&](MYSQL* conn) {
                     first = db::LeaderboardRepository::add_win(conn, id_b, GameMode::kDuel,
                                                                today);
                     second = db::LeaderboardRepository::add_win(conn, id_b, GameMode::kDuel,
                                                                 today);
                     for (long long i = 2; i < target_b; ++i) {
                       db::LeaderboardRepository::add_win(conn, id_b, GameMode::kDuel, today);
                     }
                     for (long long i = 0; i < target_a; ++i) {
                       write_a = db::LeaderboardRepository::add_win(conn, id_a, GameMode::kDuel,
                                                                    today);
                     }
                     for (long long i = 0; i < target_multi; ++i) {
                       write_multi = db::LeaderboardRepository::add_win(conn, id_a, GameMode::kMulti,
                                                                        today);
                     }
                   }),
          "胜场写入任务完成");
    check(first.ok && second.ok, "同一用户当日两次胜场写入成功（upsert 累加）");
    check(write_a.ok && write_multi.ok, "双人与多人分开写入");
  }
  {
    db::LeaderboardResult daily;
    check(run_sync(service,
                   [&](MYSQL* conn) {
                     daily = db::LeaderboardRepository::query(conn, GameMode::kDuel,
                                                              Period::kDaily, today);
                   }),
          "日榜查询任务完成");
    check(daily.ok, "双人日榜查询成功");
    check(daily.date == today, "日榜返回日期");

    long long wins_a = -1;
    long long wins_b = -1;
    for (const auto& entry : daily.entries) {
      if (entry.user_id == id_a) wins_a = entry.wins;
      if (entry.user_id == id_b) wins_b = entry.wins;
    }
    check(wins_a == target_a, "A 当日双人胜场符合写入次数");
    check(wins_b == target_b, "B 当日双人胜场 2");

    db::LeaderboardResult total;
    run_sync(service, [&](MYSQL* conn) {
      total = db::LeaderboardRepository::query(conn, GameMode::kDuel, Period::kTotal, "");
    });
    check(total.ok && total.date.empty(), "总榜查询成功且无日期");
    wins_b = -1;
    for (const auto& entry : total.entries) {
      if (entry.user_id == id_b) wins_b = entry.wins;
    }
    check(wins_b == target_b, "B 总榜胜场符合写入次数");

    db::LeaderboardResult multi;
    run_sync(service, [&](MYSQL* conn) {
      multi = db::LeaderboardRepository::query(conn, GameMode::kMulti, Period::kDaily, today);
    });
    long long multi_a = -1;
    for (const auto& entry : multi.entries) {
      if (entry.user_id == id_a) multi_a = entry.wins;
    }
    check(multi_a == target_multi, "多人胜场与双人分离统计");
  }

  section("并列名次（1,1,3）");
  {
    run_sync(service, [&](MYSQL* conn) {
      db::LeaderboardRepository::add_win(conn, id_a, GameMode::kDuel, today);  // A 再胜 1 次，与 B 持平
      const db::UserWrite write = db::UserRepository::create(
          conn, user_c, "牛仔C", crypto::make_password_hash("pw_c_123456"));
      id_c = write.id;
      for (long long i = 0; i < target_a; ++i) {
        db::LeaderboardRepository::add_win(conn, id_c, GameMode::kDuel, today);
      }
    });

    db::LeaderboardResult daily;
    run_sync(service, [&](MYSQL* conn) {
      daily = db::LeaderboardRepository::query(conn, GameMode::kDuel, Period::kDaily, today);
    });

    int rank_a = -1;
    int rank_b = -1;
    int rank_c = -1;
    long long wins_a = 0;
    long long wins_b = 0;
    long long wins_c = 0;
    for (const auto& entry : daily.entries) {
      if (entry.user_id == id_a) {
        rank_a = entry.rank;
        wins_a = entry.wins;
      }
      if (entry.user_id == id_b) {
        rank_b = entry.rank;
        wins_b = entry.wins;
      }
      if (entry.user_id == id_c) {
        rank_c = entry.rank;
        wins_c = entry.wins;
      }
    }
    check(wins_a == target_b && wins_b == target_b, "A/B 同胜场");
    check(wins_c == target_a, "C 胜场符合写入次数");
    check(rank_a > 0 && rank_a == rank_b, "同胜场同名次");
    check(rank_c > rank_a, "低胜场名次靠后");
    check(daily.entries.size() <= 10, "榜单最多 10 条");
    for (std::size_t i = 1; i < daily.entries.size(); ++i) {
      check(daily.entries[i - 1].wins >= daily.entries[i].wins, "按胜场降序");
      if (daily.entries[i - 1].wins == daily.entries[i].wins) {
        check(daily.entries[i - 1].user_id < daily.entries[i].user_id,
              "同胜场按 user_id 升序");
      }
    }
  }

  section("重启后数据仍在");
  {
    db::DbService reopened(cfg, 2);
    if (!reopened.start(err)) {
      check(false, "重新打开连接池");
    } else {
      db::LeaderboardResult total;
      check(run_sync(reopened,
                     [&](MYSQL* conn) {
                       total = db::LeaderboardRepository::query(conn, GameMode::kDuel,
                                                                Period::kTotal, "");
                     }),
            "重启后查询任务完成");
      long long wins_b = -1;
      for (const auto& entry : total.entries) {
        if (entry.user_id == id_b) wins_b = entry.wins;
      }
      check(wins_b == target_b, "重启后胜场持久化");
      reopened.stop();
    }
  }

  section("清理测试数据");
  {
    const std::string ids =
        std::to_string(id_a) + "," + std::to_string(id_b) + "," + std::to_string(id_c);
    const bool cleaned = run_sync(service, [&](MYSQL* conn) {
      const std::string del_lb =
          "DELETE FROM leaderboard_wins WHERE user_id IN (" + ids + ")";
      const std::string del_users = "DELETE FROM users WHERE id IN (" + ids + ")";
      if (mysql_real_query(conn, del_lb.c_str(), del_lb.size()) != 0 ||
          mysql_real_query(conn, del_users.c_str(), del_users.size()) != 0) {
        std::cout << "  清理失败: " << mysql_error(conn) << "\n";
      }
    });
    check(cleaned, "测试数据已清理");
  }

  service.stop();

  std::cout << "\n----------------------------------------" << std::endl;
  std::cout << "断言总数: " << g_checks << "  失败: " << g_failed << std::endl;
  if (g_failed == 0) {
    std::cout << "PASS: 数据库集成用例全部通过\n";
    return 0;
  }
  std::cout << "FAIL: 存在失败用例\n";
  return 1;
}
