#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "protocol/Json.h"
#include "protocol/Message.h"

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const std::string& label) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "[FAIL] " << label << '\n';
  }
}

using cowboy::protocol::Json;
using cowboy::protocol::MessageType;

void test_parse() {
  auto parsed = cowboy::protocol::parse_object(R"({"type":"LOGIN"})");
  check(parsed.ok && parsed.value.is_object(), "合法对象可解析");
  check(!cowboy::protocol::parse_object("{").ok, "截断 JSON 被拒绝");
  check(!cowboy::protocol::parse_object("plain text").ok, "普通字符串不是合法 JSON");
  check(!cowboy::protocol::parse_object("[]").ok, "数组被拒绝");
  check(!cowboy::protocol::parse_object("null").ok, "null 被拒绝");
  check(!cowboy::protocol::parse_object("12").ok, "数字被拒绝");

  std::string value;
  std::string error;
  Json object{{"s", "ok"}, {"n", 4}};
  check(cowboy::protocol::required_string(object, "s", value, error) && value == "ok",
        "必填字符串读取");
  check(!cowboy::protocol::required_string(object, "missing", value, error),
        "缺字符串字段被拒绝");
  check(!cowboy::protocol::required_string(object, "n", value, error),
        "数字不能作为字符串");
  std::int64_t number = 0;
  check(cowboy::protocol::optional_i64(object, "n", number, error) && number == 4,
        "可选整数读取");
  check(!cowboy::protocol::optional_i64(object, "s", number, error),
        "字符串不能作为整数");

  const Json error_frame = cowboy::protocol::error_message("CODE", "消息");
  check(error_frame["type"] == "ERROR" && error_frame["code"] == "CODE" &&
            error_frame["msg"] == "消息",
        "统一 ERROR 结构");
  const Json ack = cowboy::protocol::ack_message("TEST_ACK", false, "no");
  check(ack["type"] == "TEST_ACK" && ack["ok"] == false && ack["msg"] == "no",
        "统一 ACK 结构");
}

void test_types_and_fields() {
  const std::vector<std::pair<std::string, Json>> requests = {
      {"REGISTER", {{"type", "REGISTER"}, {"username", "abc"}, {"password", "123456"}}},
      {"LOGIN", {{"type", "LOGIN"}, {"username", "abc"}, {"password", "123456"}}},
      {"RENAME", {{"type", "RENAME"}, {"name", "牛仔"}}},
      {"GET_LEADERBOARD", {{"type", "GET_LEADERBOARD"}, {"mode", "DUEL"}, {"period", "DAILY"}}},
      {"MATCH", {{"type", "MATCH"}, {"mode", "DUEL"}}},
      {"MATCH_CANCEL", {{"type", "MATCH_CANCEL"}, {"mode", "DUEL"}}},
      {"CREATE_ROOM", {{"type", "CREATE_ROOM"}, {"mode", "MULTI"}, {"max_players", 10}}},
      {"ROOM_QUERY", {{"type", "ROOM_QUERY"}, {"room_code", "0123"}}},
      {"JOIN_ROOM", {{"type", "JOIN_ROOM"}, {"room_code", "0123"}}},
      {"ROOM_BOT", {{"type", "ROOM_BOT"}, {"op", "ADD"}}},
      {"START_GAME", {{"type", "START_GAME"}}},
      {"LEAVE_ROOM", {{"type", "LEAVE_ROOM"}}},
      {"ACTION", {{"type", "ACTION"}, {"act", "GUN"}, {"target", 2}}},
      {"EXIT_SPECTATE", {{"type", "EXIT_SPECTATE"}}},
      {"BACK_TO_LOBBY", {{"type", "BACK_TO_LOBBY"}}},
  };

  for (const auto& entry : requests) {
    MessageType type;
    const std::string& name = entry.first;
    check(cowboy::protocol::parse_message_type(name, type), name + " 被识别");
    check(name == cowboy::protocol::message_name(type), name + " 名称往返");
    check(!cowboy::protocol::validate_fields(type, entry.second), name + " 合法字段通过");
    Json bad = entry.second;
    if (name == "START_GAME" || name == "LEAVE_ROOM" || name == "EXIT_SPECTATE" ||
        name == "BACK_TO_LOBBY") {
      continue;
    }
    if (name == "ACTION") {
      bad["target"] = "2";
    } else if (name == "CREATE_ROOM") {
      bad["max_players"] = "10";
    } else {
      bad.erase(name == "REGISTER" || name == "LOGIN" ? "password" :
                name == "RENAME" ? "name" :
                name == "ROOM_BOT" ? "op" :
                name == "ROOM_QUERY" || name == "JOIN_ROOM" ? "room_code" : "mode");
    }
    const auto error = cowboy::protocol::validate_fields(type, bad);
    check(error.has_value() && !error->message.empty(), name + " 错字段返回可控错误");
  }

  MessageType ignored;
  check(!cowboy::protocol::parse_message_type("PING", ignored), "自定义 PING 不属于协议");
  check(!cowboy::protocol::parse_message_type("", ignored), "空类型未知");
  check(std::string(cowboy::protocol::ack_name(MessageType::kRegister)) == "REGISTER_ACK",
        "注册 ACK 映射");
  check(std::string(cowboy::protocol::ack_name(MessageType::kRoomQuery)) == "ROOM_PREVIEW",
        "看房响应映射");
  check(std::string(cowboy::protocol::ack_name(MessageType::kStartGame)) == "ERROR",
        "开始游戏没有伪 ACK");
  check(std::string(cowboy::protocol::ack_name(MessageType::kRoomBot)) == "ROOM_BOT_ACK",
        "人机管理 ACK 映射");

  const Json bad_bot{{"type", "MATCH"}, {"mode", "DUEL"}, {"bot", "yes"}};
  const auto bot_error = cowboy::protocol::validate_fields(MessageType::kMatch, bad_bot);
  check(bot_error.has_value() && !bot_error->message.empty(), "MATCH.bot 必须是布尔值");
  const Json practice_ok{{"type", "CREATE_ROOM"}, {"mode", "MULTI"}, {"practice", true}};
  check(!cowboy::protocol::validate_fields(MessageType::kCreateRoom, practice_ok),
        "CREATE_ROOM.practice 合法通过");
  const Json remove_bot{{"type", "ROOM_BOT"}, {"op", "REMOVE"}, {"pid", -1}};
  check(!cowboy::protocol::validate_fields(MessageType::kRoomBot, remove_bot),
        "ROOM_BOT.REMOVE 带 pid 合法通过");
}

}  // namespace

int main() {
  test_parse();
  test_types_and_fields();
  std::cout << "protocol_test assertions=" << checks << " failures=" << failures << '\n';
  return failures == 0 ? 0 : 1;
}
