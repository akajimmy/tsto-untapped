// weather_src.cpp -- the game's weather sprite grid, rewritten as readable C++ (local, 2026-12-05; review
// docs\REVIEW-2026-12-04.md, reimplementation 2). Falling snow, rain, raining donuts and confetti are one small
// picture repeated over a grid of cells that covers the screen; two game functions do it:
//
//   0x10cd2e0  how many columns and rows the grid needs for the screen;
//   0x10cd3ac  every frame: where each cell goes, so the grid follows the camera (at the art scale) and wraps
//              around, which makes it look endless.
//
// Each must do exactly what the game's function did, with one intended difference: the game writes the cells'
// positions without looking at how many the sprite node can hold (it is sized once, when the effect starts), so a
// bigger screen or a deeper zoom-out wrote past the end. Here the node is grown first, with the game's own routine.
// The port's other change (a grid sized for the camera's zoom below the game's minimum) stays in weather.cpp.
//
// Written from the functions' instructions (tools\re.py fn). Float arithmetic is kept in the game's order, one
// operation at a time, so the results are the same bits.
//
// ARC_SRC_WEATHER: unset or 1, these run in place of the game's functions. 0, the game's own run. check, both run
// on every call and what they leave is compared; differences and totals go to the log ("[weather-src]").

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

constexpr uint64_t kOperatorNew = 0x19bdd80;     // operator new(size)                    (import stub)
constexpr uint64_t kScreenSize = 0xe19c38;       // () -> width in the low half, height in the high half
constexpr uint64_t kRenderer = 0x13c867c;        // () -> the renderer
constexpr uint64_t kArtTiersGlobal = 0x1ae00f8;  // the art tier object (made on first use, 8 bytes)
constexpr uint64_t kArtTiersCtor = 0xd70494;
constexpr uint64_t kArtScaleOf = 0xd70a60;       // (tiers, renderer, 1) -> s0: screen units per art unit
constexpr uint64_t kArtScaleFactor = 0x1ad0ba8;  // float: multiplied into the art scale (0.25 x 4 in practice)
constexpr uint64_t kMinimumZoom = 0x3fae1c;      // float 0.6: the game's own furthest zoom-out
constexpr uint64_t kCameraGlobal = 0x1adfb90;    // the town camera's owner (made on first use); camera at +0xb8
constexpr uint64_t kCameraCtor = 0x105a424;
constexpr uint64_t kScreenCentreInTown = 0xe1f548;  // (x8 = out 3 floats): the town point under the screen centre
constexpr uint64_t kTownToPan = 0x123fc5c;          // (camera, &out 2 floats, s0 = x, s1 = z): that point as a pan
constexpr uint64_t kGrowNode = 0x115976c;           // (node, count): appends zeroed positions

// ---- the precipitation instance and its sprite node (CODE-MAP "Weather sprite grid") ---------------------------------

constexpr uint64_t kGetNode = 0xc0;        // method: (instance) -> its sprite node, or 0
constexpr uint64_t kCentre = 0xa0;         // two ints: half the screen width and height
constexpr uint64_t kDirty = 0xcc;          // byte: cleared by the update
constexpr uint64_t kPlaced = 0xd0;         // byte: set by the update
constexpr uint64_t kInfo = 0xe0;           // -> the effect's description
constexpr uint64_t kInfoTile = 0x110;      //    -> two floats: the tile's width and height in art units
constexpr uint64_t kInfoPanFactor = 0x118; //    float: how much of the camera's pan the grid follows
constexpr uint64_t kPositionsBegin = 0xd8; // node: vector of 12-byte positions (x, y, z)
constexpr uint64_t kPositionsEnd = 0xe0;

Result Method(uint64_t object, uint64_t slot, Regs regs) { return CallAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs); }

