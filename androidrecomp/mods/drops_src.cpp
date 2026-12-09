// drops_src.cpp -- the game's reward drop, rewritten as readable C++ (local, 2026-12-05). This is what runs when a
// tapped indicator (money ready, job done) pays out: it works out the reward and throws the coins, XP stars, donuts
// and special currencies onto the town as indicator items. It must do exactly what the game's functions did.
//
//   0x12ad758  drop(request): where the pieces start (the owner, or the owner's own point for a character), the
//              reward resolved (formulas and chances rolled once), bonuses applied, the whole reward told to the
//              award manager, then one split per currency: money, XP (or XP and bonus XP), donuts, every special
//              currency (capped at what the player may still hold), and last the item reward.
//   0x12ad2f0  split(amount): one piece per decimal digit of the amount (125 gives pieces of 100, 20 and 5), or one
//              piece for the lot. Each piece becomes an indicator item that carries its own reward, or is awarded at
//              once when the request asks for no items. All five of its callers are in 0x12ad758, so with that from
//              source the game's copy no longer runs.
//
// Written from the functions' instructions (tools\re.py fn; decompile in _deps\decomp\drops*). The reward's own
// arithmetic (0x1040424 and the getters), the bonuses, the award manager, the item factory and the indicator step are
// still the game's, called from here.
//
// A request with an item reward (a consumable: its id at source +0x68) is handed to the game's own routine whole:
// that part builds three strings and a larger carrier object, and no test town drops one yet.
//
// ARC_SRC_DROPS: unset or 1, this runs in place of the game's routine. 0, the game's own runs. check: the source
// version runs dry first (it rolls and computes but creates and awards nothing), then the game's own runs for real
// from the same random seed, and every piece it creates is compared with the dry run's list ("[drops-src]").

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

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

// ---- game functions and globals this file uses ----------------------------------------------------------------------

