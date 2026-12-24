// hud.cpp -- the sizes of the town screen's buttons and bars (local, 2026-12-17; Nick: a size for each group).
//
// Four sizes in percent, read at every lay-out, so a change shows as soon as the HUD is laid out again (the host does
// that through the game's own hide and show when HudSizesChanged says so):
//   ARC_HUD_SIZE_BAR     the level and money bar (menu 2, bottom left)
//   ARC_HUD_SIZE_ROUND   the idle citizens button, the event buttons (menu 25) and the zoom bar under them
//   ARC_HUD_SIZE_BOTTOM  friends, move and build (menu 24, bottom right)
//   ARC_HUD_SIZE_TASKS   the task list (menu 3, left)
//
// A menu's size is the game's own: its layout routine lays a menu out on an area that much larger and shrinks the root
// (title.cpp, LayoutMenuHook), so words, pictures and touch areas go together and every part keeps its screen corner.
// The idle button and the zoom bar are in the level bar's menu; tools\mod_scripts.py puts each in a group of its own in
// mainhud.mnt (IdleCharacterGroup, ZoomBarGroup), which is sized here. Without those groups (the plain game scripts)
// they follow the bar.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include "game.h"
#include "mods.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

constexpr int kBarMenu = 2, kTaskMenu = 3, kBottomMenu = 24, kEventMenu = 25;
constexpr uint64_t kMenuWidth = 0x94, kMenuHeight = 0x98, kMenuRoot = 0x10;
constexpr uint64_t kSetPosition = 0x13fb7f0;  // (element; x, y, z)
constexpr uint64_t kSetScale = 0x13fb5b4;     // (element; x, y)
constexpr uint64_t kTaskListSize = 0xc22718;  // the task list's size method: counts the rows that fit, once
constexpr float kCensusStep = 100.0f;         // mod_scripts.py CENSUS_STEP: how far the idle button is moved (to the right)
constexpr uint64_t kCensusState = 0x19f7168;  // GameState_Census's vtable (its entry 0x8e012c needs no building)
constexpr uint64_t kStateMachine = 0x123dbe4, kSetNextState = 0x708d78;  // as the game's own buttons switch state
constexpr uint64_t kSetShown = 0x13fb900;     // (element, shown)

// The census button and the Town Hall (Nick, 2026-12-21: "confirm it only appears if city hall is built"). With the
// game scripts of tools\mod_scripts.py --census-hall the idle button is in a group of its own (IdleButtonMove) and
// the port decides: g_census_moves says that layout is there, g_hall that the button shows: the Town Hall stands
// in the town and the F1 switch Census Quick Access Button (ARC_CENSUS_BUTTON, on unless switched off) is on.
bool g_census_moves = false, g_hall = false;

// True while a Town Hall stands in the town. The town (pointer at [0x1af4338] + 0xd0, what 0x105d988 returns) keeps
// its buildings behind an object at +0x5b0 whose methods +0x48 and +0x50 write the first and the end place of a
// list in blocks of 0x100 bytes (place: current, block start, block end, the block's entry in the block table), as
// the game's own count of one kind of building walks it (0x113eae8). A building's kind is the pointer at +0x1f0 and
// its name comes from its method +0x48 ("TownHall", the name the game logs when one is selected). Bit 1 of the byte
// at +0x1d1 and bit 0 of the byte at +0x64 leave a building out of the game's count, so they do here. The name is
// asked once per kind; after that the walk only reads.
bool TownHallStands() {
  uint64_t base = 0, town = 0, list = 0;
  if (!Read(At(0x1af4338), &base) || !base || !Read(base + 0xd0, &town) || !town || !Read(town + 0x5b0, &list) ||
      !list || !Readable(list, 8))
    return false;
  static uint64_t known_town = 0;
  static std::unordered_map<uint64_t, bool> known;  // a kind of building -> it is the Town Hall
  if (town != known_town) known.clear();
  known_town = town;
  uint64_t first[4] = {}, end[4] = {};
  Regs a{list}, z{list};
  a.x[8] = Addr(first);
  z.x[8] = Addr(end);
  if (!CallAt(Ptr(Ptr(list) + 0x48), a).ok || !CallAt(Ptr(Ptr(list) + 0x50), z).ok) return false;
  uint64_t at = first[0], block_end = first[2], entry = first[3];
  for (int n = 0; at != end[0] && n < 200000; ++n) {
    uint64_t b = 0;
    if (!Read(at, &b)) return false;
    if (b && Readable(b, 0x1f8) && !(Ref<uint8_t>(b + 0x1d1) & 2) && !(Ref<uint8_t>(b + 0x64) & 1)) {
      const uint64_t kind = Ptr(b + 0x1f0);
      auto it = known.find(kind);
      if (it == known.end()) {
        const char* const name = reinterpret_cast<const char*>(CallAt(Ptr(Ptr(b) + 0x48), Regs{b}).x0);
        it = known.emplace(kind, name && Readable(Addr(name), 9) && strcmp(name, "TownHall") == 0).first;
      }
      if (it->second) return true;
    }
    at += 8;
    if (at == block_end) {
      entry += 8;
      if (!Read(entry, &at) || !at) return false;
      block_end = at + 0x100;
    }
  }
  return false;
}

