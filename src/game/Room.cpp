#include "game/Room.h"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>

#include <algorithm>
#include <chrono>
#include <limits>
#include <random>
#include <utility>

#include "game/Bot.h"
#include "util/Time.h"

namespace cowboy::game {
namespace {

namespace asio = boost::asio;
using protocol::Json;
using namespace std::chrono_literals;

constexpr auto kRoundDuration = 10s;
constexpr auto kRoundRevealDelay = 6s;
constexpr auto kSetRevealDelay = 3s;

const char* warning_name(ActWarning warning) {
  switch (warning) {
    case ActWarning::kLowAmmoReload:
      return "LOW_AMMO_RELOAD";
    case ActWarning::kInvalidTargetShield:
      return "INVALID_TARGET_SHIELD";
    case ActWarning::kNone:
      break;
  }
  return "";
}

Json scores_json(const std::unordered_map<std::int64_t, int>& scores) {
  Json value = Json::object();
  for (const auto& entry : scores) value[std::to_string(entry.first)] = entry.second;
  return value;
}

}  // namespace

Room::Room(boost::asio::io_context& ioc, GameMode mode, std::string code,
           int max_players, std::vector<InitialPlayer> players, RoomEvents events)
    : strand_(asio::make_strand(ioc)),
      mode_(mode),
      code_(std::move(code)),
      max_players_(max_players),
      events_(std::move(events)),
      round_timer_(strand_),
      intermission_timer_(strand_),
      rng_(std::random_device{}()) {
  players_.reserve(players.size());
  for (auto& initial : players) {
    Player player;
    player.session = initial.session;
    player.pid = initial.pid;
    player.name = std::move(initial.name);
    player.is_bot = initial.is_bot;
    players_.push_back(std::move(player));
  }
  if (!players_.empty()) host_ = players_.front().pid;
}

Room::Player* Room::find_player(std::int64_t pid) {
  for (auto& player : players_) {
    if (player.pid == pid) return &player;
  }
  return nullptr;
}

const Room::Player* Room::find_player(std::int64_t pid) const {
  for (const auto& player : players_) {
    if (player.pid == pid) return &player;
  }
  return nullptr;
}

Json Room::room_json_locked() const {
  Json members = Json::array();
  for (const auto& player : players_) {
    if (!player.left) {
      members.push_back({{"pid", player.pid}, {"name", player.name},
                         {"offline", player.offline}, {"is_bot", player.is_bot}});
    }
  }
  const char* state = state_ == State::kWaiting ? "WAITING" :
                      state_ == State::kPlaying ? "PLAYING" : "FINISHED";
  return Json{{"code", code_}, {"mode", mode_name(mode_)}, {"host", host_},
              {"max_players", max_players_}, {"state", state}, {"players", members}};
}

Json Room::players_json_locked() const {
  Json players = Json::array();
  for (const auto& player : players_) {
    players.push_back({{"pid", player.pid}, {"name", player.name},
                       {"ammo", player.ammo}, {"alive", player.alive},
                       {"kills", player.kills}, {"offline", player.offline},
                       {"is_bot", player.is_bot}, {"left", player.left}});
  }
  return players;
}

Json Room::kill_ranking_locked() const {
  std::vector<const Player*> ranked;
  ranked.reserve(players_.size());
  for (const auto& player : players_) ranked.push_back(&player);
  std::sort(ranked.begin(), ranked.end(), [](const Player* lhs, const Player* rhs) {
    if (lhs->kills != rhs->kills) return lhs->kills > rhs->kills;
    return lhs->pid < rhs->pid;
  });

  Json result = Json::array();
  int previous_kills = -1;
  int rank = 0;
  for (std::size_t index = 0; index < ranked.size(); ++index) {
    const Player& player = *ranked[index];
    if (index == 0 || player.kills != previous_kills) {
      rank = static_cast<int>(index + 1);
      previous_kills = player.kills;
    }
    result.push_back({{"rank", rank}, {"pid", player.pid}, {"name", player.name},
                      {"kills", player.kills}, {"alive", player.alive},
                      {"offline", player.offline}, {"left", player.left},
                      {"is_bot", player.is_bot}});
  }
  return result;
}

void Room::broadcast_locked(const Json& message) {
  const std::string frame = message.dump();
  for (const auto& player : players_) {
    if (player.left) continue;
    if (auto session = player.session.lock()) {
      if (session->is_open()) session->send(frame);
    }
  }
}

void Room::broadcast_room_info_locked() {
  broadcast_locked(Json{{"type", "ROOM_INFO"}, {"room", room_json_locked()}});
}

void Room::preview(Session session) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session)]() mutable {
    self->preview_locked(std::move(session));
  });
}

