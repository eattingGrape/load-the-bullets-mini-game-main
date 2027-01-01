// T1 规则引擎单测：覆盖 AC-01 ~ AC-07 与 §12.6 关键用例。
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "game/Rules.h"

namespace {

using cowboy::game::Act;
using cowboy::game::ActWarning;
using cowboy::game::PlayerView;
using cowboy::game::ResolvedPlayer;
using cowboy::game::RoundResult;
using cowboy::game::Submission;
using cowboy::game::Verdict;

int g_checks = 0;
int g_failed = 0;

void section(const std::string& name) { std::cout << "\n== " << name << " ==\n"; }

void check(bool ok, const std::string& label) {
  ++g_checks;
  if (!ok) {
    ++g_failed;
    std::cout << "  [FAIL] " << label << "\n";
  }
}

void check_eq(long long actual, long long expected, const std::string& label) {
  ++g_checks;
  if (actual != expected) {
    ++g_failed;
    std::cout << "  [FAIL] " << label << " 实际=" << actual << " 期望=" << expected << "\n";
  }
}

void check_str(const std::string& actual, const std::string& expected,
               const std::string& label) {
  ++g_checks;
  if (actual != expected) {
    ++g_failed;
    std::cout << "  [FAIL] " << label << " 实际=" << actual << " 期望=" << expected << "\n";
  }
}

const ResolvedPlayer* find_player(const RoundResult& result, int pid) {
  for (const auto& player : result.players) {
    if (player.pid == pid) return &player;
  }
  return nullptr;
}

bool has_death(const RoundResult& result, int pid) {
  for (std::int64_t dead : result.deaths) {
    if (dead == pid) return true;
  }
  return false;
}

std::vector<PlayerView> make_players(const std::vector<int>& ammo) {
  std::vector<PlayerView> players;
  for (std::size_t i = 0; i < ammo.size(); ++i) {
    players.push_back(PlayerView{static_cast<int>(i + 1), ammo[i], true});
  }
  return players;
}

Submission sub(int pid, Act act, int target = 0, bool has_target = false) {
  Submission submission;
  submission.pid = pid;
  submission.act = act;
  if (has_target) submission.target = target;
  return submission;
}

// ---------------------------------------------------------------- AC-01

void test_judge_table() {
  section("AC-01 判定表 25 格");

  const Act acts[5] = {Act::kReload, Act::kGun, Act::kBomb, Act::kShield, Act::kShieldBomb};
  const Verdict expected[5][5] = {
      {Verdict::kDraw, Verdict::kDie, Verdict::kDie, Verdict::kDraw, Verdict::kDraw},
      {Verdict::kKill, Verdict::kDraw, Verdict::kBoth, Verdict::kBlock, Verdict::kKill},
      {Verdict::kKill, Verdict::kKill, Verdict::kDraw, Verdict::kKill, Verdict::kBlock},
      {Verdict::kDraw, Verdict::kBlock, Verdict::kDie, Verdict::kDraw, Verdict::kDraw},
      {Verdict::kDraw, Verdict::kDie, Verdict::kBlock, Verdict::kDraw, Verdict::kDraw},
  };

  for (int row = 0; row < 5; ++row) {
    for (int col = 0; col < 5; ++col) {
      const Verdict actual = cowboy::game::judge(acts[row], acts[col]);
      check_str(cowboy::game::verdict_name(actual),
                cowboy::game::verdict_name(expected[row][col]),
                std::string("judge(") + cowboy::game::act_name(acts[row]) + "," +
                    cowboy::game::act_name(acts[col]) + ")");
    }
  }

  // 方向不对称必须成立（§4.2 目标感知）。
  check_str(cowboy::game::verdict_name(cowboy::game::judge(Act::kGun, Act::kBomb)), "BOTH",
            "GUN->BOMB 必须是 BOTH");
  check_str(cowboy::game::verdict_name(cowboy::game::judge(Act::kBomb, Act::kGun)), "KILL",
            "BOMB->GUN 必须是 KILL");

  Act parsed = Act::kReload;
  check(cowboy::game::parse_act("SHIELD_BOMB", parsed) && parsed == Act::kShieldBomb,
        "parse_act(SHIELD_BOMB)");
  check(!cowboy::game::parse_act("SHOOT", parsed), "parse_act 拒绝未知动作");
}

// ---------------------------------------------------------------- AC-02

void test_ammo() {
  section("AC-02 弹药无上限 / 炸弹门槛 / 无硬直");

  {
    const auto players = make_players({5});
    const RoundResult result = cowboy::game::resolve_round(players, {sub(1, Act::kReload)}, false);
    check_eq(find_player(result, 1)->ammo_after, 6, "5 弹药装弹后到 6（无上限）");
  }
  {
    const auto players = make_players({0});
    const RoundResult result = cowboy::game::resolve_round(players, {sub(1, Act::kReload)}, false);
    check_eq(find_player(result, 1)->ammo_after, 1, "0 弹药装弹后到 1");
  }
  {
    // 4 颗放炸弹 → 兜底 RELOAD（弹药 4→5），并给出低弹告警。
    const auto players = make_players({4, 0});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb)}, true);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kReload, "4 弹药放炸弹 → RELOAD");
    check(p1->warning == ActWarning::kLowAmmoReload, "4 弹药放炸弹 → LOW_AMMO_RELOAD");
    check_eq(p1->ammo_after, 5, "4 弹药兜底装弹后 5");
  }
  {
    // 6 颗放炸弹 → 清 0。
    const auto players = make_players({6, 0});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb)}, true);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kBomb, "6 弹药放炸弹 → 生效");
    check_eq(p1->ammo_after, 0, "炸弹清空全部弹药");
    check(p1->warning == ActWarning::kNone, "正常动作无告警");
  }
  {
    // 0 弹药开枪 → RELOAD。
    const auto players = make_players({0, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun)}, true);
    check(find_player(result, 1)->effective == Act::kReload, "0 弹药开枪 → RELOAD");
    check(find_player(result, 1)->warning == ActWarning::kLowAmmoReload, "0 弹药开枪 → 告警");
  }
  {
    // 无硬直：炸弹后下一轮只要弹药够就能立刻开枪（不存在强制装弹）。
    const auto players = make_players({5, 0});
    const RoundResult bombed =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb)}, true);
    check_eq(find_player(bombed, 1)->ammo_after, 0, "炸弹后弹药 0");

    std::vector<PlayerView> next = {{1, 0, true}, {2, 0, true}};
    const RoundResult reloaded =
        cowboy::game::resolve_round(next, {sub(1, Act::kReload)}, true);
    check_eq(find_player(reloaded, 1)->ammo_after, 1, "炸弹后下一轮装弹正常");

    std::vector<PlayerView> third = {{1, 1, true}, {2, 0, true}};
    const RoundResult shot = cowboy::game::resolve_round(third, {sub(1, Act::kGun)}, true);
    check(find_player(shot, 1)->effective == Act::kGun, "炸弹后无硬直，可直接开枪");
  }
  {
    // 弹药超过 5 仍然合法（8 颗）。
    const auto players = make_players({8, 0});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb)}, true);
    check(find_player(result, 1)->effective == Act::kBomb, "8 弹药放炸弹合法");
    check_eq(find_player(result, 1)->ammo_after, 0, "8 弹药炸弹后清 0");
  }
}

