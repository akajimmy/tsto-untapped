// update_src.cpp -- the indicator manager's per-frame update, rewritten as readable C++ (local, 2026-12-05). Once a
// frame the manager deals with the item that was tapped, steps every item, lets waiting items collect themselves, and
// moves the floating texts ("+125", "1 Land Token"). It must do exactly what the game's functions did.
//
//   0x12a9f08  update(manager; s0 = dt): the tapped item (manager +0x168) first: events, then by the item's kind it
//              is removed, or its carrier collects it, or its character is told. Then the step for every item, the
//              self-collect pass, the manager's layers, and the floating texts with the finished ones dropped.
//   0x12a9ce8  self-collect(manager; s0 = dt): every item of a type that collects itself counts its wait down; at
//              zero it is removed (which collects it), at most two a frame.
//   0x12aa578  floating text step(text; s0 = dt): where the text is drawn this frame and how far it has risen.
//
// Written from the functions' instructions (tools\re.py fn). Still the game's, called from here: the item step
// 0x12a10f4 (itself from source, mods\indicators_src.cpp, reached through its hook), the removal 0x129ef20, the
// carrier's collect (method +0x10; for a reward piece that is mods\landing_src.cpp, reached through its hook), the
// building relayout 0x12a8d50 and the character's tap 0xe1b200.
//
// ARC_SRC_UPDATE: unset or 1, this runs in place of the game's routine. 0, the game's own runs. check: this runs,
// and two of its parts are compared with the game's as they go ("[update-src]"): the self-collect pass (a dry run
// from source predicts every item's wait and how many collect, then the game's own 0x12a9ce8 does it for real), and
// the floating text step (source and the game's own both run on the same text and the results are compared). The
// tapped-item part has no side-by-side check: it is logged, and the runs show the same drops as before.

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

constexpr uint64_t kOperatorNew = 0x19bdd80;     // operator new(size)                   (import stub)
constexpr uint64_t kOperatorDelete = 0x19bdd60;  // operator delete(p)                   (import stub)
constexpr uint64_t kOperatorDeleteArray = 0x19bdd50;  // operator delete[](p)            (import stub)
constexpr uint64_t kTreeNext = 0x1456dc4;        // (node) -> the next node in key order
constexpr uint64_t kEventsGlobal = 0x1adfba0;    // the event manager (made on first use, 0x2160 bytes)
constexpr uint64_t kEventsCtor = 0x1007bfc;
constexpr uint64_t kSendEvent = 0x1007e20;       // (events, id, data)
constexpr uint64_t kDataGlobal = 0x1adf8b0;      // the game data (made on first use, 0x150 bytes)
constexpr uint64_t kDataCtor = 0x10861d4;
constexpr uint64_t kDataReady = 0x109168c;       // (data) -> bit 0
constexpr uint64_t kRemoveItem = 0x129ef20;      // (manager, item, 1, collect; x8 = out)
constexpr uint64_t kRelayout = 0x12a8d50;        // (manager, building, 0, 0, 0, 0): the building's icons again
constexpr uint64_t kCharacterBusy = 0x104be5c;   // (character) -> bit 0
constexpr uint64_t kCharacterTapped = 0xe1b200;  // (character, 0)
constexpr uint64_t kStep = 0x12a10f4;            // (manager, item, 1; s0 = dt): hooked, so called with CallHooked
constexpr uint64_t kSelfCollect = 0x12a9ce8;     // (manager; s0 = dt)
constexpr uint64_t kPaused = 0x123d560;          // () -> bit 0: no item collects itself now
constexpr uint64_t kLayerUpdate = 0x13fc098;     // (layer)
constexpr uint64_t kFloatingStep = 0x12aa578;    // (text; s0 = dt)
constexpr uint64_t kScreen = 0x13c867c;          // () -> the screen: int width at +0x60, int height at +0x64
constexpr uint64_t kCameraGlobal = 0x1adfb90;    // the town camera (made on first use, 0x1b0 bytes)
constexpr uint64_t kCameraCtor = 0x105a424;
constexpr uint64_t kProject = 0x105d7fc;         // (camera, &world point; x8 = out 2 floats): town to screen
constexpr uint64_t kSetPosition = 0x13fb7f0;     // (element; s0 x, s1 y, s2 z)
constexpr uint64_t kDrawText = 0xd9c6c0;         // (x, y, text)