struct Sizes {
  float bar, round, bottom, tasks;
  bool operator==(const Sizes& o) const {
    return bar == o.bar && round == o.round && bottom == o.bottom && tasks == o.tasks;
  }
};

float Percent(const char* name) {
  const float v = SettingFloat(name, 100.0f) / 100.0f;
  return v >= 0.4f && v <= 2.0f ? v : 1.0f;
}
Sizes Now() {
  return {Percent("ARC_HUD_SIZE_BAR"), Percent("ARC_HUD_SIZE_ROUND"), Percent("ARC_HUD_SIZE_BOTTOM"), Percent("ARC_HUD_SIZE_TASKS")};
}

int32_t Measure(uint64_t e, uint64_t slot) { return static_cast<int32_t>(CallAt(Ptr(Ptr(e) + slot), Regs{e}).x0); }
uint64_t Element(uint64_t menu, int page, int index) {
  return CallAt(Ptr(Ptr(menu) + 0x40), Regs{menu, static_cast<uint32_t>(page), static_cast<uint32_t>(index)}).x0;
}

// An element of the main HUD by its name in mainhud.mnt.
uint64_t HudElement(uint64_t menu, const std::string& name) {
  const uint64_t page = Ptr(At(0x1abcd60));  // the component number the HUD's own elements are asked for with
  if (!page) return 0;
  const uint64_t id = Call(0x13d3948, Regs{Addr(name.c_str()), name.size()}).x0;
  return Element(menu, Ref<int32_t>(page), static_cast<int32_t>(id));
}

// Shrinks or grows a group about the top corner it belongs to (x: 0 left, the area's width right).
void SizeGroup(uint64_t menu, const char* name, float k, float corner_x) {
  const uint64_t e = HudElement(menu, name);
  static bool said = false;
  if (!e) {
    if (!said) Log("[hud] no group %s in the game scripts: it follows the level bar's size\n", name);
    said = true;
    return;
  }
  if (k == 1.0f) return;
  Call(kSetScale, Regs{e}.S(0, k).S(1, k));
  Call(kSetPosition, Regs{e}.S(0, std::round(corner_x * (1.0f - k))).S(1, 0.0f).S(2, 0.0f));
}

// The rows that fit: (the list's area height - the heights of two parts of the level bar and of the idle button) / a
// row's height - 1. The three heights are the parts' own, so the area is changed for the call by as much as they are
// larger or smaller on the list's scale.
void TaskListSizeHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  const Sizes s = Now();
  const uint64_t bar = Call(0x1293234, Regs{Ptr(At(0x1ae0128)), kBarMenu, 0}).x0;
  // The older layout (tools\mod_scripts.py --census-button): the census button stands above the idle button, which
  // is that much lower. In the newer one (--census-hall) the idle button goes to the right and the list keeps its room.
  const float census =
      bar && Ptr(bar + kMenuRoot) && HudElement(bar, "CensusButton") && !g_census_moves ? kCensusStep : 0.0f;
  if (Ref<int32_t>(menu + 0x110) != 0 || !bar || !Ptr(bar + kMenuRoot) ||
      (s.bar == s.tasks && s.round == s.tasks && census == 0.0f)) {
    h.Original();
    return;
  }
  const int page = Ref<int32_t>(Ptr(At(0x1abcd60)));
  const auto height = [&](uint64_t id) {
    const uint64_t e = Element(bar, page, Ref<int32_t>(Ptr(At(id))));
    return e ? static_cast<float>(Measure(e, 0x40)) : 0.0f;
  };
  const float parts = height(0x1abec50) + height(0x1abec58), idle = height(0x1abec60);
  const float was = Ref<float>(menu + kMenuHeight);
  Ref<float>(menu + kMenuHeight) =
      was + parts * (1.0f - s.bar / s.tasks) + idle * (1.0f - s.round / s.tasks) - census * s.round / s.tasks;
  h.Original();
  Ref<float>(menu + kMenuHeight) = was;
  Log("[hud] task list: %d rows (list %.0f%%, bar %.0f%%, round %.0f%%%s)\n", Ref<int32_t>(menu + 0x110), s.tasks * 100.0f,
      s.bar * 100.0f, s.round * 100.0f, census > 0.0f ? ", census button above the idle button" : "");
}