// ---------------------------------------------------------------- AC-03

void test_target_validation() {
  section("AC-03 非法目标 / 非法弹药兜底");

  // 多人：GUN 缺目标 → SHIELD + 告警。
  {
    const auto players = make_players({3, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun)}, false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kShield, "多人 GUN 缺目标 → SHIELD");
    check(p1->warning == ActWarning::kInvalidTargetShield, "缺目标 → INVALID_TARGET_SHIELD");
    check_eq(p1->ammo_after, 3, "SHIELD 不耗弹");
  }
  // 多人：目标是自己。
  {
    const auto players = make_players({3, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 1, true)}, false);
    check(find_player(result, 1)->effective == Act::kShield, "目标是自己 → SHIELD");
  }
  // 多人：目标不存在。
  {
    const auto players = make_players({3, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 999, true)}, false);
    check(find_player(result, 1)->effective == Act::kShield, "目标不存在 → SHIELD");
  }
  // 多人：目标是已死玩家。
  {
    std::vector<PlayerView> players = {{1, 3, true}, {2, 1, false}, {3, 1, true}};
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 2, true)}, false);
    check(find_player(result, 1)->effective == Act::kShield, "目标是死者 → SHIELD");
    check_eq(static_cast<long long>(result.players.size()), 2, "死者不进入本轮结算");
  }
  // 多人：合法目标正常生效且扣弹。
  {
    const auto players = make_players({3, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 2, true)}, false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kGun, "合法目标 → GUN 生效");
    check_eq(p1->ammo_after, 2, "GUN 消耗 1 颗");
    check(has_death(result, 2), "被瞄准的 RELOAD 玩家死亡");
  }
  // 双人：GUN 不带目标也打对手。
  {
    const auto players = make_players({1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun)}, true);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kGun, "双人 GUN 无需目标");
    check(p1->target.has_value() && *p1->target == 2, "双人 GUN 目标自动为对手");
    check(has_death(result, 2), "双人 GUN 命中 RELOAD 对手");
  }
  // 未提交 → 默认 RELOAD。
  {
    const auto players = make_players({2, 1});
    const RoundResult result = cowboy::game::resolve_round(players, {}, true);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kReload, "超时未提交 → RELOAD");
    check_eq(p1->ammo_after, 3, "超时 RELOAD 弹药 +1");
    check_eq(static_cast<long long>(result.deaths.size()), 0, "双方装弹无人死亡");
    check(!p1->target.has_value(), "非攻击动作没有目标（nullopt）");
  }
  // R-18 多人：负数 pid 人机是合法目标。
  {
    const std::vector<PlayerView> players = {{1, 3, true}, {-1, 1, true}, {-2, 1, true}};
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, -1, true)}, false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kGun, "瞄准负数 pid 人机 → GUN 生效");
    check(p1->target.has_value() && *p1->target == -1, "目标保留负数人机 pid");
    check_eq(p1->ammo_after, 2, "开枪消耗 1 颗");
    check(has_death(result, -1), "负数 pid 人机被命中死亡");
    check_eq(p1->kills_gained, 1, "击杀负数 pid 人机计 1");
  }
  // R-18 多人：目标是已死的负数 pid 人机 → SHIELD 不扣弹。
  {
    const std::vector<PlayerView> players = {{1, 3, true}, {-1, 1, false}, {-2, 1, true}};
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, -1, true)}, false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kShield, "瞄准已死负数 pid 人机 → SHIELD");
    check_eq(p1->ammo_after, 3, "非法目标兜底为防御不扣弹");
  }
  // R-18 多人：pid=0 也是合法目标（双人匹配人机 pid 约定，不得视为无目标）。
  {
    const std::vector<PlayerView> players = {{1, 1, true}, {0, 0, true}, {-1, 0, true}};
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 0, true)}, false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->effective == Act::kGun, "pid=0 作为多人目标有效");
    check(p1->target.has_value() && *p1->target == 0, "目标保留 pid=0");
    check(has_death(result, 0), "pid=0 目标被命中");
  }
  // R-18 多人：人机打人机正常，互射仍双活。
  {
    const std::vector<PlayerView> players = {{1, 1, true}, {-1, 1, true}, {-2, 1, true}};
    const RoundResult hit =
        cowboy::game::resolve_round(players, {sub(-1, Act::kGun, -2, true)}, false);
    const ResolvedPlayer* bot = find_player(hit, -1);
    check(bot->effective == Act::kGun && bot->target.has_value() && *bot->target == -2,
          "人机 GUN 瞄准负数 pid 人机生效");
    check_eq(bot->ammo_after, 0, "人机开枪消耗 1 颗");
    check(has_death(hit, -2), "人机命中另一台人机");
    check_eq(bot->kills_gained, 1, "人机击杀 +1");

    const RoundResult mutual =
        cowboy::game::resolve_round(players,
                                    {sub(-1, Act::kGun, -2, true), sub(-2, Act::kGun, -1, true)},
                                    false);
    check_eq(static_cast<long long>(mutual.deaths.size()), 0, "两台人机互射双活");
  }
}

