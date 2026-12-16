// item_src.cpp -- how the game makes an indicator item, rewritten as readable C++ (local, 2026-12-05). An indicator
// item is anything that floats over the town and can be tapped or collected: a dropped coin, an XP star, a "job done"
// thumb, a money-ready icon. Every one of them is made here. It must do exactly what the game's functions did.
//
//   0x12a03fc  create on an owner (manager, owner, description): the item belongs to a building or character.
//   0x12a1f04  create at a point (manager, point, description): the item has no owner and starts at that point.
//   0x12a0610  create (manager, description): the part both share. Whether the item may exist at all (the tutorial
//              and the level's own table of item types), the item object, its place in the manager's lists, its
//              flags, how long it waits before it collects itself, whether it starts dimmed, its picture, and the layer it is drawn in.
//   0x129f900  the item object itself: one of three sizes by type, with a random start angle.
//
// The two wrappers are the only callers of 0x12a0610 and 0x12a0610 is the only caller of 0x129f900 that matters here
// (0xdffe5c makes its own), so with the wrappers from source the game's copies of all four no longer run.
//
// Written from the functions' instructions (tools\re.py fn; decompile in _deps\decomp\drops). Still the game's, called
// from here: the picture builder 0x12a233c (3,178 instructions), the dimmed test 0x12a01a0, the layer lookup
// 0x12a54e4, the indicator step 0x12a10f4, the removal 0x129ef20 and the tree and map primitives.
//
// ARC_SRC_ITEMS: unset or 1, this runs in place of the game's routines. 0, the game's own run. check: the wrappers
// run from source, but for the shared part the source version runs dry first (it decides and changes nothing), then
// the game's own 0x12a0610 runs for real, and the item it made is compared with what the dry run decided
// ("[item-src]"). The lists and maps the game's run fills are not compared: those are exercised by running live.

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

// ---- game functions and globals this file uses ----------------------------------------------------------------------

constexpr uint64_t kOperatorNew = 0x19bdd80;     // operator new(size)                   (import stub)
constexpr uint64_t kOperatorDeleteArray = 0x19bdd50;  // operator delete[](p)            (import stub)
constexpr uint64_t kMalloc = 0x19bdeb0;          // malloc(size)                         (import stub)
constexpr uint64_t kRand = 0x19be020;            // rand()                               (import stub)
constexpr uint64_t kGuardAcquire = 0x19bde60;    // __cxa_guard_acquire(guard)           (import stub)
constexpr uint64_t kGuardRelease = 0x19bde70;    // __cxa_guard_release(guard)           (import stub)
constexpr uint64_t kGameAlloc = 0x12cbbb0;       // (size, 0, 0, 0, 0, 0): the game's own allocator
constexpr uint64_t kTreeNext = 0x1456dc4;        // (node) -> the next node in key order
constexpr uint64_t kTreeInsert = 0x1456f38;      // (node, parent, anchor, side): links a node in and rebalances
constexpr uint64_t kOwnerMapInsert = 0x12af0a8;  // (map, -, hint, &key; x8 = out): a new entry for an owner

constexpr uint64_t kIsVisiting = 0x105a940;      // () -> bit 0: the town shown is not the player's own
constexpr uint64_t kTutorialGlobal = 0x1adea98;  // the tutorial (made on first use, 0x70 bytes)
constexpr uint64_t kTutorialCtor = 0x74b8c8;
constexpr uint64_t kTutorialStep = 0x74bcc4;     // (tutorial) -> w0: its step
constexpr uint64_t kTownShown = 0x12319e0;       // () -> the town being shown
constexpr uint64_t kTownOwn = 0x12352ec;         // () -> the player's own town
constexpr uint64_t kDataGlobal = 0x1adf8b0;      // the game data (made on first use, 0x150 bytes)
constexpr uint64_t kDataCtor = 0x10861d4;
constexpr uint64_t kPlayer = 0x110e0f0;          // () -> the player's data
constexpr uint64_t kPlayerAllowsA = 0x11128b0;   // (player, 0) -> bit 0
constexpr uint64_t kPlayerAllowsB = 0x1112900;   // (player, 1) -> bit 0
constexpr uint64_t kTypeOnBuilding = 0x12a1ffc;  // (building or 0, type) -> bit 0
constexpr uint64_t kComponentKey = 0x1ad04e8;    // the kind of building part asked for by types 10, 0x12, 0x13
constexpr uint64_t kComponentGuard = 0x1aec2d0;
constexpr uint64_t kFriendTown = 0x123dbe4;      // () -> the friend-town state
constexpr uint64_t kFriendActive = 0x14245a4;    // (state) -> non-zero while a friend's town is shown
constexpr uint64_t kFriendCurrent = 0x14245ac;   // (state) -> its current part
constexpr uint64_t kFriendId = 0x1ae3158;        // an int id handed out on first use
constexpr uint64_t kFriendIdGuard = 0x1ae3160;
constexpr uint64_t kIdCounterSlot = 0x1abcaa8;   // -> the counter the id comes from
constexpr uint64_t kItemBaseCtor = 0x140429c;    // (item): the UI element every item starts as
constexpr uint64_t kItemVtable = 0x1a425d0, kItemVtableType0 = 0x1a42770, kItemVtableType1 = 0x1a426a0;
constexpr uint64_t kItemClockA = 0x105d988, kItemClockB = 0x113baec;  // B(A()) -> w0, kept in the item at +0x14c
constexpr uint64_t kKeyNodeVtable = 0x1a42910;   // a counted copy of an item key, one per distinct key
constexpr uint64_t kKeyEqual = 0x12a77a4;        // (key, key) -> bit 0
constexpr uint64_t kDimmed = 0x12a01a0;          // (manager, item) -> bit 0: the item starts dimmed
constexpr uint64_t kRemoveItem = 0x129ef20;      // (manager, item, 1, 1; x8 = out)
constexpr uint64_t kBuildPicture = 0x12a233c;    // (manager, item, type, key, desc +0x18, id, desc +0x30)
constexpr uint64_t kLayerOf = 0x12a54e4;         // (manager, type) -> the container items of that type are drawn in
constexpr uint64_t kRedrawGlobal = 0x1adfb98;    // (made on first use, 0x58 bytes)
constexpr uint64_t kRedrawCtor = 0xd4d578;
constexpr uint64_t kRedrawTest = 0xd4efec;       // (it, 0, 0) -> bit 0
constexpr uint64_t kRedrawSet = 0xd4dd7c;        // (it, 1)
constexpr uint64_t kSetVisible = 0x13fb900;      // (item, byte)
constexpr uint64_t kStep = 0x12a10f4;            // (manager, item, 0; s0 = 0): the indicator step, run once at once.
                                                 // Called with CallHooked: the step has its own hook (indicators.cpp)
