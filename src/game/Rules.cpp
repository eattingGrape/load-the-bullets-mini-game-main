#include "game/Rules.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace cowboy::game {
namespace {

// §4.2 判定表：行 = 攻击方动作，列 = 受击方动作。
constexpr Verdict kTable[5][5] = {
    // 受击方:  RELOAD       GUN         BOMB        SHIELD       SHIELD_BOMB
    /* RELOAD      */ {Verdict::kDraw, Verdict::kDie, Verdict::kDie, Verdict::kDraw, Verdict::kDraw},
    /* GUN         */ {Verdict::kKill, Verdict::kDraw, Verdict::kBoth, Verdict::kBlock, Verdict::kKill},
    /* BOMB        */ {Verdict::kKill, Verdict::kKill, Verdict::kDraw, Verdict::kKill, Verdict::kBlock},
    /* SHIELD      */ {Verdict::kDraw, Verdict::kBlock, Verdict::kDie, Verdict::kDraw, Verdict::kDraw},
    /* SHIELD_BOMB */ {Verdict::kDraw, Verdict::kDie, Verdict::kBlock, Verdict::kDraw, Verdict::kDraw},
};

constexpr int kActCount = static_cast<int>(Act::kShieldBomb) + 1;
static_assert(sizeof(kTable) / sizeof(kTable[0]) == kActCount,
              "判定表行数必须与动作数一致");
static_assert(sizeof(kTable[0]) / sizeof(kTable[0][0]) == kActCount,
              "判定表列数必须与动作数一致");

}  // namespace

const char* act_name(Act act) {
  switch (act) {
    case Act::kReload:
      return "RELOAD";
    case Act::kGun:
      return "GUN";
    case Act::kBomb:
      return "BOMB";
    case Act::kShield:
      return "SHIELD";
    case Act::kShieldBomb:
      return "SHIELD_BOMB";
  }
  return "RELOAD";
}

bool parse_act(std::string_view text, Act& out) {
  if (text == "RELOAD") {
    out = Act::kReload;
  } else if (text == "GUN") {
    out = Act::kGun;
  } else if (text == "BOMB") {
    out = Act::kBomb;
  } else if (text == "SHIELD") {
    out = Act::kShield;
  } else if (text == "SHIELD_BOMB") {
    out = Act::kShieldBomb;
  } else {
    return false;
  }
  return true;
}

const char* verdict_name(Verdict verdict) {
  switch (verdict) {
    case Verdict::kDraw:
      return "DRAW";
    case Verdict::kKill:
      return "KILL";
    case Verdict::kBoth:
      return "BOTH";
    case Verdict::kDie:
      return "DIE";
    case Verdict::kBlock:
      return "BLOCK";
  }
  return "DRAW";
}

Verdict judge(Act attacker, Act defender) {
  return kTable[static_cast<int>(attacker)][static_cast<int>(defender)];
}