// ---------------------------------------------------------------- AC-04

void test_duel_bo3() {
  section("AC-04 双人双亡与互射");

  // GUN ↔ BOMB 互为目标 → 同轮双亡。
  {
    const auto players = make_players({1, 5});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun), sub(2, Act::kBomb)}, true);
    check_eq(static_cast<long long>(result.deaths.size()), 2, "GUN↔BOMB 双亡");
    check(has_death(result, 1) && has_death(result, 2), "双方都死");
    check_eq(find_player(result, 1)->ammo_after, 0, "双亡方 GUN 仍扣弹");
    check_eq(find_player(result, 2)->ammo_after, 0, "双亡方 BOMB 仍清弹");
  }
  // 双方都 GUN → 双活。
  {
    const auto players = make_players({1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun), sub(2, Act::kGun)}, true);
    check_eq(static_cast<long long>(result.deaths.size()), 0, "双方 GUN → 双活");
    check_eq(find_player(result, 1)->kills_gained, 0, "互射双活不计击杀");
    check_eq(find_player(result, 2)->kills_gained, 0, "互射双活不计击杀");
  }
  // 双方都 BOMB → 双活。
  {
    const auto players = make_players({5, 5});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb), sub(2, Act::kBomb)}, true);
    check_eq(static_cast<long long>(result.deaths.size()), 0, "双方 BOMB → 双活");
    check_eq(find_player(result, 1)->ammo_after, 0, "炸弹后弹药清 0");
  }
  // GUN 打 SHIELD → 被挡。
  {
    const auto players = make_players({1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun), sub(2, Act::kShield)}, true);
    check_eq(static_cast<long long>(result.deaths.size()), 0, "GUN 被 SHIELD 挡下");
    check_eq(find_player(result, 1)->kills_gained, 0, "被挡不计击杀");
    check_eq(find_player(result, 1)->ammo_after, 0, "被挡仍扣弹");
  }
}

