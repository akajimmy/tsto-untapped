// indicators_src.cpp -- the game's per-item indicator step 0x12a10f4, rewritten as readable C++ (local, 2026-12-05;
// review docs\REVIEW-2026-12-04.md, reimplementation 1). It must do exactly what the game's function did; the port's
// own change (icons keep their proportion when zoomed out) stays in indicators.cpp, which runs after this.
//
// Written from the function's 858 instructions and Ghidra's decompile (_deps\decomp\indicators and indicators1).
// Float arithmetic is kept in the game's order, one operation at a time, so the results are the same bits.
//
// ARC_SRC_INDICATORS: unset or 1, this runs in place of the game's function (the default since 2026-12-05). 0, the
// game's own function runs. check, both run on every
// call and every byte of the item they leave is compared (see CheckedStep); differences go to the log.
//
// What one step does, in order:
//   1. the bob: an angle that advances 200 degrees a second, and a vertical offset of sin(angle) x 8 screen units;
//   2. the owner (the building or character the icon belongs to) gives the world point the icon hangs over;
//      a building's build timer gets its bar fraction and its time text here;
//   3. placement state: a new item is put over its owner (and a dropped reward gets a random landing point), an item
//      on its way flies there along a curve for half a second, and when it lands the game is told (event 0x37);
//   4. always: the world point is projected to the screen and written as the item's position.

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

constexpr uint64_t kOperatorNew = 0x19bdd80;        // operator new(size)                  (import stub)
constexpr uint64_t kOperatorDeleteArr = 0x19bdd50;  // operator delete[](p)                (import stub)
constexpr uint64_t kRand = 0x19be020;               // rand()                              (import stub)
constexpr uint64_t kGuardAcquire = 0x19bde60;       // __cxa_guard_acquire(guard)          (import stub)
constexpr uint64_t kGuardRelease = 0x19bde70;       // __cxa_guard_release(guard)          (import stub)
constexpr uint64_t kSinDegrees = 0x13ddbcc;         // table sine of an angle in degrees   (s0) -> s0
constexpr uint64_t kSinRadians = 0x13ddec0;         // table sine of an angle in radians   (s0) -> s0
constexpr uint64_t kCosRadians = 0x13de048;         // table cosine of an angle in radians (s0) -> s0
constexpr uint64_t kWorldToScreen = 0x105d7fc;      // (x8 = out, camera, &world point)
constexpr uint64_t kScreenToWorld = 0x105d7e0;      // (x8 = out, camera, &screen point)
constexpr uint64_t kSetShown = 0x13fb900;           // (item, shown): byte +0xd1, and the item's method +0x78 on change
constexpr uint64_t kCharacterIconOffset = 0x1053e6c;   // (x8 = out 2 floats, character): from its current animation
constexpr uint64_t kCharacterIconOffset2 = 0x1054040;  // (x8 = out 2 floats, character): the same, other source
constexpr uint64_t kCharacterHasIconPoint = 0x1053f44; // (character) -> bit 0: its model has an attachment point
constexpr uint64_t kCharacterIconPoint = 0x1053fb4;    // (x8 = out 3 floats, character): that point
constexpr uint64_t kCharacterVehicle = 0xe28884;       // (character) -> the object it rides, or 0
constexpr uint64_t kBuildTotalTime = 0x11dac7c;        // (building) -> s0: [[building + 0x1f0] + 0x268] as a float
constexpr uint64_t kTextTable = 0x71cb3c;              // () -> the text table singleton, or 0
constexpr uint64_t kFormatTime = 0xe1e640;             // (s0 = seconds, &string, 0, 0): "1h 20m" style text
constexpr uint64_t kStringAssign = 0x6eed04;           // (&string, first, last)
constexpr uint64_t kGroupProgressItems = 0x12a99c4;    // (manager, owner): lays out the owner's type 0 items in a row
constexpr uint64_t kGroupOwnerItems = 0x12a9600;       // (manager, owner): lays out all the owner's items in a row
constexpr uint64_t kGroupAllItems = 0x12a9454;         // (manager): kGroupOwnerItems for every building owner
constexpr uint64_t kEventManagerGlobal = 0x1adfba0;    // EventManager* (made on first use, 0x2160 bytes)
constexpr uint64_t kEventManagerCtor = 0x1007bfc;
constexpr uint64_t kEventListen = 0x1008438;           // (event manager, event id, listener)
constexpr uint64_t kEventSend = 0x1007e20;             // (event manager, event id, &data)
constexpr uint64_t kItemListenerVtable = 0x1a428d0;    // listener {vtable, item}, 0x10 bytes
constexpr uint64_t kWaitGateGlobal = 0x1adf7e8;        // singleton (0xf0 bytes); int +0xe0 non-zero holds waiting items
constexpr uint64_t kWaitGateCtor = 0xf774ac;
constexpr uint64_t kCameraGlobal = 0x1afb0b0;          // the town camera's owner; camera object at +0xb8, zoom +0x84
constexpr uint64_t kScreenFactorSlot = 0x1abec70;      // -> float: screen units per design unit
constexpr uint64_t kScreenFactorSlot2 = 0x1abcac8;     // -> float: used once for the landing margin
constexpr uint64_t kLandingMargin = 0x1afb098;         // int: that float x 8, computed on first use
constexpr uint64_t kLandingMarginGuard = 0x1afb0c0;
constexpr uint64_t kBuildComponentKey = 0x1ad0038;     // key for the building's build-progress part (method +0x18)
constexpr uint64_t kBuildComponentGuard = 0x1ae3628;

