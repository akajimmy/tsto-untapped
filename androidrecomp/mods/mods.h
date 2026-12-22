// mods.h -- what the host (arc_boot on the PC) calls in the game mods (local, 2026-12-02; BACKLOG "portable mod
// layer"). The mods reach the game only through game.h; the host gives them its input and takes back what its
// window needs to know. Inputs a phone does not have (wheel notches, keys) arrive as plain numbers, so the mod that
// acts on them is game code an Android build could drive from its own gestures.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace mods {

// Once, after game.h is bound and before the game's first frame: hooks the game functions the mods change. Each mod
// reads its own settings here (see the mod's file for its ARC_ names).
void Install();

// The version pin (2026-12-04). Every address in the mods, in the host's overrides and in CODE-MAP belongs to one
// build of the game library. Given the SHA-256 of the library file (lower-case hex): the name of the known copy
// it is, or nullptr for a file the mods were not written for.
const char* KnownLibrary(const char* sha256_hex);

// What the host collected for this frame.
struct FrameIn {
  long frame = 0;          // frames drawn since start
  int zoom_notches = 0;    // wheel notches over the town since last frame (+ zooms in)
  int store_notches = 0;   // wheel notches over the open store since last frame (+ towards earlier cards)
  int store_x = 0;         // where the mouse was for the last of them, in pixels across the window
  int pan_x = 0, pan_y = 0;  // a held pan direction, -1 / 0 / 1 each (WASD, arrow keys, or a test's pan=)
  int mouse_x = -1, mouse_y = -1;  // where the mouse is over the window, -1 when it is not (or a test's hover=)
};

// What the host's window needs for the next frame.
struct FrameOut {
  bool town = false;        // the town is what is on screen: the wheel zooms
  bool store_open = false;  // the store is open: the wheel scrolls its cards
  bool friend_map = false;  // the friends map is what is on screen: the wheel drags across, not down
  int zoom_limit = 0;       // -1 the zoom is at its zoom-out limit, 1 at its zoom-in limit, 0 neither
  std::vector<std::array<int, 4>> scroll_areas;  // x0, y0, x1, y1: lists inside the town where the wheel scrolls
};

// Every frame, after the game's frame. False when a game call failed (the host has reported it; stop the run).
bool Frame(const FrameIn& in, FrameOut* out);

// ---- for the host's resize handling ---------------------------------------------------------------------------------

// Re-show the open store page in place at the new size, through the game's own tab switch (store menu = menu 91).
// *reshown: whether it did. False when a game call failed.
bool StoreReshow(uint64_t store_menu, bool* reshown);
// The window changed size with a character's job list open: the game builds it again (joblist.cpp). False: none open.
bool JobListResized();
// Ask the game to rebuild a selected building's panel (menu 19) on its next frame. False when no building state is
// known.
bool RequestBuildingPanelRefresh();

// ---- for the host's exit --------------------------------------------------------------------------------------------

// Make the game save and upload the town on its next frame instead of when its timers run out. False when the land
// session is not known yet or its saving is not armed (byte +0xb05), in which case the game will not save.
bool SaveNow();

// ---- for the host's mouse path (ARC_MOUSE_UI) ------------------------------------------------------------------------

// One floating indicator's tap button (rent ready, quest marks, job done, dropped rewards) and its screen box.
struct IndicatorButton {
  uint64_t button = 0;  // the BGMenuButton child (the tap area)
  uint64_t item = 0;    // the IndicatorItem
  int type = 0;         // item +0x164 (1 quest-giver bubble, 43 job done, 44 quest mark, 5 / 7 dropped rewards)
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // the game's own tap box (the button through its world matrix)
  // The icon: the union of the item's drawn picture children (flags & 0x8). icon false when it has none (dropped
  // rewards are drawn elsewhere); then the mouse uses the game's box.
  bool icon = false;
  float ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
  int pictures = 0;     // how many picture children went into the icon box
  // The mouse's hit box: the icon plus margins, by default 50 % of its size on every side (ARC_INDICATOR_HIT_MARGINS,
  // Nick 2026-12-02). Equals the game's box when there is no icon.
  float hx0 = 0, hy0 = 0, hx1 = 0, hy1 = 0;
  bool drawn = false;   // item and button drawable bytes both 1
  // Raw numbers for checking the box (2026-12-02): item a, d, tx, ty; button a, d, tx, ty; world matrix used (1/0),
  // its a, d, -, tx, ty; button size w, h.
  float raw[16] = {};
};
// Every indicator's tap button as of the last game frame.
void IndicatorButtons(std::vector<IndicatorButton>* out);

// A mouse drag that started at (x, y), window pixels: true when that is on the open store's rows or scrollbar, with no
// popup over them. The store then follows StoreDragTo until StoreDragEnd, and the game gets no touch for it.
bool StoreDragStart(int x, int y);
void StoreDragTo(int y);
void StoreDragEnd();

// ---- for test tooling -----------------------------------------------------------------------------------------------

// A store main-page element by its name-list index (StoreMenusNameList.txt), or 0.
uint64_t StoreElement(uint64_t store_menu, int index);

// True once after one of the HUD's sizes changed: lay the HUD out again. hud.cpp
bool HudSizesChanged();

// How much larger than the window a menu is laid out to fit into it (1: as it is). title.cpp
float SmallWindowScale(int menu_id, int width, int height);
// The same screen's background picture, when its area grows or shrinks by these two ratios (mods\title.cpp).
void StretchMenuBackground(int menu_id, uint64_t root, float width_ratio, float height_ratio);

}  // namespace mods
