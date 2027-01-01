#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "protocol/Json.h"

namespace cowboy::protocol {

enum class MessageType : std::uint8_t {
  kRegister,
  kLogin,
  kRename,
  kGetLeaderboard,
  kMatch,
  kMatchCancel,
  kCreateRoom,
  kRoomQuery,
  kJoinRoom,
  kRoomBot,
  kStartGame,
  kLeaveRoom,
  kAction,
  kExitSpectate,
  kBackToLobby,
};

struct ParseResult {
  bool ok = false;
  MessageType type = MessageType::kRegister;
  std::string type_name;
  std::string code;
  std::string message;
};

struct FieldError {
  std::string code;
  std::string message;
  std::string ack_type;
};

bool parse_message_type(std::string_view value, MessageType& out);
const char* message_name(MessageType type);
const char* ack_name(MessageType type);
std::optional<FieldError> validate_fields(MessageType type, const Json& object);

}  // namespace cowboy::protocol