constexpr int kEventCharacterChange = 0x27;  // listened to by a type 1 item over a character
constexpr int kEventIndicatorLanded = 0x37;  // sent when an item reaches its place

// ---- the item (an IndicatorItem; CODE-MAP "Indicator step") ---------------------------------------------------------

constexpr uint64_t kScreenX = 0x14;       // float: the item's matrix translation x
constexpr uint64_t kScreenY = 0x24;       // float: translation y
constexpr uint64_t kOwnerHidden = 0xcd;   // byte: the owner says it is not visible
constexpr uint64_t kDimmed = 0xce;        // byte: set for a character that is fading or busy
constexpr uint64_t kAnchor = 0x108;       // 3 floats: world point the item is at
constexpr uint64_t kTarget = 0x114;       // 3 floats: world point it is going to
constexpr uint64_t kPosition = 0x120;     // 3 floats: its own world point, used when it has no owner
constexpr uint64_t kOwner = 0x138;        // the building or character, or 0
constexpr uint64_t kEventValue = 0x148;   // int: sent with the landed event
constexpr uint64_t kFlyTimer = 0x150;     // float: seconds left of the flight (starts at 0.5)
constexpr uint64_t kBobAngle = 0x154;     // float: degrees, 0 .. 360
constexpr uint64_t kType = 0x164;         // int: the indicator type
constexpr uint64_t kFlags = 0x168;        // byte: the bits below
constexpr uint64_t kAttached = 0x170;     // type 1 over a character: its event listener; type 0: the text object
constexpr uint64_t kProgressBar = 0x178;  // type 0: the progress bar (fraction +0x1b4, dirty byte +0x1cd), or 0
constexpr uint64_t kTimeText = 0x180;     // type 0: the time text last shown (a game string, 0x18 bytes)

constexpr uint8_t kArrived = 0x01;  // the item is at its anchor
constexpr uint8_t kPlaced = 0x02;   // first-time placement has been done
constexpr uint8_t kBobs = 0x08;     // the item bobs
constexpr uint8_t kWaiting = 0x20;  // held back until the wait gate opens

// Sets of indicator types, as bit masks the game tests with (1 << type).
constexpr uint64_t kTypesAtOwnersPoint = 0x100010000002;  // 1, 28, 44: placed at the character's own point, no size
constexpr uint64_t kTypesDropped = 0x60400c4000e0;        // dropped rewards: they land at a random point
constexpr uint64_t kTypesSilent = 0x1295f22c0c02;         // no landed event for these

bool TypeIn(uint32_t type, uint64_t mask, uint32_t count) { return type < count && ((1ull << type) & mask) != 0; }

// The owner's methods used here (vtable offsets).
constexpr uint64_t kOwnerPart = 0x18;      // (owner, key) -> a part of it, or 0
constexpr uint64_t kOwnerBox = 0x88;       // (s0 = 0, owner, &box): its world box
constexpr uint64_t kOwnerHiddenFn = 0xa0;  // (owner) -> bit 0: it is shown
constexpr uint64_t kOwnerKind = 0xb0;      // (owner) -> 0 a building, 1 a character
constexpr uint64_t kOwnerPoint = 0xd8;     // (owner, &point): a character's own point

struct Vec2 {
  float x = 0, y = 0;
};
struct Vec3 {
  float x = 0, y = 0, z = 0;
};
struct Box {
  float min_x = 0, min_y = 0, min_z = 0, max_x = 0, max_y = 0, max_z = 0;
};

Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }

// float -> int as the processor's fcvtzs does it: toward zero, out-of-range values clamp, not-a-number gives 0.
int32_t ToInt(float v) {
  if (!(v == v)) return 0;
  if (v >= 2147483648.f) return INT32_MAX;
  if (v <= -2147483648.f) return INT32_MIN;
  return static_cast<int32_t>(v);
}

