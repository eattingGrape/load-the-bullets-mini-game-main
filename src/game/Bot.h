#pragma once

#include "game/Rules.h"

#include <cstdint>
#include <optional>
#include <random>
#include <vector>

namespace cowboy::game {

struct BotChoice {
  Act act = Act::kReload;
  std::optional<std::int64_t> target;  // 仅 GUN 有目标；人机 pid 可为负数
};

// 只读取公开存活列表和自己的弹药，不读取其他玩家本轮提交。
BotChoice choose_bot_action(std::int64_t pid, int ammo, bool is_duel,
                            const std::vector<std::int64_t>& alive_opponents,
                            std::mt19937& rng);

}  // namespace cowboy::game
