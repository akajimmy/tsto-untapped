// reward_src.cpp -- the game's reward arithmetic, rewritten as readable C++ (local, 2026-12-05). A reward is what a
// job, a building's income or a quest pays: donuts, money, XP and any number of special currencies. Each amount is
// either a plain number or a formula (an expression from the game's scripts), and the whole reward can carry a
// chance. It must do exactly what the game's functions did.
//
//   0x103f500  money(reward)      0x103f66c  xp(reward)      0x103f7d8  donuts(reward)
//              When the reward's chance applies to this currency, one random number is drawn and the amount is 0
//              unless it is below the chance. Then the formula's value if there is a formula, else the plain number.
//   0x103f944  special(reward, index): the same for special currency number index, which can also have a multiplier
//              formula of its own: amount x multiplier, rounded up.
//   0x1040424  resolve(reward, context): every formula is evaluated once with the context and replaced by its plain
//              result, the chance is rolled once per currency through the getters above, and the reward is left
//              with plain numbers, chance 1 and no flags. This is what a drop does before it splits the amounts.
//
// Written from the functions' instructions (tools\re.py fn). Still the game's, called from here: the formula
// objects themselves (0x13d38f0 and 0x120f8d0 give a counted pointer to one; its methods +0x10, +0x38 and +0x40
// give a double, evaluate with a context, and give an int), the reward's rules 0x104005c and the bonus multipliers
// 0x1290818.
//
// ARC_SRC_REWARD: unset or 1, these run in place of the game's. 0, the game's own run. check: for a getter the
// source version and the game's own both run from the same random seed and their results are compared; for resolve
// the source version runs on a copy of the reward and the game's own on the reward itself, from the same seed, and
// the two rewards are compared ("[reward-src]"). The seed is drawn from rand itself, so a caller that seeded rand
// for its own comparison (the drop check) still sees the same sequence on both of its passes.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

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

constexpr uint64_t kRand = 0x19be020;           // rand()                                (import stub)
constexpr uint64_t kSrand = 0x19be370;          // srand(seed)                           (import stub)
constexpr uint64_t kFree = 0x19bdea0;           // free(p)                               (import stub)
constexpr uint64_t kHandleTarget = 0x13d38f0;   // (&handle) -> what 0x120f8d0 wants
constexpr uint64_t kHandleLock = 0x120f8d0;     // (target, 2; x8 = out): out = {formula object or 0, its count or 0}
constexpr uint64_t kHandleEmpty = 0x13d387c;    // (out, 0): out = the empty handle
constexpr uint64_t kNullHandleSlot = 0x1abcab0; // -> the address of the empty handle's value
constexpr uint64_t kRewardCopy = 0x103ed78;     // (to 0x50 bytes, from)
constexpr uint64_t kRewardFree = 0x103ef1c;     // (reward): frees its two arrays

// The reward (0x50 bytes).
constexpr uint64_t kRewDonuts = 0x04, kRewMoney = 0x08, kRewXp = 0x0c;
constexpr uint64_t kRewSpecials = 0x10;      // unsigned count of special currencies
constexpr uint64_t kRewMoneyFormula = 0x18, kRewDonutsFormula = 0x20, kRewXpFormula = 0x28;  // handles, 0 = none
constexpr uint64_t kRewChanceFormula = 0x30; // handle, 0 = none
constexpr uint64_t kRewSpecialList = 0x38;   // -> entries of 0x28 bytes
constexpr uint64_t kRewChance = 0x48;        // float
constexpr uint64_t kRewChanceFlags = 0x4c;   // byte: bit 0 donuts, bit 1 money, bit 2 XP, bit 3 special currencies
constexpr size_t kRewardSize = 0x50;
// One special currency: id at +8, amount at +0x10, an amount formula at +0x18, a multiplier formula at +0x20.
constexpr uint64_t kSpecialSize = 0x28, kSpecialId = 0x08, kSpecialAmount = 0x10, kSpecialFormula = 0x18, kSpecialTimes = 0x20;

constexpr float kRandToUnit = 4.656612873077393e-10f;  // 2^-31

uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }
Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }

// A counted pointer to a formula object, as 0x120f8d0 hands it out.
struct Formula {
  uint64_t object = 0, count = 0;

