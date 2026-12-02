// weather.cpp -- the weather sprite grid fix (local, 2026-11-30; moved from arc_boot.cpp 2026-12-02).
//
// Found in runs ow9 / ow10 / sp1, see CODE-MAP "Weather". PrecipitationInstance's update (0x10cd3ac) asks 0x10cd2e0
// for a grid of cols x rows covering the screen at the current zoom, and writes one position per cell into its
// BGSceneSpriteArrayNode with 0x115995c, which does not check the node's position vector (+0xd8 / +0xe0). The vector
// is sized once, when the effect is created, so a bigger window (or a further zoom-out) writes past its end into the
// next heap block -- in about half of runs a parsed HUD layout command, which crashes the HUD's next layout. A phone
// at a larger zoom-out would hit the same bug. The fix runs before the update: the same grid query, and the node's
// own grow routine (0x115976c, appends zeroed positions, the one the creating code uses) when the grid has more
// cells than the vector. Hooks on the update's vtable entries (PrecipitationInstance method 40,
// TimedPrecipitationInstance methods 34, 40, 46 and its state setter 0x10cf410, which call it directly).
// ARC_WEATHER_FIX=0 turns it off.

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

void WeatherGridHook(Hooked& h) {
  const uint64_t inst = h.X(0);
  const uint64_t vt = Ptr(inst);
  const uint64_t get_node = Ptr(vt ? vt + 0xc0 : 0);  // the instance's sprite node (0xfb3774: inst +0x50)
  const uint64_t info = Ptr(inst + 0xe0);
  const uint64_t tile = Ptr(info ? info + 0x110 : 0);  // tile size pair, 0x10cd2e0's argument
  if (get_node && tile) {
    const uint64_t node = CallAt(get_node, {inst}).x0;
    if (node && Readable(node + 0xd8, 24)) {
      const uint64_t grid = Call(0x10cd2e0, {tile}).x0;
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

}  // namespace

namespace detail {

void InstallWeather() {
  if (SettingOff("ARC_WEATHER_FIX")) return;
  for (const uint64_t at : {0x10cd3acull, 0x10cf5f0ull, 0x10cf36cull, 0x10cf580ull, 0x10cf410ull})
    Hook(at, WeatherGridHook);
}

}  // namespace detail
}  // namespace mods
