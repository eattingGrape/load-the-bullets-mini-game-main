#include "game/Mode.h"

namespace cowboy {

const char* mode_name(GameMode mode) {
  return mode == GameMode::kDuel ? "DUEL" : "MULTI";
}

const char* period_name(Period period) {
  return period == Period::kDaily ? "DAILY" : "TOTAL";
}

bool parse_mode(std::string_view text, GameMode& out) {
  if (text == "DUEL") {
    out = GameMode::kDuel;
    return true;
  }
  if (text == "MULTI") {
    out = GameMode::kMulti;
    return true;
  }
  return false;
}

bool parse_period(std::string_view text, Period& out) {
  if (text == "DAILY") {
    out = Period::kDaily;
    return true;
  }
  if (text == "TOTAL") {
    out = Period::kTotal;
    return true;
  }
  return false;
}

}  // namespace cowboy