constexpr int kEventTapped = 0x4f, kEventTappedIncome = 0xd8, kEventTappedOwned = 0xdd;

// The item.
constexpr uint64_t kItemOwner = 0x138, kItemCarrier = 0x140, kItemNumber = 0x148, kItemTimer = 0x158, kItemType = 0x164;
constexpr uint64_t kItemFlags = 0x168;

// The manager.
constexpr uint64_t kMgrLayersBegin = 0x08, kMgrLayersEnd = 0x10;
constexpr uint64_t kMgrByOwner = 0x28;       // tree anchor: every item, keyed by owner; +0x30 is the first node
constexpr uint64_t kMgrTextsBegin = 0x138, kMgrTextsEnd = 0x140;  // the floating texts
constexpr uint64_t kMgrTapped = 0x168;       // the item tapped since the last update, or 0
constexpr uint64_t kMgrCollected = 0x1c8;    // int: how many items collected themselves this frame
constexpr uint64_t kMgrStepped = 0x1d7;      // byte set once the items were stepped
constexpr uint64_t kMgrSelfCollect = 0x1d8;  // byte: items may collect themselves

constexpr uint64_t kNodeRight = 0x00, kNodeLeft = 0x08, kNodeRoot = 0x10, kNodeKey = 0x20, kNodeValue = 0x28;

// A floating text (0x88 bytes).
constexpr uint64_t kTextString = 0x00;       // the game's string: begin, inline text from +9, capacity end at +0x10
constexpr uint64_t kTextWorld = 0x18;        // 3 floats: the town point it floats over
constexpr uint64_t kTextX = 0x24, kTextY = 0x28;  // floats: the screen point, for a text with no town point
constexpr uint64_t kTextElements = 0x40;     // four UI elements or 0: +0x40, +0x48, +0x50, +0x58
constexpr uint64_t kTextAge = 0x60, kTextSpeed = 0x64, kTextLife = 0x68, kTextRise = 0x6c;  // floats
constexpr uint64_t kTextOffsetY = 0x70, kTextOffsetX = 0x74, kTextPadA = 0x78, kTextPadB = 0x7c, kTextPadC = 0x80;  // ints
constexpr uint64_t kTextAnchored = 0x84, kTextStepped = 0x85;  // bytes
constexpr size_t kTextSize = 0x88;

void* P(uint64_t address) { return reinterpret_cast<void*>(address); }
uint32_t W0(const Result& r) { return static_cast<uint32_t>(r.x0); }
Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }
uint32_t KindOf(uint64_t owner) { return W0(Method(owner, 0xb0, {owner})); }

uint64_t Singleton(uint64_t global, uint64_t size, uint64_t ctor) {
  uint64_t& slot = Ref<uint64_t>(At(global));
  if (!slot) {
    const uint64_t made = Call(kOperatorNew, {size}).x0;
    Call(ctor, {made});
    slot = made;
  }
  return slot;
}

// float -> int as the processor's fcvtzs does it: toward zero, not-a-number gives 0, too large clamps.
int32_t ToInt(float v) {
  if (v != v) return 0;
  if (v >= 2147483648.0f) return INT32_MAX;
  if (v <= -2147483648.0f) return INT32_MIN;
  return static_cast<int32_t>(v);
}

float IntAt(uint64_t address) { return static_cast<float>(Ref<int32_t>(address)); }

void Remove(uint64_t manager, uint64_t item, uint64_t collect) {
  uint64_t out = 0;
  Call(kRemoveItem, Regs{manager, item, 1, collect}.X(8, Addr(&out)));
}

struct Stats {
  long frames = 0, taps = 0, collected = 0, texts = 0, text_steps = 0, different = 0;
} g_stats;

int Mode() {
  static int mode = -1;  // 0 the game's routine, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_UPDATE");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[update-src] the indicator manager's update 0x12a9f08 runs %s\n",
          mode == 1 ? "from source" : "from source, its self-collect pass and floating text step compared with the game's");
  }
  return mode;
}

void Different(const char* what, uint64_t source, uint64_t game) {
  ++g_stats.different;
  if (g_stats.different <= 40)
    Log("[update-src] DIFFERENT at frame %ld: %s: source %#llx, the game's %#llx\n", FrameNumber(), what,
        static_cast<unsigned long long>(source), static_cast<unsigned long long>(game));
}