constexpr uint64_t kOperatorNew = 0x19bdd80;    // operator new(size)                    (import stub)
constexpr uint64_t kSrand = 0x19be370;          // srand(seed)                           (import stub)
constexpr uint64_t kCopySource = 0x1065030;     // (to, from): copies a reward source (the request's +0x58 gets one)
constexpr uint64_t kCharacterRide = 0xe28884;   // (character) -> what it rides or stands in, or 0
constexpr uint64_t kRewardCopy = 0x103ed78;     // (to 0x50 bytes, from)
constexpr uint64_t kRewardInit = 0x103eb40;     // (to 0x50 bytes, first int, 0, 0, 0, 0, 0, 0): an empty reward
constexpr uint64_t kRewardFree = 0x103ef1c;     // (reward): frees its two arrays
constexpr uint64_t kRewardResolve = 0x1040424;  // (reward, 0): formulas and chances become plain numbers (uses rand)
constexpr uint64_t kRewardRules = 0x104005c;    // (reward, a, b): the reward's own rules (clean vandalism, by time)
constexpr uint64_t kRewardBonus = 0x1290818;    // (bonus manager, reward): the town's money and XP multipliers
constexpr uint64_t kRewardMoney = 0x103f500;    // (reward) -> w0
constexpr uint64_t kRewardXp = 0x103f66c;
constexpr uint64_t kRewardDonuts = 0x103f7d8;
constexpr uint64_t kRewardSpecial = 0x103f944;  // (reward, index) -> w0: the amount of special currency number index
constexpr uint64_t kRewardAddSpecial = 0x103ec70;  // (reward, &key, amount, 0): appends one special currency
constexpr uint64_t kBonusManagerGlobal = 0x1afb0a0;
constexpr uint64_t kAwardGlobal = 0x1ae3150;    // the award manager (made on first use, 0x60 bytes)
constexpr uint64_t kAwardCtor = 0x109c28c;
constexpr uint64_t kAwardWhole = 0x109c564;     // (award, reward, name, int, out reward or 0, 0; s0): the whole reward
constexpr uint64_t kAwardPiece = 0x109c500;     // (award, reward, name, int, 0, 0; s0 = 0): one piece, with no item
constexpr uint64_t kXpModeGlobal = 0x1ae0210;   // (made on first use, 0x1e0 bytes) byte +0x1d9: bonus XP is on
constexpr uint64_t kXpModeCtor = 0x129e88c;
constexpr uint64_t kXpRateGlobal = 0x1ae0480;   // (made on first use, 0xa8 bytes) float +0xa0: XP per plain XP
constexpr uint64_t kXpRateCtor = 0x128ed58;
constexpr uint64_t kDataGlobal = 0x1adf8b0;     // the game data (made on first use, 0x150 bytes); +0xb8 currencies
constexpr uint64_t kDataCtor = 0x10861d4;
constexpr uint64_t kKeyVtable = 0x19da378;      // a lookup key: this vtable, then an int id at +8
constexpr uint64_t kCurrencyCap = 0xf60ad0;     // (currency) -> w0: the most the player may hold, 0 = no limit
constexpr uint64_t kPlayer = 0x110e0f0;         // () -> the player's data
constexpr uint64_t kPlayerHas = 0x110fd14;      // (player, &key) -> w0: how much of that currency the player holds
constexpr uint64_t kCallbackCtor = 0xfe7b34;    // (0xa0 bytes, reward, name, int, owner, text): a piece's own reward
constexpr uint64_t kIndicatorsGlobal = 0x1afb0b8;  // the indicator manager
// Items are made through item_src.cpp: ItemCreateOnOwner (0x12a03fc: indicators, owner, &item of 0x40 bytes) and
// ItemCreateAtPoint (0x12a1f04: indicators, &point of 3 floats, &item); both give the indicator item or 0.
constexpr uint64_t kIsVisiting = 0x105a940;     // () -> bit 0: the town shown is not the player's own
constexpr uint64_t kEventsGlobal = 0x1adfba0;   // the event manager (made on first use, 0x2160 bytes)
constexpr uint64_t kEventsCtor = 0x1007bfc;
constexpr uint64_t kSendEvent = 0x1007e20;      // (events, id, data)
constexpr uint64_t kAfterDrop = 0x724ddc;       // (): a tutorial or hint step that follows a drop
constexpr uint64_t kPieceSizes = 0x40173c;      // unsigned ints 1, 10, 100, ... 10,000,000, read downward from the top

constexpr int kEventDropped = 0x57;

// Indicator item types (CODE-MAP "Indicator step from source"): what a dropped piece looks like.
constexpr int kMoney = 5, kDonuts = 6, kXp = 7, kSpecial = 0x1a, kBonusXp = 0x2d;

// ---- the request (0x12ad758's one argument) -------------------------------------------------------------------------

constexpr uint64_t kReqOwner = 0x00;      // the building or character paying out; cleared for a character
constexpr uint64_t kReqPoint = 0x08;      // -> 3 floats: where the pieces start when there is no owner
constexpr uint64_t kReqSource = 0x10;     // -> the reward source: reward at +0x18, item reward id +0x68, count +0x6c
constexpr uint64_t kReqAwardScale = 0x18; // float, passed to the award manager
constexpr uint64_t kReqItemWord = 0x20;   // copied into every item (+8)
constexpr uint64_t kReqName = 0x28;       // text: what paid out
constexpr uint64_t kReqNumber = 0x30;     // int that goes with the name
constexpr uint64_t kReqText = 0x38;       // text or 0, kept by each piece
constexpr uint64_t kReqQuiet = 0x40;      // byte: when set the step after the drop is skipped
constexpr uint64_t kReqOnePiece = 0x41;   // byte: one piece per currency instead of one per digit
constexpr uint64_t kReqItemFloat = 0x44;  // float copied into every item (+0x2c)
constexpr uint64_t kReqRuleA = 0x48, kReqRuleB = 0x50;  // the two arguments of the reward's own rules
constexpr uint64_t kReqSourceOut = 0x58;  // 0, or a reward source that gets a copy of the request's
constexpr uint64_t kReqItemFlagA = 0x61;  // byte, bit 0 copied into every item (+0x39)
constexpr uint64_t kReqMakeItems = 0x62;  // byte, bit 0: pieces become indicator items; else they are awarded at once
constexpr uint64_t kReqItemFlagB = 0x63;  // byte, bit 0 copied into every item (+0x3b)