// float -> int as the processor's fcvtzs does it: toward zero, out-of-range values clamp, not-a-number gives 0.
int32_t ToInt(float v) {
  if (!(v == v)) return 0;
  if (v >= 2147483648.0f) return INT32_MAX;
  if (v <= -2147483648.0f) return INT32_MIN;
  return static_cast<int32_t>(v);
}

// int x int as the processor's 32-bit mul does it (wraps).
int32_t Mul(int32_t a, int32_t b) { return static_cast<int32_t>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b)); }

float ArtScale() {
  uint64_t& tiers = Ref<uint64_t>(At(kArtTiersGlobal));
  if (!tiers) {
    const uint64_t made = Call(kOperatorNew, Regs{8}).x0;
    Call(kArtTiersCtor, Regs{made});
    tiers = made;
  }
  return Call(kArtScaleOf, Regs{tiers, Call(kRenderer).x0, 1}).s0;
}

uint64_t Camera() {
  uint64_t& owner = Ref<uint64_t>(At(kCameraGlobal));
  if (!owner) {
    const uint64_t made = Call(kOperatorNew, Regs{0x1b0}).x0;
    Call(kCameraCtor, Regs{made});
    owner = made;
  }
  return Ref<uint64_t>(owner + 0xb8);
}

uint64_t Pack(int32_t cols, int32_t rows) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(rows)) << 32) | static_cast<uint32_t>(cols);
}

// ---- 0x10cd2e0: the grid for the screen --------------------------------------------------------------------------------

// Columns in the low half, rows in the high half. A cell is the tile at the art scale, at the game's furthest
// zoom-out (0.6), where one screen shows the most town; one more column and row than fit, for the wrap.
uint64_t Grid(uint64_t tile) {
  const uint64_t screen = Call(kScreenSize).x0;
  const float art = ArtScale();
  if (!tile) return Pack(3, 3);
  float scale = art * Ref<float>(At(kMinimumZoom));
  scale = scale * Ref<float>(At(kArtScaleFactor));
  const float cell_w = scale * Ref<float>(tile);
  const float cell_h = scale * Ref<float>(tile + 4);
  float cols = static_cast<float>(static_cast<int32_t>(screen & 0xffffffff)) / cell_w;
  float rows = static_cast<float>(static_cast<int32_t>(screen >> 32)) / cell_h;
  rows = rows + 1.0f;
  cols = cols + 1.0f;
  return Pack(ToInt(cols), ToInt(rows));
}

// ---- 0x10cd3ac: where the cells go this frame -----------------------------------------------------------------------------

// A coordinate brought into low .. high by whole grid sizes, the way the game's two loops do it. The game's loops
// do not end when the grid size is 0 or less; that cannot draw anything either way, so here they stop.
float Wrap(float v, float low, float high, float size) {
  if (!(size > 0.0f)) return v;
  if (v < low) {
    do {
      v = v + size;
    } while (v < low);
  }
  while (v > high) v = v - size;
  return v;
}

long Positions(uint64_t node) {
  const uint64_t begin = Ref<uint64_t>(node + kPositionsBegin), end = Ref<uint64_t>(node + kPositionsEnd);
  return end >= begin ? static_cast<long>((end - begin) / 12) : 0;
}