void Room::preview_locked(Session session) {
  Json room = room_json_locked();
  session->send(Json{{"type", "ROOM_PREVIEW"}, {"ok", true},
                     {"code", room["code"]}, {"mode", room["mode"]},
                     {"host_name", find_player(host_) ? find_player(host_)->name : ""},
                     {"player_count", room["players"].size()},
                     {"max_players", max_players_}, {"state", room["state"]},
                     {"room", room}}.dump());
}

void Room::join(Session session, std::int64_t pid, std::string name, Done done) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid,
                       name = std::move(name), done = std::move(done)]() mutable {
    self->join_locked(std::move(session), pid, std::move(name), std::move(done));
  });
}

void Room::join_locked(Session session, std::int64_t pid, std::string name, Done done) {
  auto reject = [&](const std::string& message) {
    session->send(protocol::ack_frame("JOIN_ACK", false, message));
    if (done) done(false);
  };
  if (state_ != State::kWaiting) return reject("房间已开局或已结束");
  // 重复加入必须先于“替换人机”判定，避免真人顶掉自己的位置。
  if (find_player(pid)) return reject("玩家已在房间内");

  Player player;
  player.session = session;
  player.pid = pid;
  player.name = std::move(name);

  if (static_cast<int>(players_.size()) < max_players_) {
    players_.push_back(std::move(player));
  } else {
    const auto bot = std::find_if(players_.begin(), players_.end(), [](const Player& item) {
      return item.is_bot && !item.left;
    });
    if (bot == players_.end()) return reject("房间已满");
    // 满房时新真人替换最早加入的人机，并保留其位置。
    *bot = std::move(player);
  }
  session->send(Json{{"type", "JOIN_ACK"}, {"ok", true}, {"room", room_json_locked()}}.dump());
  if (done) done(true);
  broadcast_room_info_locked();
}

void Room::start_game(Session session, std::int64_t pid) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid]() mutable {
    auto reject = [&](const std::string& message) {
      session->send(protocol::error_frame("START_REJECTED", message));
    };
    if (self->state_ != State::kWaiting) return reject("房间不在等待状态");
    if (self->host_ != pid) return reject("仅房主可以开始游戏");
    const std::size_t count = self->players_.size();
    if (self->mode_ == GameMode::kDuel && count != 2) return reject("双人房需要 2 人");
    if (self->mode_ == GameMode::kMulti && (count < 3 || count > 10)) {
      return reject("多人房需要 3-10 人");
    }
    self->begin_game_locked();
  });
}

void Room::start_random() {
  asio::post(strand_, [self = shared_from_this()]() {
    if (self->state_ == State::kWaiting) self->begin_game_locked();
  });
}

bool Room::add_bot_locked(bool zero_pid_bot) {
  if (static_cast<int>(players_.size()) >= max_players_) return false;
  Player bot;
  bot.is_bot = true;
  if (zero_pid_bot) {
    if (find_player(0)) return false;
    bot.pid = 0;
    bot.name = "人机";
  } else {
    bot.pid = -(++bot_seq_);
    bot.name = "人机" + std::to_string(bot_seq_);
  }
  players_.push_back(std::move(bot));
  return true;
}

