#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "auth/AuthService.h"
#include "game/PlayerState.h"
#include "game/RoomManager.h"

namespace cowboy::app {

class Application : public std::enable_shared_from_this<Application> {
 public:
  using Session = net::WsSession::Ptr;

  Application(boost::asio::io_context& ioc, db::DbService& db);

  void handle_message(Session session, std::string text);
  void handle_close(Session session, std::string reason);
  void stop();

 private:
  struct Client {
    Session session;
    std::int64_t pid = 0;
    std::string name;
    game::PlayerState state = game::PlayerState::kLobby;
    std::uint64_t match_token = 0;
    std::int64_t match_deadline_ms = 0;
    std::weak_ptr<game::Room> room;
    bool auth_pending = false;
    std::uint64_t auth_token = 0;
  };
  using ClientPtr = std::shared_ptr<Client>;
  using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;

  void dispatch_locked(const Session& session, const std::string& text);
  void disconnect_client_locked(std::uint64_t session_id, const std::string& reason);
  ClientPtr ensure_client_locked(const Session& session);
  ClientPtr find_client_locked(std::uint64_t session_id);
  bool require_lobby_locked(const ClientPtr& client, const std::string& ack = "ERROR");

  void handle_register_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_login_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_rename_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_leaderboard_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_match_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_match_cancel_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_create_room_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_room_query_locked(const ClientPtr& client, const protocol::Json& request);
  void handle_join_room_locked(const ClientPtr& client, const protocol::Json& request);

  game::RoomEvents make_room_events();
  void start_random_room_locked(std::vector<ClientPtr> players, GameMode mode, int bot_count);
  void record_win(std::int64_t pid, GameMode mode);
  static bool remove_from_queue(std::deque<ClientPtr>& queue, std::uint64_t session_id);

  boost::asio::io_context& ioc_;
  db::DbService& db_;
  Strand strand_;
  auth::AuthService auth_;
  game::RoomManager rooms_;
  std::unordered_map<std::uint64_t, ClientPtr> clients_;
  std::unordered_map<std::int64_t, std::uint64_t> online_;

  std::deque<ClientPtr> duel_queue_;
  boost::asio::steady_timer duel_timer_;
  bool stopping_ = false;
};

}  // namespace cowboy::app