constexpr uint64_t kEventsGlobal = 0x1adfba0;    // the event manager (made on first use, 0x2160 bytes)
constexpr uint64_t kEventsCtor = 0x1007bfc;
constexpr uint64_t kSendEvent = 0x1007e20;       // (events, id, data)
constexpr uint64_t kListen = 0x1008438;          // (events, id, listener)
constexpr uint64_t kItemListenerVtable = 0x1a428d0;  // a listener of 0x10 bytes: this vtable, then the item

constexpr int kEventCharacterItem = 0x7e, kEventListened = 0x27, kEventItemMade = 0x35;

// ---- the description (0x40 bytes; the wrappers add the owner at +0x40) ----------------------------------------------

constexpr uint64_t kDescType = 0x00;      // the item type
constexpr uint64_t kDescKey = 0x08;       // -> the item's key, 0x1c bytes
constexpr uint64_t kDescCarrier = 0x10;   // 0, or the object that says what collecting the item does
constexpr uint64_t kDescPictureA = 0x18;  // for the picture builder
constexpr uint64_t kDescNotDimmed = 0x20; // byte: the item never starts dimmed
constexpr uint64_t kDescId = 0x24;        // int: with the type, picks the item's wait
constexpr uint64_t kDescFirst = 0x28;     // byte: the owner's first item of this kind (flag 0x10)
constexpr uint64_t kDescTimer = 0x2c;     // float: above 0, the item's wait in seconds
constexpr uint64_t kDescPictureB = 0x30;  // for the picture builder
constexpr uint64_t kDescFlag20 = 0x38;    // byte: flag 0x20
constexpr uint64_t kDescVisible = 0x39;   // byte: handed to kSetVisible
constexpr uint64_t kDescOnce = 0x3a;      // byte: one per owner (flag 0x40)
constexpr uint64_t kDescByte161 = 0x3b;   // byte copied to the item's +0x161
constexpr uint64_t kDescOwner = 0x40;
constexpr size_t kDescSize = 0x40, kKeySize = 0x1c;

// ---- the item ---------------------------------------------------------------------------------------------------------

constexpr uint64_t kItemDimmed = 0xce, kItemPoint = 0x120, kItemKeyNode = 0x130, kItemOwner = 0x138, kItemCarrier = 0x140;
constexpr uint64_t kItemAngle = 0x154, kItemTimer = 0x158, kItemByte161 = 0x161, kItemType = 0x164, kItemFlags = 0x168;
constexpr uint64_t kItemListener = 0x170;

// ---- the manager ------------------------------------------------------------------------------------------------------

constexpr uint64_t kMgrByOwner = 0x28;       // tree anchor: every item, keyed by owner (several per owner)
constexpr uint64_t kMgrByOwnerSize = 0x48;
constexpr uint64_t kMgrOwnerMap = 0x90;      // map owner -> byte; its anchor is at +0x98
constexpr uint64_t kMgrOwnerAnchor = 0x98;
constexpr uint64_t kMgrTimerAnchor = 0xd0;   // tree anchor: (type, id) -> float wait in seconds
constexpr uint64_t kMgrShortBegin = 0x150, kMgrShortEnd = 0x158, kMgrShortCap = 0x160;  // the short-wait XP items, oldest first
constexpr uint64_t kMgrKeyNodes = 0x1b8;     // -> the first key node
constexpr uint64_t kMgrShortCount = 0x1c0, kMgrShortLimit = 0x1c4;
constexpr uint64_t kMgrTimerDefault = 0x1d0; // float

