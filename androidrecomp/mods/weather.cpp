// weather.cpp -- the weather sprite grid fix (local, 2026-11-30; moved from arc_boot.cpp 2026-12-02).
//
// Found in runs ow9 / ow10 / sp1, see CODE-MAP "Weather". PrecipitationInstance's update (0x10cd3ac) asks 0x10cd2e0
// for a grid of cols x rows covering the screen at the current zoom, and writes one position per cell into its
// BGSceneSpriteArrayNode with 0x115995c, which does not check the node's position vector (+0xd8 / +0xe0). The vector
// is sized once, when the effect is created, so a bigger window (or a further zoom-out) writes past its end into the
// next heap block -- in about half of runs a parsed HUD layout command, which crashes the HUD's next layout. A phone
// at a larger zoom-out would hit the same bug. The fix runs before the update: the same grid query, and the node's
// own grow routine (0x115976c, appends zeroed positions, the one the creating code uses) when the grid has more
// cells than the vector. ARC_WEATHER_FIX=0 turns it off.
//
// Since 2026-12-05 both game functions run from source (weather_src.cpp; ARC_SRC_WEATHER=0 gives the game's own
// back, check compares them), and the source update grows the node itself. One hook on the update covers every
// caller: 0x10cd3ac is in tools\direct_hooks.txt, so the four TimedPrecipitationInstance routines that call it
// directly (0x10cf36c, 0x10cf410, 0x10cf580, 0x10cf5f0) no longer need hooks of their own.

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

uint64_t GridAtZoom(uint64_t tile);

void WeatherGridHook(Hooked& h) {
  if (detail::WeatherUpdateSource(h, GridAtZoom)) return;  // from source; else grow here, then the game's own
  const uint64_t inst = h.X(0);
  const uint64_t vt = Ptr(inst);
  const uint64_t get_node = Ptr(vt ? vt + 0xc0 : 0);  // the instance's sprite node (0xfb3774: inst +0x50)
  const uint64_t info = Ptr(inst + 0xe0);
  const uint64_t tile = Ptr(info ? info + 0x110 : 0);  // tile size pair, 0x10cd2e0's argument
  if (get_node && tile) {
    const uint64_t node = CallAt(get_node, {inst}).x0;
    if (node && Readable(node + 0xd8, 24)) {
      // The same answer the update will get through GridForZoomHook (a Call here runs the game's function
      // directly, past the hook: run snb5 grew the node for 5 x 4 while the update wrote 10 x 7, and hung).
      const uint64_t grid = GridAtZoom(tile);
      const long long cols = static_cast<int32_t>(grid & 0xffffffff), rows = static_cast<int32_t>(grid >> 32);
      const long long cells = cols * rows;
      const uint64_t b = Ptr(node + 0xd8), e = Ptr(node + 0xe0);
      const long long have = e >= b ? static_cast<long long>((e - b) / 12) : 0;
      if (cells > have && cells < 100000) {
        Call(0x115976c, {node, static_cast<uint64_t>(cells - have)});
        const long long now = static_cast<long long>((Ptr(node + 0xe0) - Ptr(node + 0xd8)) / 12);
        static int said = 0;
        if (said < 8) {
          ++said;
          Log("[weather] sprite grid %lldx%lld: node %#llx grown from %lld to %lld positions\n", cols, rows,
              static_cast<unsigned long long>(node), have, now);
        }
      }
    }
  }
  h.Original();
}