  explicit Formula(uint64_t handle_address) {
    const uint64_t target = Call(kHandleTarget, {handle_address}).x0;
    Call(kHandleLock, Regs{target, 2}.X(8, Addr(this)));
  }
  Formula(const Formula&) = delete;
  Formula& operator=(const Formula&) = delete;
  // The game's release: one off the count; at zero the object is deleted and the count freed.
  ~Formula() {
    if (!count) return;
    const int32_t left = reinterpret_cast<std::atomic<int32_t>*>(count)->fetch_sub(1) - 1;
    if (left > 0) return;
    if (object) Method(object, 8, {object});
    Call(kFree, {count});
  }
  float Double() const { return static_cast<float>(Method(object, 0x10, {object}).d0); }
  void Evaluate(uint64_t context) const { Method(object, 0x38, {object, context}); }
  uint32_t Int() const { return W0(Method(object, 0x40, {object})); }
};

// float -> unsigned as the processor's fcvtpu does it: rounded up, below 0 and not-a-number give 0, too large clamps.
uint32_t CeilUnsigned(float v) {
  if (!(v > 0.0f)) return 0;
  const float up = std::ceil(v);
  if (up >= 4294967296.0f) return UINT32_MAX;
  return static_cast<uint32_t>(up);
}

// The reward's chance: one random number in 0..1 against the chance (a formula's value, or the plain float).
bool ChancePasses(uint64_t reward) {
  const float drawn = static_cast<float>(static_cast<int32_t>(W0(Call(kRand)))) * kRandToUnit;
  float chance = Ref<float>(reward + kRewChance);
  if (Ref<uint64_t>(reward + kRewChanceFormula)) {
    const Formula f(reward + kRewChanceFormula);
    if (f.object) chance = f.Double();
  }
  return drawn < chance;
}

// 0x103f500, 0x103f66c, 0x103f7d8.
uint32_t Amount(uint64_t reward, int chance_bit, uint64_t formula, uint64_t plain) {
  if ((Ref<uint8_t>(reward + kRewChanceFlags) >> chance_bit) & 1)
    if (!ChancePasses(reward)) return 0;
  if (!Ref<uint64_t>(reward + formula)) return Ref<uint32_t>(reward + plain);
  const Formula f(reward + formula);
  return f.object ? f.Int() : 0;  // the game does not test the object here; with none it would fault
}

uint32_t Money(uint64_t reward) { return Amount(reward, 1, kRewMoneyFormula, kRewMoney); }
uint32_t Xp(uint64_t reward) { return Amount(reward, 2, kRewXpFormula, kRewXp); }
uint32_t Donuts(uint64_t reward) { return Amount(reward, 0, kRewDonutsFormula, kRewDonuts); }

// 0x103f944.
uint32_t Special(uint64_t reward, uint32_t index) {
  if (Ref<uint32_t>(reward + kRewSpecials) <= index) return 0;
  if (Ref<uint8_t>(reward + kRewChanceFlags) & 8)
    if (!ChancePasses(reward)) return 0;
  const uint64_t entry = Ref<uint64_t>(reward + kRewSpecialList) + static_cast<uint64_t>(index) * kSpecialSize;
  const bool has_formula = Ref<uint64_t>(entry + kSpecialFormula) != 0;
  if (!Ref<uint64_t>(entry + kSpecialTimes)) {
    if (!has_formula) return Ref<uint32_t>(entry + kSpecialAmount);
    const Formula f(entry + kSpecialFormula);
    return f.object ? f.Int() : 0;
  }
  // With a multiplier: amount x multiplier, rounded up. A zero amount skips the multiplier.
  float amount;
  if (!has_formula) {
    amount = static_cast<float>(Ref<uint32_t>(entry + kSpecialAmount));
  } else {
    const Formula f(entry + kSpecialFormula);
    amount = f.object ? f.Double() : 0.0f;
  }
  float times = 1.0f;
  if (!(amount == 0.0f)) {
    const Formula f(entry + kSpecialTimes);
    if (f.object) times = f.Double();
  }
  return CeilUnsigned(amount * times);
}

uint64_t EmptyHandle() {
  uint64_t out = 0;
  Call(kHandleEmpty, {Addr(&out), 0});
  return out;
}

// One currency's formula, evaluated with the context: its result becomes the plain number and the formula goes.
void Settle(uint64_t handle_address, uint64_t plain_address, uint64_t context, bool empty_from_slot) {
  if (!Ref<uint64_t>(handle_address)) return;
  const Formula f(handle_address);
  if (f.object) {
    f.Evaluate(context);
    Ref<uint32_t>(plain_address) = f.Int();
  }
  Ref<uint64_t>(handle_address) = empty_from_slot ? Ref<uint64_t>(Ref<uint64_t>(At(kNullHandleSlot))) : EmptyHandle();
}