// Tree nodes (the game's red-black tree): right child, left child, parent, colour, then the key at +0x20 and the value
// at +0x28. An anchor is a node whose parent is the root.
constexpr uint64_t kNodeRight = 0x00, kNodeLeft = 0x08, kNodeRoot = 0x10, kNodeKey = 0x20, kNodeValue = 0x28;

void* P(uint64_t address) { return reinterpret_cast<void*>(address); }
Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }
uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }

// What an owner is: 0 a building, 1 a character (its method +0xb0).
uint32_t KindOf(uint64_t owner) { return W0(Method(owner, 0xb0, {owner})); }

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

// The first node whose 64-bit key is not below the one asked for, or the anchor.
uint64_t LowerBound(uint64_t anchor, uint64_t key) {
  uint64_t found = anchor;
  for (uint64_t n = Ref<uint64_t>(anchor + kNodeRoot); n;) {
    if (Ref<uint64_t>(n + kNodeKey) >= key) {
      found = n;
      n = Ref<uint64_t>(n + kNodeLeft);
    } else {
      n = Ref<uint64_t>(n + kNodeRight);
    }
  }
  return found;
}

// The owner map's node for this owner when its byte is set, else 0.
uint64_t OwnerMarked(uint64_t manager, uint64_t owner) {
  const uint64_t anchor = manager + kMgrOwnerAnchor;
  const uint64_t n = LowerBound(anchor, owner);
  if (n == anchor || Ref<uint64_t>(n + kNodeKey) > owner) return 0;
  return Ref<uint8_t>(n + kNodeValue) ? n : 0;
}

int Mode();
long g_no_wait = 0;  // items made with Auto-Collect Drops on

// The port's Auto-Collect Drops (Nick, 2026-12-05: "skip the 2s timer or 1.5 or whatever. anywhere there is a
// collect duration set to 0"): a dropped reward piece (cash 5, donut 6, XP 7, a special currency 8 and 26, bonus
// XP 45; since 2026-12-16 also a consumable such as a Squidport tile 22, and 35 and 38) gets no wait, so the manager's own self-collect pass takes it at its next update. ARC_AUTO_COLLECT_DROPS,
// on unless 0, read for every item (the F1 panel). Never in check mode, where the item must be the game's.
bool NoWait(uint32_t type) {
  if (type != 5 && type != 6 && type != 7 && type != 8 && type != 22 && type != 26 && type != 35 && type != 38 && type != 45)
    return false;
  return Mode() == 1 && !SettingOff("ARC_AUTO_COLLECT_DROPS");
}

// The wait the manager keeps for (type, id), or its default. Item +0x158 is a countdown in seconds: the manager's
// update takes the frame time off it (0x12a9ce8) and, for a type that collects itself, removes the item at zero.
uint32_t TimerFor(uint64_t manager, int32_t type, int32_t id) {
  const uint64_t anchor = manager + kMgrTimerAnchor;
  uint64_t found = anchor;
  for (uint64_t n = Ref<uint64_t>(anchor + kNodeRoot); n;) {
    const int32_t t = Ref<int32_t>(n + kNodeKey);
    if (t < type || (t == type && Ref<int32_t>(n + kNodeKey + 4) < id)) {
      n = Ref<uint64_t>(n + kNodeRight);
    } else {
      found = n;
      n = Ref<uint64_t>(n + kNodeLeft);
    }
  }
  if (found != anchor) {
    const int32_t t = Ref<int32_t>(found + kNodeKey);
    if (t > type || (t == type && Ref<int32_t>(found + kNodeKey + 4) > id)) found = anchor;
  }
  return Ref<uint32_t>(found == anchor ? manager + kMgrTimerDefault : found + kNodeValue);
}

// ---- 0x129f900: the item object --------------------------------------------------------------------------------------

uint64_t NewItem(uint32_t type) {
  const uint64_t size = type == 0 ? 0x198 : type == 1 ? 0x178 : 0x170;
  const uint64_t item = Call(kMalloc, {size}).x0;
  Call(kItemBaseCtor, {item});
  Ref<uint64_t>(item) = At(kItemVtable);
  std::memset(P(item + 0x108), 0, 0x24);
  Ref<uint64_t>(item + kItemOwner) = 0;
  Ref<uint64_t>(item + kItemCarrier) = 0;
  Ref<uint64_t>(item + kItemKeyNode) = 0;
  Ref<uint32_t>(item + 0x148) = 0;
  Ref<uint32_t>(item + 0x14c) = W0(Call(kItemClockB, {Call(kItemClockA).x0}));
  Ref<uint32_t>(item + 0x150) = 0;
  // A random start angle: rand() / 2^31 x 360.
  float angle = static_cast<float>(static_cast<int32_t>(W0(Call(kRand)))) * 4.656612873077393e-10f;
  angle = angle * 360.0f;
  angle = angle + 0.0f;
  Ref<uint16_t>(item + 0x160) = 1;
  Ref<uint32_t>(item + kItemType) = 0x2f;
  Ref<uint8_t>(item + kItemFlags) = 0xc;
  Ref<uint64_t>(item + kItemTimer) = 0;
  Ref<float>(item + kItemAngle) = angle;
  if (type == 0) {
    Ref<uint64_t>(item) = At(kItemVtableType0);
    Ref<uint64_t>(item + 0x170) = 0;
    Ref<uint64_t>(item + 0x178) = 0;
    Ref<uint64_t>(item + 0x180) = item + 0x189;
    Ref<uint16_t>(item + 0x188) = 0;
  } else if (type == 1) {
    Ref<uint64_t>(item) = At(kItemVtableType1);
    Ref<uint64_t>(item + 0x170) = 0;
  }
  return item;
}