bool Room::has_human_locked() const {
  return std::any_of(players_.begin(), players_.end(),
                     [](const Player& player) { return !player.is_bot && !player.left; });
}

void Room::start_practice(int bot_count, bool zero_pid_bot) {
  asio::post(strand_, [self = shared_from_this(), bot_count, zero_pid_bot]() {
    if (self->state_ != State::kWaiting || !self->has_human_locked()) return;
    for (int index = 0; index < bot_count; ++index) self->add_bot_locked(zero_pid_bot);
    const std::size_t count = self->players_.size();
    if (self->mode_ == GameMode::kDuel && count != 2) return;
    if (self->mode_ == GameMode::kMulti && (count < 3 || count > 10)) return;
    self->begin_game_locked();
  });
}

void Room::manage_bot(Session session, std::int64_t pid, bool add, std::int64_t bot_pid) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid, add,
                       bot_pid]() mutable {
    self->manage_bot_locked(std::move(session), pid, add, bot_pid);
  });
}

void Room::manage_bot_locked(Session session, std::int64_t pid, bool add,
                             std::int64_t bot_pid) {
  auto reply = [&](bool ok, const std::string& message) {
    Json ack{{"type", "ROOM_BOT_ACK"}, {"ok", ok}};
    if (!ok) ack["msg"] = message;
    session->send(ack.dump());
  };
  if (state_ != State::kWaiting) return reply(false, "仅开局前可管理人机");
  if (host_ != pid) return reply(false, "仅房主可以管理人机");

  if (add) {
    if (!add_bot_locked(false)) return reply(false, "房间已满");
    reply(true, "");
  } else {
    const auto found = std::find_if(players_.begin(), players_.end(),
                                    [bot_pid](const Player& player) {
                                      return player.pid == bot_pid && player.is_bot;
                                    });
    if (found == players_.end()) return reply(false, "房间内没有该人机");
    players_.erase(found);
    reply(true, "");
  }
  broadcast_room_info_locked();
}

void Room::begin_game_locked() {
  if (state_ != State::kWaiting) return;
  state_ = State::kPlaying;
  set_no_ = 1;
  round_no_ = 1;
  if (mode_ == GameMode::kDuel) {
    scores_.clear();
    for (const auto& player : players_) scores_[player.pid] = 0;
  }
  for (auto& player : players_) {
    player.alive = true;
    player.ammo = 0;
    player.kills = 0;
    player.left = false;
  }
  Json start{{"type", "GAME_START"}, {"mode", mode_name(mode_)},
             {"players", players_json_locked()}};
  if (!code_.empty()) start["room_code"] = code_;
  broadcast_locked(start);
  if (events_.started) events_.started(shared_from_this());
  start_round_locked();
}

void Room::start_round_locked() {
  if (state_ != State::kPlaying) return;
  ++round_generation_;
  round_open_ = true;
  resolved_ = false;
  submissions_.clear();
  fallbacks_.clear();
  bot_timers_.clear();

  const std::int64_t server_time = epoch_ms();
  Json message{{"type", "ROUND_START"}, {"mode", mode_name(mode_)},
               {"round_no", round_no_}, {"players", players_json_locked()},
               {"deadline_ms", server_time + 10000}, {"server_time_ms", server_time}};
  if (mode_ == GameMode::kDuel) {
    message["set_no"] = set_no_;
    message["scores"] = scores_json(scores_);
  }
  broadcast_locked(message);

  const std::uint64_t generation = round_generation_;
  round_timer_.expires_after(kRoundDuration);
  round_timer_.async_wait(asio::bind_executor(
      strand_, [weak = weak_from_this(), generation](boost::system::error_code ec) {
        if (ec) return;
        if (auto self = weak.lock()) self->resolve_round_locked(generation);
      }));
  schedule_bots_locked();
}