float ScreenFactor() { return Ref<float>(Ref<uint64_t>(At(kScreenFactorSlot))); }
uint64_t Camera() { return Ref<uint64_t>(At(kCameraGlobal)); }

// A function-local static's guard: true when this call is the one that must initialise it.
bool GuardEnter(uint64_t guard) {
  if (Ref<uint8_t>(At(guard)) & 1) return false;
  return static_cast<uint32_t>(Call(kGuardAcquire, Regs{At(guard)}).x0) != 0;
}
void GuardLeave(uint64_t guard) { Call(kGuardRelease, Regs{At(guard)}); }

uint64_t EventManager() {
  uint64_t manager = Ref<uint64_t>(At(kEventManagerGlobal));
  if (!manager) {
    manager = Call(kOperatorNew, Regs{0x2160}).x0;
    Call(kEventManagerCtor, Regs{manager});
    Ref<uint64_t>(At(kEventManagerGlobal)) = manager;
  }
  return manager;
}

// The game's string: {begin, end or (a length byte and the text itself, from +9), end of capacity}.
struct GameString {
  uint8_t raw[0x18] = {};
};
uint64_t StringBegin(uint64_t s) { return Ref<uint64_t>(s); }
uint64_t StringEnd(uint64_t s) {
  return StringBegin(s) == s + 9 ? s + 9 + static_cast<int64_t>(Ref<int8_t>(s + 8)) : Ref<uint64_t>(s + 8);
}

// The box of the item's owner; without an owner, 50 units around the item's own point (and up from it).
Box OwnerBox(uint64_t item, uint64_t owner) {
  Box box;
  if (owner) {
    Method(owner, kOwnerBox, Regs{owner, Addr(&box)}.S(0, 0.f));
    return box;
  }
  const Vec3 p = Ref<Vec3>(item + kPosition);
  box.min_x = p.x + -50.f;
  box.min_y = p.y + 0.f;
  box.min_z = p.z + -50.f;
  box.max_x = p.x + 50.f;
  box.max_y = p.y + 50.f;
  box.max_z = p.z + 50.f;
  return box;
}

// What a checked run must not do twice; the rewrite records it instead (see CheckedStep).
struct DryRun {
  bool listener = false;      // would have made the character listener
  bool landed = false;        // would have sent the landed event
  bool text_changed = false;  // would have set the time text
  std::string text;
  bool random_target = false; // the target came from rand()
  Vec2 landing_a, landing_b;  // the two points the random target is spread around
  Vec2 landing_spread;
};

// ---- step 2a: an item over a character ------------------------------------------------------------------------------

// Sets the anchor from the character and returns nothing to lay out. offset gets the character's icon offset added;
// *own_point is set when the character's model has an attachment point, which then replaces the anchor in step 4.
void CharacterOwner(uint64_t item, uint64_t owner, float screen, Vec2* offset, bool* has_own_point, Vec3* own_point,
                    DryRun* dry) {
  const uint32_t type = Ref<uint32_t>(item + kType);
  const bool at_owners_point = TypeIn(type, kTypesAtOwnersPoint, 0x2d);

  bool icon_offset = at_owners_point;
  Vec2 from_character;
  if (at_owners_point) {
    Call(kCharacterIconOffset, Regs{owner}.X(8, Addr(&from_character)));
  } else if (Call(kCharacterHasIconPoint, Regs{owner}).x0 & 1) {
    Call(kCharacterIconPoint, Regs{owner}.X(8, Addr(own_point)));
    *has_own_point = true;
  } else {
    Call(kCharacterIconOffset2, Regs{owner}.X(8, Addr(&from_character)));
    icon_offset = true;
  }
  if (icon_offset) {
    float x = from_character.x * screen;
    float y = from_character.y * screen;
    if (const uint64_t camera = Ref<uint64_t>(Camera() + 0xb8)) {
      const float zoom = Ref<float>(camera + 0x84);
      x = x * zoom;
      y = y * zoom;
    }
    offset->x = x + offset->x;
    offset->y = y + offset->y;
  }
  Ref<uint8_t>(item + kFlags) |= kArrived;

  Vec3 anchor;
  if (at_owners_point) {
    Method(owner, kOwnerPoint, Regs{owner, Addr(&anchor)});
  } else {
    // Over the middle of the character (and of what it rides), one and a half times its height up.
    Box box;
    Method(owner, kOwnerBox, Regs{owner, Addr(&box)}.S(0, 0.f));
    if (const uint64_t vehicle = Call(kCharacterVehicle, Regs{owner}).x0)
      Method(vehicle, kOwnerBox, Regs{vehicle, Addr(&box)}.S(0, 0.f));
    anchor.x = (box.min_x + box.max_x) * 0.5f;
    anchor.y = box.max_y * 1.5f;
    anchor.z = (box.min_z + box.max_z) * 0.5f;
  }
  Ref<Vec3>(item + kAnchor) = anchor;
  Ref<Vec3>(item + kTarget) = anchor;

  if (Ref<float>(owner + 0x260) < 1.f && Ref<int32_t>(owner + 0x274) == 0) Ref<uint8_t>(item + kDimmed) = 1;

  // A type 1 item over a character whose current job is not marked +0xb6: dimmed, and it listens for event 0x27.
  if (type != 1) return;
  const uint64_t job = Ref<uint64_t>(owner + 0x1d0);
  if (!job || Ref<uint8_t>(job + 0xb6) != 0) return;
  Ref<uint8_t>(item + kDimmed) = 1;
  if (Ref<uint64_t>(item + kAttached) != 0) return;
  if (dry) {
    dry->listener = true;
    return;
  }
  const uint64_t listener = Call(kOperatorNew, Regs{0x10}).x0;
  Ref<uint64_t>(listener) = At(kItemListenerVtable);
  Ref<uint64_t>(listener + 8) = item;
  Call(kEventListen, Regs{EventManager(), kEventCharacterChange, listener});
  const uint64_t old = Ref<uint64_t>(item + kAttached);
  if (old != listener) {
    if (old) Method(old, 8, Regs{old});  // deleting destructor
    Ref<uint64_t>(item + kAttached) = listener;
  }
}