// ---- 0x12a0610: create -----------------------------------------------------------------------------------------------

// What the routine decides about the item, for the check.
struct Decided {
  bool made = false;
  uint64_t owner = 0, carrier = 0;
  uint32_t type = 0;
  uint8_t flags = 0, byte161 = 0;
  uint32_t timer = 0;  // the float's bits
  int dimmed = -1;     // 0 or 1 when the routine itself sets it; -1 when the game's dimmed test does
};

// May an item of this type exist now? The tutorial and the level's table of item types say.
bool Allowed(uint64_t desc) {
  const uint32_t type = Ref<uint32_t>(desc + kDescType);
  const uint64_t owner = Ref<uint64_t>(desc + kDescOwner);
  const uint64_t tutorial = Singleton(kTutorialGlobal, 0x70, kTutorialCtor);
  const uint64_t shown = Call(kTownShown).x0;
  const uint64_t own = Call(kTownOwn, {shown}).x0;
  if (shown == own || W0(Call(kTutorialStep, {tutorial})) == 6 || W0(Call(kTutorialStep, {tutorial})) == 7) {
    const uint64_t data = Singleton(kDataGlobal, 0x150, kDataCtor);
    const uint64_t row = Ref<uint64_t>(Ref<uint64_t>(data + 0xa0) + 0x640) + static_cast<uint64_t>(type) * 0x10;
    if (!Ref<uint8_t>(row + 9)) return false;
  } else {
    uint32_t allows = W0(Call(kPlayerAllowsA, {Call(kPlayer).x0, 0}));
    const uint64_t building = owner && KindOf(owner) == 0 ? owner : 0;
    if (W0(Call(kTypeOnBuilding, {building, type})) & 1) allows = W0(Call(kPlayerAllowsB, {Call(kPlayer).x0, 1}));
    const uint64_t data = Singleton(kDataGlobal, 0x150, kDataCtor);
    const uint64_t row = Ref<uint64_t>(Ref<uint64_t>(data + 0xa0) + 0x640) + static_cast<uint64_t>(type) * 0x10;
    if (!Ref<uint8_t>(row + 8)) return false;
    if (!Ref<uint8_t>(row + 0xc) && !(allows & 1)) return false;
  }
  switch (type) {
    case 1:
      return false;
    case 10:
    case 0x12:
    case 0x13: {
      // On a building these need the building to have a certain part and to be in state 5 or later.
      if (!owner || KindOf(owner) != 0) return true;
      const uint64_t parts = Ref<uint64_t>(owner + 0x1f0);
      if (!(Ref<uint8_t>(At(kComponentGuard)) & 1) && W0(Call(kGuardAcquire, {At(kComponentGuard)})))
        Call(kGuardRelease, {At(kComponentGuard)});
      if (!Method(parts, 0x18, {parts, At(kComponentKey)}).x0) return false;
      return Ref<int32_t>(owner + 0x27c) >= 5;
    }
    case 0xd:
      if (owner) KindOf(owner);
      return true;
    default:
      return true;
  }
}

// In a friend's town, on a building whose friend actions are on, items wait half a second.
bool ShortTimer(uint64_t owner) {
  if (!owner || KindOf(owner) != 0) return false;
  if (!Call(kFriendActive, {Call(kFriendTown).x0}).x0) return false;
  const uint64_t state = Call(kFriendTown).x0;
  const uint64_t current = Call(kFriendCurrent, {state}).x0;
  if (!current) return false;
  if (!(Ref<uint8_t>(At(kFriendIdGuard)) & 1) && W0(Call(kGuardAcquire, {At(kFriendIdGuard)}))) {
    uint32_t& counter = Ref<uint32_t>(Ref<uint64_t>(At(kIdCounterSlot)));
    Ref<uint32_t>(At(kFriendId)) = counter++;
    Call(kGuardRelease, {At(kFriendIdGuard)});
  }
  const int32_t id = Ref<int32_t>(At(kFriendId));
  const uint64_t anchor = state + 0x48;
  uint64_t found = anchor;
  for (uint64_t n = Ref<uint64_t>(anchor + kNodeRoot); n;) {
    if (Ref<int32_t>(n + kNodeKey) >= id) {
      found = n;
      n = Ref<uint64_t>(n + kNodeLeft);
    } else {
      n = Ref<uint64_t>(n + kNodeRight);
    }
  }
  const uint64_t part = found == anchor || id < Ref<int32_t>(found + kNodeKey) ? 0 : Ref<uint64_t>(found + kNodeValue);
  if (current != part) return false;
  const uint64_t on = Ref<uint64_t>(Ref<uint64_t>(owner + 0x1f0) + 0x208);
  return on && Ref<uint8_t>(on);
}