constexpr uint64_t kSourceReward = 0x18, kSourceItemId = 0x68;

// The reward (0x50 bytes).
constexpr uint64_t kRewFirst = 0x00, kRewDonuts = 0x04, kRewMoney = 0x08, kRewXp = 0x0c;
constexpr uint64_t kRewSpecials = 0x10;    // unsigned count of special currencies
constexpr uint64_t kRewRules = 0x14;       // unsigned count of rules
constexpr uint64_t kRewSpecialList = 0x38; // -> entries of 0x28 bytes: id at +8, amount at +0x10
constexpr uint64_t kSpecialSize = 0x28, kSpecialId = 0x08, kSpecialAmount = 0x10;

// A piece's own reward (the object made by kCallbackCtor).
constexpr uint64_t kCbReward = 0x28, kCbOwner = 0x78, kCbName = 0x80, kCbNumber = 0x88, kCbText = 0x90, kCbBonusXp = 0x98;

Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }

// The object a global points to, made on first use the way the game makes it.
uint64_t Singleton(uint64_t global, uint64_t size, uint64_t ctor) {
  uint64_t& slot = Ref<uint64_t>(At(global));
  if (!slot) {
    const uint64_t made = Call(kOperatorNew, {size}).x0;
    Call(ctor, {made});
    slot = made;
  }
  return slot;
}

// float -> unsigned as the processor's fcvtzu does it: toward zero, below 0 and not-a-number give 0, too large clamps.
uint32_t ToUnsigned(float v) {
  if (!(v > 0.0f)) return 0;
  if (v >= 4294967296.0f) return UINT32_MAX;
  return static_cast<uint32_t>(v);
}

uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }

// ---- one piece -------------------------------------------------------------------------------------------------------

// Everything that decides one piece: compared field by field in check mode.
struct Piece {
  int how = 0;            // 0 an item on the owner, 1 an item at a point, 2 awarded at once
  uint64_t owner = 0;
  float point[3] = {0, 0, 0};
  int type = 0;
  uint32_t first = 0, donuts = 0, money = 0, xp = 0;
  uint32_t specials = 0, special_id = 0, special_amount = 0;
  uint64_t item_word = 0;
  uint32_t id = 0;
  uint32_t item_float = 0;  // the float's bits
  uint8_t flag_a = 0, flag_b = 0, bonus_xp = 0;
  uint32_t number = 0;
  char name[48] = {0}, text[48] = {0};
};

void CopyText(char* to, size_t size, uint64_t from) {
  to[0] = 0;
  if (!from) return;
  for (size_t i = 0; i + 1 < size; ++i) {
    const char c = Get<char>(from + i);
    to[i] = c;
    to[i + 1] = 0;
    if (!c) break;
  }
}

// What a drop is made with, read from the request once.
struct Drop {
  uint64_t request = 0;
  uint64_t owner = 0;        // after the character rule: 0 means the pieces start at the point
  float point[3] = {0, 0, 0};
  uint8_t reward[0x50] = {0};
  bool dry = false;          // check mode: compute and list, create and award nothing
  bool consolidate = false;  // the port's Consolidate Drops: every currency drops as one piece
  std::vector<Piece>* list = nullptr;
  long pieces = 0;
};

