// landing_src.cpp -- what a dropped reward piece does when it is collected, rewritten as readable C++ (local,
// 2026-12-05). It is method 2 of the piece's carrier (GainVisualRewardCallback, vtable 0x1a21a58; made by the drop,
// drops_src.cpp), called with the indicator item once the item has flown to its target. It must do exactly what the
// game's function did.
//
//   0xfe7c64(carrier, item) -> 1
//     1. the piece's reward is given to the player (the award manager, 0x109c5c8)
//     2. the floating text is put together, one part per currency in the piece: "+86" money, XP, donuts, and each
//        special currency by name ("+1 Free Land Token"); a sound for each
//     3. the text is shown over the town at the item's place, a little larger at random (or at the bonus XP's own
//        size), anchored at one of the item's two points at random
//     4. when the HUD has a counter for what was collected, the item's pictures are moved into a new element that
//        flies to that counter
//
// Written from the function's instructions (tools\re.py fn; decompile in _deps\decomp\drops5). The text builders,
// the sounds, the floating text manager and the HUD are still the game's, called from here.
//
// ARC_SRC_LANDING: unset or 1, this runs in place of the game's function. 0, the game's own runs. check: the source
// version runs dry first (it builds the text and decides everything, awards, shows and plays nothing), then the
// game's own runs for real from the same random seed, and the floating text and the fly effect it starts are compared
// with what the dry run decided ("[landing-src]").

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

// ---- game functions and globals this file uses ----------------------------------------------------------------------