// The short-wait XP items are counted; past the limit the oldest goes.
void PushShortTimer(uint64_t manager, uint64_t item, uint64_t owner) {
  uint32_t count = Ref<uint32_t>(manager + kMgrShortCount) + 1;
  uint64_t end = Ref<uint64_t>(manager + kMgrShortEnd);
  Ref<uint32_t>(manager + kMgrShortCount) = count;
  if (end < Ref<uint64_t>(manager + kMgrShortCap)) {
    Ref<uint64_t>(manager + kMgrShortEnd) = end + 8;
    Ref<uint64_t>(end) = item;
  } else {
    int64_t bytes = static_cast<int64_t>(end - Ref<uint64_t>(manager + kMgrShortBegin));
    const uint64_t room = bytes ? static_cast<uint64_t>(bytes >> 2) : 1;  // twice as many, or one
    const uint64_t fresh = room ? Call(kGameAlloc, {room * 8, 0, 0, 0, 0, 0}).x0 : 0;
    const uint64_t begin = Ref<uint64_t>(manager + kMgrShortBegin);
    bytes = static_cast<int64_t>(Ref<uint64_t>(manager + kMgrShortEnd) - begin);
    std::memmove(P(fresh), P(begin), static_cast<size_t>(bytes));
    Ref<uint64_t>(fresh + bytes) = item;
    if (const uint64_t old = Ref<uint64_t>(manager + kMgrShortBegin)) Call(kOperatorDeleteArray, {old});
    count = Ref<uint32_t>(manager + kMgrShortCount);
    Ref<uint64_t>(manager + kMgrShortBegin) = fresh;
    Ref<uint64_t>(manager + kMgrShortEnd) = fresh + bytes + 8;
    Ref<uint64_t>(manager + kMgrShortCap) = fresh + room * 8;
  }
  if (static_cast<int32_t>(count) <= Ref<int32_t>(manager + kMgrShortLimit)) return;
  const uint64_t oldest = Ref<uint64_t>(Ref<uint64_t>(manager + kMgrShortBegin));
  if (Ref<uint64_t>(oldest + kItemOwner)) {
    const uint32_t kind = KindOf(owner);
    if (owner && kind == 0) {
      uint64_t out = 0;
      Call(kRemoveItem, Regs{manager, oldest, 1, 1}.X(8, Addr(&out)));
    }
  }
  const uint64_t begin = Ref<uint64_t>(manager + kMgrShortBegin);
  end = Ref<uint64_t>(manager + kMgrShortEnd);
  if (begin + 8 < end) {
    std::memmove(P(begin), P(begin + 8), static_cast<size_t>(end - (begin + 8)));
    end = Ref<uint64_t>(manager + kMgrShortEnd);
  }
  Ref<uint64_t>(manager + kMgrShortEnd) = end - 8;
}

// The counted node for the item's key: the one already in the manager's list, or a new one at its end.
uint64_t KeyNode(uint64_t manager, uint64_t key) {
  uint64_t last = 0;
  for (uint64_t n = Ref<uint64_t>(manager + kMgrKeyNodes); n; n = Ref<uint64_t>(n + 0x30)) {
    last = n;
    if (W0(Call(kKeyEqual, {n + 0xc, key})) & 1) return n;
  }
  const uint64_t node = Call(kOperatorNew, {0x40}).x0;
  Ref<uint32_t>(node + 8) = 0;
  Ref<uint64_t>(node + 0x38) = manager + kMgrKeyNodes;
  Ref<uint64_t>(node) = At(kKeyNodeVtable);
  std::memcpy(P(node + 0xc), P(key), kKeySize);
  Ref<uint64_t>(node + 0x28) = last;
  Ref<uint64_t>(node + 0x30) = 0;
  Ref<uint64_t>(last ? last + 0x30 : manager + kMgrKeyNodes) = node;
  return node;
}

