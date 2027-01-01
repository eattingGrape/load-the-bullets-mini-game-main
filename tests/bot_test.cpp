#include <iostream>
#include <random>
#include <vector>

#include "game/Bot.h"
#include "game/Rules.h"

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const char* label) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "[FAIL] " << label << '\n';
  }
}

}  // namespace

int main() {
  std::mt19937 rng(1234567);
  for (int ammo = 0; ammo <= 12; ++ammo) {
    for (int iteration = 0; iteration < 500; ++iteration) {
      const auto choice = cowboy::game::choose_bot_action(1, ammo, false, {2, 3, 4}, rng);
      if (ammo == 0) check(choice.act == cowboy::game::Act::kReload, "无弹 Bot 必装弹");
      if (choice.act == cowboy::game::Act::kGun) {
        check(ammo >= cowboy::game::kGunCost, "Bot 开枪弹药足够");
        check(choice.target.has_value() && *choice.target >= 2 && *choice.target <= 4,
              "Bot 多人目标存活且非自己");
      }
      if (choice.act == cowboy::game::Act::kBomb) {
        check(ammo >= cowboy::game::kBombCost, "Bot 炸弹弹药足够");
      }
    }
  }
  const auto duel = cowboy::game::choose_bot_action(0, 1, true, {9}, rng);
  check(duel.act != cowboy::game::Act::kGun ||
            (duel.target.has_value() && *duel.target == 9),
        "双人 Bot 目标固定对手");
  const auto no_target = cowboy::game::choose_bot_action(0, 1, false, {}, rng);
  check(no_target.act != cowboy::game::Act::kGun, "无合法目标时 Bot 不开枪");
  for (int iteration = 0; iteration < 500; ++iteration) {
    const auto neg = cowboy::game::choose_bot_action(-1, 1, false, {-2, 1}, rng);
    if (neg.act == cowboy::game::Act::kGun) {
      check(neg.target.has_value() && (*neg.target == -2 || *neg.target == 1),
            "人机可瞄准负数 pid 人机");
    }
  }

  std::cout << "bot_test assertions=" << checks << " failures=" << failures << '\n';
  return failures == 0 ? 0 : 1;
}