// 0x12ad2f0: one currency's amount as pieces. id is the special currency's id, or -1.
void Split(Drop& d, int type, uint32_t amount, uint32_t id) {
  if (!amount) return;
  const uint64_t q = d.request;
  // The port's own change, not the game's (Nick, 2026-12-05: "when a reward drops e.g. multiple piles of cash and
  // multip xp tokens, combine them into one. some value, fewer icons/taps"): with Consolidate Drops on, every
  // drop is split the way the game splits one that asks for one piece per currency.
  const bool one_piece = (Ref<uint8_t>(q + kReqOnePiece) & 1) || d.consolidate;
  const bool make_items = Ref<uint8_t>(q + kReqMakeItems) & 1;
  const uint64_t name = Ref<uint64_t>(q + kReqName), text = Ref<uint64_t>(q + kReqText);
  const uint32_t number = Ref<uint32_t>(q + kReqNumber);
  // The sizes are read downward: from 1 for one piece, from 10,000,000 otherwise. The last one read is 1, which
  // always takes what is left.
  uint64_t size_at = At(kPieceSizes) + (one_piece ? 0 : 0x1c);
  for (; amount; size_at -= 4) {
    const uint32_t size = Ref<uint32_t>(size_at);
    if (static_cast<int32_t>(amount) < static_cast<int32_t>(size)) continue;
    const uint32_t piece = size ? amount / size * size : 0;
    amount -= piece;
    if (!piece) continue;
    ++d.pieces;

    Piece p;
    p.how = !make_items ? 2 : d.owner ? 0 : 1;
    p.owner = make_items ? d.owner : 0;
    if (p.how == 1) std::memcpy(p.point, d.point, sizeof p.point);
    p.type = type;
    p.first = Ref<uint32_t>(Addr(d.reward) + kRewFirst);
    if (type == kMoney) p.money = piece;
    if (type == kDonuts) p.donuts = piece;
    if (type == kXp || type == kBonusXp) p.xp = piece;
    if (type == kSpecial) p.specials = 1, p.special_id = id, p.special_amount = piece;
    p.number = number;
    CopyText(p.name, sizeof p.name, name);
    if (make_items) {
      p.item_word = Ref<uint64_t>(q + kReqItemWord);
      p.id = id;
      p.item_float = Ref<uint32_t>(q + kReqItemFloat);
      p.flag_a = Ref<uint8_t>(q + kReqItemFlagA) & 1;
      p.flag_b = Ref<uint8_t>(q + kReqItemFlagB) & 1;
      p.bonus_xp = type == kBonusXp;
      CopyText(p.text, sizeof p.text, text);
    }
    if (d.list) d.list->push_back(p);
    if (d.dry) continue;

    // The piece's own reward: empty but for this one amount.
    uint8_t reward[0x50];
    Call(kRewardInit, {Addr(reward), p.first, 0, 0, 0, 0, 0, 0});
    Ref<uint32_t>(Addr(reward) + kRewMoney) = p.money;  // the game writes only the one that applies; the rest are 0
    Ref<uint32_t>(Addr(reward) + kRewDonuts) = p.donuts;
    Ref<uint32_t>(Addr(reward) + kRewXp) = p.xp;
    if (type == kSpecial) {
      uint64_t key[2] = {At(kKeyVtable), id};
      Call(kRewardAddSpecial, {Addr(reward), Addr(key), piece, 0});
    }
    if (!make_items) {
      const uint64_t award = Singleton(kAwardGlobal, 0x60, kAwardCtor);
      Call(kAwardPiece, Regs{award, Addr(reward), name, number, 0, 0}.S(0, 0.0f));
    } else {
      const uint64_t carrier = Call(kOperatorNew, {0xa0}).x0;
      Call(kCallbackCtor, {carrier, Addr(reward), name, number, d.owner, text});
      const uint64_t indicators = Ref<uint64_t>(At(kIndicatorsGlobal));
      Ref<uint8_t>(carrier + kCbBonusXp) = p.bonus_xp;
      uint8_t item[0x40] = {0};  // the game leaves six padding bytes unset; everything else as here
      Ref<int32_t>(Addr(item) + 0x00) = type;
      Ref<uint64_t>(Addr(item) + 0x08) = p.item_word;
      Ref<uint64_t>(Addr(item) + 0x10) = carrier;
      Ref<uint32_t>(Addr(item) + 0x24) = id;
      Ref<uint32_t>(Addr(item) + 0x2c) = p.item_float;
      Ref<uint8_t>(Addr(item) + 0x39) = p.flag_a;
      Ref<uint8_t>(Addr(item) + 0x3b) = p.flag_b;
      const uint64_t made = d.owner ? ItemCreateOnOwner(indicators, d.owner, Addr(item))
                                    : ItemCreateAtPoint(indicators, Addr(d.point), Addr(item));
      if (!made) Method(carrier, 8, {carrier});  // no item: the carrier deletes itself
    }
    Call(kRewardFree, {Addr(reward)});
  }
}