void Room::schedule_bots_locked() {
  for (const auto& player : players_) {
    if (!player.alive || (!player.is_bot && !player.offline)) continue;
    auto timer = std::make_shared<asio::steady_timer>(strand_);
    bot_timers_.push_back(timer);
    const int delay = std::uniform_int_distribution<int>(1000, 3000)(rng_);
    const std::uint64_t generation = round_generation_;
    const std::int64_t pid = player.pid;
    timer->expires_after(std::chrono::milliseconds(delay));
    timer->async_wait(asio::bind_executor(
        strand_, [weak = weak_from_this(), pid, generation](boost::system::error_code ec) {
          if (!ec) {
            if (auto self = weak.lock()) self->submit_bot_locked(pid, generation);
          }
        }));
  }
}

void Room::submit_bot_locked(std::int64_t pid, std::uint64_t generation) {
  if (state_ != State::kPlaying || !round_open_ || resolved_ ||
      generation != round_generation_) return;
  Player* player = find_player(pid);
  if (!player || !player->alive || (!player->is_bot && !player->offline) ||
      submissions_.count(pid)) return;

  std::vector<std::int64_t> opponents;
  for (const auto& other : players_) {
    if (other.alive && other.pid != pid) opponents.push_back(other.pid);
  }
  const BotChoice choice = choose_bot_action(pid, player->ammo, mode_ == GameMode::kDuel,
                                             opponents, rng_);
  accept_action_locked(nullptr, *player, choice.act, choice.target, true);
}

void Room::submit_action(Session session, std::int64_t pid, Act act,
                         std::optional<std::int64_t> target) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid, act,
                       target]() mutable {
    Player* player = self->find_player(pid);
    if (!player) {
      session->send(protocol::ack_frame("ACTION_ACK", false, "不在当前对局中"));
      return;
    }
    self->accept_action_locked(std::move(session), *player, act, target, false);
  });
}

void Room::accept_action_locked(Session session, Player& player, Act requested,
                                std::optional<std::int64_t> target, bool from_bot) {
  auto reject = [&](const std::string& message) {
    if (session && !from_bot) session->send(protocol::ack_frame("ACTION_ACK", false, message));
  };
  if (state_ != State::kPlaying || !round_open_ || resolved_) {
    return reject("当前不在可提交阶段");
  }
  if (!player.alive) return reject("死亡玩家不能提交动作");
  if (player.left || (player.offline && !from_bot)) return reject("离线角色由 AI 接管");
  if (submissions_.count(player.pid)) return reject("locked");

  Act effective = requested;
  std::optional<std::int64_t> effective_target;
  std::string warning;
  if ((effective == Act::kGun && player.ammo < kGunCost) ||
      (effective == Act::kBomb && player.ammo < kBombCost)) {
    effective = Act::kReload;
    warning = "LOW_AMMO_RELOAD";
  }

  if (effective == Act::kGun) {
    if (mode_ == GameMode::kDuel) {
      for (const auto& other : players_) {
        if (other.alive && other.pid != player.pid) {
          effective_target = other.pid;
          break;
        }
      }
    } else if (target && *target != player.pid) {
      const Player* target_player = find_player(*target);
      if (target_player && target_player->alive) effective_target = *target;
    }
    if (!effective_target) {
      effective = Act::kShield;
      warning = "INVALID_TARGET_SHIELD";
    }
  }

  Submission submission;
  submission.pid = player.pid;
  submission.act = effective;
  submission.target = effective_target;
  submissions_[player.pid] = submission;
  if (!warning.empty()) fallbacks_[player.pid] = FallbackInfo{requested, warning};

  if (session && !from_bot) {
    Json ack{{"type", "ACTION_ACK"}, {"ok", true},
             {"requested_act", act_name(requested)}, {"effective_act", act_name(effective)}};
    if (!warning.empty()) ack["warning"] = warning;
    session->send(ack.dump());
  }

  bool all_submitted = true;
  for (const auto& current : players_) {
    if (current.alive && !submissions_.count(current.pid)) {
      all_submitted = false;
      break;
    }
  }
  if (all_submitted) resolve_round_locked(round_generation_);
}