// A state of the game's state machine by its vtable. The machine keeps its states in a map from a number given out at
// run time to the state (root at +0x58; a node's children at +0 and +8, its state at +0x28), so it is walked.
uint64_t FindState(uint64_t node, uint64_t vtable, int depth) {
  if (!node || depth > 48 || !Readable(node, 0x30)) return 0;
  const uint64_t state = Ptr(node + 0x28);
  if (state && Readable(state, 8) && Ptr(state) == vtable) return state;
  if (const uint64_t left = FindState(Ptr(node), vtable, depth + 1)) return left;
  return FindState(Ptr(node + 8), vtable, depth + 1);
}

}  // namespace

namespace {
bool CensusWanted() { return !SettingOff("ARC_CENSUS_BUTTON") && TownHallStands(); }
}  // namespace

namespace {
// A bottom button the game has taken out of its row (2026-12-22, Nick with every size at 70: "the trophy icon is
// overlaying the friendship level box"). On the friends map the game moves the first of menu 24's buttons, the
// friend points trophy, to the right edge of the map's Friendship Level box (menu 0, 488 pixels wide at 2560): the
// button's group gets x = 488 - the row's x (-2488 in a row at 2976; hidden run friend-map-sizes). The menu's root
// is shrunk by the buttons' size, so at 70 that came out at 342 pixels, over the box, which keeps its size. A
// group standing left of its row is put where the game meant it on screen: x = meant / size - the row's x. Looked
// at every frame while the size is not 100, since the game places it after the layout; what was written is
// remembered so that it is done once per move.
void PlaceMovedButtons(float size) {
  static std::unordered_map<uint64_t, float> written;
  if (size == 1.0f) return;
  const uint64_t menu = Call(0x1293234, Regs{Ptr(At(0x1ae0128)), kBottomMenu, 0}).x0;
  uint64_t root = 0, list = 0, b = 0, e = 0;
  if (!menu || !Ref<uint8_t>(menu + 0xa5) || !Read(menu + kMenuRoot, &root) || !root || !Readable(root, 0xe8)) return;
  if (!Read(root + 0xe0, &list) || !list || !Read(list, &b) || !Read(list + 8, &e) || !b || e < b || e - b > 8 * 64) return;
  for (uint64_t p = b; p < e; p += 8) {
    uint64_t row = 0, rl = 0, rb = 0, re = 0;
    if (!Read(p, &row) || !row || !Readable(row, 0xe8) || Ref<uint32_t>(row + 0xb0) != 0x2) continue;
    if (!Read(row + 0xe0, &rl) || !rl || !Read(rl, &rb) || !Read(rl + 8, &re) || !rb || re < rb || re - rb > 8 * 64) continue;
    const float row_x = Ref<float>(row + 0x14);
    for (uint64_t q = rb; q < re; q += 8) {
      uint64_t g = 0;
      if (!Read(q, &g) || !g || !Readable(g, 0xe8) || Ref<uint32_t>(g + 0xb0) != 0x2) continue;
      const float x = Ref<float>(g + 0x14);
      const auto it = written.find(g);
      if (it != written.end() && it->second == x) continue;  // as this left it
      if (x >= 0.0f || row_x + x < 0.0f) {                   // in its row
        if (it != written.end()) written.erase(it);
        continue;
      }
      const float meant = row_x + x, to = std::round(meant / size - row_x);
      Call(kSetPosition, Regs{g}.S(0, to).S(1, Ref<float>(g + 0x24)).S(2, Ref<float>(g + 0x34)));
      written[g] = Ref<float>(g + 0x14);
      static int said = 0;
      if (said++ < 8) Log("[hud] a bottom button out of its row: meant at %.0f pixels, the buttons at %.0f%%: moved from %.0f to %.0f\n", meant, size * 100.0f, x, to);
    }
  }
}
}  // namespace

