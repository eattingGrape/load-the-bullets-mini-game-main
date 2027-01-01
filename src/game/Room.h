#pragma once

#include "game/Rules.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include <boost/asio/steady_timer.hpp>

#include "game/Mode.h"
#include "net/WsSession.h"
#include "protocol/Json.h"

namespace cowboy::game {

class Room;

struct RoomEvents {
  std::function<void(std::shared_ptr<Room>)> started;
  std::function<void(std::shared_ptr<Room>)> finished;
  // 主动离开/回大厅时，Application 将对应连接恢复为大厅状态。
  std::function<void(std::shared_ptr<Room>, std::int64_t, std::uint64_t)> left;
  std::function<void(std::shared_ptr<Room>)> retired;
  std::function<void(std::int64_t, GameMode)> record_win;
};

// 房间可变状态只在独立 strand 上访问；session->send 自身再投递连接 strand。
class Room : public std::enable_shared_from_this<Room> {
 public:
  using Ptr = std::shared_ptr<Room>;
  using Session = net::WsSession::Ptr;
  using Done = std::function<void(bool)>;

  struct InitialPlayer {
    Session session;
    std::int64_t pid = 0;
    std::string name;
    bool is_bot = false;
  };

  Room(boost::asio::io_context& ioc, GameMode mode, std::string code,
       int max_players, std::vector<InitialPlayer> players, RoomEvents events);

  GameMode mode() const { return mode_; }
  const std::string& code() const { return code_; }

  void preview(Session session);
  void join(Session session, std::int64_t pid, std::string name, Done done);
  void start_game(Session session, std::int64_t pid);
  void start_random();
  // 建房后立即补 bot_count 个人机并开局；zero_pid_bot 为双人模式专用（pid=0）。
  void start_practice(int bot_count, bool zero_pid_bot);
  // op=ADD 添加人机；op=REMOVE 移除 bot_pid。仅房主、仅等待阶段。
  void manage_bot(Session session, std::int64_t pid, bool add, std::int64_t bot_pid);
  void leave_waiting(Session session, std::int64_t pid);
  void submit_action(Session session, std::int64_t pid, Act act,
                     std::optional<std::int64_t> target);
  void disconnect(std::int64_t pid, std::uint64_t session_id);
  void exit_spectate(Session session, std::int64_t pid);
  void back_to_lobby(Session session, std::int64_t pid);
  void shutdown();

 private:
  enum class State { kWaiting, kPlaying, kFinished, kRetired };

  struct Player {
    std::weak_ptr<net::WsSession> session;
    std::int64_t pid = 0;
    std::string name;
    int ammo = 0;
    int kills = 0;
    bool alive = true;
    bool offline = false;
    bool is_bot = false;
    bool left = false;
  };

  void preview_locked(Session session);
  void join_locked(Session session, std::int64_t pid, std::string name, Done done);
  void manage_bot_locked(Session session, std::int64_t pid, bool add, std::int64_t bot_pid);
  bool add_bot_locked(bool zero_pid_bot);
  bool has_human_locked() const;
  void begin_game_locked();
  void start_round_locked();
  void schedule_bots_locked();
  void submit_bot_locked(std::int64_t pid, std::uint64_t generation);
  void accept_action_locked(Session session, Player& player, Act requested,
                            std::optional<std::int64_t> target, bool from_bot);
  void resolve_round_locked(std::uint64_t generation);
  void schedule_next_round_locked(bool set_break);
  void finish_locked(std::optional<std::int64_t> winner, const std::string& reason);
  void retire_locked();
  void maybe_retire_locked();

  Player* find_player(std::int64_t pid);
  const Player* find_player(std::int64_t pid) const;
  protocol::Json room_json_locked() const;
  protocol::Json players_json_locked() const;
  protocol::Json kill_ranking_locked() const;
  void broadcast_locked(const protocol::Json& message);
  void broadcast_room_info_locked();
  void transfer_host_locked();

  using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;
  Strand strand_;
  GameMode mode_;
  std::string code_;
  int max_players_;
  State state_ = State::kWaiting;
  std::vector<Player> players_;
  std::int64_t host_ = 0;
  int bot_seq_ = 0;
  RoomEvents events_;

  int set_no_ = 1;
  int round_no_ = 1;
  std::unordered_map<std::int64_t, int> scores_;
  std::uint64_t round_generation_ = 0;
  bool round_open_ = false;
  bool resolved_ = true;
  std::unordered_map<std::int64_t, Submission> submissions_;
  // R-20：提交阶段兜底信息（原始请求动作 + 告警），用于 ROUND_RESULT.actions 公开兜底原因。
  struct FallbackInfo {
    Act requested = Act::kReload;
    std::string warning;
  };
  std::unordered_map<std::int64_t, FallbackInfo> fallbacks_;
  boost::asio::steady_timer round_timer_;
  boost::asio::steady_timer intermission_timer_;
  std::vector<std::shared_ptr<boost::asio::steady_timer>> bot_timers_;
  std::mt19937 rng_;
};

}  // namespace cowboy::game
