#pragma once

#include <string_view>

namespace cowboy {

// §8.1 的 mode 字段。
enum class GameMode { kDuel, kMulti };

// §8.1 的 period 字段。
enum class Period { kDaily, kTotal };

const char* mode_name(GameMode mode);
const char* period_name(Period period);

bool parse_mode(std::string_view text, GameMode& out);
bool parse_period(std::string_view text, Period& out);

}  // namespace cowboy