constexpr uint64_t kOperatorNew = 0x19bdd80;      // operator new(size)                  (import stub)
constexpr uint64_t kOperatorDeleteArray = 0x19bdd50;  // operator delete[](p)            (import stub)
constexpr uint64_t kMalloc = 0x19bdeb0;           // malloc(size)                        (import stub)
constexpr uint64_t kStrlen = 0x19bdd90;           // strlen(text)                        (import stub)
constexpr uint64_t kRand = 0x19be020;             // rand()                              (import stub)
constexpr uint64_t kSrand = 0x19be370;            // srand(seed)                         (import stub)
constexpr uint64_t kAwardGlobal = 0x1ae3150;      // the award manager (made on first use, 0x60 bytes)
constexpr uint64_t kAwardCtor = 0x109c28c;
constexpr uint64_t kAwardCollected = 0x109c5c8;   // (award, reward, name, int): the piece is the player's now
constexpr uint64_t kHud = 0x129e4c0;              // () -> the HUD's counters, or 0
constexpr uint64_t kHudHasCounter = 0x129e24c;    // (hud, kind) -> bit 0: a counter for this kind is showing
constexpr uint64_t kHudFlyTo = 0x129dc34;         // (hud, element, kind, word, handle) -> bit 0: taken
constexpr uint64_t kHudFlyToListed = 0x129e088;   // (hud, element, index) -> bit 0: taken
constexpr uint64_t kRewardMoney = 0x103f500;      // (reward) -> w0
constexpr uint64_t kRewardXp = 0x103f66c;
constexpr uint64_t kRewardDonuts = 0x103f7d8;
constexpr uint64_t kRewardSpecial = 0x103f944;    // (reward, index) -> w0
constexpr uint64_t kSoundMoney = 0x724e7c, kSoundXp = 0x724c9c, kSoundBonusXp = 0x724d3c, kSoundDonuts = 0x72587c;
constexpr uint64_t kCurrencySoundOf = 0xf5f59c;   // (currency) -> its sound
constexpr uint64_t kSoundPlay = 0x7247b0;         // (sound)
constexpr uint64_t kFormat = 0x70047c;            // (&string, format, value): printf into a game string
constexpr uint64_t kTextPool = 0x71cb3c;          // () -> the text pool
constexpr uint64_t kTextAppend = 0x1431a48;       // (pool, &string, key, &arguments, count): adds the pool's text
constexpr uint64_t kTextKey3 = 0x71d0bc;          // (a, b, c) -> a pool key made of three parts
constexpr uint64_t kAppendCounted = 0xfe72a8;     // (&string, key, count, name key): adds "+3 donuts"
constexpr uint64_t kAppendNamed = 0x82acf0;       // (&string, key, amount text, name): adds "+1 Free Land Token"
constexpr uint64_t kSpecialAmountText = 0xe1e148; // (&key, amount, &string): the amount as the currency writes it
constexpr uint64_t kDataGlobal = 0x1adf8b0;       // the game data (made on first use, 0x150 bytes)
constexpr uint64_t kDataCtor = 0x10861d4;
constexpr uint64_t kDataBonusXp = 0xa0, kDataGroups = 0xa8, kDataCurrencies = 0xb8;
constexpr uint64_t kKeyVtable = 0x19da378;        // a lookup key: this vtable, then an int id at +8
constexpr uint64_t kTypeName = 0x12ad0b0;         // (indicator type) -> its name text
constexpr uint64_t kHashText = 0x13d39a4;         // (text, length) -> a text handle
constexpr uint64_t kBonusXpLookup = 0xfc52b0;     // (bonus XP table, handle) -> the bonus XP's entry or 0
constexpr uint64_t kNamePlural = 0xf5f1d4, kNameSingular = 0xf5f1cc, kNamePlain = 0xf5f1c4;  // (currency) -> name key or 0
constexpr uint64_t kNameText = 0xe24a7c;          // (name key, 0) -> text
constexpr uint64_t kNoName = 0x3ca41a;            // the text used when a currency has no name
constexpr uint64_t kCurrencyKey = 0xf5e9f8;       // (x8 = out key, currency): its key (id at +8)
constexpr uint64_t kGroupLookup = 0x10275e0;      // (groups, id) -> group or 0
constexpr uint64_t kEntryActive = 0xf2a950;       // (entry) -> bit 0
constexpr uint64_t kIsVisiting = 0x105a940;       // () -> bit 0: the town shown is not the player's own
constexpr uint64_t kFriendTown = 0x123dbe4;       // () -> the visited town's state; +0x168 its event
constexpr uint64_t kOwnTown = 0x1234854;          // () -> the own town's state; +0x158 its event
constexpr uint64_t kFloatingGlobal = 0x1af3230;   // the floating text manager (also keeps what an item carries)
constexpr uint64_t kFloatingShow = 0x12ac160;     // (floating, text, &town point, 0, bonus XP entry or 0; s0 = size)
constexpr uint64_t kCarriedFind = 0x12ab860;      // (floating, item, &out word) -> &handle or 0
constexpr uint64_t kCarriedDrop = 0x12a82ac;      // (floating, item)
constexpr uint64_t kHandleInit = 0x13d3874;       // (&handle): an empty text handle
constexpr uint64_t kContainerCtor = 0x140429c;    // (0x108 bytes): a menu container
constexpr uint64_t kChildCount = 0x1404618;       // (container) -> w0
constexpr uint64_t kChildAt = 0x140462c;          // (container, index) -> child
constexpr uint64_t kSetPosition = 0x13fb7f0;      // MenuElement_SetPosition(element; s0, s1, s2)

constexpr float kRandToUnit = 4.656612873077393e-10f;  // 2^-31 (bits 0x30000000): rand() into 0..1

// Texts in the game's read-only data.
constexpr uint64_t kTxtUnsigned = 0x359a12;       // "%u"
constexpr uint64_t kTxtMoney = 0x3a1c06;          // "UI_FloatingMoney"
constexpr uint64_t kTxtXp = 0x3de28f;             // "UI_FloatingExp"
constexpr uint64_t kTxtDonut = 0x3b405b;          // "UI_FloatingDonut"
constexpr uint64_t kTxtSpendable = 0x3d4b56;      // "UI_FloatingSpendable"
constexpr uint64_t kTxtRes = 0x368326, kTxtPlural = 0x36832b, kTxtSingular = 0x3bc0e3, kTxtPremium = 0x34c245;