// ---- step 2b: a building's build timer ------------------------------------------------------------------------------

// The bar's fraction and the time-left text of a type 0 item with a progress bar.
void BuildProgress(uint64_t manager, uint64_t item, uint64_t owner, DryRun* dry) {
  Call(kGroupProgressItems, Regs{manager, owner});
  if (GuardEnter(kBuildComponentGuard)) GuardLeave(kBuildComponentGuard);  // the key is a constant; nothing to make
  const uint64_t part = Method(owner, kOwnerPart, Regs{owner, At(kBuildComponentKey)}).x0;
  const float done = part ? Ref<float>(part + 0x1c) : 0.f;
  const float total = Call(kBuildTotalTime, Regs{owner}).s0;

  const uint64_t bar = Ref<uint64_t>(item + kProgressBar);
  const float fraction = done / total;
  Ref<float>(bar + 0x1b4) = total != 0.f ? fraction : 1.f;
  Ref<uint8_t>(bar + 0x1cd) = 1;

  // The text: empty unless the building's +0xe8 part answers nothing for 0 and the text table exists.
  GameString text;
  const uint64_t t = Addr(&text);
  Ref<uint64_t>(t) = t + 9;
  const uint64_t sub = owner + 0xe8;
  const uint64_t answer = Method(sub, 0x10, Regs{sub, 0}).x0;
  if ((!answer || Ref<uint64_t>(answer) == 0) && Call(kTextTable).x0 != 0)
    Call(kFormatTime, Regs{t, 0, 0}.S(0, total - done));

  const uint64_t shown = item + kTimeText;
  const uint64_t length = StringEnd(t) - StringBegin(t);
  const bool same = length == StringEnd(shown) - StringBegin(shown) &&
                    std::memcmp(reinterpret_cast<const void*>(StringBegin(t)),
                                reinterpret_cast<const void*>(StringBegin(shown)), length) == 0;
  if (!same) {
    if (dry) {
      dry->text_changed = true;
      dry->text.assign(reinterpret_cast<const char*>(StringBegin(t)), length);
    } else {
      const uint64_t label = Ref<uint64_t>(item + kAttached);
      Method(label, 0xb0, Regs{label, StringBegin(t), static_cast<uint32_t>(length)});
      const uint64_t first = StringBegin(t);
      Call(kStringAssign, Regs{shown, first, first + std::strlen(reinterpret_cast<const char*>(first))});
    }
  }
  const uint64_t begin = StringBegin(t);
  if (begin != t + 9 && begin != 0 && static_cast<int64_t>(Ref<uint64_t>(t + 0x10) - begin) >= 2)
    Call(kOperatorDeleteArr, Regs{begin});
}

// ---- step 3a: first-time placement ----------------------------------------------------------------------------------

// The margin a dropped reward keeps from the far sides of its owner's box: the screen factor x 8, computed once.
float LandingMargin() {
  if (GuardEnter(kLandingMarginGuard)) {
    Ref<int32_t>(At(kLandingMargin)) = ToInt(Ref<float>(Ref<uint64_t>(At(kScreenFactorSlot2))) * 8.f);
    GuardLeave(kLandingMarginGuard);
  }
  return static_cast<float>(Ref<int32_t>(At(kLandingMargin)));
}

float RandomUnit() { return static_cast<float>(static_cast<int32_t>(Call(kRand).x0)) * 4.656612873077393e-10f; }

