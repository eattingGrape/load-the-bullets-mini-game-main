#include "game/Bot.h"

#include <algorithm>

namespace cowboy::game {

BotChoice choose_bot_action(std::int64_t, int ammo, bool is_duel,
                            const std::vector<std::int64_t>& alive_opponents,
                            std::mt19937& rng) {
  BotChoice choice;
  if (ammo <= 0) return choice;

  const int roll = std::uniform_int_distribution<int>(1, 100)(rng);
  if (ammo >= 5 && roll <= 35) {
    choice.act = Act::kBomb;
  } else if (roll <= 75) {
    choice.act = Act::kGun;
  } else if (roll <= 88) {
    choice.act = Act::kReload;
  } else if (roll <= 96) {
    choice.act = Act::kShield;
  } else {
    choice.act = Act::kShieldBomb;
  }

  if (choice.act == Act::kGun) {
    if (is_duel) {
      if (!alive_opponents.empty()) choice.target = alive_opponents.front();
    } else if (!alive_opponents.empty()) {
      const auto index = std::uniform_int_distribution<std::size_t>(
          0, alive_opponents.size() - 1)(rng);
      choice.target = alive_opponents[index];
    } else {
      choice.act = Act::kShield;
    }
  }
  return choice;
}

}  // namespace cowboy::game