// 0x1040424.
void Resolve(uint64_t reward, uint64_t context) {
  float chance = Ref<float>(reward + kRewChance);
  if (Ref<uint64_t>(reward + kRewChanceFormula)) {
    const Formula f(reward + kRewChanceFormula);
    if (f.object) chance = f.Double();
  }
  Ref<float>(reward + kRewChance) = chance;
  Ref<uint64_t>(reward + kRewChanceFormula) = EmptyHandle();

  Settle(reward + kRewMoneyFormula, reward + kRewMoney, context, false);
  Ref<uint32_t>(reward + kRewMoney) = Money(reward);
  Settle(reward + kRewXpFormula, reward + kRewXp, context, false);
  Ref<uint32_t>(reward + kRewXp) = Xp(reward);
  Settle(reward + kRewDonutsFormula, reward + kRewDonuts, context, false);
  Ref<uint32_t>(reward + kRewDonuts) = Donuts(reward);

  const uint64_t null_handle = Ref<uint64_t>(At(kNullHandleSlot));
  for (uint64_t i = 0; i < Ref<uint32_t>(reward + kRewSpecials); ++i) {
    const uint64_t entry = Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize;
    Settle(entry + kSpecialFormula, entry + kSpecialAmount, context, true);
    Ref<uint32_t>(entry + kSpecialAmount) = Special(reward, static_cast<uint32_t>(i));
    if (Ref<uint64_t>(entry + kSpecialTimes)) Ref<uint64_t>(entry + kSpecialTimes) = Ref<uint64_t>(null_handle);
  }
  Ref<float>(reward + kRewChance) = 1.0f;
  Ref<uint8_t>(reward + kRewChanceFlags) = 0;
  Ref<uint64_t>(reward + kRewChanceFormula) = Ref<uint64_t>(null_handle);
}

// ---- hooks and the check ----------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routines, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_REWARD");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[reward-src] the reward getters and resolve run %s\n",
          mode == 1 ? "from source" : "checked: source and the game's from the same random seed, compared");
  }
  return mode;
}

bool g_in_resolve_check = false;  // the game's own resolve is running for the comparison: its getters are left alone

struct Stats {
  long getters = 0, resolves = 0, with_chance = 0, with_formula = 0, different = 0;
} g_stats;

void Different(const char* what, uint64_t source, uint64_t game) {
  ++g_stats.different;
  if (g_stats.different <= 40)
    Log("[reward-src] DIFFERENT at frame %ld: %s: source %llu, the game's %llu\n", FrameNumber(), what,
        static_cast<unsigned long long>(source), static_cast<unsigned long long>(game));
}

void Report() {
  Log("[reward-src] %s: %ld getter calls, %ld resolves (%ld with a chance, %ld with a formula), %ld different\n",
      Mode() == 2 ? "check" : "source", g_stats.getters, g_stats.resolves, g_stats.with_chance, g_stats.with_formula,
      g_stats.different);
}

template <typename Source>
void GetterHook(Hooked& h, const char* name, Source source) {
  if (Mode() == 0 || g_in_resolve_check) return h.Original();
  ++g_stats.getters;
  if (Mode() == 1) return h.SetX(0, source());
  const uint32_t seed = W0(Call(kRand));
  Call(kSrand, {seed});
  const uint32_t ours = source();
  Call(kSrand, {seed});
  h.Original();
  if (static_cast<uint32_t>(h.X(0)) != ours) Different(name, ours, static_cast<uint32_t>(h.X(0)));
  if (g_stats.getters % 2000 == 0) Report();
}

void MoneyHook(Hooked& h) {
  const uint64_t reward = h.X(0);
  GetterHook(h, "money", [reward] { return Money(reward); });
}
void XpHook(Hooked& h) {
  const uint64_t reward = h.X(0);
  GetterHook(h, "xp", [reward] { return Xp(reward); });
}
void DonutsHook(Hooked& h) {
  const uint64_t reward = h.X(0);
  GetterHook(h, "donuts", [reward] { return Donuts(reward); });
}
void SpecialHook(Hooked& h) {
  const uint64_t reward = h.X(0);
  const uint32_t index = static_cast<uint32_t>(h.X(1));
  GetterHook(h, "special currency", [reward, index] { return Special(reward, index); });
}