void Room::resolve_round_locked(std::uint64_t generation) {
  if (state_ != State::kPlaying || resolved_ || generation != round_generation_) return;
  resolved_ = true;
  round_open_ = false;
  round_timer_.cancel();
  for (auto& timer : bot_timers_) timer->cancel();
  bot_timers_.clear();

  std::vector<PlayerView> snapshot;
  for (const auto& player : players_) {
    if (player.alive) {
      snapshot.push_back({player.pid, player.ammo, true});
    }
  }
  std::vector<Submission> submissions;
  submissions.reserve(submissions_.size());
  for (const auto& entry : submissions_) submissions.push_back(entry.second);
  const game::RoundResult resolved =
      game::resolve_round(snapshot, submissions, mode_ == GameMode::kDuel);

  Json actions = Json::array();
  Json events = Json::array();
  Json deaths = Json::array();
  for (const auto& item : resolved.players) {
    Player* player = find_player(item.pid);
    if (!player) continue;
    player->ammo = item.ammo_after;
    player->alive = item.alive_after;
    if (mode_ == GameMode::kMulti) player->kills += item.kills_gained;
    Json action{{"pid", player->pid}, {"act", act_name(item.effective)}};
    if (item.target) action["target"] = *item.target;
    const auto fallback = fallbacks_.find(item.pid);
    if (fallback != fallbacks_.end()) {
      action["requested_act"] = act_name(fallback->second.requested);
      action["warning"] = fallback->second.warning;
    } else if (item.warning != ActWarning::kNone) {
      action["requested_act"] = act_name(item.requested);
      action["warning"] = warning_name(item.warning);
    }
    actions.push_back(std::move(action));
  }
  for (const auto& event : resolved.events) {
    events.push_back(Json{{"attack", act_name(event.attack)},
                          {"attacker", event.attacker},
                          {"target", event.target},
                          {"verdict", verdict_name(event.verdict)}});
  }
  for (std::int64_t pid : resolved.deaths) deaths.push_back(pid);

  bool double_death = false;
  bool set_over = false;
  bool match_over = false;
  std::optional<std::int64_t> winner;
  std::string reason = "NORMAL";

  if (mode_ == GameMode::kDuel) {
    double_death = resolved.players.size() == 2 &&
                   std::all_of(resolved.players.begin(), resolved.players.end(),
                               [](const ResolvedPlayer& player) { return !player.alive_after; });
    for (const auto& item : resolved.players) {
      if (item.alive_after) {
        const Player* player = find_player(item.pid);
        const bool other_dead = std::any_of(
            resolved.players.begin(), resolved.players.end(), [&](const ResolvedPlayer& other) {
              return other.pid != item.pid && !other.alive_after;
            });
        if (player && other_dead) {
          ++scores_[player->pid];
          winner = player->pid;
          set_over = true;
          match_over = scores_[player->pid] >= 2;
        }
      }
    }
  } else {
    std::size_t alive_count = 0;
    const Player* last = nullptr;
    for (const auto& player : players_) {
      if (player.alive) {
        ++alive_count;
        last = &player;
      }
    }
    match_over = alive_count <= 1;
    if (match_over && alive_count == 0) {
      reason = "ALL_DEAD";
    } else if (match_over && last) {
      if (last->offline || last->is_bot) {
        reason = "AI_LAST";
      } else {
        winner = last->pid;
      }
    }
  }

  Json result{{"type", "ROUND_RESULT"}, {"mode", mode_name(mode_)},
              {"round_no", round_no_}, {"actions", actions}, {"events", events},
              {"deaths", deaths}, {"players", players_json_locked()}, {"set_over", set_over},
              {"match_over", match_over}};
  if (mode_ == GameMode::kDuel) {
    result["set_no"] = set_no_;
    result["scores"] = scores_json(scores_);
    result["double_death"] = double_death;
  }
  broadcast_locked(result);

  if (match_over) {
    finish_locked(winner, reason);
    return;
  }

  bool set_break = false;
  if (mode_ == GameMode::kDuel) {
    if (double_death) {
      ++round_no_;
      for (auto& player : players_) {
        player.alive = true;
        player.ammo = 0;
      }
    } else if (set_over) {
      ++set_no_;
      round_no_ = 1;
      set_break = true;
      for (auto& player : players_) {
        player.alive = true;
        player.ammo = 0;
      }
    } else {
      ++round_no_;
    }
  } else {
    ++round_no_;
  }
  schedule_next_round_locked(set_break);
}

