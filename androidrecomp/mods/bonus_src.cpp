// bonus_src.cpp -- the town's money and XP bonus, rewritten as readable C++ (local, 2026-12-05). Every payout of a
// job or a building passes through here: the amounts a reward gives are raised by the town's bonus percentages.
// It must do exactly what the game's functions did.
//
//   0x129051c  apply(manager, &money, &xp): each amount becomes amount + amount x bonus, rounded up. The bonus is
//              the sum of three parts, never below 0:
//                1. the manager's running sum from placed items (+0x98 XP, +0x9c money; each item's definition
//                   gives its share, the XML child Bonus money= exp=),
//                2. the values of the manager's formula entries (a map at +0x30 for XP, at +0x68 for money),
//                3. the rating part below (the same for both).
//   0xef3088   rating part(land rating): (percent per star / 100) x (whole stars, plus a half when half stars
//              count and the fraction is a half or more).
//   0x1290818  apply to a reward(manager, reward): money and XP of the reward through apply, written back when the
//              reward's rules say so (0x103efa8 with 2 and 4); XP then x the manager's XP multiplier (+0xa0),
//              cut to a whole number; with rule 8 each special currency gets the rating part too (0x12906bc) and
//              what that adds is added to the reward (0x103fe70).
//
// Written from the functions' instructions (tools\re.py fn). Still the game's, called from here: a formula entry's
// value 0x128ffb4, the map's next node 0x1456dc4, the current land's rating object 0xeb9d64 and its star value
// (method +0x30), the reward getters and rules, and the special currency routines.
//
// ARC_SRC_BONUS: unset or 1, these run in place of the game's. 0, the game's own run. check: source and the game's
// both run and their results are compared ("[bonus-src]"); for a reward the source runs on a copy, from the same
// random seed. The parts of the bonus are logged whenever they change, with the first payouts.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "game.h"
#include "mods_internal.h"

#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kApply = 0x129051c;
constexpr uint64_t kRatingPart = 0xef3088;
constexpr uint64_t kApplyToReward = 0x1290818;

constexpr uint64_t kRand = 0x19be020;            // rand()                                (import stub)
constexpr uint64_t kSrand = 0x19be370;           // srand(seed)                           (import stub)
constexpr uint64_t kFormulaContext = 0x1ae04f8;  // -> the object formula entries are evaluated with (made on first use)
constexpr uint64_t kLandRatings = 0x1ae4540;     // -> the list of land ratings (made on first use)
constexpr uint64_t kEntryValue = 0x128ffb4;      // (map node + 0x28, context) -> s0: the entry's value
constexpr uint64_t kMapNext = 0x1456dc4;         // (map node) -> the next node
constexpr uint64_t kCurrentRating = 0xeb9d64;    // (land ratings) -> the rating object of the land being played
constexpr uint64_t kRewardMoney = 0x103f500, kRewardXp = 0x103f66c, kRewardSpecial = 0x103f944;
constexpr uint64_t kRewardRule = 0x103efa8;      // (reward, mask) -> w0 bit 0
constexpr uint64_t kSpecialBonus = 0x12906bc;    // (unused, &amount, &key): the rating part on one special currency
constexpr uint64_t kSpecialAdd = 0x103fe70;      // (reward, &key, w2 = how much more)
constexpr uint64_t kSpecialKeyVtable = 0x19da378;
constexpr uint64_t kRewardCopy = 0x103ed78;      // (to 0x50 bytes, from)
constexpr uint64_t kRewardFree = 0x103ef1c;      // (reward): frees its two arrays

// The bonus manager (global 0x1afb0a0).
constexpr uint64_t kMgrXpMap = 0x30, kMgrMoneyMap = 0x68;  // map header; the first node is at header + 8
constexpr uint64_t kMgrXpItems = 0x98, kMgrMoneyItems = 0x9c, kMgrXpTimes = 0xa0;  // floats
// A land rating object.
constexpr uint64_t kRatingPercent = 0x7c;  // float: bonus percent per star
constexpr uint64_t kRatingHalves = 0x81;   // byte: half stars count
// The reward.
constexpr uint64_t kRewMoney = 0x08, kRewXp = 0x0c, kRewSpecials = 0x10, kRewSpecialList = 0x38;
constexpr size_t kRewardSize = 0x50;
constexpr uint64_t kSpecialSize = 0x28, kSpecialId = 0x08, kSpecialAmount = 0x10;

uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }

// The processor's fmax: not-a-number if either is.
float FMax(float a, float b) {
  if (std::isnan(a) || std::isnan(b)) return std::nanf("");
  if (a == b) return std::signbit(a) ? b : a;
  return a > b ? a : b;
}
// float -> int as fcvtps does it: rounded up, not-a-number gives 0, too large clamps.
int32_t CeilSigned(float v) {
  if (std::isnan(v)) return 0;
  const float up = std::ceil(v);
  if (up >= 2147483648.0f) return INT32_MAX;
  if (up <= -2147483648.0f) return INT32_MIN;
  return static_cast<int32_t>(up);
}
// float -> unsigned as fcvtzu does it: cut, below 0 and not-a-number give 0, too large clamps.
uint32_t CutUnsigned(float v) {
  if (!(v > 0.0f)) return 0;
  if (v >= 4294967296.0f) return UINT32_MAX;
  return static_cast<uint32_t>(v);
}

// The parts of the bonus as last computed, for the log.
struct Parts {
  float xp_items = 0, money_items = 0, xp_formulas = 0, money_formulas = 0;
  int xp_entries = 0, money_entries = 0;
  float stars = 0, percent = 0, rating = 0;
  int halves = 0;
  bool operator==(const Parts& o) const { return memcmp(this, &o, sizeof *this) == 0; }
};

// 0xef3088. stars_out, percent_out, halves_out: what it read, for the log.
float RatingPart(uint64_t rating, Parts* parts = nullptr) {
  const float stars = CallAt(Ref<uint64_t>(Ref<uint64_t>(rating) + 0x30), {rating}).s0;
  float whole = 0.0f;
  const float fraction = std::modf(stars, &whole);
  const bool halves = Ref<uint8_t>(rating + kRatingHalves) != 0;
  const float half = (!halves || fraction < 0.5f) ? 0.0f : 0.5f;
  const float percent = Ref<float>(rating + kRatingPercent);
  if (parts) {
    parts->stars = stars;
    parts->percent = percent;
    parts->halves = halves;
  }
  return (percent / 100.0f) * (whole + half);
}

float MapSum(uint64_t header, uint64_t context, int* entries) {
  float sum = 0.0f;
  for (uint64_t node = Ref<uint64_t>(header + 8); node != header; node = Call(kMapNext, {node}).x0) {
    sum = sum + Call(kEntryValue, {node + 0x28, context}).s0;
    ++*entries;
  }
  return sum;
}

// 0x129051c. False when one of the two objects it needs does not exist yet (the game makes them here; left to it).
bool Apply(uint64_t manager, uint64_t money_address, uint64_t xp_address, Parts* parts) {
  const uint64_t context = Ref<uint64_t>(At(kFormulaContext));
  const uint64_t ratings = Ref<uint64_t>(At(kLandRatings));
  if (!context || !ratings) return false;
  Parts p;
  p.xp_items = Ref<float>(manager + kMgrXpItems);
  p.money_items = Ref<float>(manager + kMgrMoneyItems);
  p.xp_formulas = MapSum(manager + kMgrXpMap, context, &p.xp_entries);
  p.money_formulas = MapSum(manager + kMgrMoneyMap, context, &p.money_entries);
  const float money_bonus = p.money_items + p.money_formulas;
  const float xp_bonus = p.xp_items + p.xp_formulas;
  const uint64_t rating = Call(kCurrentRating, {ratings}).x0;
  p.rating = FMax(RatingPart(rating, &p), 0.0f);

  const float xp = static_cast<float>(Ref<int32_t>(xp_address));
  const float xp_share = FMax(xp_bonus + p.rating, 0.0f) * xp;
  const float money_before = static_cast<float>(Ref<int32_t>(money_address));
  Ref<int32_t>(xp_address) = CeilSigned(xp_share + xp);
  const float money_after = static_cast<float>(Ref<int32_t>(money_address));  // read again, as the game does
  const float money_share = FMax(money_bonus + p.rating, 0.0f) * money_before;
  Ref<int32_t>(money_address) = CeilSigned(money_share + money_after);
  if (parts) *parts = p;
  return true;
}

struct SpecialKey {
  uint64_t vtable;
  uint32_t id;
  uint32_t pad = 0;
};