// grid_for: the grid the update asks for (the game's call goes through the port's zoom widening; so does this).
// Returns the number of cells written.
int32_t Update(uint64_t instance, uint64_t (*grid_for)(uint64_t tile)) {
  const uint64_t node = Method(instance, kGetNode, Regs{instance}).x0;
  if (!node) return 0;
  Ref<uint8_t>(instance + kDirty) = 0;
  const float art = ArtScale();
  const uint64_t tile = Ref<uint64_t>(Ref<uint64_t>(instance + kInfo) + kInfoTile);
  const float factor = Ref<float>(At(kArtScaleFactor));
  const float tile_w = Ref<float>(tile), tile_h = Ref<float>(tile + 4);
  const uint64_t grid = grid_for(tile);
  const int32_t cols = static_cast<int32_t>(grid & 0xffffffff), rows = static_cast<int32_t>(grid >> 32);

  // The camera's pan, from the town point under the screen centre.
  float pan[2] = {0, 0};
  const uint64_t camera = Camera();
  const int32_t count = Mul(rows, cols);
  if (camera) {
    float centre[4] = {};
    Call(kScreenCentreInTown, Regs().X(8, Addr(centre)));
    Regs regs{camera, Addr(pan)};
    regs.S(0, centre[0]).S(1, centre[2]);
    Call(kTownToPan, regs);
  }

  // The node sits at the middle of the screen.
  const uint64_t screen = Call(kScreenSize).x0;
  const int32_t half_w = ToInt(static_cast<float>(static_cast<int32_t>(screen & 0xffffffff)) * 0.5f);
  const int32_t half_h = ToInt(static_cast<float>(static_cast<int32_t>(screen >> 32)) * 0.5f);
  const float pan_factor = Ref<float>(Ref<uint64_t>(instance + kInfo) + kInfoPanFactor);
  Ref<uint8_t>(instance + kPlaced) = 1;
  Ref<uint64_t>(instance + kCentre) = Pack(half_w, half_h);
  if (count < 1) return 0;

  const float scale = art * factor;
  const float pan_x = pan[0] * pan_factor;
  const float pan_y = pan[1] * pan_factor;
  const int32_t cell_w = ToInt(scale * tile_w);
  const int32_t cell_h = ToInt(scale * tile_h);
  const float grid_w = static_cast<float>(Mul(cols, cell_w));
  const float grid_h = static_cast<float>(Mul(rows, cell_h));
  const float half_cell_w = static_cast<float>(cell_w) * 0.5f;
  const float half_cell_h = static_cast<float>(cell_h) * 0.5f;
  const float left = grid_w * -0.5f, right = grid_w * 0.5f;
  const float top = grid_h * -0.5f, bottom = grid_h * 0.5f;

  // The intended difference from the game: room for every cell before any is written.
  const long have = Positions(node);
  if (count > have && count < 100000) {
    Call(kGrowNode, Regs{node, static_cast<uint64_t>(count - have)});
    static int said = 0;
    if (said < 8) {
      ++said;
      Log("[weather] sprite grid %dx%d: node %#llx grown from %ld to %ld positions\n", cols, rows,
          static_cast<unsigned long long>(node), have, Positions(node));
    }
  }
  const long room = Positions(node);
  float* positions = reinterpret_cast<float*>(Ref<uint64_t>(node + kPositionsBegin));
  for (int32_t i = 0; i < count && i < room; ++i) {
    const int32_t row = cols ? i / cols : 0;
    const int32_t col = i - Mul(row, cols);
    float x = pan_x + static_cast<float>(Mul(col, cell_w));
    x = Wrap(x, left, right, grid_w);
    float y = pan_y + static_cast<float>(Mul(row, cell_h));
    y = Wrap(y, top, bottom, grid_h);
    positions[i * 3 + 0] = x - half_cell_w;
    positions[i * 3 + 1] = half_cell_h - y;
    positions[i * 3 + 2] = 0.0f;
  }
  return count;
}

// ---- modes and the check ---------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's functions, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_WEATHER");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[weather-src] the weather grid routines 0x10cd2e0, 0x10cd3ac run %s\n",
          mode == 1 ? "from source" : "checked: source and the game's, compared");
  }
  return mode;
}

struct Stats {
  long grids = 0, updates = 0, cells = 0, no_node = 0, different = 0;
} g_stats;

void Different(const char* what, const char* text) {
  ++g_stats.different;
  if (g_stats.different <= 40) Log("[weather-src] DIFFERENT %s frame %ld: %s\n", what, FrameNumber(), text);
}

void Report() {
  Log("[weather-src] check: %ld grid sizes, %ld updates (%ld cells, %ld with no node), %ld different\n", g_stats.grids,
      g_stats.updates, g_stats.cells, g_stats.no_node, g_stats.different);
}

}  // namespace