// ---------------------------------------------------------------- AC-05

void test_multi_mutual() {
  section("AC-05 多人 GUN 互射判定");

  // A→B→C→A 三人环形互射：没有任何互射对，每人被上一家命中 → 全死。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kGun, 1, true)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 3, "3 人环形无互射对 → 全死");
    check_eq(find_player(result, 1)->kills_gained, 1, "环形命中每人 +1 击杀");
    check_eq(find_player(result, 2)->kills_gained, 1, "环形命中每人 +1 击杀");
    check_eq(find_player(result, 3)->kills_gained, 1, "环形命中每人 +1 击杀");
  }
  // A↔B 互射 → 双活。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 1, true),
                                     sub(3, Act::kReload)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 0, "A↔B 互射双活");
  }
  // A→B、C→A：A 的枪口对着 B，挡不住 C → A 死、B 死、C 活。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kReload),
                                     sub(3, Act::kGun, 1, true)},
                                    false);
    check(has_death(result, 1) && has_death(result, 2), "A→B、C→A：A、B 死亡");
    check(!has_death(result, 3), "A→B、C→A：C 存活");
    check_eq(find_player(result, 1)->kills_gained, 1, "A 命中 B 计 +1");
    check_eq(find_player(result, 3)->kills_gained, 1, "C 命中 A 计 +1");
    check_eq(find_player(result, 2)->kills_gained, 0, "B 装弹无击杀");
  }
  // A↔B 互射、C→A：A/B 互相抵消；C 的子弹命中 A → A 死，B/C 活。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 1, true),
                                     sub(3, Act::kGun, 1, true)},
                                    false);
    check(has_death(result, 1), "A↔B 互射 + C→A：A 被 C 命中");
    check(!has_death(result, 2) && !has_death(result, 3), "B/C 存活");
    check_eq(find_player(result, 1)->kills_gained, 0, "互射不计击杀");
    check_eq(find_player(result, 2)->kills_gained, 0, "互射不计击杀");
    check_eq(find_player(result, 3)->kills_gained, 1, "C 命中 A 计 +1");
  }
  // A→B、B↔C：B 与 C 互射抵消；A 的子弹命中 B → B 死，A/C 活。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kGun, 2, true)},
                                    false);
    check(has_death(result, 2), "A→B、B↔C：B 被 A 命中");
    check(!has_death(result, 1) && !has_death(result, 3), "A/C 存活");
    check_eq(find_player(result, 1)->kills_gained, 1, "A 命中 B 计 +1");
    check_eq(find_player(result, 2)->kills_gained, 0, "互射不计击杀");
    check_eq(find_player(result, 3)->kills_gained, 0, "互射不计击杀");
  }
  // 4 人环形互射 → 全死。
  {
    const auto players = make_players({1, 1, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kGun, 4, true), sub(4, Act::kGun, 1, true)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 4, "4 人环形全死");
  }
  // 环形 + 外部炸弹叠加：A/B/C 成环，D 的炸弹命中三人。
  {
    const auto players = make_players({1, 1, 1, 5});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kGun, 1, true), sub(4, Act::kBomb)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 3, "环形 + 外部炸弹 → 3 人死亡");
    check(find_player(result, 4)->alive_after, "炸弹人未被瞄准 → 存活（4.5）");
    check_eq(find_player(result, 4)->kills_gained, 3, "炸弹杀 3 人计 3 次击杀");
  }
  // BOMB 不参与互射：A→B、B 出 BOMB、C 装弹 → A/B 因 BOTH 双亡，C 被炸死，三人全灭。
  {
    const auto players = make_players({1, 5, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kBomb),
                                     sub(3, Act::kReload)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 3, "枪打炸弹 + 炸弹群攻 → 全灭");
    check_eq(find_player(result, 1)->kills_gained, 1, "枪手命中炸弹人 +1");
    check_eq(find_player(result, 2)->kills_gained, 2, "炸弹人杀 A/C 计 2");
  }
}

