#include "protocol/Json.h"

namespace cowboy::protocol {

ObjectParse parse_object(const std::string& text) {
  ObjectParse result;
  result.value = Json::parse(text, nullptr, false);
  if (result.value.is_discarded()) {
    result.code = "BAD_JSON";
    result.message = "消息必须是合法 JSON";
    return result;
  }
  if (!result.value.is_object()) {
    result.code = "BAD_MESSAGE";
    result.message = "消息必须是 JSON 对象";
    return result;
  }
  result.ok = true;
  return result;
}

bool required_string(const Json& object, const char* key, std::string& out,
                     std::string& error) {
  const auto found = object.find(key);
  if (found == object.end() || !found->is_string()) {
    error = std::string("字段 ") + key + " 必须是字符串";
    return false;
  }
  out = found->get<std::string>();
  return true;
}

bool optional_string(const Json& object, const char* key, std::string& out,
                     std::string& error) {
  const auto found = object.find(key);
  if (found == object.end()) return true;
  if (!found->is_string()) {
    error = std::string("字段 ") + key + " 必须是字符串";
    return false;
  }
  out = found->get<std::string>();
  return true;
}

bool optional_i64(const Json& object, const char* key, std::int64_t& out,
                  std::string& error) {
  const auto found = object.find(key);
  if (found == object.end()) return true;
  if (!found->is_number_integer()) {
    error = std::string("字段 ") + key + " 必须是整数";
    return false;
  }
  out = found->get<std::int64_t>();
  return true;
}

Json error_message(std::string code, std::string message) {
  return Json{{"type", "ERROR"}, {"code", std::move(code)}, {"msg", std::move(message)}};
}

Json ack_message(std::string type, bool ok, std::string message) {
  Json value{{"type", std::move(type)}, {"ok", ok}};
  if (!message.empty()) value["msg"] = std::move(message);
  return value;
}

std::string error_frame(std::string code, std::string message) {
  return error_message(std::move(code), std::move(message)).dump();
}

std::string ack_frame(std::string type, bool ok, std::string message) {
  return ack_message(std::move(type), ok, std::move(message)).dump();
}

}  // namespace cowboy::protocol