void Report() {
  Log("[update-src] %s: %ld frames, %ld taps, %ld items collected themselves, %ld floating texts (%ld steps), %ld different\n",
      Mode() == 2 ? "check" : "source", g_stats.frames, g_stats.taps, g_stats.collected, g_stats.texts,
      g_stats.text_steps, g_stats.different);
}

// ---- the tapped item --------------------------------------------------------------------------------------------------

// Is the item still one of the manager's? It is looked for among its owner's items.
bool StillThere(uint64_t manager, uint64_t item) {
  const uint64_t anchor = manager + kMgrByOwner;
  uint64_t n = Ref<uint64_t>(anchor + kNodeRoot);
  if (!n) return false;
  const uint64_t owner = Ref<uint64_t>(item + kItemOwner);
  uint64_t first = anchor;
  while (n) {
    if (Ref<uint64_t>(n + kNodeKey) >= owner) {
      first = n;
      n = Ref<uint64_t>(n + kNodeLeft);
    } else {
      n = Ref<uint64_t>(n + kNodeRight);
    }
  }
  if (first == anchor || owner < Ref<uint64_t>(first + kNodeKey)) return false;
  uint64_t last = first;
  for (;;) {
    last = Call(kTreeNext, {last}).x0;
    if (last == anchor) break;
    if (!(Ref<uint64_t>(item + kItemOwner) >= Ref<uint64_t>(last + kNodeKey))) break;
  }
  if (first == last) return false;
  for (n = first;;) {
    if (Ref<uint64_t>(n + kNodeValue) == item) return true;
    n = Call(kTreeNext, {n}).x0;
    if (n == anchor || n == last) return false;
  }
}

// What a tap on the item does. Returns a word for the log.
const char* Tapped(uint64_t manager, uint64_t item) {
  struct {
    uint32_t number;
    uint64_t item;
    uint8_t one;
  } tapped = {Ref<uint32_t>(item + kItemNumber), item, 1};
  Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventTapped), Addr(&tapped)});
  if (const uint64_t owner = Ref<uint64_t>(item + kItemOwner)) {
    const uint32_t type = Ref<uint32_t>(item + kItemType);
    if (type <= 0x2b && ((1ull << type) & 0x82800001421cull)) {
      struct {
        uint64_t owner, item;
        uint32_t number;
      } owned = {owner, item, Ref<uint32_t>(item + kItemNumber)};
      if (type == 0xe || type == 2)
        Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventTappedIncome), Addr(&owned)});
      Call(kSendEvent, {Singleton(kEventsGlobal, 0x2160, kEventsCtor), static_cast<uint64_t>(kEventTappedOwned), Addr(&owned)});
    }
  }

  if (Ref<uint8_t>(item + kItemFlags) & 4) {
    // An item that is only a sign: it goes, and its building's icons are laid out again.
    if (!(W0(Call(kDataReady, {Singleton(kDataGlobal, 0x150, kDataCtor)})) & 1)) {
      Remove(manager, item, 1);
      return "a sign, removed (data not ready)";
    }
    uint64_t building = Ref<uint64_t>(item + kItemOwner);
    if (building && KindOf(building) != 0) building = 0;
    const uint32_t type = Ref<uint32_t>(item + kItemType);
    Remove(manager, item, 1);
    if (!building) return "a sign, removed";
    const uint32_t t = type - 2;
    if (t > 0x2b || ((0xdf5ffffaf78ull >> t) & 1)) return "a sign, removed";
    Call(kRelayout, {manager, building, 0, 0, 0, 0});
    return "a sign, removed, its building laid out again";
  }

  bool to_character = false;
  if (uint64_t owner = Ref<uint64_t>(item + kItemOwner); owner && KindOf(owner) == 1) {
    owner = Ref<uint64_t>(item + kItemOwner);
    const uint64_t character = KindOf(owner) == 1 ? owner : 0;
    to_character = (W0(Call(kCharacterBusy, {character})) & 1) != 0;
  }
  if (!to_character) {
    if (const uint64_t carrier = Ref<uint64_t>(item + kItemCarrier)) {
      // The carrier collects. It answers 1 when the item stays for now (a reward piece flies off on its own).
      const uint64_t collect = Ref<uint64_t>(Ref<uint64_t>(carrier) + 0x10);
      if (W0(CallHookedAt(collect, {carrier, item})) & 1) return "collected by its carrier";
      Remove(manager, item, 0);
      return "collected by its carrier, removed";
    }
  }
  uint64_t owner = Ref<uint64_t>(item + kItemOwner);
  if (!owner || KindOf(owner) != 1) return "nothing to do";
  owner = Ref<uint64_t>(item + kItemOwner);
  Call(kCharacterTapped, {KindOf(owner) == 1 ? owner : 0, 0});
  return "its character told";
}