// ---------------------------------------------------------------- AC-06

void test_bomb_semantics() {
  section("AC-06 炸弹不被 GUN 反杀");

  // A 出 BOMB、B/C 对 A 出 GUN → 三人全死（§4.5）。
  {
    const auto players = make_players({5, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kBomb), sub(2, Act::kGun, 1, true),
                                     sub(3, Act::kGun, 1, true)},
                                    false);
    check_eq(static_cast<long long>(result.deaths.size()), 3, "炸弹 + 双枪打炸弹人 → 全灭");
    check_eq(find_player(result, 1)->kills_gained, 2, "炸弹人杀 2 人");
    check_eq(find_player(result, 2)->kills_gained, 1, "BOTH 也给攻击方 +1");
    check_eq(find_player(result, 3)->kills_gained, 1, "BOTH 也给攻击方 +1");
  }
  // A 出炸弹、B 枪打 C → A 存活（炸弹人只在被 GUN 瞄准时才死）。
  {
    const auto players = make_players({5, 1, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kBomb), sub(2, Act::kGun, 3, true)},
                                    false);
    const ResolvedPlayer* p1 = find_player(result, 1);
    check(p1->alive_after, "炸弹人未被 GUN 瞄准 → 存活");
    check(has_death(result, 2) && has_death(result, 3), "被炸弹命中者死亡");
    check_eq(p1->kills_gained, 2, "炸弹人击杀 2");
  }
  // 炸弹打 GUN 只杀枪手，不因对方出 GUN 而自爆。
  {
    const auto players = make_players({5, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kBomb), sub(2, Act::kGun, 3, true), sub(3, Act::kReload)}, false);
    check(find_player(result, 1)->alive_after, "BOMB 对 GUN 不反伤炸弹人");
    check(has_death(result, 2), "GUN 玩家被炸死");
  }
  // SHIELD 只挡子弹，不挡炸弹。
  {
    const auto players = make_players({5, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kBomb), sub(2, Act::kShield), sub(3, Act::kShieldBomb)}, false);
    check(has_death(result, 2), "SHIELD 挡不住炸弹");
    check(!has_death(result, 3), "SHIELD_BOMB 挡住炸弹");
  }
  // SHIELD_BOMB 不挡子弹。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun, 2, true), sub(2, Act::kShieldBomb)}, false);
    check(has_death(result, 2), "SHIELD_BOMB 挡不住子弹");
  }
  // 死者只死一次：既在环上又被炸弹命中。
  {
    const auto players = make_players({1, 1, 1, 5});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kGun, 1, true), sub(4, Act::kBomb)},
                                    false);
    int a_count = 0;
    for (std::int64_t dead : result.deaths) {
      if (dead == 1) ++a_count;
    }
    check_eq(a_count, 1, "同轮多次致死只记录一次");
  }
}