RoundResult resolve_round(const std::vector<PlayerView>& players,
                          const std::vector<Submission>& submissions, bool is_duel) {
  RoundResult result;

  // 本轮开始时的存活快照：BOMB 群攻与目标校验都只读这份快照，
  // 不按边结算边移除，避免结果依赖遍历顺序（§4.4）。
  std::unordered_set<std::int64_t> alive;
  std::unordered_map<std::int64_t, int> ammo;
  std::vector<std::int64_t> order;
  for (const auto& player : players) {
    ammo[player.pid] = player.ammo;
    if (player.alive) {
      alive.insert(player.pid);
      order.push_back(player.pid);
    }
  }

  std::unordered_map<std::int64_t, Submission> submissions_by_pid;
  for (const auto& submission : submissions) {
    submissions_by_pid[submission.pid] = submission;
  }

  struct Actor {
    std::int64_t pid;
    Act requested;
    Act effective;
    std::optional<std::int64_t> target;
    ActWarning warning;
  };

  std::vector<Actor> actors;
  actors.reserve(order.size());

  for (std::int64_t pid : order) {
    Actor actor{pid, Act::kReload, Act::kReload, std::nullopt, ActWarning::kNone};

    const auto submitted = submissions_by_pid.find(pid);
    if (submitted != submissions_by_pid.end()) {
      const Submission& submission = submitted->second;
      actor.requested = submission.act;
      actor.effective = submission.act;

      // 弹药兜底优先于目标兜底（§4.4 第 1 步的列举顺序）。
      if (actor.effective == Act::kGun && ammo[pid] < kGunCost) {
        actor.effective = Act::kReload;
        actor.warning = ActWarning::kLowAmmoReload;
      } else if (actor.effective == Act::kBomb && ammo[pid] < kBombCost) {
        actor.effective = Act::kReload;
        actor.warning = ActWarning::kLowAmmoReload;
      }

      if (actor.effective == Act::kGun) {
        if (is_duel) {
          // 双人固定打对手，忽略客户端 target（§4.6）。
          for (std::int64_t other : order) {
            if (other != pid) {
              actor.target = other;
              break;
            }
          }
          if (!actor.target) {
            actor.effective = Act::kShield;
            actor.warning = ActWarning::kInvalidTargetShield;
          }
        } else if (submission.target && *submission.target != pid &&
                   alive.count(*submission.target) > 0) {
          actor.target = *submission.target;
        } else {
          actor.effective = Act::kShield;
          actor.warning = ActWarning::kInvalidTargetShield;
        }
      }
    }

    actors.push_back(actor);
  }

  std::unordered_map<std::int64_t, Act> effective_by_pid;
  for (const auto& actor : actors) effective_by_pid[actor.pid] = actor.effective;

  // §4.4 第 2 步：建立 GUN 攻击关系（有效动作 = GUN 且目标有效），用于判断互射。
  std::unordered_map<std::int64_t, std::int64_t> gun_target;
  gun_target.reserve(actors.size());
  for (const auto& actor : actors) {
    if (actor.effective == Act::kGun && actor.target) {
      gun_target[actor.pid] = *actor.target;
    }
  }

  std::unordered_set<std::int64_t> died;
  std::unordered_map<std::int64_t, int> kills;
  for (std::int64_t pid : order) kills[pid] = 0;

  const auto defender_act = [&effective_by_pid](std::int64_t pid) {
    const auto found = effective_by_pid.find(pid);
    return found == effective_by_pid.end() ? Act::kReload : found->second;
  };

  const auto apply_verdict = [&died, &kills](std::int64_t attacker, std::int64_t defender,
                                             Verdict verdict) {
    switch (verdict) {
      case Verdict::kKill:
        died.insert(defender);
        kills[attacker] += 1;
        break;
      case Verdict::kBoth:
        died.insert(attacker);
        died.insert(defender);
        kills[attacker] += 1;
        break;
      case Verdict::kDie:
        died.insert(attacker);
        break;
      case Verdict::kBlock:
      case Verdict::kDraw:
        break;
    }
  };

  // §4.4 第 4、5 步：只有 GUN / BOMB 产生攻击事件。
  for (const auto& actor : actors) {
    if (actor.effective == Act::kGun && actor.target) {
      const std::int64_t target = *actor.target;
      Verdict verdict = judge(Act::kGun, defender_act(target));
      if (verdict == Verdict::kDraw && defender_act(target) == Act::kGun) {
        // §4.2/§4.3 互射感知：只有受击方的枪口也指着攻击者才双活，否则命中。
        const auto back = gun_target.find(target);
        verdict = back != gun_target.end() && back->second == actor.pid ? Verdict::kDraw
                                                                        : Verdict::kKill;
      }
      result.events.push_back(AttackEvent{Act::kGun, actor.pid, target, verdict});
      apply_verdict(actor.pid, target, verdict);
    } else if (actor.effective == Act::kBomb) {
      for (std::int64_t other : order) {
        if (other == actor.pid) continue;  // 炸弹玩家不吃自己的炸弹
        const Verdict verdict = judge(Act::kBomb, defender_act(other));
        result.events.push_back(AttackEvent{Act::kBomb, actor.pid, other, verdict});
        apply_verdict(actor.pid, other, verdict);
      }
    }
  }

  // §4.4 第 6、7 步：统一置死（取并集，只死一次）后结算资源。
  for (const auto& actor : actors) {
    ResolvedPlayer resolved;
    resolved.pid = actor.pid;
    resolved.requested = actor.requested;
    resolved.effective = actor.effective;
    resolved.target = actor.target;
    resolved.warning = actor.warning;
    resolved.alive_after = died.count(actor.pid) == 0;
    resolved.kills_gained = kills[actor.pid];

    int ammo_after = ammo[actor.pid];
    switch (actor.effective) {
      case Act::kReload:
        ammo_after += 1;  // 无上限
        break;
      case Act::kGun:
        ammo_after = std::max(0, ammo_after - kGunCost);  // 被挡/双亡/自己死亡都扣
        break;
      case Act::kBomb:
        ammo_after = 0;  // 清空全部，即使被挡或自己死亡
        break;
      case Act::kShield:
      case Act::kShieldBomb:
        break;
    }
    resolved.ammo_after = ammo_after;

    if (!resolved.alive_after) result.deaths.push_back(actor.pid);
    result.players.push_back(resolved);
  }

  return result;
}

}  // namespace cowboy::game