// The carrier (drops_src.cpp) and the indicator item (CODE-MAP "Indicator step from source").
constexpr uint64_t kCbReward = 0x28, kCbName = 0x80, kCbNumber = 0x88, kCbText = 0x90;
constexpr uint64_t kRewSpecials = 0x10, kRewSpecialList = 0x38, kSpecialSize = 0x28, kSpecialId = 0x08;
constexpr uint64_t kItemX = 0x14, kItemY = 0x24;        // where the item is drawn
constexpr uint64_t kItemAnchor = 0x108, kItemTarget = 0x114;  // its two town points
constexpr uint64_t kItemNoFly = 0x161;                  // byte: never flies to a counter
constexpr uint64_t kItemType = 0x164;
constexpr int kBonusXpType = 0x2d;

// What was collected, for the HUD: 0 nothing, 1 money, 2 XP, 3 donuts, 5 a special currency with its own counter,
// 6 the running event's currency, 7 one listed in a counter group (with its place in the list), else 8 + the id.
constexpr int kKindMoney = 1, kKindXp = 2, kKindDonuts = 3, kKindOwnCounter = 5, kKindEvent = 6, kKindListed = 7;

Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }

uint64_t Singleton(uint64_t global, uint64_t size, uint64_t ctor) {
  uint64_t& slot = Ref<uint64_t>(At(global));
  if (!slot) {
    const uint64_t made = Call(kOperatorNew, {size}).x0;
    Call(ctor, {made});
    slot = made;
  }
  return slot;
}

uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }

int32_t ToInt(float v) {  // fcvtzs
  if (!(v == v)) return 0;
  if (v >= 2147483648.0f) return INT32_MAX;
  if (v <= -2147483648.0f) return INT32_MIN;
  return static_cast<int32_t>(v);
}

// The game's string: 0x18 bytes. The text pointer, then (while the text is short) a length byte with the text
// itself from +9, or the end pointer and the end of the allocation.
struct GameString {
  uint64_t w[3];
  GameString() { Clear(); }
  ~GameString() { Free(); }
  void Clear() {
    w[0] = Addr(this) + 9;
    w[1] = w[2] = 0;
  }
  void Free() {  // as the game does it at the end of a scope
    if (w[0] != Addr(this) + 9 && w[0] && static_cast<int64_t>(w[2] - w[0]) >= 2) Call(kOperatorDeleteArray, {w[0]});
    Clear();
  }
  uint64_t Text() const { return w[0]; }
  GameString(const GameString&) = delete;
  GameString& operator=(const GameString&) = delete;
};

std::string Copy(uint64_t text) {
  std::string out;
  for (size_t i = 0; text && i < 400; ++i) {
    const char c = Get<char>(text + i);
    if (!c) break;
    out.push_back(c);
  }
  return out;
}

// Everything the routine decides. In check mode the dry run's is compared with what the game's own run shows.
struct Decided {
  std::string text;
  bool shown = false;          // the floating text call was made
  bool random = false;         // its size and anchor come from two rand() values
  uint64_t anchor = 0;         // the town point it is shown at (an address inside the item)
  uint32_t size = 0;           // the size's bits
  uint64_t bonus = 0;          // the bonus XP entry
  int kind = 0;
  int fly = 0;                 // 0 no fly effect, 1 to a counter by kind, 2 to a listed counter
  uint32_t index = 0;
};

// The floating text's size from one rand() value: 1 + rand x 2.25, or 1 + the bonus XP's own factor x rand.
uint32_t SizeBits(uint64_t bonus, uint32_t random) {
  float a, b;
  if (bonus) {
    a = Ref<float>(bonus + 0xc);
    b = static_cast<float>(static_cast<int32_t>(random)) * kRandToUnit;
  } else {
    a = static_cast<float>(static_cast<int32_t>(random)) * kRandToUnit;
    b = 2.25f;
  }
  float size = a * b;
  size = size + 0.0f;
  size = size + 1.0f;
  uint32_t bits;
  std::memcpy(&bits, &size, 4);
  return bits;
}