// ---- 0x12a9ce8: items collect themselves ----------------------------------------------------------------------------

struct Waited {
  uint64_t item;
  uint32_t timer;  // the float's bits after this frame
  bool collects;
};

// In a dry run nothing is written or removed; what would happen to each item is listed.
void SelfCollect(uint64_t manager, float dt, bool dry, std::vector<Waited>* list, int32_t* count_out) {
  int32_t count = Ref<int32_t>(manager + kMgrCollected);
  if (count_out) *count_out = count;
  if (W0(Call(kPaused)) & 1) return;
  const uint64_t anchor = manager + kMgrByOwner;
  std::vector<uint64_t> collect;
  for (uint64_t n = Ref<uint64_t>(anchor + kNodeLeft); n != anchor; n = Call(kTreeNext, {n}).x0) {
    if (count > 1) break;
    const uint64_t item = Ref<uint64_t>(n + kNodeValue);
    const uint32_t type = Ref<uint32_t>(item + kItemType);
    const uint64_t data = Singleton(kDataGlobal, 0x150, kDataCtor);
    const uint64_t row = Ref<uint64_t>(Ref<uint64_t>(data + 0xa0) + 0x640) + static_cast<uint64_t>(type) * 0x10;
    if (!Ref<uint8_t>(row + 0xa) || (Ref<uint8_t>(item + kItemFlags) & 0x20)) continue;
    const float left = Ref<float>(item + kItemTimer) - dt;
    if (!dry) Ref<float>(item + kItemTimer) = left;
    const bool collects = left <= 0.0f && Ref<uint8_t>(manager + kMgrSelfCollect);
    if (collects) {
      ++count;
      if (!dry) Ref<int32_t>(manager + kMgrCollected) = count;
      collect.push_back(item);
    }
    if (list) {
      uint32_t bits;
      std::memcpy(&bits, &left, 4);
      list->push_back({item, bits, collects});
    }
  }
  if (count_out) *count_out = count;
  if (!dry)
    for (const uint64_t item : collect) Remove(manager, item, 1);
}

void SelfCollectChecked(uint64_t manager, float dt) {
  const int32_t before = Ref<int32_t>(manager + kMgrCollected);
  if (Mode() != 2) {
    int32_t after = before;
    SelfCollect(manager, dt, false, nullptr, &after);
    g_stats.collected += after - before;
    return;
  }
  std::vector<Waited> list;
  int32_t predicted = before;
  SelfCollect(manager, dt, true, &list, &predicted);
  Call(kSelfCollect, Regs{manager}.S(0, dt));
  const int32_t after = Ref<int32_t>(manager + kMgrCollected);
  if (after != predicted) Different("how many items collected themselves", static_cast<uint64_t>(predicted), static_cast<uint64_t>(after));
  for (const Waited& w : list)  // an item that collected is gone; the others keep their new wait
    if (!w.collects && Ref<uint32_t>(w.item + kItemTimer) != w.timer)
      Different("an item's wait (float bits)", w.timer, Ref<uint32_t>(w.item + kItemTimer));
  g_stats.collected += after - before;
}

// ---- 0x12aa578: one floating text, one frame ------------------------------------------------------------------------

