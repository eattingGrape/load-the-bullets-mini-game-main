#include "protocol/Message.h"

#include <array>

#include "protocol/Json.h"

namespace cowboy::protocol {
namespace {

constexpr std::array<std::pair<MessageType, const char*>, 15> kTypes{{
    {MessageType::kRegister, "REGISTER"},
    {MessageType::kLogin, "LOGIN"},
    {MessageType::kRename, "RENAME"},
    {MessageType::kGetLeaderboard, "GET_LEADERBOARD"},
    {MessageType::kMatch, "MATCH"},
    {MessageType::kMatchCancel, "MATCH_CANCEL"},
    {MessageType::kCreateRoom, "CREATE_ROOM"},
    {MessageType::kRoomQuery, "ROOM_QUERY"},
    {MessageType::kJoinRoom, "JOIN_ROOM"},
    {MessageType::kRoomBot, "ROOM_BOT"},
    {MessageType::kStartGame, "START_GAME"},
    {MessageType::kLeaveRoom, "LEAVE_ROOM"},
    {MessageType::kAction, "ACTION"},
    {MessageType::kExitSpectate, "EXIT_SPECTATE"},
    {MessageType::kBackToLobby, "BACK_TO_LOBBY"},
}};

bool require_string(const Json& object, const char* key, std::string& error) {
  std::string ignored;
  return required_string(object, key, ignored, error);
}

bool allow_string(const Json& object, const char* key, std::string& error) {
  std::string ignored;
  return optional_string(object, key, ignored, error);
}

bool allow_bool(const Json& object, const char* key, std::string& error) {
  const auto found = object.find(key);
  if (found == object.end()) return true;
  if (!found->is_boolean()) {
    error = std::string("字段 ") + key + " 必须是布尔值";
    return false;
  }
  return true;
}

}  // namespace

bool parse_message_type(std::string_view value, MessageType& out) {
  for (const auto& entry : kTypes) {
    if (value == entry.second) {
      out = entry.first;
      return true;
    }
  }
  return false;
}

const char* message_name(MessageType type) {
  for (const auto& entry : kTypes) {
    if (entry.first == type) return entry.second;
  }
  return "UNKNOWN";
}

const char* ack_name(MessageType type) {
  switch (type) {
    case MessageType::kRegister: return "REGISTER_ACK";
    case MessageType::kLogin: return "LOGIN_ACK";
    case MessageType::kRename: return "RENAME_ACK";
    case MessageType::kMatchCancel: return "MATCH_CANCEL_ACK";
    case MessageType::kCreateRoom: return "CREATE_ROOM_ACK";
    case MessageType::kRoomQuery: return "ROOM_PREVIEW";
    case MessageType::kJoinRoom: return "JOIN_ACK";
    case MessageType::kRoomBot: return "ROOM_BOT_ACK";
    case MessageType::kLeaveRoom: return "LEAVE_ROOM_ACK";
    case MessageType::kAction: return "ACTION_ACK";
    case MessageType::kExitSpectate: return "EXIT_SPECTATE_ACK";
    case MessageType::kBackToLobby: return "BACK_TO_LOBBY_ACK";
    case MessageType::kGetLeaderboard: return "LEADERBOARD";
    case MessageType::kMatch: return "ERROR";
    case MessageType::kStartGame: return "ERROR";
  }
  return "ERROR";
}

std::optional<FieldError> validate_fields(MessageType type, const Json& object) {
  std::string error;

  switch (type) {
    case MessageType::kRegister:
      if (!require_string(object, "username", error) ||
          !require_string(object, "password", error) ||
          !allow_string(object, "name", error)) break;
      return std::nullopt;
    case MessageType::kLogin:
      if (!require_string(object, "username", error) ||
          !require_string(object, "password", error)) break;
      return std::nullopt;
    case MessageType::kRename:
      if (!require_string(object, "name", error)) break;
      return std::nullopt;
    case MessageType::kGetLeaderboard:
      if (!require_string(object, "mode", error) ||
          !require_string(object, "period", error)) break;
      return std::nullopt;
    case MessageType::kMatch:
      if (!require_string(object, "mode", error) || !allow_bool(object, "bot", error)) break;
      return std::nullopt;
    case MessageType::kMatchCancel:
      if (!require_string(object, "mode", error)) break;
      return std::nullopt;
    case MessageType::kCreateRoom: {
      if (!require_string(object, "mode", error) || !allow_bool(object, "practice", error)) break;
      std::int64_t ignored = 0;
      if (!optional_i64(object, "max_players", ignored, error)) break;
      return std::nullopt;
    }
    case MessageType::kRoomBot: {
      if (!require_string(object, "op", error)) break;
      std::int64_t ignored = 0;
      if (!optional_i64(object, "pid", ignored, error)) break;
      return std::nullopt;
    }
    case MessageType::kRoomQuery:
    case MessageType::kJoinRoom:
      if (!require_string(object, "room_code", error)) break;
      return std::nullopt;
    case MessageType::kAction: {
      if (!require_string(object, "act", error)) break;
      const auto target = object.find("target");
      if (target != object.end() && !target->is_number_integer()) {
        error = "字段 target 必须是整数";
        break;
      }
      return std::nullopt;
    }
    case MessageType::kStartGame:
    case MessageType::kLeaveRoom:
    case MessageType::kExitSpectate:
    case MessageType::kBackToLobby:
      return std::nullopt;
  }
  return FieldError{"BAD_FIELDS", error, ack_name(type)};
}

}  // namespace cowboy::protocol