// 0x12a0610. desc is the wrapper's copy of the description, with the owner at +0x40. In a dry run nothing is made
// or changed; what would be decided is returned in d.
uint64_t Create(uint64_t manager, uint64_t desc, bool dry, Decided& d) {
  const uint32_t type = Ref<uint32_t>(desc + kDescType);
  const uint64_t owner = Ref<uint64_t>(desc + kDescOwner);
  if (!(W0(Call(kIsVisiting)) & 1) && !Allowed(desc)) return 0;
  // One per owner: refused while the owner is marked.
  if (Ref<uint8_t>(desc + kDescOnce) && OwnerMarked(manager, owner)) return 0;

  d.made = true;
  const uint64_t item = dry ? 0 : NewItem(type);
  uint64_t carrier = Ref<uint64_t>(desc + kDescCarrier);
  if (carrier && !dry) {
    uint8_t key[kKeySize];
    std::memcpy(key, P(Ref<uint64_t>(desc + kDescKey)), kKeySize);
    Method(carrier, 0x20, {carrier, Addr(key)});
    carrier = Ref<uint64_t>(desc + kDescCarrier);
  }
  d.owner = owner;
  d.carrier = carrier;
  d.type = type;
  d.flags = dry ? 0xc : Ref<uint8_t>(item + kItemFlags);
  if (!dry) {
    Ref<uint64_t>(item + kItemOwner) = owner;
    Ref<uint64_t>(item + kItemCarrier) = carrier;
    Ref<uint32_t>(item + kItemType) = type;
    const uint64_t node = KeyNode(manager, Ref<uint64_t>(desc + kDescKey));
    ++Ref<uint32_t>(node + 8);
    if (const uint64_t old = Ref<uint64_t>(item + kItemKeyNode)) Method(old, 0, {old});
    Ref<uint64_t>(item + kItemKeyNode) = node;
  }

  d.byte161 = Ref<uint8_t>(desc + kDescByte161);
  d.flags = static_cast<uint8_t>(Ref<uint8_t>(desc + kDescOnce) ? d.flags | 0x40 : d.flags & ~0x40);
  d.flags = static_cast<uint8_t>(Ref<uint8_t>(desc + kDescFirst) ? d.flags | 0x10 : d.flags & ~0x10);
  d.flags = static_cast<uint8_t>((d.flags & ~0x20) | (Ref<uint8_t>(desc + kDescFlag20) << 5));
  if (!dry) {
    Ref<uint8_t>(item + kItemByte161) = d.byte161;
    Ref<uint8_t>(item + kItemFlags) = d.flags;
  }

  // The wait before it collects itself.
  if (ShortTimer(owner)) {
    d.timer = 0x3f000000;  // 0.5
    if (!dry) {
      Ref<uint32_t>(item + kItemTimer) = d.timer;
      if (type == 0x2d || type == 7) PushShortTimer(manager, item, owner);
    }
  } else {
    d.timer = TimerFor(manager, static_cast<int32_t>(type), Ref<int32_t>(desc + kDescId));
  }
  if (Ref<float>(desc + kDescTimer) > 0.0f) d.timer = Ref<uint32_t>(desc + kDescTimer);
  if (!dry && NoWait(static_cast<uint32_t>(type))) {  // the port's own change, not the game's
    d.timer = 0;
    if (!g_no_wait++) Log("[item-src] Auto-Collect Drops is on: dropped pieces get no wait\n");
  }
  if (!dry) Ref<uint32_t>(item + kItemTimer) = d.timer;

  // Dimmed, and flag 4.
  if (Ref<uint8_t>(desc + kDescNotDimmed)) d.dimmed = 0;
  else if (!dry) Ref<uint8_t>(item + kItemDimmed) = W0(Call(kDimmed, {manager, item})) & 1;
  if (!dry && d.dimmed == 0) Ref<uint8_t>(item + kItemDimmed) = 0;
  if (owner && KindOf(owner) == 0 && type == 0x24) {
    const uint64_t building = KindOf(owner) == 0 ? owner : 0;
    const uint64_t part = Ref<uint64_t>(Ref<uint64_t>(building + 0x1f0) + 0x228);
    d.flags = static_cast<uint8_t>(part && !Ref<uint8_t>(part + 0x20) ? d.flags & ~4 : d.flags | 4);
  }
  if (type <= 0x27 && ((1ull << type) & 0x8450800800ull)) d.flags &= ~4;
  if (!dry) Ref<uint8_t>(item + kItemFlags) = d.flags;

  // The owner's mark: a marked owner's new item is dimmed and is not a first one; an unmarked owner's first item
  // marks the owner, and every item the owner already has gets its dimmed state worked out again.
  if (OwnerMarked(manager, owner)) {
    if (Ref<uint8_t>(desc + kDescFirst)) {
      d.dimmed = 1;
      d.flags &= ~0x10;
      if (!dry) {
        Ref<uint8_t>(desc + kDescFirst) = 0;
        Ref<uint8_t>(item + kItemDimmed) = 1;
        Ref<uint8_t>(item + kItemFlags) = d.flags;
      }
    }
  } else if ((d.flags & 0x10) && !dry) {
    const uint64_t anchor = manager + kMgrOwnerAnchor;
    uint64_t node = LowerBound(anchor, owner);
    if (node == anchor || owner < Ref<uint64_t>(node + kNodeKey)) {
      uint64_t out = 0;
      Call(kOwnerMapInsert, Regs{manager + kMgrOwnerMap, 0, node, item + kItemOwner}.X(8, Addr(&out)));
      node = out;
    }
    Ref<uint8_t>(node + kNodeValue) = 1;
    const uint64_t all = manager + kMgrByOwner;
    if (Ref<uint64_t>(all + kNodeRoot)) {
      uint64_t first = LowerBound(all, owner);
      if (first != all) {
        uint64_t last = first;
        while (Ref<uint64_t>(last + kNodeKey) <= owner) {
          last = Call(kTreeNext, {last}).x0;
          if (last == all) break;
        }
        while (first != last) {
          const uint64_t other = Ref<uint64_t>(first + kNodeValue);
          if (Ref<uint64_t>(other + kItemOwner) == owner)
            Ref<uint8_t>(other + kItemDimmed) = W0(Call(kDimmed, {manager, other})) & 1;
          first = Call(kTreeNext, {first}).x0;
          if (first == all) break;
        }
      }
    }
  }
  if (dry) return 0;

  // The picture, the layer, and the manager's list of every item by owner.
  if (type != 0x28)
    Call(kBuildPicture, {manager, item, type, Ref<uint64_t>(desc + kDescKey), Ref<uint64_t>(desc + kDescPictureA),
                         Ref<uint32_t>(desc + kDescId), Ref<uint64_t>(desc + kDescPictureB)});
  const uint64_t layer = Call(kLayerOf, {manager, type}).x0;
  Method(layer, 0xb0, {layer, item});
  {
    const uint64_t all = manager + kMgrByOwner;
    const uint64_t key = Ref<uint64_t>(item + kItemOwner);
    uint64_t parent = all;
    uint64_t side = 0;  // 0 left, 1 right
    if (uint64_t n = Ref<uint64_t>(all + kNodeRoot)) {
      while (n) {
        parent = n;
        n = Ref<uint64_t>(n + (key < Ref<uint64_t>(n + kNodeKey) ? kNodeLeft : kNodeRight));
      }
      side = key >= Ref<uint64_t>(parent + kNodeKey);
    }
    const uint64_t node = Call(kGameAlloc, {0x30, 0, 0, 0, 0, 0}).x0;
    Ref<uint64_t>(node + kNodeKey) = key;
    Ref<uint64_t>(node + kNodeValue) = item;
    Call(kTreeInsert, {node, parent, all, side});
    ++Ref<uint64_t>(manager + kMgrByOwnerSize);
  }
  const uint64_t redraw = Singleton(kRedrawGlobal, 0x58, kRedrawCtor);
  if (!(W0(Call(kRedrawTest, {redraw, 0, 0})) & 1)) Call(kRedrawSet, {redraw, 1});
  Call(kSetVisible, {item, Ref<uint8_t>(desc + kDescVisible)});
  return item;
}