// ---------------------------------------------------------------- AC-07 / 击杀归属

void test_kills_attribution() {
  section("AC-07 击杀归属");

  // 炸弹杀 9 人 → 9 次击杀。
  {
    std::vector<PlayerView> players;
    for (int i = 1; i <= 10; ++i) players.push_back(PlayerView{i, i == 1 ? 5 : 0, true});
    const RoundResult result = cowboy::game::resolve_round(players, {sub(1, Act::kBomb)}, false);
    check_eq(find_player(result, 1)->kills_gained, 9, "炸弹杀 9 人计 9 击杀");
    check_eq(static_cast<long long>(result.deaths.size()), 9, "其余 9 人死亡");
    check(find_player(result, 1)->alive_after, "炸弹人存活");
  }
  // 同一受害者被多把枪打 → 所有攻击者都 +1。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players,
        {sub(1, Act::kGun, 3, true), sub(2, Act::kGun, 3, true), sub(3, Act::kReload)}, false);
    check_eq(find_player(result, 1)->kills_gained, 1, "多攻击者：A +1");
    check_eq(find_player(result, 2)->kills_gained, 1, "多攻击者：B +1");
    check(has_death(result, 3), "受害者死亡");
  }
  // 同一受害者出 SHIELD → 两把枪都被挡，都不得分。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players,
        {sub(1, Act::kGun, 3, true), sub(2, Act::kGun, 3, true), sub(3, Act::kShield)}, false);
    check_eq(find_player(result, 1)->kills_gained, 0, "被 SHIELD 挡下不计击杀");
    check_eq(find_player(result, 2)->kills_gained, 0, "被 SHIELD 挡下不计击杀");
    check(!has_death(result, 3), "SHIELD 挡下多把枪");
  }
  // 死者的攻击仍然产生击杀。
  {
    const auto players = make_players({1, 1, 5});
    const RoundResult result =
        cowboy::game::resolve_round(players,
                                    {sub(1, Act::kGun, 3, true), sub(2, Act::kGun, 3, true),
                                     sub(3, Act::kBomb)},
                                    false);
    check(has_death(result, 1) && has_death(result, 2) && has_death(result, 3), "三人全灭");
    check_eq(find_player(result, 1)->kills_gained, 1, "死者 A 的攻击仍计击杀");
    check_eq(find_player(result, 2)->kills_gained, 1, "死者 B 的攻击仍计击杀");
    check_eq(find_player(result, 3)->kills_gained, 2, "炸弹人杀 2 人");
  }
  // 打空（目标装弹但自己没子弹）不计击杀。
  {
    const auto players = make_players({0, 1});
    const RoundResult result =
        cowboy::game::resolve_round(players, {sub(1, Act::kGun, 2, true)}, false);
    check_eq(find_player(result, 1)->kills_gained, 0, "兜底为 RELOAD 不计击杀");
  }
}

void test_duel_mutual_guard() {
  section("双人局双方固定互为目标 → 互射双活");

  const auto players = make_players({1, 1});
  const RoundResult result =
      cowboy::game::resolve_round(players, {sub(1, Act::kGun), sub(2, Act::kGun)}, true);
  check_eq(static_cast<long long>(result.deaths.size()), 0, "双人互射双活");
  check(result.players.size() == 2, "双人结算返回双方状态");
}

// ---------------------------------------------------------------- R-20

std::string event_signature(const cowboy::game::AttackEvent& event) {
  return std::string(cowboy::game::act_name(event.attack)) + ":" +
         std::to_string(event.attacker) + "->" + std::to_string(event.target) + ":" +
         cowboy::game::verdict_name(event.verdict);
}

