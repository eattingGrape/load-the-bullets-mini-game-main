#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace cowboy::protocol {

using Json = nlohmann::json;

struct ObjectParse {
  bool ok = false;
  Json value;
  std::string code;
  std::string message;
};

ObjectParse parse_object(const std::string& text);
bool required_string(const Json& object, const char* key, std::string& out,
                     std::string& error);
bool optional_string(const Json& object, const char* key, std::string& out,
                     std::string& error);
bool optional_i64(const Json& object, const char* key, std::int64_t& out,
                  std::string& error);
Json error_message(std::string code, std::string message);
Json ack_message(std::string type, bool ok, std::string message = {});
std::string error_frame(std::string code, std::string message);
std::string ack_frame(std::string type, bool ok, std::string message = {});

}  // namespace cowboy::protocol