// Its anchor from the next rand() value: the item's target point for the lower half, its anchor for the upper.
uint64_t AnchorOf(uint64_t item, uint32_t random) {
  float pick = static_cast<float>(static_cast<int32_t>(random)) * kRandToUnit;
  pick = pick + pick;
  pick = pick + 0.0f;
  return ToInt(pick) == 0 ? item + kItemTarget : item + kItemAnchor;
}

// 0xfe7c64. In a dry run nothing is awarded, played, shown or moved, and the two random numbers are not drawn
// (the check works them out from the stream the game's own run draws from).
Decided Collect(uint64_t carrier, uint64_t item, bool dry) {
  Decided d;
  const uint64_t reward = carrier + kCbReward;
  const uint64_t award = Singleton(kAwardGlobal, 0x60, kAwardCtor);
  if (!dry) Call(kAwardCollected, {award, reward, Ref<uint64_t>(carrier + kCbName), Ref<uint32_t>(carrier + kCbNumber)});

  GameString text;
  const uint64_t hud = Call(kHud).x0;
  int kind = 0;
  uint64_t bonus = 0;

  if (const uint32_t money = W0(Call(kRewardMoney, {reward}))) {
    if (!dry) Call(kSoundMoney);
    GameString amount;
    Call(kFormat, {Addr(&amount), At(kTxtUnsigned), money});
    uint64_t arguments[1] = {amount.Text()};
    Call(kTextAppend, {Call(kTextPool).x0, Addr(&text), At(kTxtMoney), Addr(arguments), 1});
    kind = kKindMoney;
  }
  if (const uint32_t xp = W0(Call(kRewardXp, {reward}))) {
    {
      GameString amount;
      Call(kFormat, {Addr(&amount), At(kTxtUnsigned), xp});
      uint64_t arguments[1] = {amount.Text()};
      Call(kTextAppend, {Call(kTextPool).x0, Addr(&text), At(kTxtXp), Addr(arguments), 1});
    }
    if (item && Ref<int32_t>(item + kItemType) == kBonusXpType) {
      if (!dry) Call(kSoundBonusXp);
      const uint64_t table = Ref<uint64_t>(Singleton(kDataGlobal, 0x150, kDataCtor) + kDataBonusXp);
      const uint64_t name = Call(kTypeName, {Ref<uint32_t>(item + kItemType)}).x0;
      const uint64_t length = Call(kStrlen, {name}).x0;
      bonus = Call(kBonusXpLookup, {table, Call(kHashText, {name, length}).x0}).x0;
    } else {
      if (!dry) Call(kSoundXp);
    }
    kind = kKindXp;
  }
  if (const uint32_t donuts = W0(Call(kRewardDonuts, {reward}))) {
    const uint64_t name = Call(kTextKey3, {At(kTxtRes), At(donuts == 1 ? kTxtSingular : kTxtPlural), At(kTxtPremium)}).x0;
    Call(kAppendCounted, {Addr(&text), At(kTxtDonut), donuts, name});
    if (!dry) Call(kSoundDonuts);
    kind = kKindDonuts;
  }

  // Special currencies: each adds its part of the text and may decide the kind.
  uint32_t index = 0;
  const uint32_t specials = Ref<uint32_t>(reward + kRewSpecials);
  for (uint64_t i = 0; i < specials; ++i) {
    const uint32_t id = Ref<uint32_t>(Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize + kSpecialId);
    const uint64_t currencies = Ref<uint64_t>(Singleton(kDataGlobal, 0x150, kDataCtor) + kDataCurrencies);
    uint64_t key[2] = {At(kKeyVtable), id};
    const uint64_t currency = Method(currencies, 0x18, {currencies, Addr(key), 1}).x0;
    if (!currency) continue;
    if (!dry) Call(kSoundPlay, {Call(kCurrencySoundOf, {currency}).x0});
    const uint64_t plural = Call(kNamePlural, {currency}).x0;
    const uint64_t singular = Call(kNameSingular, {currency}).x0;
    uint64_t name_key = plural;
    if (!(plural && W0(Call(kRewardSpecial, {reward, i})) > 1)) {
      name_key = singular;
      if (!name_key) name_key = Call(kNamePlain, {currency}).x0;
    }
    const uint64_t name = name_key ? Call(kNameText, {name_key, 0}).x0 : At(kNoName);
    {
      GameString amount;
      uint64_t key2[2] = {At(kKeyVtable), Ref<uint32_t>(Ref<uint64_t>(reward + kRewSpecialList) + i * kSpecialSize + kSpecialId)};
      Call(kSpecialAmountText, {Addr(key2), W0(Call(kRewardSpecial, {reward, i})), Addr(&amount)});
      Call(kAppendNamed, {Addr(&text), At(kTxtSpendable), amount.Text(), name});
    }
    const uint32_t group_id = Ref<uint32_t>(currency + 0xc0);
    const uint64_t group_key = Ref<uint64_t>(currency + 0xc8);
    if (!group_id || !group_key) {
      if (Ref<uint8_t>(currency + 0xd0)) {
        kind = kKindOwnCounter;
        continue;
      }
      uint64_t mine[3] = {0, 0, 0};
      Call(kCurrencyKey, Regs{currency}.X(8, Addr(mine)));
      kind = static_cast<int>(static_cast<uint32_t>(mine[1]) + 8);
      // The running event's currency, of the town shown.
      uint64_t event_currency = 0;
      if ((Call(kIsVisiting).x0 & 1) && Ref<uint64_t>(Call(kFriendTown).x0 + 0x168)) {
        event_currency = Ref<uint64_t>(Ref<uint64_t>(Call(kFriendTown).x0 + 0x168) + 0x1d0);
      } else {
        if (Call(kIsVisiting).x0 & 1) continue;
        if (!Ref<uint64_t>(Call(kOwnTown).x0 + 0x158)) continue;
        event_currency = Ref<uint64_t>(Ref<uint64_t>(Call(kOwnTown).x0 + 0x158) + 0x1d0);
      }
      if (!event_currency) continue;
      uint64_t theirs[3] = {0, 0, 0};
      Call(kCurrencyKey, Regs{currency}.X(8, Addr(mine)));
      Call(kCurrencyKey, Regs{event_currency}.X(8, Addr(theirs)));
      if (static_cast<uint32_t>(mine[1]) == static_cast<uint32_t>(theirs[1])) kind = kKindEvent;
      continue;
    }
    const uint64_t group = Call(kGroupLookup, {Ref<uint64_t>(Singleton(kDataGlobal, 0x150, kDataCtor) + kDataGroups), group_id}).x0;
    if (!group) continue;
    const uint64_t list = Ref<uint64_t>(group + 0x48);
    for (uint64_t at = Ref<uint64_t>(list + 0x1c0); at != Ref<uint64_t>(list + 0x1c8); at += 8, ++index) {
      const uint64_t entry = Ref<uint64_t>(at);
      if ((Call(kEntryActive, {entry}).x0 & 1) && Ref<uint64_t>(entry + 0x70) == group_key) {
        kind = kKindListed;
        break;
      }
    }
  }

  // The floating text. A carrier with its own text shows that, at size 1, at the item's target point.
  const uint64_t floating = Ref<uint64_t>(At(kFloatingGlobal));
  if (const uint64_t own_text = Ref<uint64_t>(carrier + kCbText)) {
    d.text = Copy(own_text);
    d.anchor = item + kItemTarget;
    const float one = 1.0f;
    std::memcpy(&d.size, &one, 4);
    if (!dry) Call(kFloatingShow, Regs{floating, own_text, d.anchor, 0, 0}.S(0, 1.0f));
  } else {
    d.text = Copy(text.Text());
    d.bonus = bonus;
    d.random = true;
    if (!dry) {
      d.size = SizeBits(bonus, W0(Call(kRand)));
      d.anchor = AnchorOf(item, W0(Call(kRand)));
      float size;
      std::memcpy(&size, &d.size, 4);
      Call(kFloatingShow, Regs{floating, text.Text(), d.anchor, 0, bonus}.S(0, size));
    }
  }
  d.shown = true;
  d.kind = kind;
  d.index = index;

  // The fly to the HUD counter: the item's pictures move into a new element, which the HUD takes.
  if (hud && kind && (Call(kHudHasCounter, {hud, static_cast<uint32_t>(kind)}).x0 & 1) && !Ref<uint8_t>(item + kItemNoFly)) {
    d.fly = kind == kKindListed ? 2 : 1;
    if (!dry) {
      uint64_t word = 0, handle = 0;
      Call(kHandleInit, {Addr(&handle)});
      if (const uint64_t carried = Call(kCarriedFind, {floating, item, Addr(&word)}).x0) {
        handle = Ref<uint64_t>(carried);
        Call(kCarriedDrop, {floating, item});
      }
      const uint64_t element = Call(kMalloc, {0x108}).x0;
      Call(kContainerCtor, {element});
      while (W0(Call(kChildCount, {item}))) {
        const uint64_t child = Call(kChildAt, {item, 0}).x0;
        Method(item, 0xb8, {item, child});     // out of the item
        Method(element, 0xb0, {element, child});  // into the new element
      }
      Call(kSetPosition, Regs{element}
                             .S(0, static_cast<float>(ToInt(Ref<float>(item + kItemX))))
                             .S(1, static_cast<float>(ToInt(Ref<float>(item + kItemY))))
                             .S(2, 0.0f));
      // The port's own change, not the game's (2026-12-05): an item the icon scaling has made smaller for the zoom
      // (indicators.cpp, ScaleItem) hands that scale on, so the picture does not jump back to full size as it
      // leaves for the counter. The game's flight starts every element at scale 1 (see FlyStepHook there).
      {
        const float a = Ref<float>(item + 0x8);
        if (a > 0.0f && a < 1.0f) FlyStartScale(element, a);
      }
      const uint64_t taken = kind == kKindListed
                                 ? Call(kHudFlyToListed, {hud, element, index}).x0
                                 : Call(kHudFlyTo, {hud, element, static_cast<uint32_t>(kind), word, handle}).x0;
      if (!(taken & 1)) Method(element, 8, {element});
    }
  }
  return d;
}