// What the whole drop came to, for the log.
struct Totals {
  uint32_t money = 0, xp = 0, bonus_xp = 0, donuts = 0, special = 0;
  long pieces = 0;
  uint64_t owner_after = 0;
};

int Mode();
long g_consolidated = 0;  // drops made with Consolidate Drops on

// 0x12ad758. In a dry run nothing outside this function's own copies is written.
Totals DropRewards(uint64_t q, bool dry, std::vector<Piece>* list) {
  Drop d;
  d.request = q;
  d.dry = dry;
  d.list = list;
  // Consolidate Drops (ARC_CONSOLIDATE_DROPS, live from the F1 panel; on unless 0). Never in check mode, where
  // the pieces must be the game's.
  d.consolidate = !dry && Mode() == 1 && !SettingOff("ARC_CONSOLIDATE_DROPS");
  if (d.consolidate && !g_consolidated++)
    Log("[drops-src] Consolidate Drops is on: each currency of a drop is one piece\n");
  Totals t;
  const uint64_t asked_owner = Ref<uint64_t>(q + kReqOwner);  // before a character stops being the owner below

  if (!dry && Ref<uint64_t>(q + kReqSourceOut)) Call(kCopySource, {Ref<uint64_t>(q + kReqSourceOut), Ref<uint64_t>(q + kReqSource)});

  // Where the pieces start. A building keeps them (they are placed on it); a character (kind 1) and kind 2 give
  // their own point instead and stop being the owner, a character that rides something gives that thing's point.
  std::memcpy(d.point, reinterpret_cast<const void*>(Ref<uint64_t>(q + kReqPoint)), sizeof d.point);
  d.owner = Ref<uint64_t>(q + kReqOwner);
  if (d.owner) {
    const uint32_t kind = W0(Method(d.owner, 0xb0, {d.owner}));
    float at[4] = {0, 0, 0, 0};
    if (kind == 1) {
      Method(d.owner, 0xe0, Regs{d.owner}.X(8, Addr(at)));
      std::memcpy(d.point, at, sizeof d.point);
      if (const uint64_t ride = Call(kCharacterRide, {d.owner}).x0) {
        Method(ride, 0xe0, Regs{ride}.X(8, Addr(at)));
        std::memcpy(d.point, at, sizeof d.point);
      }
      d.owner = 0;
    } else if (W0(Method(d.owner, 0xb0, {d.owner})) == 2) {  // the game asks a second time
      Method(d.owner, 0xe0, Regs{d.owner}.X(8, Addr(at)));
      std::memcpy(d.point, at, sizeof d.point);
      d.owner = 0;
    }
    if (!dry && !d.owner) Ref<uint64_t>(q + kReqOwner) = 0;
  }
  t.owner_after = d.owner;

  // The reward: a copy of the source's, resolved to plain numbers, then the rules and the town's bonuses.
  const uint64_t reward = Addr(d.reward);
  Call(kRewardCopy, {reward, Ref<uint64_t>(q + kReqSource) + kSourceReward});
  RewardOwnerNote(asked_owner, dry);
  CallHooked(kRewardResolve, {reward, 0});
  if (Ref<uint32_t>(reward + kRewRules)) Call(kRewardRules, {reward, Ref<uint64_t>(q + kReqRuleA), Ref<uint64_t>(q + kReqRuleB)});
  CallHooked(kRewardBonus, {Ref<uint64_t>(At(kBonusManagerGlobal)), reward});

  const uint64_t award = Singleton(kAwardGlobal, 0x60, kAwardCtor);
  if (!dry) {
    const uint64_t out = Ref<uint64_t>(q + kReqSourceOut);
    Call(kAwardWhole, Regs{award, reward, Ref<uint64_t>(q + kReqName), Ref<uint32_t>(q + kReqNumber),
                           out ? out + kSourceReward : 0, 0}
                          .S(0, Ref<float>(q + kReqAwardScale)));
  }

  t.money = W0(CallHooked(kRewardMoney, {reward}));
  Split(d, kMoney, t.money, 0xffffffff);

  // XP: all plain, or (bonus XP on) a share as plain XP and the rest as bonus XP.
  const uint64_t xp_mode = Singleton(kXpModeGlobal, 0x1e0, kXpModeCtor);
  if (!Ref<uint8_t>(xp_mode + 0x1d9)) {
    t.xp = W0(CallHooked(kRewardXp, {reward}));
    Split(d, kXp, t.xp, 0xffffffff);
  } else {
    const float all = static_cast<float>(W0(CallHooked(kRewardXp, {reward})));
    const float rate = Ref<float>(Singleton(kXpRateGlobal, 0xa8, kXpRateCtor) + 0xa0);
    t.xp = ToUnsigned(all / rate);
    Split(d, kXp, t.xp, 0xffffffff);
    t.bonus_xp = W0(CallHooked(kRewardXp, {reward})) - t.xp;
    Split(d, kBonusXp, t.bonus_xp, 0xffffffff);
  }

  t.donuts = W0(CallHooked(kRewardDonuts, {reward}));
  Split(d, kDonuts, t.donuts, 0xffffffff);

  // Special currencies: one that has a limit and is marked as limited drops no more than the player may still hold.
  for (uint64_t i = 0; i < Ref<uint32_t>(reward + kRewSpecials); ++i) {
    uint32_t amount = W0(CallHooked(kRewardSpecial, {reward, i}));
    const uint32_t id = Ref<uint32_t>(Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize + kSpecialId);
    const uint64_t currencies = Ref<uint64_t>(Singleton(kDataGlobal, 0x150, kDataCtor) + 0xb8);
    uint64_t key[2] = {At(kKeyVtable), id};
    const uint64_t currency = Method(currencies, 0x18, {currencies, Addr(key), 1}).x0;
    if (currency && W0(Call(kCurrencyCap, {currency})) && (Ref<uint8_t>(currency + 0x1a0) >> 5 & 1)) {
      uint64_t key2[2] = {At(kKeyVtable), id};
      const uint32_t has = W0(Call(kPlayerHas, {Call(kPlayer).x0, Addr(key2)}));
      if (has + amount > W0(Call(kCurrencyCap, {currency}))) amount = W0(Call(kCurrencyCap, {currency})) - has;
    }
    t.special += amount;
    Split(d, kSpecial, amount, id);
  }

  // (The item reward would be dropped here; requests that have one never reach this function.)

  if (!dry) {
    if (!(Call(kIsVisiting).x0 & 1)) Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), kEventDropped, 0});
    if (!Ref<uint8_t>(q + kReqQuiet)) Call(kAfterDrop);
  }
  Call(kRewardFree, {reward});
  t.pieces = d.pieces;
  return t;
}

