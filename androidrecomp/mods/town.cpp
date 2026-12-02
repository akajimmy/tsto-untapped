// town.cpp -- the town as the other mods and the host see it (local; moved from arc_boot.cpp 2026-12-02).

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <vector>

#include "game.h"
#include "mods.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// GameState_BuildingSelected (vtable 0x19ed378) as last seen by its update (method 7, 0x805a04, called through the
// vtable): the resize code sets its refresh byte (+0x2d5) when the building panel is up (2026-12-01).
std::atomic<uint64_t> g_building_state{0};
void BuildingStateUpdateHook(Hooked& h) {
  g_building_state.store(h.X(0));
  h.Original();
}

// WholeLandSession (singleton class 11BGSingletonI16WholeLandSessionE; method 5 0xdd66d0 is its per-frame update,
// 2026-12-01). The update counts down two save timers by the frame time -- +0xf58 and +0xf5c (floats) -- and when
// one reaches 0 (with the byte +0xb05 set) it posts that save to the save worker (0xdcbfcc for +0xf58, 0xdcc138 /
// 0xdcc348 for +0xf5c); one is the local save, the other the server upload ("Server save on thread!"). Project
// Springfield's config sets ServerSaveInterval 1000 (s), so between uploads progress exists only on the PC, and
// the port's exit (which waited 15 s for a timed upload) closed without one: Nick lost 7 minutes of play on
// switching folders (2026-12-01). At exit SaveNow sets both timers to 0, so the game's own update does its own
// local save and server upload on the next frame, the way a timer would.
std::atomic<uint64_t> g_land_session{0};
void LandSessionUpdateHook(Hooked& h) {
  g_land_session.store(h.X(0));
  h.Original();
}

// The screen area a menu draws (2026-12-02): the union of its drawn pictures and buttons (type flags +0xb0 0x8 /
// 0x24, drawable +0xd1, screen x / y +0x14 / +0x24, width / height as ints +0xb8 / +0xbc), found through the element
// tree (root menu +0x10, children list at +0xe0: begin, end). A button's own pictures (+0x138) hold offsets inside
// it and are not walked. False when nothing is drawn.
bool MenuDrawnArea(uint64_t menu, std::array<int, 4>* out) {
  const uint64_t base = Base();
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), n = 0;
  // Positions are relative to the parent container (run wl3: menu 19's raw values fell outside its panel), so the
  // walk adds them up.
  std::function<void(uint64_t, int, float, float)> walk = [&](uint64_t node, int depth, float px, float py) {
    uint64_t vt = 0;
    if (depth > 20 || !Read(node, &vt) || vt < base + 0x1900000 || vt > base + 0x1b10000) return;
    if (!Readable(node, 0xe8)) return;
    const uint32_t flags = Ref<uint32_t>(node + 0xb0);
    const uint8_t drawn = Ref<uint8_t>(node + 0xd1);
    const float ax = px + Ref<float>(node + 0x14), ay = py + Ref<float>(node + 0x24);
    if (!drawn && depth > 0) return;  // a hidden container hides what is in it
    if ((flags == 0x8 || flags == 0x24) && drawn) {
      const float x = ax, y = ay;
      const int w = Ref<int32_t>(node + 0xb8), h = Ref<int32_t>(node + 0xbc);
      if (w > 0 && h > 0 && w < 4000 && h < 4000 && x > -4000 && x < 8000 && y > -4000 && y < 8000) {
        x0 = std::min(x0, static_cast<int>(x));
        y0 = std::min(y0, static_cast<int>(y));
        x1 = std::max(x1, static_cast<int>(x) + w);
        y1 = std::max(y1, static_cast<int>(y) + h);
        ++n;
      }
    }
    uint64_t list = 0, b = 0, e = 0;
    if (!Read(node + 0xe0, &list) || !list || !Read(list, &b) || !Read(list + 8, &e)) return;
    if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return;
    for (uint64_t p = b; p < e; p += 8) {
      uint64_t child = 0;
      if (Read(p, &child)) walk(child, depth + 1, ax, ay);
    }
  };
  uint64_t root = 0;
  if (Read(menu + 0x10, &root)) walk(root, 0, 0.0f, 0.0f);
  if (!n) return false;
  *out = {x0, y0, x1, y1};
  return true;
}

}  // namespace