bool HasFormula(uint64_t reward) {
  if (Ref<uint64_t>(reward + kRewMoneyFormula) || Ref<uint64_t>(reward + kRewXpFormula) ||
      Ref<uint64_t>(reward + kRewDonutsFormula) || Ref<uint64_t>(reward + kRewChanceFormula))
    return true;
  for (uint64_t i = 0; i < Ref<uint32_t>(reward + kRewSpecials); ++i) {
    const uint64_t entry = Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize;
    if (Ref<uint64_t>(entry + kSpecialFormula) || Ref<uint64_t>(entry + kSpecialTimes)) return true;
  }
  return false;
}

void CompareRewards(uint64_t ours, uint64_t games) {
  if (Ref<uint32_t>(ours + kRewDonuts) != Ref<uint32_t>(games + kRewDonuts)) Different("resolved donuts", Ref<uint32_t>(ours + kRewDonuts), Ref<uint32_t>(games + kRewDonuts));
  if (Ref<uint32_t>(ours + kRewMoney) != Ref<uint32_t>(games + kRewMoney)) Different("resolved money", Ref<uint32_t>(ours + kRewMoney), Ref<uint32_t>(games + kRewMoney));
  if (Ref<uint32_t>(ours + kRewXp) != Ref<uint32_t>(games + kRewXp)) Different("resolved xp", Ref<uint32_t>(ours + kRewXp), Ref<uint32_t>(games + kRewXp));
  if (Ref<uint32_t>(ours + kRewChance) != Ref<uint32_t>(games + kRewChance)) Different("resolved chance (float bits)", Ref<uint32_t>(ours + kRewChance), Ref<uint32_t>(games + kRewChance));
  if (Ref<uint8_t>(ours + kRewChanceFlags) != Ref<uint8_t>(games + kRewChanceFlags)) Different("resolved chance flags", Ref<uint8_t>(ours + kRewChanceFlags), Ref<uint8_t>(games + kRewChanceFlags));
  if (Ref<uint64_t>(ours + kRewMoneyFormula) != Ref<uint64_t>(games + kRewMoneyFormula) ||
      Ref<uint64_t>(ours + kRewXpFormula) != Ref<uint64_t>(games + kRewXpFormula) ||
      Ref<uint64_t>(ours + kRewDonutsFormula) != Ref<uint64_t>(games + kRewDonutsFormula) ||
      Ref<uint64_t>(ours + kRewChanceFormula) != Ref<uint64_t>(games + kRewChanceFormula))
    Different("a formula handle left after resolve", Ref<uint64_t>(ours + kRewChanceFormula), Ref<uint64_t>(games + kRewChanceFormula));
  const uint32_t count = Ref<uint32_t>(games + kRewSpecials);
  if (Ref<uint32_t>(ours + kRewSpecials) != count) return Different("special currency count", Ref<uint32_t>(ours + kRewSpecials), count);
  for (uint64_t i = 0; i < count; ++i) {
    const uint64_t a = Ref<uint64_t>(ours + kRewSpecialList) + i * kSpecialSize;
    const uint64_t b = Ref<uint64_t>(games + kRewSpecialList) + i * kSpecialSize;
    if (Ref<uint32_t>(a + kSpecialId) != Ref<uint32_t>(b + kSpecialId)) Different("special currency id", Ref<uint32_t>(a + kSpecialId), Ref<uint32_t>(b + kSpecialId));
    if (Ref<uint32_t>(a + kSpecialAmount) != Ref<uint32_t>(b + kSpecialAmount)) Different("resolved special currency amount", Ref<uint32_t>(a + kSpecialAmount), Ref<uint32_t>(b + kSpecialAmount));
    if (Ref<uint64_t>(a + kSpecialFormula) != Ref<uint64_t>(b + kSpecialFormula) || Ref<uint64_t>(a + kSpecialTimes) != Ref<uint64_t>(b + kSpecialTimes))
      Different("a special currency's formula handle left after resolve", Ref<uint64_t>(a + kSpecialFormula), Ref<uint64_t>(b + kSpecialFormula));
  }
}

uint64_t g_note_owner = 0;  // RewardOwnerNote: whose reward the next resolve is for
bool g_note_quiet = false;