bool HudSizesChanged() {
  static Sizes last = Now();
  const Sizes now = Now();
  PlaceMovedButtons(now.bottom);
  // The Town Hall built, stored or put back: the HUD is laid out again, which shows or hides the census button
  // and counts the task list's rows again. Looked at twice a second.
  static int frame = 0;
  bool hall_changed = false;
  if (g_census_moves && ++frame % 30 == 0 && CensusWanted() != g_hall) {
    hall_changed = true;
    Log("[hud] census button: it is %s (the F1 switch or the Town Hall changed)\n", g_hall ? "taken away" : "put up");
  }
  if (now == last && !hall_changed) return false;
  last = now;
  return true;
}

namespace detail {

// The census button (Nick, 2026-12-21: a button above the idle citizens button, always there). The Town Hall's own
// way in is a state switch with nothing filled in, so the same switch is made here.
bool OpenCensus() {
  const uint64_t machine = Call(kStateMachine, Regs{}).x0;
  if (!machine || !Readable(machine, 0x80)) return false;
  if (g_census_moves && !g_hall) {
    Log("[hud] census button: not opened (it is hidden)\n");
    return false;
  }
  const uint64_t state = FindState(Ptr(machine + 0x58), At(kCensusState), 0);
  const int waiting = Ref<int32_t>(machine + 0x7c);
  if (!state || waiting > 0 || Ptr(machine + 0x28) == state) {
    Log("[hud] census button: not opened (%s)\n", !state ? "no census state" : waiting > 0 ? "a change of state is waiting" : "already open");
    return false;
  }
  Call(kSetNextState, Regs{machine, state, 0, 0});
  Log("[hud] census button: opened the Town Census\n");
  return true;
}

float HudMenuSize(int id) {
  const Sizes s = Now();
  switch (id) {
    case kBarMenu: return s.bar;
    case kTaskMenu: return s.tasks;
    case kBottomMenu: return s.bottom;
    case kEventMenu: return s.round;
    default: return 1.0f;
  }
}

// ARC_HUD_TREE=MENU (tests): the menu's parts down to three levels as it leaves the layout, each with its place.
void TreeOut(uint64_t node, int depth) {
  uint64_t vt = 0;
  if (depth > 6 || !Read(node, &vt) || vt < Base() + 0x1900000 || vt > Base() + 0x1b10000 || !Readable(node, 0xe8)) return;
  Log("[hud-tree] %*s%#llx vt +%#llx id %#x flags %#x drawn %d at %.0f,%.0f scale %.2f size %dx%d\n", depth * 2, "",
      static_cast<unsigned long long>(node), static_cast<unsigned long long>(vt - Base()), Ref<uint32_t>(node + 0x90),
      Ref<uint32_t>(node + 0xb0), Ref<uint8_t>(node + 0xd1), Ref<float>(node + 0x14), Ref<float>(node + 0x24),
      Ref<float>(node + 0x8), Ref<int32_t>(node + 0xb8), Ref<int32_t>(node + 0xbc));
  uint64_t list = 0, b = 0, e = 0;
  if (!Read(node + 0xe0, &list) || !list || !Read(list, &b) || !Read(list + 8, &e)) return;
  if (!b || e < b || (e - b) % 8 || e - b > 8 * 200) return;
  for (uint64_t q = b; q < e; q += 8) {
    uint64_t child = 0;
    if (Read(q, &child)) TreeOut(child, depth + 1);
  }
}

void HudMenuLaidOut(int id, uint64_t menu) {
  const Sizes s = Now();
  if (const int tree = static_cast<int>(SettingFloat("ARC_HUD_TREE", -1.0f)); tree == id || tree == 999) {
    Log("[hud-tree] menu %d %#llx, manager scale %.3f\n", id, static_cast<unsigned long long>(menu), Ref<float>(Ptr(At(0x1ae0128)) + 0x5a8));
    TreeOut(Ptr(menu + kMenuRoot), 0);
  }
  if (id == kBarMenu) {
    // The census button's picture is the game's Town Hall picture, larger than the button (about 145 x 117 of
    // mainhud.mnt's units): drawn at 0.42 of its size, 61 x 49 units in the disc. The group's place for that size was
    // measured from the pixels in hidden runs (tools: the near-white pixels inside the frame), not worked out (with 51, 49 the picture's middle is within half a unit of the button's): with
    // 47, 46 the picture's middle was 3 left of and 2 above the button's middle (59, 56). Another size needs another
    // place (ARC_CENSUS_ICON_SCALE, ARC_CENSUS_ICON_X, ARC_CENSUS_ICON_Y).
    const uint64_t census = HudElement(menu, "CensusButton"), move = HudElement(menu, "IdleButtonMove");
    g_census_moves = census && move;
    if (g_census_moves) {
      g_hall = CensusWanted();
      Call(kSetShown, Regs{census, g_hall ? 1u : 0u});
      if (const uint64_t icon = HudElement(menu, "CensusIconGroup")) Call(kSetShown, Regs{icon, g_hall ? 1u : 0u});
      // A group's place is in pixels and mainhud.mnt's numbers are units, 1.5 pixels each at 2560x1440 and at
      // 1280x720 alike (measured; the manager's UI scale at +0x5a8 reads 1.0 and is not it). The button is 96 units
      // high in the scripts, so its measured height gives the pixels a unit. 100 as pixels left the idle button
      // 50 pixels too high, over the census button's lower end (Nick, 2026-12-21: "alignment is off").
      const float unit = static_cast<float>(Measure(census, 0x40)) / 96.0f;
      const float px = unit >= 0.25f && unit <= 8.0f ? unit : 1.5f;
      // To the right of the census button, not under it (Nick, 2026-12-22: "the idle citizen button should move to
      // the right, not down").
      Call(kSetPosition, Regs{move}.S(0, g_hall ? std::round(kCensusStep * px) : 0.0f).S(1, 0.0f).S(2, 0.0f));
      Log("[hud] census button: %.3f pixels a unit, the idle button %.0f to the right\n", px, g_hall ? std::round(kCensusStep * px) : 0.0f);
      Log("[hud] census button: %s\n", g_hall ? "shown (the Town Hall stands in the town)" :
             SettingOff("ARC_CENSUS_BUTTON") ? "hidden (switched off in F1)" : "hidden (no Town Hall in the town)");
    }
    if (const uint64_t icon = HudElement(menu, "CensusIconGroup")) {
      const float k = SettingFloat("ARC_CENSUS_ICON_SCALE", 0.42f);
      const float x = SettingFloat("ARC_CENSUS_ICON_X", 51.0f), y = SettingFloat("ARC_CENSUS_ICON_Y", 49.0f);
      Call(kSetScale, Regs{icon}.S(0, k).S(1, k));
      Call(kSetPosition, Regs{icon}.S(0, x).S(1, y).S(2, 0.0f));
    }
  }
  if (id == kBarMenu && s.round != s.bar) {
    SizeGroup(menu, "IdleCharacterGroup", s.round / s.bar, 0.0f);
    SizeGroup(menu, "ZoomBarGroup", s.round / s.bar, Ref<float>(menu + kMenuWidth));
  }
  if (id == kTaskMenu && s.tasks != s.bar) {
    // The list stands on the level bar: its lower end's distance from the window's bottom goes with the bar's size.
    const uint64_t root = Ptr(menu + kMenuRoot), foot = Element(menu, 0, 1);
    if (!root || !foot) return;
    const float above = Ref<float>(menu + kMenuHeight) - static_cast<float>(Measure(foot, 0x50));
    const float x = Ref<float>(root + 0x14), y = Ref<float>(root + 0x24);
    Call(kSetPosition, Regs{root}.S(0, x).S(1, std::round(y + above * (s.tasks - s.bar))).S(2, Ref<float>(root + 0x34)));
    Log("[hud] task list: its lower end is %.0f above the window's bottom at full size, moved by %.0f\n", above,
        Ref<float>(root + 0x24) - y);
  }
}

void InstallHud() { Hook(kTaskListSize, TaskListSizeHook); }

}  // namespace detail
}  // namespace mods
