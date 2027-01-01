#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cowboy::game {

// §4.1 动作。枚举顺序必须与判定表列顺序一致。
enum class Act {
  kReload = 0,
  kGun = 1,
  kBomb = 2,
  kShield = 3,
  kShieldBomb = 4,
};

// §4.2 判定结果。
enum class Verdict { kDraw, kKill, kBoth, kDie, kBlock };

// §4.4 第 1 步的兜底提示。kNone 表示动作按请求生效。
enum class ActWarning { kNone, kLowAmmoReload, kInvalidTargetShield };

constexpr int kGunCost = 1;
constexpr int kBombCost = 5;

const char* act_name(Act act);
bool parse_act(std::string_view text, Act& out);
const char* verdict_name(Verdict verdict);

// §4.2 判定表。只有 kGun / kBomb 会作为攻击方被结算，
// 其余三行仅用于表完整性（不会产生攻击事件）。
// 注意：kGun 对 kGun 的 DRAW 仅在互射时成立，结算时由 resolve_round 按目标关系区分。
Verdict judge(Act attacker, Act defender);

struct PlayerView {
  std::int64_t pid = 0;
  int ammo = 0;
  bool alive = true;
};

// 一条提交。未提交的存活玩家由 resolve_round 兜底为 RELOAD。
// 双人局忽略 target，固定打对手（§4.6）。
// 目标存在性由 optional 表达：人机 pid 可为负数或 0，不得用正负判断有无目标（R-18）。
struct Submission {
  std::int64_t pid = 0;
  Act act = Act::kReload;
  std::optional<std::int64_t> target;  // nullopt 表示没有目标
};

struct ResolvedPlayer {
  std::int64_t pid = 0;
  Act requested = Act::kReload;
  Act effective = Act::kReload;
  std::optional<std::int64_t> target;  // nullopt 表示没有目标
  ActWarning warning = ActWarning::kNone;
  int ammo_after = 0;
  bool alive_after = false;
  int kills_gained = 0;
};

// R-20：单次有效攻击的判定记录，仅用于回合揭示，不参与任何规则判定。
struct AttackEvent {
  Act attack = Act::kGun;  // 只会是 kGun 或 kBomb
  std::int64_t attacker = 0;
  std::int64_t target = 0;
  Verdict verdict = Verdict::kDraw;
};

struct RoundResult {
  // 只包含本轮开始时存活的玩家，顺序与入参 players 一致。
  std::vector<ResolvedPlayer> players;
  // 本轮死亡的 pid（本轮开始时存活、结算后死亡），顺序同上。
  std::vector<std::int64_t> deaths;
  // R-20 判定记录：按 players 顺序、同一攻击者 GUN 先于 BOMB、BOMB 目标按 players 顺序。
  std::vector<AttackEvent> events;
};

// §4.4 单轮结算全流程（纯函数，不依赖任何 I/O）。
// players 为结算前快照；submissions 为已锁定提交；is_duel 表示双人局。
RoundResult resolve_round(const std::vector<PlayerView>& players,
                          const std::vector<Submission>& submissions, bool is_duel);

}  // namespace cowboy::game