// ---- modes and the check ---------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routine, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_LANDING");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[landing-src] the collect routine 0xfe7c64 runs %s\n",
          mode == 1 ? "from source" : "checked: a dry run from source, then the game's, compared");
  }
  return mode;
}

struct Stats {
  long collected = 0, flew = 0, later_in_stream = 0, different = 0;
} g_stats;

Decided* g_recording = nullptr;  // set while the game's own routine runs in check mode

void Different(const char* text) {
  ++g_stats.different;
  if (g_stats.different <= 40) Log("[landing-src] DIFFERENT frame %ld: %s\n", FrameNumber(), text);
}

void FloatingShowHook(Hooked& h) {
  if (g_recording) {
    g_recording->shown = true;
    g_recording->text = Copy(h.X(1));
    g_recording->anchor = h.X(2);
    const float size = h.S(0);
    std::memcpy(&g_recording->size, &size, 4);
    g_recording->bonus = h.X(4);
  }
  h.Original();
}

// The other rewards' collect routines (the same method of their carriers, still the game's own): a consumable such as a
// Squidport tile 0xfe5818, an item for the inventory 0xfe656c, and 0xfe6c98. Their piece starts its flight at the scale
// it had on the ground too, as in Collect above.
float g_taking = 0.0f;
void OtherCollectHook(Hooked& h) {
  const uint64_t item = h.X(1);
  g_taking = item && Readable(item, 0x180) ? Ref<float>(item + 0x8) : 0.0f;
  Log("[landing] frame %ld: piece of type %d collected at scale %.2f\n", FrameNumber(),
      item && Readable(item, 0x180) ? Ref<int32_t>(item + 0x164) : -1, g_taking);
  h.Original();
  g_taking = 0.0f;
}
void KeepScale(uint64_t element) {
  if (element && g_taking > 0.0f && g_taking < 1.0f) FlyStartScale(element, g_taking);
}