namespace detail {

void InstallTown() {
  Hook(0x805a04, BuildingStateUpdateHook);
  Hook(0xdd66d0, LandSessionUpdateHook);
}

// Wheel mode (2026-11-30): zoom (a two-finger pinch) when the town is what is on screen -- the MenuManager shows only
// HUD-family menus -- otherwise scroll, which menus with lists need.
bool TownShowing(uint64_t mgr) {
  bool hud = false, other = false;
  for (int id = 0; id < kMenuCount && !other; ++id) {
    const uint64_t menu = Menu(mgr, id);
    if (!menu || !Ref<uint8_t>(menu + 0xa5)) continue;
    // Also the town's own panels (2026-12-01, Nick: in move mode the wheel panned instead of zooming): 19,
    // eMenu_Status (a selected building's or character's panel), and 7, eMenu_PlaceLand (placing a land
    // expansion). The town is still what is on screen with these up.
    // And (2026-12-01 late, Nick: no wheel zoom in move mode or in the friend town; menus from his log): move mode
    // (GameState_Rearrange) shows 5 eMenu_Decoration, 123 eMenu_TipText and, with a building picked up, 6
    // eMenu_ReorganizeOptions; a friend's town (FriendState) shows 4 eMenu_FriendHUD.
    const bool hud_family = id == 2 || id == 3 || id == 24 || id == 25 || id == 71 || id == 75 || id == 19 ||
                            id == 7 || id == 4 || id == 5 || id == 6 || id == 123;
    (hud_family ? hud : other) = true;
  }
  return hud && !other;
}

// Lists inside the town's own panels (2026-12-02, Nick: the wheel must scroll the task list and a character's list
// of jobs). The task sidebar (menu 3, CustomHUDSidebar) and a selected character's or building's panel (menu 19,
// eMenu_Status) count as town for the zoom; over them the wheel scrolls (the window's drag, as in every other list).
// Their areas are measured each frame from what they draw. mgr 0: not in town, no areas.
void ListAreas(uint64_t mgr, std::vector<std::array<int, 4>>* areas) {
  areas->clear();
  if (mgr) {
    for (int id : {3, 19}) {
      const uint64_t menu = Menu(mgr, id);
      if (!menu || !Ref<uint8_t>(menu + 0xa5)) continue;
      std::array<int, 4> r;
      if (MenuDrawnArea(menu, &r)) areas->push_back(r);
    }
  }
  static std::vector<std::array<int, 4>> last_areas{{-1, -1, -1, -1}};
  if (*areas != last_areas) {
    last_areas = *areas;
    static int said = 0;
    if (said++ < 60) {
      Log("[wheel] list areas:");
      for (const auto& a : *areas) Log(" %d,%d-%d,%d", a[0], a[1], a[2], a[3]);
      Log("%s\n", areas->empty() ? " none" : "");
    }
  }
}

}  // namespace detail

// The building panel (menu 19) after a resize (2026-12-01; run rz4): hiding and re-showing it from outside crashed
// the next frame. The game's own refresh: when GameState_BuildingSelected's byte +0x2d5 is set, its update (method
// 7, 0x805a04) closes any popup (0xbc31a0) and calls the panel builder 0x801f30(state, mode +0x2b4), which hides
// menu 19, rebuilds the rows and shows it again, at the new size.
bool RequestBuildingPanelRefresh() {
  const uint64_t st = g_building_state.load();
  uint64_t svt = 0;
  if (st && Readable(st, 0x2d8)) svt = Ref<uint64_t>(st);
  if (svt != At(0x19ed378)) return false;
  Ref<uint8_t>(st + 0x2d5) = 1;
  return true;
}

bool SaveNow() {
  const uint64_t s = g_land_session.load();
  if (!s || !Readable(s + 0xb00, 0x70)) return false;
  float& t1 = Ref<float>(s + 0xf58);
  float& t2 = Ref<float>(s + 0xf5c);
  const uint8_t armed = Ref<uint8_t>(s + 0xb05);
  Log("[save] exit: save timers %.1f s and %.1f s (armed %u) set to 0\n", t1, t2, armed);
  t1 = 0.f;
  t2 = 0.f;
  return true;
}

}  // namespace mods