void FloatingStep(uint64_t text, float dt) {
  float x = Ref<float>(text + kTextX), y = Ref<float>(text + kTextY);
  const uint64_t screen = Call(kScreen).x0;
  // How fast it rises: its speed x the screen width / 640.
  float rise = IntAt(screen + 0x60) / 640.0f;
  rise = Ref<float>(text + kTextSpeed) * rise;
  if (Ref<uint8_t>(text + kTextAnchored)) {
    // Over a town point: that point on the screen, in whole pixels, then each element in its place around it.
    float point[2] = {0, 0};
    Call(kProject, Regs{Singleton(kCameraGlobal, 0x1b0, kCameraCtor), text + kTextWorld}.X(8, Addr(point)));
    const float px = static_cast<float>(ToInt(point[0])), py = static_cast<float>(ToInt(point[1]));
    if (const uint64_t icon = Ref<uint64_t>(text + kTextElements + 8)) {
      float ex = IntAt(text + kTextPadB) * 0.5f;
      ex = ex + px;
      const float ey = py + IntAt(text + kTextOffsetY);
      Call(kSetPosition, Regs{icon}.S(0, ex).S(1, ey).S(2, 0.0f));
      // An icon with a height: the rise is its speed x dt x (screen height / icon height, whole).
      if (W0(Method(Ref<uint64_t>(text + kTextElements + 8), 0x40, {Ref<uint64_t>(text + kTextElements + 8)}))) {
        const int32_t height = Ref<int32_t>(screen + 0x64);
        const uint64_t again = Ref<uint64_t>(text + kTextElements + 8);
        const int32_t icon_height = static_cast<int32_t>(W0(Method(again, 0x40, {again})));
        const int32_t ratio = icon_height == 0 ? 0 : (height == INT32_MIN && icon_height == -1) ? INT32_MIN : height / icon_height;
        rise = Ref<float>(text + kTextSpeed) * dt;
        rise = rise * static_cast<float>(ratio);
      }
    }
    if (const uint64_t label = Ref<uint64_t>(text + kTextElements)) {
      const float ey = py + IntAt(text + kTextOffsetY);
      Call(kSetPosition, Regs{label}.S(0, px).S(1, ey).S(2, 0.0f));
    }
    if (Ref<uint64_t>(text + kTextElements + 0x10)) {
      Ref<float>(Ref<uint64_t>(text + kTextElements + 0x10) + 0x14) = px + IntAt(text + kTextOffsetX);
      float ey = py + IntAt(text + kTextOffsetY);
      ey = ey - IntAt(text + kTextPadA);
      Ref<float>(Ref<uint64_t>(text + kTextElements + 0x10) + 0x24) = ey;
    }
    if (Ref<uint64_t>(text + kTextElements + 0x18)) {
      float ex = px - IntAt(text + kTextOffsetX);
      ex = ex - IntAt(text + kTextPadB);
      Ref<float>(Ref<uint64_t>(text + kTextElements + 0x18) + 0x14) = ex;
      float ey = py + IntAt(text + kTextOffsetY);
      ey = ey - IntAt(text + kTextPadA);
      ey = ey - IntAt(text + kTextPadC);
      Ref<float>(Ref<uint64_t>(text + kTextElements + 0x18) + 0x24) = ey;
    }
  } else {
    // At a screen point: drawn as plain text. (The game keeps x at +0x24 and y at +0x28; the offset goes on +0x28.)
    const float down = y + IntAt(text + kTextOffsetY);
    Call(kDrawText, {static_cast<uint64_t>(static_cast<uint32_t>(ToInt(x))), static_cast<uint64_t>(static_cast<uint32_t>(ToInt(down))),
                     Ref<uint64_t>(text + kTextString)});
  }
  const float age = Ref<float>(text + kTextAge);
  Ref<uint8_t>(text + kTextStepped) = 1;
  float moved = rise * Ref<float>(text + kTextRise);
  moved = IntAt(text + kTextOffsetY) - moved;
  Ref<float>(text + kTextAge) = age + dt;
  Ref<int32_t>(text + kTextOffsetY) = ToInt(moved);
}

void FloatingStepChecked(uint64_t text, float dt) {
  ++g_stats.text_steps;
  if (Mode() != 2) return FloatingStep(text, dt);
  uint8_t before[kTextSize], source[kTextSize];
  std::memcpy(before, P(text), kTextSize);
  FloatingStep(text, dt);
  std::memcpy(source, P(text), kTextSize);
  std::memcpy(P(text), before, kTextSize);
  Call(kFloatingStep, Regs{text}.S(0, dt));
  if (std::memcmp(source, P(text), kTextSize)) {
    uint32_t a, b;
    std::memcpy(&a, source + kTextOffsetY, 4);
    b = Ref<uint32_t>(text + kTextOffsetY);
    Different("a floating text after its step (offset shown)", a, b);
  }
}