// ---- modes and the check ---------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routine, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_DROPS");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[drops-src] the reward drop 0x12ad758 (with its split 0x12ad2f0) runs %s\n",
          mode == 1 ? "from source" : "checked: a dry run from source, then the game's, compared");
  }
  return mode;
}

struct Stats {
  long drops = 0, pieces = 0, items = 0, at_once = 0, with_item_reward = 0, different = 0;
} g_stats;

std::vector<Piece>* g_recording = nullptr;  // set while the game's own drop runs in check mode

void Different(const char* text) {
  ++g_stats.different;
  if (g_stats.different <= 40) Log("[drops-src] DIFFERENT frame %ld: %s\n", FrameNumber(), text);
}

void Report() {
  Log("[drops-src] %s: %ld drops (%ld pieces: %ld items, %ld awarded at once), %ld with an item reward left to the "
      "game, %ld different\n",
      Mode() == 2 ? "check" : "source", g_stats.drops, g_stats.pieces, g_stats.items, g_stats.at_once,
      g_stats.with_item_reward, g_stats.different);
}

void Describe(const Piece& p, char* text, size_t size) {
  std::snprintf(text, size,
                "how %d owner %#llx point %.1f,%.1f,%.1f type %d first %u money %u xp %u donuts %u special %u/%u/%u "
                "word %#llx id %d float %#x flags %d%d%d number %u name '%s' text '%s'",
                p.how, static_cast<unsigned long long>(p.owner), p.point[0], p.point[1], p.point[2], p.type, p.first,
                p.money, p.xp, p.donuts, p.specials, p.special_id, p.special_amount,
                static_cast<unsigned long long>(p.item_word), static_cast<int32_t>(p.id), p.item_float, p.flag_a,
                p.flag_b, p.bonus_xp, p.number, p.name, p.text);
}