// The name a building or character gives itself (its method +0x48), or a word when there is none to ask.
std::string OwnerName(uint64_t owner) {
  if (!owner) return "(owner not known)";
  if (!Readable(owner, 8) || !Readable(Ref<uint64_t>(owner), 0x50)) return "(owner unreadable)";
  const uint64_t name = Method(owner, 0x48, {owner}).x0;
  if (!name || !Readable(name, 1)) return "(no name)";
  std::string out;
  for (uint64_t i = 0; i < 80 && Readable(name + i, 1) && Ref<char>(name + i); ++i) out += Ref<char>(name + i);
  return out;
}

// A reward's amounts and which of them have a formula, as text, for the formula log.
std::string Amounts(uint64_t reward) {
  char b[160];
  snprintf(b, sizeof b, "money %u%s, xp %u%s, donuts %u%s, chance %.3f%s (flags %u)", Ref<uint32_t>(reward + kRewMoney),
           Ref<uint64_t>(reward + kRewMoneyFormula) ? " [formula]" : "", Ref<uint32_t>(reward + kRewXp),
           Ref<uint64_t>(reward + kRewXpFormula) ? " [formula]" : "", Ref<uint32_t>(reward + kRewDonuts),
           Ref<uint64_t>(reward + kRewDonutsFormula) ? " [formula]" : "", Ref<float>(reward + kRewChance),
           Ref<uint64_t>(reward + kRewChanceFormula) ? " [formula]" : "", Ref<uint8_t>(reward + kRewChanceFlags));
  std::string out = b;
  for (uint64_t i = 0; i < Ref<uint32_t>(reward + kRewSpecials) && i < 8; ++i) {
    const uint64_t entry = Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize;
    snprintf(b, sizeof b, ", special %u: %u%s%s", Ref<uint32_t>(entry + kSpecialId), Ref<uint32_t>(entry + kSpecialAmount),
             Ref<uint64_t>(entry + kSpecialFormula) ? " [formula]" : "",
             Ref<uint64_t>(entry + kSpecialTimes) ? " [times formula]" : "");
    out += b;
  }
  return out;
}

void ResolveHook(Hooked& h) {
  const uint64_t note_owner = g_note_owner;
  const bool quiet = g_note_quiet;
  g_note_owner = 0;
  g_note_quiet = false;
  if (Mode() == 0) return h.Original();
  const uint64_t reward = h.X(0), context = h.X(1);
  ++g_stats.resolves;
  if (Ref<uint8_t>(reward + kRewChanceFlags)) ++g_stats.with_chance;
  const bool formula = HasFormula(reward);
  if (formula) ++g_stats.with_formula;
  // A reward with a formula (rare: 2 of 41 in Nick's play, 2026-12-05): who it is for and what it was before.
  const bool tell = formula && !quiet && g_stats.with_formula <= 200;
  const std::string before = tell ? Amounts(reward) : std::string();
  if (Mode() == 1) {
    Resolve(reward, context);
  } else {
    alignas(8) uint8_t copy[kRewardSize] = {0};
    Call(kRewardCopy, {Addr(copy), reward});
    const uint32_t seed = W0(Call(kRand));
    Call(kSrand, {seed});
    Resolve(Addr(copy), context);
    Call(kSrand, {seed});
    g_in_resolve_check = true;
    h.Original();
    g_in_resolve_check = false;
    CompareRewards(Addr(copy), reward);
    Call(kRewardFree, {Addr(copy)});
  }
  if (g_stats.resolves <= 100)
    Log("[reward-src] frame %ld: resolved to money %u, xp %u, donuts %u, %u special\n", FrameNumber(),
        Ref<uint32_t>(reward + kRewMoney), Ref<uint32_t>(reward + kRewXp), Ref<uint32_t>(reward + kRewDonuts),
        Ref<uint32_t>(reward + kRewSpecials));
  if (tell)
    Log("[reward-src] frame %ld: a reward with a formula, of %s: before: %s; after: %s\n", FrameNumber(),
        OwnerName(note_owner).c_str(), before.c_str(), Amounts(reward).c_str());
  Report();
}

}  // namespace

void RewardOwnerNote(uint64_t owner, bool quiet) {
  g_note_owner = owner;
  g_note_quiet = quiet;
}

void InstallReward() {
  if (Mode() == 0) return;
  Hook(0x103f500, MoneyHook);
  Hook(0x103f66c, XpHook);
  Hook(0x103f7d8, DonutsHook);
  Hook(0x103f944, SpecialHook);
  Hook(0x1040424, ResolveHook);
}

}  // namespace mods::detail