// Puts a new item over its owner and gives it a target. A dropped reward stays where it is for now (*fly_point)
// and flies to the target in the steps that follow.
void PlaceNew(uint64_t manager, uint64_t item, uint64_t owner, uint64_t group_owner, Vec3* fly_point, DryRun* dry) {
  Box box = OwnerBox(item, owner);
  const uint64_t building = owner && static_cast<int32_t>(Method(owner, kOwnerKind, Regs{owner}).x0) == 0 ? owner : 0;

  // Over the middle of the box; over a building, at the height its data gives ([building + 0x1f0] + 0x234, 0 .. 1).
  Vec3 anchor;
  anchor.x = (box.max_x + box.min_x) * 0.5f;
  anchor.z = (box.max_z + box.min_z) * 0.5f;
  if (building) {
    const float height = Ref<float>(Ref<uint64_t>(building + 0x1f0) + 0x234);
    anchor.y = box.min_y + (box.max_y - box.min_y) * height;
  } else {
    anchor.y = (box.max_y + box.min_y) * 0.5f;
  }
  Ref<Vec3>(item + kAnchor) = anchor;

  // The owner's items are laid out side by side (this may move the anchor just written).
  if (owner) Call(kGroupOwnerItems, Regs{manager, group_owner});
  else Call(kGroupAllItems, Regs{manager});

  Vec3 centre;
  centre.x = (box.min_x + box.max_x) * 0.5f;
  centre.y = (box.min_y + box.max_y) * 0.5f;
  centre.z = (box.min_z + box.max_z) * 0.5f;

  const uint32_t type = Ref<uint32_t>(item + kType);
  if (!TypeIn(type, kTypesDropped, 0x2f)) {
    Ref<Vec3>(item + kTarget) = centre;
    Ref<uint8_t>(item + kFlags) |= kArrived | kPlaced;
    return;
  }

  // A dropped reward: it lands near one of two opposite corners of the box's floor, picked at random, within
  // 0.3 of the way to the middle. A box larger than the margin is cut down first.
  const float depth = box.max_z - box.min_z;
  const float margin = LandingMargin();
  const float width = box.max_x - box.min_x;
  bool cut = false;
  if (depth > margin) {
    box.min_z = (depth - margin) + box.min_z;
    cut = true;
  }
  if (width > margin) {
    box.max_x = box.max_x - ((width - margin) + Ref<float>(manager + 0x10c));
    cut = true;
  }
  if (cut) {
    centre.x = (box.min_x + box.max_x) * 0.5f;
    centre.z = (box.min_z + box.max_z) * 0.5f;
  }
  const float spread_x = (centre.x - box.min_x) * 0.3f;
  const float spread_z = (centre.z - box.min_z) * 0.3f;
  const bool far_corner = RandomUnit() + 0.f > 0.5f;
  const float corner_x = far_corner ? box.max_x : box.min_x;
  const float corner_z = far_corner ? box.max_z : box.min_z;
  const float target_x = corner_x + ((spread_x + spread_x) * RandomUnit() - spread_x);
  const float target_z = corner_z + ((spread_z + spread_z) * RandomUnit() - spread_z);
  if (dry) {
    dry->random_target = true;
    dry->landing_a = {box.min_x, box.min_z};
    dry->landing_b = {box.max_x, box.max_z};
    dry->landing_spread = {spread_x, spread_z};
  }
  Ref<float>(item + kTarget) = target_x;
  *fly_point = Ref<Vec3>(item + kAnchor);
  Ref<float>(item + kTarget + 4) = 0.f;
  Ref<float>(item + kTarget + 8) = target_z;
  Ref<float>(item + kFlyTimer) = 0.5f;
  Ref<uint8_t>(item + kFlags) = static_cast<uint8_t>((Ref<uint8_t>(item + kFlags) & ~kArrived) | kPlaced);
}

// ---- step 3b: the flight --------------------------------------------------------------------------------------------