void check_events(const RoundResult& result, const std::vector<std::string>& expected,
                  const std::string& label) {
  check_eq(static_cast<long long>(result.events.size()),
           static_cast<long long>(expected.size()), label + " 事件数量");
  const std::size_t count = std::min(result.events.size(), expected.size());
  for (std::size_t i = 0; i < count; ++i) {
    check_str(event_signature(result.events[i]), expected[i],
              label + " 事件[" + std::to_string(i) + "]");
  }
}

void test_attack_events() {
  section("R-20 events[] 攻击判定记录");

  // 被防御挡住 + 炸弹逐个目标（顺序按 players，BOMB 目标按 players）。
  {
    const auto players = make_players({1, 1, 5});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun, 2, true), sub(2, Act::kShield), sub(3, Act::kBomb)}, false);
    check_events(result, {"GUN:1->2:BLOCK", "BOMB:3->1:KILL", "BOMB:3->2:KILL"},
                 "多人格挡与炸弹群伤");
    check_eq(find_player(result, 3)->kills_gained, 2, "炸弹击杀数不变");
    check(has_death(result, 1) && has_death(result, 2) && !has_death(result, 3),
          "事件记录不改变死亡结果");
  }

  // GUN↔BOMB：BOTH + 反向 KILL。
  {
    const auto players = make_players({1, 5});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun), sub(2, Act::kBomb)}, true);
    check_events(result, {"GUN:1->2:BOTH", "BOMB:2->1:KILL"}, "双人同归于尽事件");
    check(has_death(result, 1) && has_death(result, 2), "同归于尽双亡不变");
  }

  // 互射双活（双人互射两条 DRAW）。
  {
    const auto players = make_players({1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun), sub(2, Act::kGun)}, true);
    check_events(result, {"GUN:1->2:DRAW", "GUN:2->1:DRAW"}, "双人互射事件");
  }

  // 多人互射 + 环外命中。
  {
    const auto players = make_players({1, 1, 1});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun, 2, true), sub(2, Act::kGun, 1, true),
                  sub(3, Act::kGun, 1, true)}, false);
    check_events(result, {"GUN:1->2:DRAW", "GUN:2->1:DRAW", "GUN:3->1:KILL"},
                 "多人互射与环外命中事件");
    check(has_death(result, 1) && !has_death(result, 2) && !has_death(result, 3),
          "互射抵消后仍被 C 命中");
  }

  // 炸弹对炸弹 DRAW，双方存活。
  {
    const auto players = make_players({5, 5});
    const RoundResult result = cowboy::game::resolve_round(
        players, {sub(1, Act::kBomb), sub(2, Act::kBomb)}, false);
    check_events(result, {"BOMB:1->2:DRAW", "BOMB:2->1:DRAW"}, "炸弹互不伤害事件");
    check(result.deaths.empty(), "炸弹对炸弹无死亡");
  }

  // 非攻击动作与兜底动作不产生事件。
  {
    const auto players = make_players({0, 1});
    const RoundResult fallback_low = cowboy::game::resolve_round(
        players, {sub(1, Act::kGun, 2, true), sub(2, Act::kShield)}, false);
    check_events(fallback_low, {}, "低弹兜底不产生事件");

    const auto players2 = make_players({1, 1});
    const RoundResult fallback_target = cowboy::game::resolve_round(
        players2, {sub(1, Act::kGun, 99, true), sub(2, Act::kReload)}, false);
    check_events(fallback_target, {}, "非法目标兜底不产生事件");
  }
}

}  // namespace

int main() {
  std::cout << "cowboy rules test\n";

  test_judge_table();
  test_ammo();
  test_target_validation();
  test_duel_bo3();
  test_multi_mutual();
  test_bomb_semantics();
  test_kills_attribution();
  test_duel_mutual_guard();
  test_attack_events();

  std::cout << "\n----------------------------------------\n";
  std::cout << "断言总数: " << g_checks << "  失败: " << g_failed << "\n";
  if (g_failed == 0) {
    std::cout << "PASS: 全部规则用例通过\n";
    return 0;
  }
  std::cout << "FAIL: 存在失败用例\n";
  return 1;
}
