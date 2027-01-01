#include "app/Application.h"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/post.hpp>

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

#include "db/LeaderboardRepository.h"
#include "game/Rules.h"
#include "protocol/Message.h"
#include "util/Log.h"
#include "util/Time.h"

namespace cowboy::app {
namespace {

namespace asio = boost::asio;
using protocol::Json;
using namespace std::chrono_literals;

constexpr auto kMatchWindow = 30s;

std::string read_string(const Json& object, const char* key) {
  const auto found = object.find(key);
  return found == object.end() || !found->is_string() ? "" : found->get<std::string>();
}

Json waiting_room_json(const std::string& code, GameMode mode, int max_players,
                       const std::shared_ptr<net::WsSession>&,
                       std::int64_t pid, const std::string& name) {
  return Json{{"code", code}, {"mode", mode_name(mode)}, {"host", pid},
              {"max_players", max_players}, {"state", "WAITING"},
              {"players", Json::array({Json{{"pid", pid}, {"name", name},
                                             {"offline", false}, {"is_bot", false}}})}};
}

}  // namespace

Application::Application(boost::asio::io_context& ioc, db::DbService& db)
    : ioc_(ioc),
      db_(db),
      strand_(asio::make_strand(ioc)),
      auth_(db),
      duel_timer_(strand_) {}

void Application::handle_message(Session session, std::string text) {
  asio::post(strand_, [self = shared_from_this(), session = std::move(session),
                       text = std::move(text)]() {
    if (!self->stopping_ && session->is_open()) self->dispatch_locked(session, text);
  });
}

void Application::handle_close(Session session, std::string reason) {
  const std::uint64_t sid = session->id();
  asio::post(strand_, [self = shared_from_this(), sid, reason = std::move(reason)]() {
    if (self->stopping_) return;
    self->disconnect_client_locked(sid, reason);
  });
}

void Application::disconnect_client_locked(std::uint64_t sid, const std::string& reason) {
  auto it = clients_.find(sid);
  if (it == clients_.end() || !it->second) return;
  auto client = it->second;
  const std::int64_t pid = client->pid;
  const game::PlayerState state = client->state;
  auto room = client->room.lock();

  if (state == game::PlayerState::kMatching) {
    if (remove_from_queue(duel_queue_, sid) && duel_queue_.empty()) {
      duel_timer_.cancel();
    }
  }
  if (pid > 0) {
    const auto online = online_.find(pid);
    if (online != online_.end() && online->second == sid) online_.erase(online);
  }
  clients_.erase(it);
  if (room && pid > 0 && state != game::PlayerState::kMatching) {
    room->disconnect(pid, sid);
  }
  log_debug("会话清理 sid=" + std::to_string(sid) + " reason=" + reason);
}

void Application::stop() {
  asio::post(strand_, [self = shared_from_this()]() {
    if (self->stopping_) return;
    self->stopping_ = true;
    self->duel_timer_.cancel();
    self->duel_queue_.clear();
    for (const auto& room : self->rooms_.all()) room->shutdown();
    self->clients_.clear();
    self->online_.clear();
  });
}

Application::ClientPtr Application::ensure_client_locked(const Session& session) {
  auto& client = clients_[session->id()];
  if (!client) {
    client = std::make_shared<Client>();
    client->session = session;
  }
  return client;
}

Application::ClientPtr Application::find_client_locked(std::uint64_t session_id) {
  const auto found = clients_.find(session_id);
  return found == clients_.end() ? nullptr : found->second;
}

bool Application::require_lobby_locked(const ClientPtr& client, const std::string& ack) {
  if (client->state == game::PlayerState::kLobby) return true;
  const std::string message = "当前状态不允许此操作";
  if (ack == "ERROR") client->session->send(protocol::error_frame("INVALID_STATE", message));
  else client->session->send(protocol::ack_frame(ack, false, message));
  return false;
}

void Application::dispatch_locked(const Session& session, const std::string& text) {
  const protocol::ObjectParse parsed = protocol::parse_object(text);
  if (!parsed.ok) {
    session->send(protocol::error_frame(parsed.code, parsed.message));
    return;
  }
  const auto type_field = parsed.value.find("type");
  if (type_field == parsed.value.end()) {
    session->send(protocol::error_frame("MISSING_TYPE", "缺少字符串字段 type"));
    return;
  }
  if (!type_field->is_string()) {
    session->send(protocol::error_frame("BAD_TYPE", "字段 type 必须是字符串"));
    return;
  }

  protocol::MessageType type;
  const std::string type_name = type_field->get<std::string>();
  if (!protocol::parse_message_type(type_name, type)) {
    session->send(protocol::error_frame("UNKNOWN_TYPE", "未知消息类型: " + type_name));
    return;
  }
  if (const auto error = protocol::validate_fields(type, parsed.value)) {
    if (error->ack_type == "ERROR") session->send(protocol::error_frame(error->code, error->message));
    else session->send(protocol::ack_frame(error->ack_type, false, error->message));
    return;
  }

  ClientPtr client = ensure_client_locked(session);
  if (type == protocol::MessageType::kRegister) {
    handle_register_locked(client, parsed.value);
    return;
  }
  if (type == protocol::MessageType::kLogin) {
    handle_login_locked(client, parsed.value);
    return;
  }
  if (client->pid <= 0 || !session->authenticated()) {
    session->send(protocol::error_frame("UNAUTHORIZED", "请先登录"));
    return;
  }

  switch (type) {
    case protocol::MessageType::kRename:
      handle_rename_locked(client, parsed.value);
      break;
    case protocol::MessageType::kGetLeaderboard:
      handle_leaderboard_locked(client, parsed.value);
      break;
    case protocol::MessageType::kMatch:
      handle_match_locked(client, parsed.value);
      break;
    case protocol::MessageType::kMatchCancel:
      handle_match_cancel_locked(client, parsed.value);
      break;
    case protocol::MessageType::kCreateRoom:
      handle_create_room_locked(client, parsed.value);
      break;
    case protocol::MessageType::kRoomQuery:
      handle_room_query_locked(client, parsed.value);
      break;
    case protocol::MessageType::kJoinRoom:
      handle_join_room_locked(client, parsed.value);
      break;
    case protocol::MessageType::kRoomBot: {
      auto room = client->room.lock();
      if (!room || client->state != game::PlayerState::kRoomWaiting) {
        session->send(protocol::ack_frame("ROOM_BOT_ACK", false, "仅等待房间可管理人机"));
        break;
      }
      const std::string op = read_string(parsed.value, "op");
      if (op != "ADD" && op != "REMOVE") {
        session->send(protocol::ack_frame("ROOM_BOT_ACK", false, "op 必须为 ADD 或 REMOVE"));
        break;
      }
      const auto pid_field = parsed.value.find("pid");
      const std::int64_t bot_pid =
          pid_field == parsed.value.end() ? 0 : pid_field->get<std::int64_t>();
      room->manage_bot(session, client->pid, op == "ADD", bot_pid);
      break;
    }
    case protocol::MessageType::kStartGame: {
      auto room = client->room.lock();
      if (client->state != game::PlayerState::kRoomWaiting || !room) {
        session->send(protocol::error_frame("INVALID_STATE", "不在等待房间中"));
      } else {
        room->start_game(session, client->pid);
      }
      break;
    }
    case protocol::MessageType::kLeaveRoom: {
      auto room = client->room.lock();
      if (client->state != game::PlayerState::kRoomWaiting || !room) {
        session->send(protocol::ack_frame("LEAVE_ROOM_ACK", false, "不在等待房间中"));
      } else {
        room->leave_waiting(session, client->pid);
      }
      break;
    }
    case protocol::MessageType::kAction: {
      auto room = client->room.lock();
      if (!room || (client->state != game::PlayerState::kPlaying &&
                    client->state != game::PlayerState::kRoomWaiting)) {
        session->send(protocol::ack_frame("ACTION_ACK", false, "当前不在对局中"));
        break;
      }
      game::Act act;
      if (!game::parse_act(read_string(parsed.value, "act"), act)) {
        session->send(protocol::ack_frame("ACTION_ACK", false, "未知动作"));
        break;
      }
      std::optional<std::int64_t> target;
      if (const auto target_field = parsed.value.find("target");
          target_field != parsed.value.end()) {
        target = target_field->get<std::int64_t>();
      }
      room->submit_action(session, client->pid, act, target);
      break;
    }
    case protocol::MessageType::kExitSpectate: {
      auto room = client->room.lock();
      if (client->state != game::PlayerState::kPlaying || !room ||
          room->mode() != GameMode::kMulti) {
        session->send(protocol::ack_frame("EXIT_SPECTATE_ACK", false, "仅多人对局可退出观战"));
      } else {
        room->exit_spectate(session, client->pid);
      }
      break;
    }
    case protocol::MessageType::kBackToLobby: {
      auto room = client->room.lock();
      if (!room || (client->state != game::PlayerState::kFinished &&
                    client->state != game::PlayerState::kPlaying)) {
        session->send(protocol::ack_frame("BACK_TO_LOBBY_ACK", false, "对局尚未结束"));
      } else {
        room->back_to_lobby(session, client->pid);
      }
      break;
    }
    case protocol::MessageType::kRegister:
    case protocol::MessageType::kLogin:
      break;
  }
}

void Application::handle_register_locked(const ClientPtr& client, const Json& request) {
  if (client->pid > 0 || client->auth_pending) {
    client->session->send(protocol::ack_frame("REGISTER_ACK", false, "当前连接不能注册"));
    return;
  }
  client->auth_pending = true;
  const std::uint64_t sid = client->session->id();
  const std::uint64_t token = ++client->auth_token;
  auth_.register_user(
      strand_, read_string(request, "username"), read_string(request, "password"),
      read_string(request, "name"),
      [weak = weak_from_this(), sid, token](auth::AuthResult result) {
        if (auto self = weak.lock()) {
          asio::post(self->strand_, [self, sid, token, result = std::move(result)]() mutable {
            auto client = self->find_client_locked(sid);
            if (!client || !client->auth_pending || client->auth_token != token) return;
            client->auth_pending = false;
            Json ack{{"type", "REGISTER_ACK"}, {"ok", result.error == auth::AuthError::kOk}};
            if (result.error == auth::AuthError::kOk) ack["pid"] = result.pid;
            else ack["msg"] = result.message;
            client->session->send(ack.dump());
          });
        }
      });
}

void Application::handle_login_locked(const ClientPtr& client, const Json& request) {
  if (client->pid > 0 || client->auth_pending) {
    client->session->send(protocol::ack_frame("LOGIN_ACK", false, "已登录或认证处理中"));
    return;
  }
  client->auth_pending = true;
  const std::uint64_t sid = client->session->id();
  const std::uint64_t token = ++client->auth_token;
  auth_.login(
      strand_, read_string(request, "username"), read_string(request, "password"),
      [weak = weak_from_this(), sid, token](auth::AuthResult result) {
        if (auto self = weak.lock()) {
          asio::post(self->strand_, [self, sid, token, result = std::move(result)]() mutable {
            auto client = self->find_client_locked(sid);
            if (!client || !client->auth_pending || client->auth_token != token) return;
            client->auth_pending = false;
            if (result.error != auth::AuthError::kOk) {
              client->session->send(protocol::ack_frame("LOGIN_ACK", false, result.message));
              return;
            }
            // 同账号新登录顶掉旧连接：先清理旧会话（含在线表/匹配队列/房间断线处理），
            // 再绑定新连接，避免旧网页未关闭或异常断线时账号被永久占用无法登录。
            const auto existing = self->online_.find(result.pid);
            if (existing != self->online_.end() && existing->second != sid) {
              const std::uint64_t old_sid = existing->second;
              Session old_session;
              if (auto old_it = self->clients_.find(old_sid);
                  old_it != self->clients_.end() && old_it->second) {
                old_session = old_it->second->session;
              }
              self->disconnect_client_locked(old_sid, "REPLACED_BY_NEW_LOGIN");
              self->online_.erase(result.pid);
              if (old_session) old_session->close("REPLACED_BY_NEW_LOGIN");
            }
            client->pid = result.pid;
            client->name = result.name;
            client->state = game::PlayerState::kLobby;
            self->online_[result.pid] = sid;
            client->session->set_authenticated(result.pid);
            client->session->send(Json{{"type", "LOGIN_ACK"}, {"ok", true},
                                       {"pid", result.pid}, {"name", result.name}}.dump());
          });
        }
      });
}

void Application::handle_rename_locked(const ClientPtr& client, const Json& request) {
  if (!require_lobby_locked(client, "RENAME_ACK")) return;
  const std::uint64_t sid = client->session->id();
  const std::int64_t pid = client->pid;
  auth_.rename(strand_, pid, read_string(request, "name"),
               [weak = weak_from_this(), sid, pid](auth::AuthResult result) {
                 if (auto self = weak.lock()) {
                   asio::post(self->strand_, [self, sid, pid, result = std::move(result)]() mutable {
                     auto client = self->find_client_locked(sid);
                     if (!client || client->pid != pid) return;
                     if (result.error != auth::AuthError::kOk) {
                       client->session->send(protocol::ack_frame("RENAME_ACK", false, result.message));
                       return;
                     }
                     client->name = result.name;
                     client->session->send(Json{{"type", "RENAME_ACK"}, {"ok", true},
                                                {"name", result.name}}.dump());
                   });
                 }
               });
}

void Application::handle_leaderboard_locked(const ClientPtr& client, const Json& request) {
  GameMode mode;
  Period period;
  if (!parse_mode(read_string(request, "mode"), mode) ||
      !parse_period(read_string(request, "period"), period)) {
    client->session->send(protocol::ack_frame("LEADERBOARD", false, "mode 或 period 非法"));
    return;
  }
  const std::string date = shanghai_date(epoch_ms());
  const auto session = client->session;
  db_.post([weak = weak_from_this(), session, mode, period, date](MYSQL* conn) mutable {
    db::LeaderboardResult result = db::LeaderboardRepository::query(conn, mode, period, date);
    if (auto self = weak.lock()) {
      asio::post(self->strand_, [session, mode, period, result = std::move(result)]() mutable {
        if (!session->is_open()) return;
        Json response{{"type", "LEADERBOARD"}, {"ok", result.ok},
                      {"mode", mode_name(mode)}, {"period", period_name(period)},
                      {"date", result.date}, {"entries", Json::array()}};
        if (!result.ok) {
          response["msg"] = result.message;
        } else {
          for (const auto& entry : result.entries) {
            response["entries"].push_back({{"rank", entry.rank}, {"name", entry.name},
                                           {"wins", entry.wins}});
          }
        }
        session->send(response.dump());
      });
    }
  });
}

void Application::handle_match_locked(const ClientPtr& client, const Json& request) {
  GameMode mode;
  if (!parse_mode(read_string(request, "mode"), mode)) {
    client->session->send(protocol::error_frame("BAD_MODE", "mode 必须为 DUEL"));
    return;
  }
  if (mode == GameMode::kMulti) {
    // 多人随机匹配已下线（R-15），多人只能通过私人房或一键练习局开始。
    client->session->send(protocol::error_frame("BAD_MODE", "多人请使用创建房间"));
    return;
  }

  const auto bot_field = request.find("bot");
  const bool with_bot = bot_field != request.end() && bot_field->get<bool>();
  if (with_bot) {
    // R-09 直接人机 / R-11 匹配中放弃：同一 strand 内原子出队并立即建局。
    if (client->state == game::PlayerState::kMatching) {
      remove_from_queue(duel_queue_, client->session->id());
      if (duel_queue_.empty()) duel_timer_.cancel();
    } else if (client->state != game::PlayerState::kLobby) {
      client->session->send(protocol::error_frame("INVALID_STATE", "当前状态不允许此操作"));
      return;
    }
    ++client->match_token;
    start_random_room_locked({client}, GameMode::kDuel, 1);
    return;
  }

  if (!require_lobby_locked(client)) return;
  client->state = game::PlayerState::kMatching;
  ++client->match_token;
  const std::uint64_t sid = client->session->id();
  const std::uint64_t token = client->match_token;

  client->match_deadline_ms = epoch_ms() + 30000;
  client->session->send(Json{{"type", "MATCH_STATUS"}, {"mode", "DUEL"},
                             {"waiting_count", 1},
                             {"deadline_ms", client->match_deadline_ms},
                             {"server_time_ms", epoch_ms()}}.dump());
  if (!duel_queue_.empty()) {
    ClientPtr first = duel_queue_.front();
    duel_queue_.pop_front();
    duel_timer_.cancel();
    start_random_room_locked({first, client}, GameMode::kDuel, 0);
    return;
  }
  duel_queue_.push_back(client);
  duel_timer_.expires_after(kMatchWindow);
  duel_timer_.async_wait(asio::bind_executor(
      strand_, [weak = weak_from_this(), sid, token](boost::system::error_code ec) {
        if (ec) return;
        if (auto self = weak.lock()) {
          auto waiting = self->find_client_locked(sid);
          if (!waiting || waiting->state != game::PlayerState::kMatching ||
              waiting->match_token != token) return;
          remove_from_queue(self->duel_queue_, sid);
          if (self->duel_queue_.empty()) self->duel_timer_.cancel();
          self->start_random_room_locked({waiting}, GameMode::kDuel, 1);
        }
      }));
}

void Application::handle_match_cancel_locked(const ClientPtr& client, const Json& request) {
  GameMode mode;
  if (!parse_mode(read_string(request, "mode"), mode) || mode != GameMode::kDuel ||
      client->state != game::PlayerState::kMatching) {
    client->session->send(protocol::ack_frame("MATCH_CANCEL_ACK", false, "不在对应匹配队列中"));
    return;
  }
  const bool removed = remove_from_queue(duel_queue_, client->session->id());
  if (duel_queue_.empty()) duel_timer_.cancel();
  if (!removed) {
    client->session->send(protocol::ack_frame("MATCH_CANCEL_ACK", false, "不在对应匹配队列中"));
    return;
  }
  ++client->match_token;
  client->state = game::PlayerState::kLobby;
  client->session->send(protocol::ack_frame("MATCH_CANCEL_ACK", true));
}

bool Application::remove_from_queue(std::deque<ClientPtr>& queue, std::uint64_t session_id) {
  const auto old_size = queue.size();
  queue.erase(std::remove_if(queue.begin(), queue.end(), [session_id](const ClientPtr& client) {
                return client->session->id() == session_id;
              }), queue.end());
  return queue.size() != old_size;
}

void Application::handle_create_room_locked(const ClientPtr& client, const Json& request) {
  if (!require_lobby_locked(client, "CREATE_ROOM_ACK")) return;
  GameMode mode;
  if (!parse_mode(read_string(request, "mode"), mode)) {
    client->session->send(protocol::ack_frame("CREATE_ROOM_ACK", false, "mode 非法"));
    return;
  }
  const auto practice_field = request.find("practice");
  const bool practice = practice_field != request.end() && practice_field->get<bool>();
  if (practice && mode != GameMode::kMulti) {
    client->session->send(protocol::ack_frame("CREATE_ROOM_ACK", false, "练习局仅支持多人模式"));
    return;
  }
  // 练习局缺省 3 人（总人数）；普通多人建房缺省 10 人。
  std::int64_t requested_max = mode == GameMode::kDuel ? 2 : (practice ? 3 : 10);
  const auto max_field = request.find("max_players");
  if (max_field != request.end()) requested_max = max_field->get<std::int64_t>();
  if ((mode == GameMode::kDuel && requested_max != 2) ||
      (mode == GameMode::kMulti && (requested_max < 3 || requested_max > 10))) {
    client->session->send(protocol::ack_frame("CREATE_ROOM_ACK", false, "人数上限不符合模式"));
    return;
  }
  const int max_players = static_cast<int>(requested_max);
  const std::string code = rooms_.next_code();
  if (code.empty()) {
    client->session->send(protocol::ack_frame("CREATE_ROOM_ACK", false, "暂无可用房间码"));
    return;
  }

  std::vector<game::Room::InitialPlayer> players;
  players.push_back({client->session, client->pid, client->name, false});
  auto room = std::make_shared<game::Room>(ioc_, mode, code, max_players, std::move(players),
                                           make_room_events());
  rooms_.add(room);
  client->state = game::PlayerState::kRoomWaiting;
  client->room = room;
  if (practice) {
    // R-10/R-17 一键练习局：按总人数补 人数-1 个人机并立即开局，不经过 MATCH。
    client->session->send(Json{{"type", "CREATE_ROOM_ACK"}, {"ok", true},
                               {"practice", true}}.dump());
    room->start_practice(max_players - 1, false);
    return;
  }
  const Json room_json = waiting_room_json(code, mode, max_players, client->session,
                                           client->pid, client->name);
  client->session->send(Json{{"type", "CREATE_ROOM_ACK"}, {"ok", true}, {"room", room_json}}.dump());
  client->session->send(Json{{"type", "ROOM_INFO"}, {"room", room_json}}.dump());
}

void Application::handle_room_query_locked(const ClientPtr& client, const Json& request) {
  const std::string code = read_string(request, "room_code");
  auto room = game::valid_room_code(code) ? rooms_.find(code) : nullptr;
  if (!room) {
    client->session->send(Json{{"type", "ROOM_PREVIEW"}, {"ok", false}, {"code", code},
                               {"error_code", "ROOM_NOT_FOUND"},
                               {"msg", "房间不存在或已销毁"}}.dump());
    return;
  }
  room->preview(client->session);
}

void Application::handle_join_room_locked(const ClientPtr& client, const Json& request) {
  if (!require_lobby_locked(client, "JOIN_ACK")) return;
  const std::string code = read_string(request, "room_code");
  auto room = game::valid_room_code(code) ? rooms_.find(code) : nullptr;
  if (!room) {
    client->session->send(protocol::ack_frame("JOIN_ACK", false, "房间不存在或已销毁"));
    return;
  }
  const std::uint64_t sid = client->session->id();
  const std::int64_t pid = client->pid;
  client->state = game::PlayerState::kRoomWaiting;
  client->room = room;
  room->join(client->session, pid, client->name,
             [weak = weak_from_this(), sid, room](bool ok) {
               if (auto self = weak.lock()) {
                 asio::post(self->strand_, [self, sid, room, ok]() {
                   auto joined = self->find_client_locked(sid);
                   if (!joined) return;
                   if (ok) {
                     joined->state = game::PlayerState::kRoomWaiting;
                     joined->room = room;
                   } else {
                     joined->state = game::PlayerState::kLobby;
                     joined->room.reset();
                   }
                 });
               }
             });
}

game::RoomEvents Application::make_room_events() {
  game::RoomEvents events;
  events.started = [weak = weak_from_this()](game::Room::Ptr room) {
    if (auto self = weak.lock()) {
      asio::post(self->strand_, [self, room]() {
        for (auto& entry : self->clients_) {
          auto locked = entry.second->room.lock();
          if (locked == room) entry.second->state = game::PlayerState::kPlaying;
        }
      });
    }
  };
  events.finished = [weak = weak_from_this()](game::Room::Ptr room) {
    if (auto self = weak.lock()) {
      asio::post(self->strand_, [self, room]() {
        for (auto& entry : self->clients_) {
          auto locked = entry.second->room.lock();
          if (locked == room && entry.second->state == game::PlayerState::kPlaying) {
            entry.second->state = game::PlayerState::kFinished;
          }
        }
      });
    }
  };
  events.left = [weak = weak_from_this()](game::Room::Ptr room, std::int64_t,
                                           std::uint64_t sid) {
    if (auto self = weak.lock()) {
      asio::post(self->strand_, [self, room, sid]() {
        auto client = self->find_client_locked(sid);
        if (!client) return;
        auto locked = client->room.lock();
        if (locked != room) return;
        client->state = game::PlayerState::kLobby;
        client->room.reset();
      });
    }
  };
  events.retired = [weak = weak_from_this()](game::Room::Ptr room) {
    if (auto self = weak.lock()) {
      asio::post(self->strand_, [self, room]() { self->rooms_.remove(room); });
    }
  };
  events.record_win = [weak = weak_from_this()](std::int64_t pid, GameMode mode) {
    if (auto self = weak.lock()) self->record_win(pid, mode);
  };
  return events;
}

void Application::start_random_room_locked(std::vector<ClientPtr> players, GameMode mode,
                                           int bot_count) {
  std::vector<game::Room::InitialPlayer> initial;
  initial.reserve(players.size());
  for (const auto& client : players) {
    initial.push_back({client->session, client->pid, client->name, false});
  }

  auto room = std::make_shared<game::Room>(ioc_, mode, "",
                                           mode == GameMode::kDuel ? 2 : 10,
                                           std::move(initial), make_room_events());
  rooms_.add(room);
  for (const auto& client : players) {
    ++client->match_token;
    client->state = game::PlayerState::kPlaying;
    client->room = room;
  }
  if (bot_count > 0) room->start_practice(bot_count, mode == GameMode::kDuel);
  else room->start_random();
}

void Application::record_win(std::int64_t pid, GameMode mode) {
  const std::string date = shanghai_date(epoch_ms());
  db_.post([pid, mode, date](MYSQL* conn) {
    const db::WinWrite write = db::LeaderboardRepository::add_win(conn, pid, mode, date);
    if (!write.ok) {
      log_error("胜场写入失败 pid=" + std::to_string(pid) + " date=" + date +
                " error=" + write.message);
    }
  });
}

}  // namespace cowboy::app