// One step of the half-second flight from the anchor to the target: a curve through a control point above the
// middle, lifted on screen by the distance between the two.
Vec3 Fly(uint64_t item, float dt) {
  const float timer = Ref<float>(item + kFlyTimer) - dt;
  Ref<float>(item + kFlyTimer) = timer;
  float t = 0.5f - timer;
  t = t + t;
  if (!(t < 1.f)) t = 1.f;
  // Ease in and out: tan of -45 .. +45 degrees, brought to 0 .. 1.
  const float angle = static_cast<float>(static_cast<double>(t) * 1.5707963267948966 + -0.7853981633974483);
  const float sine = Call(kSinRadians, Regs().S(0, angle)).s0;
  const float cosine = Call(kCosRadians, Regs().S(0, angle)).s0;
  const float f = (sine / cosine) * 0.5f + 0.5f;
  const float g = 1.f - f;

  const Vec3 anchor = Ref<Vec3>(item + kAnchor);
  const Vec3 target = Ref<Vec3>(item + kTarget);
  float middle[4] = {(anchor.x + target.x) * 0.5f, (anchor.y + target.y) * 0.5f, (anchor.z + target.z) * 0.5f, 0};
  float screen[4] = {};
  Call(kWorldToScreen, Regs{Camera(), Addr(middle)}.X(8, Addr(screen)));

  // The distance, by the fast inverse square root the game uses (one Newton step).
  const float dx = target.x - anchor.x, dy = target.y - anchor.y, dz = target.z - anchor.z;
  const float squared = (dx * dx + dy * dy) + dz * dz;
  int32_t bits;
  std::memcpy(&bits, &squared, 4);
  bits = 0x5f3759df - (bits >> 1);
  float inverse;
  std::memcpy(&inverse, &bits, 4);
  float n = squared * 0.5f;
  n = n * inverse;
  n = n * inverse;
  n = 1.5f - n;
  n = n * inverse;
  screen[1] = screen[1] - squared * n;

  float control[4] = {};
  Call(kScreenToWorld, Regs{Camera(), Addr(screen)}.X(8, Addr(control)));

  const float a = g * g;
  const float b = f * (g + g);
  const float c = f * f;
  Vec3 at;
  at.x = (anchor.x * a + control[0] * b) + target.x * c;
  at.y = (anchor.y * a + control[1] * b) + target.y * c;
  at.z = (a * anchor.z + b * control[2]) + c * target.z;
  return at;
}

// ---- the step -------------------------------------------------------------------------------------------------------

void SendLanded(uint64_t item, DryRun* dry) {
  if (dry) {
    dry->landed = true;
    return;
  }
  struct {
    int32_t value;
    int32_t pad;
    uint64_t item;
  } data = {Ref<int32_t>(item + kEventValue), 0, item};
  Call(kEventSend, Regs{EventManager(), kEventIndicatorLanded, Addr(&data)});
}