// ---- 0x12a9f08: the update ------------------------------------------------------------------------------------------

void Update(uint64_t manager, float dt) {
  ++g_stats.frames;
  Ref<uint32_t>(manager + kMgrCollected) = 0;
  if (const uint64_t tapped = Ref<uint64_t>(manager + kMgrTapped)) {
    if (StillThere(manager, tapped)) {
      const uint64_t item = Ref<uint64_t>(manager + kMgrTapped);
      const uint32_t type = Ref<uint32_t>(item + kItemType);
      const char* what = Tapped(manager, item);
      ++g_stats.taps;
      if (g_stats.taps <= 200) Log("[update-src] frame %ld: tapped an item of type %#x: %s\n", FrameNumber(), type, what);
    }
    Ref<uint64_t>(manager + kMgrTapped) = 0;
  }

  // Every item's step.
  const uint64_t anchor = manager + kMgrByOwner;
  for (uint64_t n = Ref<uint64_t>(anchor + kNodeLeft); n != anchor; n = Call(kTreeNext, {n}).x0)
    CallHooked(kStep, Regs{manager, Ref<uint64_t>(n + kNodeValue), 1}.S(0, dt));

  SelfCollectChecked(manager, dt);
  Ref<uint8_t>(manager + kMgrStepped) = 1;

  // The layers, last to first.
  for (uint64_t p = Ref<uint64_t>(manager + kMgrLayersEnd); p != Ref<uint64_t>(manager + kMgrLayersBegin);) {
    p -= 8;
    Call(kLayerUpdate, {Ref<uint64_t>(p)});
  }

  // The floating texts: each one's step; one older than its life is taken apart and its place left empty.
  uint64_t begin = Ref<uint64_t>(manager + kMgrTextsBegin), end = Ref<uint64_t>(manager + kMgrTextsEnd);
  const uint64_t bytes = end - begin;
  if (static_cast<int32_t>(bytes >> 3) >= 1) {
    const uint64_t count = (bytes >> 3) & 0xffffffffull;
    for (uint64_t i = 0; i < count; ++i) {
      begin = Ref<uint64_t>(manager + kMgrTextsBegin);
      if (!Ref<uint64_t>(begin + i * 8)) continue;
      FloatingStepChecked(Ref<uint64_t>(begin + i * 8), dt);
      const uint64_t text = Ref<uint64_t>(Ref<uint64_t>(manager + kMgrTextsBegin) + i * 8);
      if (Ref<float>(text + kTextAge) <= Ref<float>(text + kTextLife)) continue;
      for (uint64_t at = text + kTextElements; at < text + kTextElements + 0x20; at += 8) {
        if (const uint64_t element = Ref<uint64_t>(at)) {
          Method(element, 8, {element});
          Ref<uint64_t>(at) = 0;
        }
      }
      const uint64_t chars = Ref<uint64_t>(text + kTextString);
      if (chars != text + 9 && chars && static_cast<int64_t>(Ref<uint64_t>(text + 0x10) - chars) >= 2)
        Call(kOperatorDeleteArray, {chars});
      Call(kOperatorDelete, {text});
      Ref<uint64_t>(Ref<uint64_t>(manager + kMgrTextsBegin) + i * 8) = 0;
      if (++g_stats.texts <= 300) Report();
    }
    begin = Ref<uint64_t>(manager + kMgrTextsBegin);
    end = Ref<uint64_t>(manager + kMgrTextsEnd);
  }
  // The empty places are closed up.
  uint64_t to = begin;
  while (to != end && Ref<uint64_t>(to)) to += 8;
  if (to != end) {
    for (uint64_t from = to + 8; from != end; from += 8)
      if (const uint64_t text = Ref<uint64_t>(from)) {
        Ref<uint64_t>(to) = text;
        to += 8;
      }
    Ref<uint64_t>(manager + kMgrTextsEnd) = to;
  }

  if (g_stats.frames % 600 == 0) Report();
}

void UpdateHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  Update(h.X(0), h.S(0));
}

}  // namespace

void InstallUpdate() {
  if (Mode() == 0) return;
  Hook(0x12a9f08, UpdateHook);
}

}  // namespace mods::detail