// ---- the check --------------------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routines, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_ITEMS");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[item-src] indicator items are made %s\n",
          mode == 1 ? "from source" : "by the game's 0x12a0610, checked against a dry run from source");
  }
  return mode;
}

struct Stats {
  long asked = 0, made = 0, refused = 0, different = 0;
} g_stats;

ItemWatcher g_watcher = nullptr;

void Different(const char* what, uint64_t dry, uint64_t game) {
  ++g_stats.different;
  if (g_stats.different <= 40)
    Log("[item-src] DIFFERENT at frame %ld: %s: source %#llx, the game's %#llx\n", FrameNumber(), what,
        static_cast<unsigned long long>(dry), static_cast<unsigned long long>(game));
}

void Report() {
  if (g_stats.asked > 20 && g_stats.asked % 20) return;
  Log("[item-src] %s: %ld asked for (%ld made, %ld refused), %ld different\n", Mode() == 2 ? "check" : "source",
      g_stats.asked, g_stats.made, g_stats.refused, g_stats.different);
}

// The shared part, by mode. desc is the wrapper's own copy.
uint64_t CreateChecked(uint64_t manager, uint64_t desc) {
  ++g_stats.asked;
  Decided d;
  uint64_t item;
  if (Mode() != 2) {
    item = Create(manager, desc, false, d);
  } else {
    uint8_t key[kKeySize];
    std::memcpy(key, P(Ref<uint64_t>(desc + kDescKey)), kKeySize);
    Create(manager, desc, true, d);
    item = Call(0x12a0610, {manager, desc}).x0;
    if (d.made != (item != 0)) {
      Different("an item was made (1) or refused (0)", d.made, item != 0);
    } else if (item) {
      if (Ref<uint64_t>(item + kItemOwner) != d.owner) Different("owner", d.owner, Ref<uint64_t>(item + kItemOwner));
      if (Ref<uint64_t>(item + kItemCarrier) != d.carrier) Different("carrier", d.carrier, Ref<uint64_t>(item + kItemCarrier));
      if (Ref<uint32_t>(item + kItemType) != d.type) Different("type", d.type, Ref<uint32_t>(item + kItemType));
      if (Ref<uint8_t>(item + kItemFlags) != d.flags) Different("flags", d.flags, Ref<uint8_t>(item + kItemFlags));
      if (Ref<uint8_t>(item + kItemByte161) != d.byte161) Different("byte +0x161", d.byte161, Ref<uint8_t>(item + kItemByte161));
      if (Ref<uint32_t>(item + kItemTimer) != d.timer) Different("wait (float bits)", d.timer, Ref<uint32_t>(item + kItemTimer));
      if (d.dimmed >= 0 && Ref<uint8_t>(item + kItemDimmed) != d.dimmed)
        Different("dimmed", static_cast<uint64_t>(d.dimmed), Ref<uint8_t>(item + kItemDimmed));
      const uint64_t node = Ref<uint64_t>(item + kItemKeyNode);
      // The game's own comparison, not the bytes: two keys can be equal for the game without being identical.
      if (!node || !(W0(Call(kKeyEqual, {node + 0xc, Addr(key)})) & 1)) Different("the key node's key", 0, node);
    }
  }
  ++(item ? g_stats.made : g_stats.refused);
  if (g_stats.asked <= 300)
    Log("[item-src] frame %ld: type %#x on %s: %s, flags %#x, wait %.3f s\n", FrameNumber(), d.type,
        d.owner ? "an owner" : "a point", item ? "made" : "refused", item ? Ref<uint8_t>(item + kItemFlags) : 0,
        item ? Ref<float>(item + kItemTimer) : 0.0f);
  Report();
  return item;
}