// 0x12a10f4(manager, item, notify; s0 = dt). dry: see CheckedStep; nullptr in normal use.
void Step(uint64_t manager, uint64_t item, bool notify, float dt_in, DryRun* dry) {
  const float dt = dt_in < 0.083333336f ? dt_in : 0.083333336f;  // at most 1/12 s

  // 1. The bob.
  float angle = 0.f;
  if (Ref<uint8_t>(item + kFlags) & kBobs) {
    angle = Ref<float>(item + kBobAngle);
    if (dt < 1.f) {
      angle = dt * 200.f + angle;
      Ref<float>(item + kBobAngle) = angle;
    }
    if (angle >= 360.f) {
      angle = angle + -360.f;
      Ref<float>(item + kBobAngle) = angle;
    }
  } else {
    Ref<float>(item + kBobAngle) = 0.f;
  }
  const float screen = ScreenFactor();
  Vec2 offset;  // added to the screen position in step 4
  offset.y = screen * (Call(kSinDegrees, Regs().S(0, angle)).s0 * 8.f);

  // 2. The owner.
  const uint64_t owner = Ref<uint64_t>(item + kOwner);
  uint64_t group_owner = 0;    // the building whose items are laid out together; 0 ends the step at 4
  bool has_own_point = false;  // a character with an attachment point: that point is used in step 4
  Vec3 fly_point;              // where the item is while it is not at its anchor
  bool place = true;
  if (owner) {
    const int32_t kind = static_cast<int32_t>(Method(owner, kOwnerKind, Regs{owner}).x0);
    if (kind == 1) {
      CharacterOwner(item, owner, screen, &offset, &has_own_point, &fly_point, dry);
    } else if (kind == 0) {
      if (Ref<int32_t>(item + kType) == 0 && Ref<uint64_t>(item + kProgressBar) != 0)
        BuildProgress(manager, item, owner, dry);
      group_owner = owner;
    }
    const uint8_t hidden = static_cast<uint8_t>(~Method(owner, kOwnerHiddenFn, Regs{owner}).x0 & 1);
    if (dry) Ref<uint8_t>(item + 0xd1) = hidden;  // what kSetShown writes, without its notification
    else Call(kSetShown, Regs{item, hidden});
    Ref<uint8_t>(item + kOwnerHidden) = hidden;
    place = group_owner != 0;
  }

  // 3. Placement state (items without an owner, and items of buildings).
  if (place) {
    const uint8_t flags = Ref<uint8_t>(item + kFlags);
    const uint32_t type = Ref<uint32_t>(item + kType);
    const bool may_notify = notify && !TypeIn(type, kTypesSilent, 0x2d);
    if (!(flags & kPlaced)) {
      PlaceNew(manager, item, owner, group_owner, &fly_point, dry);
      if (may_notify) SendLanded(item, dry);
    } else if (!(flags & kArrived)) {
      if (flags & kWaiting) {
        uint64_t gate = Ref<uint64_t>(At(kWaitGateGlobal));
        if (!gate) {
          gate = Call(kOperatorNew, Regs{0xf0}).x0;
          Call(kWaitGateCtor, Regs{gate});
          Ref<uint64_t>(At(kWaitGateGlobal)) = gate;
        }
        const uint8_t now = Ref<uint8_t>(item + kFlags);
        Ref<uint8_t>(item + kFlags) =
            Ref<int32_t>(gate + 0xe0) != 0 ? static_cast<uint8_t>(now | kWaiting) : static_cast<uint8_t>(now & ~kWaiting);
      } else if (Ref<float>(item + kFlyTimer) <= 0.f) {
        Ref<Vec3>(item + kAnchor) = Ref<Vec3>(item + kTarget);
        Ref<uint8_t>(item + kFlags) = flags | kArrived;
      } else {
        fly_point = Fly(item, dt);
      }
      if (may_notify && (Ref<uint8_t>(item + kFlags) & kArrived)) SendLanded(item, dry);
    }
  }

  // 4. The screen position.
  const bool at_anchor = (Ref<uint8_t>(item + kFlags) & kArrived) && !has_own_point;
  const Vec3 anchor = Ref<Vec3>(item + kAnchor);
  float world[4] = {at_anchor ? anchor.x : fly_point.x, at_anchor ? anchor.y : fly_point.y,
                    at_anchor ? anchor.z : fly_point.z, 0};
  float projected[4] = {};
  Call(kWorldToScreen, Regs{Camera(), Addr(world)}.X(8, Addr(projected)));
  float x = static_cast<float>(ToInt(projected[0] + 0.5f));
  float y = static_cast<float>(ToInt(projected[1] + 0.5f));

  int32_t width = static_cast<int32_t>(Method(item, 0x38, Regs{item}).x0);
  int32_t height = static_cast<int32_t>(Method(item, 0x40, Regs{item}).x0);
  const uint32_t type = Ref<uint32_t>(item + kType);
  if (type == 0) {
    // A build timer with its bar does not bob; type 0 is centred on half its width, the others on a quarter.
    if (Ref<uint64_t>(item + kProgressBar) == 0) {
      x = offset.x + x;
      y = offset.y + y;
    }
    width = static_cast<int32_t>(static_cast<uint32_t>(width) << 1);
  } else {
    x = offset.x + x;
    y = offset.y + y;
    if (TypeIn(type, kTypesAtOwnersPoint, 0x2d)) {
      width = 0;
      height = 0;
    }
  }
  Ref<float>(item + kScreenX) = static_cast<float>(ToInt(x) - ToInt(static_cast<float>(width) * 0.25f));
  Ref<float>(item + kScreenY) = static_cast<float>(ToInt(y) - height);
}

// ---- ARC_SRC_INDICATORS=check ---------------------------------------------------------------------------------------

// Runs the rewrite and then the game's function on the same item, from the same state, and compares every byte of
// the item's first 0x180 (all the step writes in the item itself is below that; the time text at +0x180 is compared
// as text). The rewrite runs dry: it does not send the landed event, make the listener, set the text or notify the
// item of a visibility change, since the game's run that follows does those. The layout calls and the progress bar
// are done by both (they write the same values twice). A random landing point cannot match; the game's is checked
// to lie within the spread the rewrite computed.
constexpr size_t kCompared = 0x180;

struct CheckStats {
  long calls = 0, different = 0, flights = 0, placed = 0, random_targets = 0, landed = 0, listeners = 0, texts = 0,
       characters = 0, buildings = 0, no_owner = 0;
} g_stats;