bool Same(const Piece& a, const Piece& b) {
  return a.how == b.how && a.owner == b.owner && !std::memcmp(a.point, b.point, sizeof a.point) && a.type == b.type &&
         a.first == b.first && a.money == b.money && a.xp == b.xp && a.donuts == b.donuts && a.specials == b.specials &&
         a.special_id == b.special_id && a.special_amount == b.special_amount && a.item_word == b.item_word &&
         a.id == b.id && a.item_float == b.item_float && a.flag_a == b.flag_a && a.flag_b == b.flag_b &&
         a.bonus_xp == b.bonus_xp && a.number == b.number && !std::strcmp(a.name, b.name) && !std::strcmp(a.text, b.text);
}

void ReadReward(Piece& p, uint64_t reward) {
  p.first = Ref<uint32_t>(reward + kRewFirst);
  p.donuts = Ref<uint32_t>(reward + kRewDonuts);
  p.money = Ref<uint32_t>(reward + kRewMoney);
  p.xp = Ref<uint32_t>(reward + kRewXp);
  p.specials = Ref<uint32_t>(reward + kRewSpecials);
  if (p.specials) {
    const uint64_t first = Ref<uint64_t>(reward + kRewSpecialList);
    p.special_id = Ref<uint32_t>(first + kSpecialId);
    p.special_amount = Ref<uint32_t>(first + kSpecialAmount);
  }
}

// A piece the game's own split makes into an item: read back from what it hands the item factory.
void RecordItem(int how, uint64_t where, uint64_t item) {
  if (!g_recording) return;
  Piece p;
  p.how = how;
  const uint64_t carrier = Ref<uint64_t>(item + 0x10);
  if (how == 0) p.owner = where;
  else std::memcpy(p.point, reinterpret_cast<const void*>(where), sizeof p.point);
  p.type = Ref<int32_t>(item + 0x00);
  p.item_word = Ref<uint64_t>(item + 0x08);
  p.id = Ref<uint32_t>(item + 0x24);
  p.item_float = Ref<uint32_t>(item + 0x2c);
  p.flag_a = Ref<uint8_t>(item + 0x39);
  p.flag_b = Ref<uint8_t>(item + 0x3b);
  ReadReward(p, carrier + kCbReward);
  p.bonus_xp = Ref<uint8_t>(carrier + kCbBonusXp);
  p.number = Ref<uint32_t>(carrier + kCbNumber);
  CopyText(p.name, sizeof p.name, Ref<uint64_t>(carrier + kCbName));
  CopyText(p.text, sizeof p.text, Ref<uint64_t>(carrier + kCbText));
  if (how == 0 && Ref<uint64_t>(carrier + kCbOwner) != p.owner) Different("a piece's carrier names another owner than its item");
  g_recording->push_back(p);
}

void AwardPieceHook(Hooked& h) {
  if (g_recording) {
    Piece p;
    p.how = 2;
    ReadReward(p, h.X(1));
    p.type = p.money ? kMoney : p.donuts ? kDonuts : p.xp ? kXp : kSpecial;  // the call does not carry the type
    p.number = static_cast<uint32_t>(h.X(3));
    CopyText(p.name, sizeof p.name, h.X(2));
    g_recording->push_back(p);
  }
  h.Original();
}