// Weather covering a box when zoomed out (2026-12-04, Nick: the new Snow fly-by "is only showing over what i bet is a
// 1080p frame"; read from the code, confirmed run snb4). The grid query 0x10cd2e0(tile) returns
//   cols = screen width / (tile width x A x K x 0.6) + 1, rows the same with heights,
// where A x K is the art-tier scale (0xd70a60 on [0x1ae00f8], times the 0.25 at 0x1ad0ba8; 1 in practice) and 0.6 is
// the constant at 0x3fae1c (through slot 0x1abf418): the game's own minimum camera zoom. The update 0x10cd3ac lays
// the cells out tile x A x K apart, wrapped around the screen centre, in a node drawn with the town camera's zoom. So
// the grid is sized for a camera that never shows more than screen / 0.6 town units. The port's zoom limits go
// below 0.6; at 0.3 the 5 x 4 grid (4600 x 3040 units) is 1380 x 912 pixels in the middle of a 2560 x 1440 screen.
// The hook sizes the grid for the camera's real zoom when that is below the game's minimum; the update, the node's
// creation (0x10cd2ac) and the timed precipitation (0x10cf36c, raining donuts and confetti) all ask this function, and
// WeatherGridHook grows the node to match. ARC_WEATHER_ZOOM_GRID=0 turns it off.
bool ZoomGridOn() {
  static const bool on = !SettingOff("ARC_WEATHER_ZOOM_GRID");
  return on;
}

// A grid from 0x10cd2e0 for this tile, widened for the camera's zoom (the same answer however often it is applied).
uint64_t WidenForZoom(uint64_t tile, uint64_t grid) {
  if (!ZoomGridOn()) return grid;
  const uint64_t cam = detail::TownCamera();
  const float zoom = cam ? Get<float>(cam + 0x84) : 0.f;
  const float min_zoom = Get<float>(At(0x3fae1c), 0.6f);
  if (!tile || !(zoom > 0.05f && zoom < min_zoom)) return grid;
  const uint64_t tiers = Ptr(At(0x1ae00f8));  // made by the game's function when missing
  float tw = 0, th = 0, k = 0;
  if (!tiers || !Read(tile, &tw) || !Read(tile + 4, &th) || !Read(At(0x1ad0ba8), &k)) return grid;
  const float a = Call(0xd70a60, Regs{tiers, Call(0x13c867c).x0, 1}).s0;
  const uint64_t screen = Call(0xe19c38).x0;
  const float sw = static_cast<float>(static_cast<int32_t>(screen & 0xffffffff));
  const float sh = static_cast<float>(static_cast<int32_t>(screen >> 32));
  const float cw = tw * a * k * zoom, ch = th * a * k * zoom;
  if (!(cw > 1.f && ch > 1.f)) return grid;
  int64_t cols = static_cast<int64_t>(sw / cw + 1.f), rows = static_cast<int64_t>(sh / ch + 1.f);
  const int64_t was_cols = static_cast<int32_t>(grid & 0xffffffff), was_rows = static_cast<int32_t>(grid >> 32);
  if (cols < was_cols) cols = was_cols;
  if (rows < was_rows) rows = was_rows;
  if (cols > 64 || rows > 64) return grid;  // a bad read, not a camera
  static int said = 0;
  if ((cols != was_cols || rows != was_rows) && said < 4) {
    ++said;
    Log("[weather] grid for zoom %.2f (game minimum %.2f): %lldx%lld instead of %lldx%lld\n", zoom, min_zoom,
        static_cast<long long>(cols), static_cast<long long>(rows), static_cast<long long>(was_cols),
        static_cast<long long>(was_rows));
  }
  return (static_cast<uint64_t>(rows) << 32) | static_cast<uint32_t>(cols);
}

// What the node is grown for (WeatherGridHook) and what the game's callers get (GridForZoomHook) must be the same.
uint64_t GridAtZoom(uint64_t tile) { return WidenForZoom(tile, detail::WeatherGridValue(tile)); }

void GridForZoomHook(Hooked& h) {
  const uint64_t tile = h.X(0);
  if (!detail::WeatherGridSource(h)) h.Original();  // from source (weather_src.cpp) or the game's own
  h.SetX(0, WidenForZoom(tile, h.X(0)));
}

}  // namespace

namespace detail {

void InstallWeather() {
  if (SettingOff("ARC_WEATHER_FIX")) return;  // the zoom grid needs the node growth, so it goes with it
  Hook(0x10cd3ac, WeatherGridHook);
  Hook(0x10cd2e0, GridForZoomHook);  // also with the zoom grid off: the function itself runs from source
}

}  // namespace detail
}  // namespace mods