void CheckedStep(Hooked& h) {
  const uint64_t manager = h.X(0), item = h.X(1);
  const bool notify = (h.X(2) & 1) != 0;
  const float dt = h.S(0);
  if (!item || !Readable(item, kCompared + 0x18)) {
    h.Original();
    return;
  }
  uint8_t before[kCompared], mine[kCompared];
  std::memcpy(before, reinterpret_cast<const void*>(item), kCompared);
  const uint8_t flags_before = Ref<uint8_t>(item + kFlags);
  const uint64_t owner = Ref<uint64_t>(item + kOwner);

  DryRun dry;
  Step(manager, item, notify, dt, &dry);
  std::memcpy(mine, reinterpret_cast<const void*>(item), kCompared);
  std::memcpy(reinterpret_cast<void*>(item), before, kCompared);
  h.Original();
  const uint8_t* game = reinterpret_cast<const uint8_t*>(item);

  ++g_stats.calls;
  if (!owner) ++g_stats.no_owner;
  else if (static_cast<int32_t>(Method(owner, kOwnerKind, Regs{owner}).x0) == 1) ++g_stats.characters;
  else ++g_stats.buildings;
  const bool placing = !owner || static_cast<int32_t>(Method(owner, kOwnerKind, Regs{owner}).x0) == 0;
  if (!placing) {
  } else if (!(flags_before & kPlaced)) ++g_stats.placed;
  else if (!(flags_before & (kArrived | kWaiting))) ++g_stats.flights;
  if (dry.random_target) ++g_stats.random_targets;
  if (dry.landed) ++g_stats.landed;
  if (dry.listener) ++g_stats.listeners;
  if (dry.text_changed) ++g_stats.texts;

  std::string report;
  char line[160];
  for (size_t i = 0; i < kCompared; ++i) {
    if (mine[i] == game[i]) continue;
    const size_t field = i & ~size_t{3};
    if (dry.random_target && (field == kTarget || field == kTarget + 8)) continue;
    if (dry.listener && field >= kAttached && field < kAttached + 8) continue;
    uint32_t a, b;
    float fa, fb;
    std::memcpy(&a, mine + field, 4);
    std::memcpy(&b, game + field, 4);
    std::memcpy(&fa, mine + field, 4);
    std::memcpy(&fb, game + field, 4);
    std::snprintf(line, sizeof line, " +0x%zx mine %08x (%g) game %08x (%g);", field, a, static_cast<double>(fa), b,
                  static_cast<double>(fb));
    report += line;
    i = field + 3;
  }
  if (dry.random_target) {
    const float tx = Ref<float>(item + kTarget), tz = Ref<float>(item + kTarget + 8);
    auto near = [&](Vec2 c) {
      const float ex = dry.landing_spread.x < 0 ? -dry.landing_spread.x : dry.landing_spread.x;
      const float ez = dry.landing_spread.y < 0 ? -dry.landing_spread.y : dry.landing_spread.y;
      return tx >= c.x - ex - 0.01f && tx <= c.x + ex + 0.01f && tz >= c.y - ez - 0.01f && tz <= c.y + ez + 0.01f;
    };
    if (!near(dry.landing_a) && !near(dry.landing_b)) {
      std::snprintf(line, sizeof line, " random target %g,%g outside %g,%g / %g,%g +- %g,%g;",
                    static_cast<double>(tx), static_cast<double>(tz), static_cast<double>(dry.landing_a.x),
                    static_cast<double>(dry.landing_a.y), static_cast<double>(dry.landing_b.x),
                    static_cast<double>(dry.landing_b.y), static_cast<double>(dry.landing_spread.x),
                    static_cast<double>(dry.landing_spread.y));
      report += line;
    }
  }
  if (dry.text_changed) {
    const uint64_t shown = item + kTimeText;
    const std::string now(reinterpret_cast<const char*>(StringBegin(shown)), StringEnd(shown) - StringBegin(shown));
    if (now != dry.text) report += " time text mine '" + dry.text + "' game '" + now + "';";
  }
  if (!report.empty()) {
    ++g_stats.different;
    if (g_stats.different <= 40)
      Log("[indicators-src] DIFFERENT item %llx type %d flags %02x frame %ld:%s\n",
          static_cast<unsigned long long>(item), Ref<int32_t>(item + kType), flags_before, FrameNumber(),
          report.c_str());
  }
  if (g_stats.calls % 20000 == 0)
    Log("[indicators-src] check: %ld steps, %ld different (characters %ld, buildings %ld, no owner %ld; new %ld, "
        "flying %ld, random landings %ld, landed events %ld, listeners %ld, time texts %ld)\n",
        g_stats.calls, g_stats.different, g_stats.characters, g_stats.buildings, g_stats.no_owner, g_stats.placed,
        g_stats.flights, g_stats.random_targets, g_stats.landed, g_stats.listeners, g_stats.texts);
}

int g_mode = -1;  // 0 the game's function, 1 the rewrite, 2 check

}  // namespace

bool IndicatorStepSource(Hooked& h) {
  if (g_mode < 0) {
    const char* v = Setting("ARC_SRC_INDICATORS");
    g_mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (g_mode) Log("[indicators-src] the indicator step 0x12a10f4 runs %s\n", g_mode == 1 ? "from source" : "checked: source, then the game's, compared");
  }
  if (g_mode == 0) return false;
  if (g_mode == 2) {
    CheckedStep(h);
    return true;
  }
  Step(h.X(0), h.X(1), (h.X(2) & 1) != 0, h.S(0), nullptr);
  return true;
}

}  // namespace mods::detail