// Types that send no "item made" event.
bool Quiet(uint32_t type) { return type <= 0x2c && ((1ull << type) & 0x1295f22c0c02ull); }

void SendMade(uint64_t item) {
  uint64_t data = item;
  Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventItemMade), Addr(&data)});
}

// 0x12a03fc.
uint64_t CreateOnOwner(uint64_t manager, uint64_t owner, uint64_t description) {
  uint64_t desc[9];
  std::memcpy(desc, P(description), kDescSize);
  desc[8] = owner;
  const uint64_t item = CreateChecked(manager, Addr(desc));
  if (!item) return 0;
  if (owner && KindOf(owner) == 1 && Ref<uint32_t>(item + kItemType) == 1) {
    // A character's own icon: an event, and unless the character says otherwise the icon starts dimmed and listens
    // for event 0x27.
    Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventCharacterItem), 0});
    const uint64_t info = Ref<uint64_t>(owner + 0x1d0);
    if (info && !Ref<uint8_t>(info + 0xb6)) {
      Ref<uint8_t>(item + kItemDimmed) = 1;
      if (Ref<uint32_t>(item + kItemType) == 1 && !Ref<uint64_t>(item + kItemListener)) {
        const uint64_t listener = Call(kOperatorNew, {0x10}).x0;
        Ref<uint64_t>(listener) = At(kItemListenerVtable);
        Ref<uint64_t>(listener + 8) = item;
        Call(kListen, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventListened), listener});
        const uint64_t old = Ref<uint64_t>(item + kItemListener);
        if (old != listener) {
          if (old) Method(old, 8, {old});
          Ref<uint64_t>(item + kItemListener) = listener;
        }
      }
    }
  } else if (Ref<uint32_t>(item + kItemType) == 0x2c) {
    Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventCharacterItem), 0});
  }
  CallHooked(kStep, Regs{manager, item, 0}.S(0, 0.0f));
  if (!Quiet(Ref<uint32_t>(item + kItemType))) SendMade(item);
  return item;
}

// 0x12a1f04.
uint64_t CreateAtPoint(uint64_t manager, uint64_t point, uint64_t description) {
  uint64_t desc[9];
  std::memcpy(desc, P(description), kDescSize);
  desc[8] = 0;
  const uint64_t item = CreateChecked(manager, Addr(desc));
  if (!item) return 0;
  std::memcpy(P(item + kItemPoint), P(point), 12);
  CallHooked(kStep, Regs{manager, item, 0}.S(0, 0.0f));
  if (!Quiet(Ref<uint32_t>(item + kItemType))) SendMade(item);
  return item;
}

void CreateOnOwnerHook(Hooked& h) {
  if (g_watcher) g_watcher(0, h.X(1), h.X(2));
  if (Mode() == 0) return h.Original();
  h.SetX(0, CreateOnOwner(h.X(0), h.X(1), h.X(2)));
}

void CreateAtPointHook(Hooked& h) {
  if (g_watcher) g_watcher(1, h.X(1), h.X(2));
  if (Mode() == 0) return h.Original();
  h.SetX(0, CreateAtPoint(h.X(0), h.X(1), h.X(2)));
}

}  // namespace

void WatchItemCreation(ItemWatcher watcher) { g_watcher = watcher; }

uint64_t ItemCreateOnOwner(uint64_t manager, uint64_t owner, uint64_t description) {
  if (Mode() == 0) return Call(0x12a03fc, {manager, owner, description}).x0;
  return CreateOnOwner(manager, owner, description);
}

uint64_t ItemCreateAtPoint(uint64_t manager, uint64_t point, uint64_t description) {
  if (Mode() == 0) return Call(0x12a1f04, {manager, point, description}).x0;
  return CreateAtPoint(manager, point, description);
}

void InstallItems() {
  if (Mode() == 0 && !g_watcher) return;
  Hook(0x12a03fc, CreateOnOwnerHook);
  Hook(0x12a1f04, CreateAtPointHook);
}

}  // namespace mods::detail