void DropHook(Hooked& h) {
  const int mode = Mode();
  const uint64_t q = h.X(0);
  if (mode == 0) return h.Original();
  ++g_stats.drops;
  if (Ref<uint32_t>(Ref<uint64_t>(q + kReqSource) + kSourceItemId)) {  // an item reward: the game's own, whole
    ++g_stats.with_item_reward;
    Log("[drops-src] frame %ld: a drop with an item reward (id %u), left to the game's routine\n", FrameNumber(),
        Ref<uint32_t>(Ref<uint64_t>(q + kReqSource) + kSourceItemId));
    return h.Original();
  }
  Totals t;
  if (mode == 1) {
    t = DropRewards(q, false, nullptr);
    g_stats.pieces += t.pieces;
    if (Ref<uint8_t>(q + kReqMakeItems) & 1) g_stats.items += t.pieces;
    else g_stats.at_once += t.pieces;
  } else {
    // The same seed before each run, so both roll the same chances. Only in check mode.
    const uint32_t seed = static_cast<uint32_t>(FrameNumber()) * 2654435761u + static_cast<uint32_t>(g_stats.drops);
    std::vector<Piece> mine, games;
    Call(kSrand, {seed});
    t = DropRewards(q, true, &mine);
    Call(kSrand, {seed});
    g_recording = &games;
    h.Original();
    g_recording = nullptr;
    if (Ref<uint64_t>(q + kReqOwner) != t.owner_after) Different("the owner left in the request");
    if (mine.size() != games.size()) {
      char text[160];
      std::snprintf(text, sizeof text, "pieces: mine %zu, the game's %zu", mine.size(), games.size());
      Different(text);
    }
    for (size_t i = 0; i < mine.size() && i < games.size(); ++i) {
      Piece a = mine[i];
      if (a.how == 2 && games[i].how == 2 && a.type == kBonusXp) a.type = kXp;  // not told apart in that call
      if (Same(a, games[i])) continue;
      char one[420], two[420], text[900];
      Describe(a, one, sizeof one);
      Describe(games[i], two, sizeof two);
      std::snprintf(text, sizeof text, "piece %zu\n    mine %s\n    game %s", i, one, two);
      Different(text);
    }
    g_stats.pieces += static_cast<long>(games.size());
    for (const Piece& p : games) ++(p.how == 2 ? g_stats.at_once : g_stats.items);
  }
  if (g_stats.drops <= 300)
    Log("[drops-src] frame %ld: money %u, xp %u, bonus xp %u, donuts %u, special %u in %ld pieces%s\n", FrameNumber(),
        t.money, t.xp, t.bonus_xp, t.donuts, t.special, t.pieces, t.owner_after ? " on their owner" : " at a point");
  Report();
}

}  // namespace

// The second drop routine 0x12ae22c is not rewritten: only script actions (0xe551e0, 0xe552bc, 0xe5547c) and one
// callback (0xfe60f0) call it, all reached through pointers, and no test has made one run. These only say so in
// the log when one does, so a way to test it can be found.
void SecondDropCallerHook(Hooked& h) {
  static long seen = 0;
  if (++seen <= 50)
    Log("[drops-src] frame %ld: a caller of the second drop routine ran: %#llx (not from source)\n", FrameNumber(),
        static_cast<unsigned long long>(h.Target() - Base()));
  h.Original();
}

void InstallDrops() {
  if (Mode() == 0) return;
  Hook(0x12ad758, DropHook);
  Hook(0xe551e0, SecondDropCallerHook);
  Hook(0xe552bc, SecondDropCallerHook);
  Hook(0xe5547c, SecondDropCallerHook);
  Hook(0xfe60f0, SecondDropCallerHook);
  if (Mode() != 2) return;
  WatchItemCreation(RecordItem);   // these only watch, and only in check mode
  Hook(0x109c500, AwardPieceHook);
}

}  // namespace mods::detail