// The grid the game's function gives for a tile, from source or (mode 0) from the game's own function.
uint64_t WeatherGridValue(uint64_t tile) { return Mode() == 0 ? Call(0x10cd2e0, Regs{tile}).x0 : Grid(tile); }

// 0x10cd2e0 (hooked in weather.cpp). False: the caller runs the game's.
bool WeatherGridSource(Hooked& h) {
  const int mode = Mode();
  if (mode == 0) return false;
  const uint64_t tile = h.X(0);
  const uint64_t mine = Grid(tile);
  if (mode == 2) {
    h.Original();
    ++g_stats.grids;
    if (h.X(0) != mine) {
      char text[120];
      std::snprintf(text, sizeof text, "mine %dx%d game %dx%d", static_cast<int32_t>(mine & 0xffffffff),
                    static_cast<int32_t>(mine >> 32), static_cast<int32_t>(h.X(0) & 0xffffffff),
                    static_cast<int32_t>(h.X(0) >> 32));
      Different("grid size", text);
    }
  }
  h.SetX(0, mine);
  return true;
}

// 0x10cd3ac (hooked in weather.cpp). False: the caller runs the game's (after growing the node itself).
bool WeatherUpdateSource(Hooked& h, uint64_t (*grid_for)(uint64_t tile)) {
  const int mode = Mode();
  if (mode == 0) return false;
  const uint64_t instance = h.X(0);
  const int32_t count = Update(instance, grid_for);
  if (mode == 1) return true;

  // Both write every cell from scratch, so the game's run after the source's starts from nothing the source left.
  const uint64_t node = Method(instance, kGetNode, Regs{instance}).x0;
  std::vector<uint8_t> mine;
  uint64_t centre = 0;
  uint8_t dirty = 0, placed = 0;
  if (node) {
    const long cells = count < Positions(node) ? count : Positions(node);
    mine.assign(reinterpret_cast<const uint8_t*>(Ref<uint64_t>(node + kPositionsBegin)),
                reinterpret_cast<const uint8_t*>(Ref<uint64_t>(node + kPositionsBegin)) + cells * 12);
    centre = Ref<uint64_t>(instance + kCentre);
    dirty = Ref<uint8_t>(instance + kDirty);
    placed = Ref<uint8_t>(instance + kPlaced);
  }
  h.Original();
  ++g_stats.updates;
  if (!node) {
    ++g_stats.no_node;
  } else {
    g_stats.cells += static_cast<long>(mine.size() / 12);
    char text[200];
    const uint8_t* game = reinterpret_cast<const uint8_t*>(Ref<uint64_t>(node + kPositionsBegin));
    for (size_t i = 0; i + 12 <= mine.size(); i += 12) {
      if (std::memcmp(mine.data() + i, game + i, 12) == 0) continue;
      float a[3], b[3];
      std::memcpy(a, mine.data() + i, 12);
      std::memcpy(b, game + i, 12);
      std::snprintf(text, sizeof text, "instance %llx cell %zu of %d: mine %g,%g,%g game %g,%g,%g",
                    static_cast<unsigned long long>(instance), i / 12, count, static_cast<double>(a[0]),
                    static_cast<double>(a[1]), static_cast<double>(a[2]), static_cast<double>(b[0]),
                    static_cast<double>(b[1]), static_cast<double>(b[2]));
      Different("cell position", text);
      break;
    }
    if (centre != Ref<uint64_t>(instance + kCentre) || dirty != Ref<uint8_t>(instance + kDirty) ||
        placed != Ref<uint8_t>(instance + kPlaced)) {
      std::snprintf(text, sizeof text, "instance %llx centre or flags", static_cast<unsigned long long>(instance));
      Different("instance fields", text);
    }
  }
  if (g_stats.updates % 300 == 0) Report();
  return true;
}

}  // namespace mods::detail