void Room::schedule_next_round_locked(bool set_break) {
  const std::uint64_t generation = round_generation_;
  intermission_timer_.expires_after(set_break ? kSetRevealDelay : kRoundRevealDelay);
  intermission_timer_.async_wait(asio::bind_executor(
      strand_, [weak = weak_from_this(), generation](boost::system::error_code ec) {
        if (ec) return;
        if (auto self = weak.lock()) {
          if (self->state_ == State::kPlaying && self->round_generation_ == generation) {
            self->start_round_locked();
          }
        }
      }));
}

void Room::finish_locked(std::optional<std::int64_t> winner, const std::string& reason) {
  if (state_ != State::kPlaying) return;
  state_ = State::kFinished;
  round_open_ = false;
  resolved_ = true;
  round_timer_.cancel();
  intermission_timer_.cancel();
  for (auto& timer : bot_timers_) timer->cancel();
  bot_timers_.clear();

  Json over{{"type", "GAME_OVER"}, {"mode", mode_name(mode_)},
            {"winner", winner ? Json(*winner) : Json(nullptr)}, {"reason", reason}};
  if (mode_ == GameMode::kDuel) {
    over["scores"] = scores_json(scores_);
  } else {
    over["kill_ranking"] = kill_ranking_locked();
  }
  broadcast_locked(over);

  if (winner && *winner > 0 && events_.record_win) {
    const Player* player = find_player(*winner);
    if (player && !player->offline && !player->is_bot && !player->left) {
      events_.record_win(*winner, mode_);
    }
  }
  if (events_.finished) events_.finished(shared_from_this());
}

void Room::transfer_host_locked() {
  host_ = 0;
  for (const auto& player : players_) {
    if (!player.left && !player.offline && !player.is_bot) {
      host_ = player.pid;
      break;
    }
  }
  if (host_ == 0) {
    for (const auto& player : players_) {
      if (!player.left && !player.is_bot) {
        host_ = player.pid;
        break;
      }
    }
  }
}

void Room::leave_waiting(Session session, std::int64_t pid) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid]() mutable {
    if (self->state_ != State::kWaiting) {
      session->send(protocol::ack_frame("LEAVE_ROOM_ACK", false, "仅开局前可退出房间"));
      return;
    }
    auto found = std::find_if(self->players_.begin(), self->players_.end(),
                              [pid](const Player& player) { return player.pid == pid; });
    if (found == self->players_.end()) {
      session->send(protocol::ack_frame("LEAVE_ROOM_ACK", false, "不在房间内"));
      return;
    }
    const std::uint64_t sid = session->id();
    self->players_.erase(found);
    session->send(protocol::ack_frame("LEAVE_ROOM_ACK", true));
    if (self->host_ == pid) self->transfer_host_locked();
    if (self->events_.left) self->events_.left(self->shared_from_this(), pid, sid);
    if (!self->has_human_locked()) {
      self->retire_locked();
    } else {
      self->broadcast_room_info_locked();
    }
  });
}