void HudFlyToHook(Hooked& h) {
  KeepScale(h.X(1));
  if (g_recording) {
    g_recording->fly = 1;
    g_recording->kind = static_cast<int>(static_cast<uint32_t>(h.X(2)));
  }
  h.Original();
}

void HudFlyToListedHook(Hooked& h) {
  KeepScale(h.X(1));
  if (g_recording) {
    g_recording->fly = 2;
    g_recording->kind = kKindListed;
    g_recording->index = static_cast<uint32_t>(h.X(2));
  }
  h.Original();
}

void CollectHook(Hooked& h) {
  const int mode = Mode();
  if (mode == 0) return h.Original();
  const uint64_t carrier = h.X(0), item = h.X(1);
  ++g_stats.collected;
  Decided d;
  if (mode == 1) {
    d = Collect(carrier, item, false);
  } else {
    // The game's own run draws from rand() before it reaches the text as well (a sound picks a variation), so
    // the two numbers it uses are a pair somewhere in the stream: the stream is listed first, then replayed.
    const uint32_t seed = static_cast<uint32_t>(FrameNumber()) * 2246822519u + static_cast<uint32_t>(g_stats.collected);
    uint32_t stream[24];
    Call(kSrand, {seed});
    for (uint32_t& r : stream) r = W0(Call(kRand));
    d = Collect(carrier, item, true);
    Decided game;
    Call(kSrand, {seed});
    g_recording = &game;
    h.Original();
    g_recording = nullptr;
    if (d.random) {
      int at = -1;
      for (int k = 0; k + 1 < 24 && at < 0; ++k)
        if (SizeBits(d.bonus, stream[k]) == game.size && AnchorOf(item, stream[k + 1]) == game.anchor) at = k;
      if (at >= 0) d.size = game.size, d.anchor = game.anchor;
      else d.size = SizeBits(d.bonus, stream[0]), d.anchor = AnchorOf(item, stream[1]);
      if (at > 0) ++g_stats.later_in_stream;
    }
    // The game's fly calls carry the kind only when the effect runs; without one there is nothing to compare it to.
    const bool same = d.shown == game.shown && d.text == game.text && d.anchor == game.anchor && d.size == game.size &&
                      d.bonus == game.bonus && d.fly == game.fly && (!game.fly || d.kind == game.kind) &&
                      (game.fly != 2 || d.index == game.index);
    if (!same) {
      char text[700];
      std::snprintf(text, sizeof text,
                    "mine '%s' at +%#llx size %#x bonus %#llx fly %d kind %d index %u\n    game '%s' at +%#llx size %#x "
                    "bonus %#llx fly %d kind %d index %u",
                    d.text.c_str(), static_cast<unsigned long long>(d.anchor - item), d.size,
                    static_cast<unsigned long long>(d.bonus), d.fly, d.kind, d.index, game.text.c_str(),
                    static_cast<unsigned long long>(game.anchor - item), game.size,
                    static_cast<unsigned long long>(game.bonus), game.fly, game.kind, game.index);
      Different(text);
    }
  }
  if (d.fly) ++g_stats.flew;
  h.SetX(0, 1);
  if (g_stats.collected <= 300)
    Log("[landing-src] frame %ld: '%s' kind %d%s\n", FrameNumber(), d.text.c_str(), d.kind,
        d.fly == 1 ? ", flies to its counter" : d.fly == 2 ? ", flies to a listed counter" : "");
  Log("[landing-src] %s: %ld collected (%ld flew to a counter, %ld with random numbers drawn before the text), "
      "%ld different\n",
      mode == 2 ? "check" : "source", g_stats.collected, g_stats.flew, g_stats.later_in_stream, g_stats.different);
}

}  // namespace

void InstallLanding() {
  for (const uint64_t routine : {0xfe5818, 0xfe656c, 0xfe6c98}) Hook(routine, OtherCollectHook);
  Hook(0x129dc34, HudFlyToHook);
  Hook(0x129e088, HudFlyToListedHook);
  if (Mode() == 0) return;
  Hook(0xfe7c64, CollectHook);  // reached only through the carrier's vtable
  if (Mode() != 2) return;
  Hook(0x12ac160, FloatingShowHook);  // only watches, and only in check mode
}

}  // namespace mods::detail