// 0x1290818.
bool ApplyToReward(uint64_t manager, uint64_t reward, Parts* parts) {
  if (!Ref<uint64_t>(At(kFormulaContext)) || !Ref<uint64_t>(At(kLandRatings))) return false;
  int32_t money = static_cast<int32_t>(W0(CallHooked(kRewardMoney, {reward})));
  int32_t xp = static_cast<int32_t>(W0(CallHooked(kRewardXp, {reward})));
  Apply(manager, Addr(&money), Addr(&xp), parts);
  if (Call(kRewardRule, {reward, 2}).x0 & 1) Ref<int32_t>(reward + kRewMoney) = money;
  if (Call(kRewardRule, {reward, 4}).x0 & 1) Ref<int32_t>(reward + kRewXp) = xp;
  const uint32_t xp_now = W0(CallHooked(kRewardXp, {reward}));
  Ref<uint32_t>(reward + kRewXp) = CutUnsigned(Ref<float>(manager + kMgrXpTimes) * static_cast<float>(xp_now));
  if (!(Call(kRewardRule, {reward, 8}).x0 & 1)) return true;
  for (uint64_t i = 0; i < Ref<uint32_t>(reward + kRewSpecials); ++i) {
    const uint32_t before = W0(CallHooked(kRewardSpecial, {reward, i}));
    int32_t amount = static_cast<int32_t>(before);
    const uint64_t id_at = i * kSpecialSize + kSpecialId;
    SpecialKey key{At(kSpecialKeyVtable), Ref<uint32_t>(Ref<uint64_t>(reward + kRewSpecialList) + id_at)};
    Call(kSpecialBonus, {before, Addr(&amount), Addr(&key)});
    const int32_t more = amount - static_cast<int32_t>(before);
    if (more <= 0) continue;
    SpecialKey add{At(kSpecialKeyVtable), Ref<uint32_t>(Ref<uint64_t>(reward + kRewSpecialList) + id_at)};
    Call(kSpecialAdd, {reward, Addr(&add), static_cast<uint32_t>(more)});
  }
  return true;
}

// ---- hooks and the check ----------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routines, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_BONUS");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[bonus-src] the town bonus runs %s\n", mode == 1 ? "from source" : "checked: source and the game's, compared");
  }
  return mode;
}

struct Stats {
  long applies = 0, rewards = 0, ratings = 0, left_to_game = 0, different = 0;
} g_stats;

bool g_in_reward_check = false;  // the game's own apply-to-reward is running for the comparison

void Different(const char* what, long long source, long long game) {
  ++g_stats.different;
  if (g_stats.different <= 40)
    Log("[bonus-src] DIFFERENT at frame %ld: %s: source %lld, the game's %lld\n", FrameNumber(), what, source, game);
}

void Report() {
  Log("[bonus-src] %s: %ld applies, %ld rewards, %ld rating parts, %ld left to the game, %ld different\n",
      Mode() == 2 ? "check" : "source", g_stats.applies, g_stats.rewards, g_stats.ratings, g_stats.left_to_game,
      g_stats.different);
}

// The parts, when they are not what was logged last.
void TellParts(const Parts& p) {
  static Parts last;
  static long told = 0;
  if (p == last && told) return;
  last = p;
  if (++told > 60) return;
  Log("[bonus-src] frame %ld: the bonus: placed items money %.4f, xp %.4f; formula entries money %.4f (%d), xp %.4f (%d); "
      "rating %.4f = %.2f%% a star x %.3f stars (half stars %s); total money %.4f, xp %.4f\n",
      FrameNumber(), p.money_items, p.xp_items, p.money_formulas, p.money_entries, p.xp_formulas, p.xp_entries, p.rating,
      p.percent, p.stars, p.halves ? "count" : "do not count", FMax(p.money_items + p.money_formulas + p.rating, 0.0f),
      FMax(p.xp_items + p.xp_formulas + p.rating, 0.0f));
}

void ApplyHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  const uint64_t manager = h.X(0), money_address = h.X(1), xp_address = h.X(2);
  ++g_stats.applies;
  const int32_t money_in = Ref<int32_t>(money_address), xp_in = Ref<int32_t>(xp_address);
  Parts parts;
  if (Mode() == 1) {
    if (!Apply(manager, money_address, xp_address, &parts)) {
      ++g_stats.left_to_game;
      return h.Original();
    }
  } else {
    int32_t money = money_in, xp = xp_in;
    const bool ran = Apply(manager, Addr(&money), Addr(&xp), &parts);
    h.Original();
    if (!ran) {
      ++g_stats.left_to_game;
      return;
    }
    if (money != Ref<int32_t>(money_address)) Different("money after the bonus", money, Ref<int32_t>(money_address));
    if (xp != Ref<int32_t>(xp_address)) Different("xp after the bonus", xp, Ref<int32_t>(xp_address));
  }
  TellParts(parts);
  if (g_stats.applies <= 60 && !g_in_reward_check)
    Log("[bonus-src] frame %ld: money %d -> %d, xp %d -> %d\n", FrameNumber(), money_in, Ref<int32_t>(money_address),
        xp_in, Ref<int32_t>(xp_address));
  if (!g_in_reward_check && (g_stats.applies <= 60 || g_stats.applies % 500 == 0)) Report();
}

void RatingHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  const uint64_t rating = h.X(0);
  ++g_stats.ratings;
  const float ours = RatingPart(rating);
  if (Mode() == 1) return h.SetS(0, ours);
  h.Original();
  const float games = h.S(0);
  if (memcmp(&ours, &games, sizeof ours) != 0)
    Different("rating part (x 1,000,000)", static_cast<long long>(ours * 1e6f), static_cast<long long>(games * 1e6f));
}

void CompareRewards(uint64_t ours, uint64_t games) {
  if (Ref<uint32_t>(ours + kRewMoney) != Ref<uint32_t>(games + kRewMoney)) Different("reward money", Ref<uint32_t>(ours + kRewMoney), Ref<uint32_t>(games + kRewMoney));
  if (Ref<uint32_t>(ours + kRewXp) != Ref<uint32_t>(games + kRewXp)) Different("reward xp", Ref<uint32_t>(ours + kRewXp), Ref<uint32_t>(games + kRewXp));
  const uint32_t count = Ref<uint32_t>(games + kRewSpecials);
  if (Ref<uint32_t>(ours + kRewSpecials) != count) return Different("special currency count", Ref<uint32_t>(ours + kRewSpecials), count);
  for (uint64_t i = 0; i < count; ++i) {
    const uint64_t a = Ref<uint64_t>(ours + kRewSpecialList) + i * kSpecialSize;
    const uint64_t b = Ref<uint64_t>(games + kRewSpecialList) + i * kSpecialSize;
    if (Ref<uint32_t>(a + kSpecialId) != Ref<uint32_t>(b + kSpecialId)) Different("special currency id", Ref<uint32_t>(a + kSpecialId), Ref<uint32_t>(b + kSpecialId));
    if (Ref<uint32_t>(a + kSpecialAmount) != Ref<uint32_t>(b + kSpecialAmount)) Different("special currency amount", Ref<uint32_t>(a + kSpecialAmount), Ref<uint32_t>(b + kSpecialAmount));
  }
}

void RewardHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  const uint64_t manager = h.X(0), reward = h.X(1);
  ++g_stats.rewards;
  const uint32_t money_in = Ref<uint32_t>(reward + kRewMoney), xp_in = Ref<uint32_t>(reward + kRewXp);
  Parts parts;
  bool ran = true;
  if (Mode() == 1) {
    ran = ApplyToReward(manager, reward, &parts);
    if (!ran) h.Original();
  } else {
    alignas(8) uint8_t copy[kRewardSize] = {0};
    Call(kRewardCopy, {Addr(copy), reward});
    const uint32_t seed = W0(Call(kRand));
    Call(kSrand, {seed});
    ran = ApplyToReward(manager, Addr(copy), &parts);
    Call(kSrand, {seed});
    g_in_reward_check = true;
    h.Original();
    g_in_reward_check = false;
    if (ran) CompareRewards(Addr(copy), reward);
    Call(kRewardFree, {Addr(copy)});
  }
  if (!ran) {
    ++g_stats.left_to_game;
    return;
  }
  TellParts(parts);
  if (g_stats.rewards <= 60)
    Log("[bonus-src] frame %ld: a reward: money %u -> %u, xp %u -> %u (xp multiplier %.3f)\n", FrameNumber(), money_in,
        Ref<uint32_t>(reward + kRewMoney), xp_in, Ref<uint32_t>(reward + kRewXp), Ref<float>(manager + kMgrXpTimes));
  Report();
}

}  // namespace

void InstallBonus() {
  if (Mode() == 0) return;
  Hook(kApply, ApplyHook);
  Hook(kRatingPart, RatingHook);
  Hook(kApplyToReward, RewardHook);
}

}  // namespace mods::detail