void Room::disconnect(std::int64_t pid, std::uint64_t session_id) {
  asio::post(strand_, [self = shared_from_this(), pid, session_id]() {
    Player* player = self->find_player(pid);
    if (!player || player->left) return;
    if (auto current = player->session.lock()) {
      if (current->id() != session_id) return;
    }

    if (self->state_ == State::kWaiting) {
      self->players_.erase(std::remove_if(self->players_.begin(), self->players_.end(),
                                         [pid](const Player& item) { return item.pid == pid; }),
                           self->players_.end());
      if (self->host_ == pid) self->transfer_host_locked();
      if (!self->has_human_locked()) self->retire_locked();
      else self->broadcast_room_info_locked();
      return;
    }

    if (self->state_ == State::kFinished) {
      player->left = true;
      player->session.reset();
      self->maybe_retire_locked();
      return;
    }
    if (self->state_ != State::kPlaying) return;

    player->session.reset();
    if (self->mode_ == GameMode::kDuel) {
      player->offline = true;
      std::optional<std::int64_t> winner;
      for (const auto& other : self->players_) {
        if (other.pid != pid) winner = other.pid;
      }
      self->finish_locked(winner, "DISCONNECT");
      self->maybe_retire_locked();
      return;
    }

    player->offline = true;
    const bool was_host = self->host_ == pid;
    if (was_host) self->transfer_host_locked();
    self->broadcast_locked(Json{{"type", "PLAYER_OFFLINE"}, {"pid", pid},
                                {"name", player->name}, {"ai_takeover", true}});
    if (was_host) self->broadcast_room_info_locked();
  });
}

void Room::exit_spectate(Session session, std::int64_t pid) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid]() mutable {
    Player* player = self->find_player(pid);
    if (self->mode_ != GameMode::kMulti || self->state_ != State::kPlaying || !player ||
        player->alive || player->offline || player->left) {
      session->send(protocol::ack_frame("EXIT_SPECTATE_ACK", false, "仅多人已死玩家可退出观战"));
      return;
    }
    player->left = true;
    player->session.reset();
    if (self->host_ == pid) self->transfer_host_locked();
    session->send(protocol::ack_frame("EXIT_SPECTATE_ACK", true));
    if (self->events_.left) self->events_.left(self->shared_from_this(), pid, session->id());
    self->broadcast_room_info_locked();
  });
}

void Room::back_to_lobby(Session session, std::int64_t pid) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session), pid]() mutable {
    Player* player = self->find_player(pid);
    if (self->state_ != State::kFinished || !player || player->left) {
      session->send(protocol::ack_frame("BACK_TO_LOBBY_ACK", false, "对局尚未结束或已离开"));
      return;
    }
    player->left = true;
    player->session.reset();
    session->send(protocol::ack_frame("BACK_TO_LOBBY_ACK", true));
    if (self->events_.left) self->events_.left(self->shared_from_this(), pid, session->id());
    self->maybe_retire_locked();
  });
}

void Room::maybe_retire_locked() {
  if (state_ == State::kWaiting && !has_human_locked()) {
    retire_locked();
    return;
  }
  if (state_ != State::kFinished) return;
  for (const auto& player : players_) {
    if (player.left || player.is_bot || player.offline) continue;
    if (auto session = player.session.lock()) {
      if (session->is_open()) return;
    }
  }
  retire_locked();
}

void Room::retire_locked() {
  if (state_ == State::kRetired) return;
  state_ = State::kRetired;
  round_timer_.cancel();
  intermission_timer_.cancel();
  for (auto& timer : bot_timers_) timer->cancel();
  bot_timers_.clear();
  if (events_.retired) events_.retired(shared_from_this());
}

void Room::shutdown() {
  asio::post(strand_, [self = shared_from_this()]() {
    self->state_ = State::kRetired;
    self->round_open_ = false;
    self->round_timer_.cancel();
    self->intermission_timer_.cancel();
    for (auto& timer : self->bot_timers_) timer->cancel();
    self->bot_timers_.clear();
    for (auto& player : self->players_) player.session.reset();
  });
}

}  // namespace cowboy::game
