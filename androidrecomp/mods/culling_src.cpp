// culling_src.cpp -- the game's three culling routines, rewritten as readable C++ (local, 2026-12-05; review
// docs\REVIEW-2026-12-04.md, reimplementation 3). Each must do exactly what the game's function did; the port's own
// changes (the wider cull range, the always-yes on-screen answer, the logs) stay in camera.cpp, around these.
//
//   0x71b8f0   the screen diagonal in town units, squared, cached in a global: how far from the screen centre
//              anything can be and still be on screen. Everything below compares against it.
//   0x10544e4  is a town object's box on screen? Four corners of the box, widened by half its size, projected.
//   0x11dac8c  one building's visibility: its distance from the screen centre against the diagonal, then hide or
//              show, the distance copied to the building's parts, and one flag.
//
// Written from the functions' instructions (tools\re.py fn). Float arithmetic is kept in the game's order, one
// operation at a time, so the results are the same bits. The distance helpers (0x11dae00, 0x115fbc0), the
// projections and the objects' own methods are still the game's, called from here.
//
// ARC_SRC_CULL: unset or 1, these run in place of the game's functions. 0, the game's own run. check, both run on
// every call and what they leave is compared; differences and totals go to the log ("[cull-src]").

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

constexpr uint64_t kOperatorNew = 0x19bdd80;      // operator new(size)                    (import stub)
constexpr uint64_t kRenderer = 0x13c867c;         // () -> the renderer: ints +0x60 and +0x64 are the screen size
constexpr uint64_t kCameraGlobal = 0x1adfb90;     // the town camera's owner (made on first use, 0x1b0 bytes)
constexpr uint64_t kCameraCtor = 0x105a424;
constexpr uint64_t kScreenToWorld = 0x105d7e0;    // (x8 = out 3 floats, camera owner, &screen point)
constexpr uint64_t kWorldToScreen = 0x105d7fc;    // (x8 = out 2 floats, camera owner, &world point)
constexpr uint64_t kDiagonalSquared = 0x1adfb88;  // float: the cached diagonal, squared
constexpr uint64_t kScreenGlobal = 0x1b009f0;     // -> object with the screen height (+0x5c) and width (+0x60)
constexpr uint64_t kCullPointGlobal = 0x1adfbb0;  // -> the visibility manager; floats +0, +4: town point at the centre
constexpr uint64_t kDistanceTenth = 0x1af8fc0;    // byte: when set, distances count a tenth
constexpr uint64_t kBuildingBoxDistance = 0x11dae00;  // (building, cull point) -> s0; rewrites the box +0x17c
constexpr uint64_t kPointBoxDistance = 0x115fbc0;     // (cull point, &box) -> s0: squared distance to the footprint
constexpr uint64_t kBuildingPart = 0xeede04;          // (building, index) -> part
constexpr uint64_t kBuildingSpecial = 0x11e1520;      // (building) -> bit 0: wanted for flag 0x1000000

constexpr float kDiagonalFallback = 750000.0f;  // used while the diagonal is still 0 (bits 0x49371b00)

// ---- the building (CODE-MAP "Building culling") ----------------------------------------------------------------------

constexpr uint64_t kBox = 0x17c;        // 6 floats: its box in town units, written by kBuildingBoxDistance
constexpr uint64_t kFlags = 0x1d0;      // 64 bits: the bits below
constexpr uint64_t kParent = 0x1e0;     // non-zero: part of another building, which does this for it
constexpr uint64_t kDistance = 0x26c;   // float: squared distance from the screen centre (also the art priority)
constexpr uint64_t kPartsBegin = 0x288; // vector of 16-byte entries, the part at +8 of each
constexpr uint64_t kPartsEnd = 0x290;

constexpr uint64_t kFlagBoxFresh = 0x10;         // the box was just rewritten
constexpr uint64_t kFlagNoSpecial = 0x200;       // skips kBuildingSpecial
constexpr uint64_t kFlagSpecial = 0x1000000;

// The building's methods used here (vtable offsets).
constexpr uint64_t kHide = 0x1e8;
constexpr uint64_t kShow = 0x1f0;
constexpr uint64_t kHasParts = 0x210;   // (building) -> bit 0

// ---- the town object of the on-screen test ---------------------------------------------------------------------------

constexpr uint64_t kObjectLink = 0x1d0;       // -> something with a pointer at +0x40 ...
constexpr uint64_t kLinkTarget = 0x40;        // ... to an object whose byte +0x1d1 bit 0 means "always on screen"
constexpr uint64_t kAlwaysOnScreen = 0x1d1;

Result Method(uint64_t object, uint64_t slot, Regs regs) {
  // The hide always through the runtime's hooks: mods\town.cpp's sprite guard is on it. The show too with the sprite
  // probe on (tests), so the probe sees it.
  static const bool probe = SettingIs("ARC_SPRITE_PROBE", '1');
  const uint64_t fn = Ref<uint64_t>(Ref<uint64_t>(object) + slot);
  return probe || slot == kHide ? CallHookedAt(fn, regs) : CallAt(fn, regs);
}

// The camera owner; the game makes it wherever it is first needed.
uint64_t Camera() {
  uint64_t& slot = Ref<uint64_t>(At(kCameraGlobal));
  if (!slot) {
    const uint64_t made = Call(kOperatorNew, Regs{0x1b0}).x0;
    Call(kCameraCtor, Regs{made});
    slot = made;
  }
  return slot;
}

struct Vec2 {
  float x = 0, y = 0;
};
struct Vec3 {
  float x = 0, y = 0, z = 0;
};

Vec3 ScreenToWorld(Vec2 screen) {
  float out[4] = {};
  float in[2] = {screen.x, screen.y};
  Call(kScreenToWorld, Regs{Camera(), Addr(in)}.X(8, Addr(out)));
  return {out[0], out[1], out[2]};
}

Vec2 WorldToScreen(Vec3 world) {
  float out[4] = {};
  float in[3] = {world.x, world.y, world.z};
  Call(kWorldToScreen, Regs{Camera(), Addr(in)}.X(8, Addr(out)));
  return {out[0], out[1]};
}

// ---- 0x71b8f0: the screen diagonal ------------------------------------------------------------------------------------

// The town points under the screen's corner (0, 0) and its opposite corner, and the squared distance between them.
float DiagonalSquared() {
  const uint64_t renderer = Call(kRenderer).x0;
  Vec2 far_corner;
  far_corner.x = static_cast<float>(Ref<int32_t>(renderer + 0x60));
  far_corner.y = static_cast<float>(Ref<int32_t>(renderer + 0x64));
  const Vec3 a = ScreenToWorld(Vec2{});
  const Vec3 b = ScreenToWorld(far_corner);
  float dx = a.x - b.x;
  float dy = a.y - b.y;
  float dz = a.z - b.z;
  dx = dx * dx;
  dy = dy * dy;
  dz = dz * dz;
  float sum = dx + dy;
  sum = sum + dz;
  return sum;
}

// 0x71b9c0: the cached value, computed first if it is still 0, and a fixed number if it stays 0.
float DiagonalLimit() {
  float& cached = Ref<float>(At(kDiagonalSquared));
  if (cached != 0.0f) return cached;
  cached = DiagonalSquared();
  if (cached != 0.0f) return cached;
  return kDiagonalFallback;
}

// ---- 0x10544e4: is the box on screen? ---------------------------------------------------------------------------------

// box: min x, y, z then max x, y, z. The box is widened by half its size on each side. Four of its corners are
// projected, one per screen edge: the test fails when a corner is above the top, below the bottom, left of the
// left edge or right of the right edge (each corner is the one that would be last to leave by that edge).
bool BoxOnScreen(uint64_t object, uint64_t box_at) {
  const uint64_t link = Ref<uint64_t>(object + kObjectLink);
  if (link) {
    const uint64_t target = Ref<uint64_t>(link + kLinkTarget);
    if (target && (Ref<uint8_t>(target + kAlwaysOnScreen) & 1)) return true;
  }
  const float* box = reinterpret_cast<const float*>(box_at);
  const float min_x = box[0], min_y = box[1], min_z = box[2], max_x = box[3], max_y = box[4], max_z = box[5];
  const float half_x = (max_x - min_x) * 0.5f;
  const float half_y = (max_y - min_y) * 0.5f;
  const float half_z = (max_z - min_z) * 0.5f;
  const float low_x = min_x - half_x;
  const float low_y = min_y - half_y;
  const float low_z = min_z - half_z;
  const float high_x = max_x + half_x;
  const float high_z = max_z + half_z;

  const Vec2 top = WorldToScreen(Vec3{low_x, low_y, high_z});
  if (top.y < 0.0f) return false;

  float height = max_y + half_y;
  height = height - low_y;
  const Vec2 bottom = WorldToScreen(Vec3{high_x + 0.0f, low_y + height, low_z + 0.0f});
  const uint64_t screen = Ref<uint64_t>(At(kScreenGlobal));
  if (bottom.y > static_cast<float>(Ref<uint32_t>(screen + 0x5c))) return false;

  const Vec2 left = WorldToScreen(Vec3{high_x, low_y, high_z});
  if (left.x < 0.0f) return false;

  const Vec2 right = WorldToScreen(Vec3{low_x, low_y, low_z});
  // Re-read: the game loads the screen object again here.
  const uint64_t screen2 = Ref<uint64_t>(At(kScreenGlobal));
  return !(right.x > static_cast<float>(Ref<uint32_t>(screen2 + 0x60)));
}

// ---- 0x11dac8c: one building's visibility ------------------------------------------------------------------------------

// What a dry run would have done, for the check.
struct BuildingDry {
  bool skipped = false;  // part of another building: nothing but the last flag
  int verdict = 0;       // 1 hide, 2 show
  float distance = 0;    // what goes to +0x26c
};

float Scaled(float distance) { return Ref<uint8_t>(At(kDistanceTenth)) == 0 ? distance : distance / 10.0f; }

void BuildingVisibility(uint64_t building, BuildingDry* dry) {
  const float limit = DiagonalLimit();
  const uint64_t cull_point = Ref<uint64_t>(At(kCullPointGlobal));
  if (Ref<uint64_t>(building + kParent) == 0) {
    // A first, cheap distance (it also rewrites the building's box). Past the limit: hidden, and that is all.
    const float rough = Scaled(Call(kBuildingBoxDistance, Regs{building, cull_point}).s0);
    if (rough > limit) {
      if (dry) {
        dry->verdict = 1;
        dry->distance = rough;
      } else {
        Method(building, kHide, Regs{building});
        Ref<float>(building + kDistance) = rough;
      }
    } else {
      // Within the limit: the exact distance from the centre to the footprint decides.
      if (!(Ref<uint64_t>(building + kFlags) & kFlagBoxFresh)) Call(kBuildingBoxDistance, Regs{building, cull_point});
      Ref<uint64_t>(building + kFlags) &= ~kFlagBoxFresh;
      const float exact = Call(kPointBoxDistance, Regs{cull_point, building + kBox}).s0;
      const bool hide = Scaled(exact) > limit;
      if (dry) {
        dry->verdict = hide ? 1 : 2;
        dry->distance = exact;
      } else {
        Ref<float>(building + kDistance) = exact;
        Method(building, hide ? kHide : kShow, Regs{building});
      }
    }
    if (dry) return;  // the parts and the flag depend on what hide and show did
    // A building made of parts gives each part its distance (the art loader's priority).
    if (Method(building, kHasParts, Regs{building}).x0 & 1) {
      auto parts = [&] {
        return static_cast<uint32_t>((Ref<uint64_t>(building + kPartsEnd) - Ref<uint64_t>(building + kPartsBegin)) >> 4);
      };
      if (parts() != 0) {
        uint32_t i = 0;
        do {
          const uint64_t part = Call(kBuildingPart, Regs{building, i}).x0;
          ++i;
          Ref<float>(part + kDistance) = Ref<float>(building + kDistance);
        } while (i < parts());
      }
    }
  } else if (dry) {
    dry->skipped = true;
    return;
  }
  uint64_t flags = Ref<uint64_t>(building + kFlags);
  if (!(flags & kFlagNoSpecial)) {
    const bool special = (Call(kBuildingSpecial, Regs{building}).x0 & 1) != 0;
    flags = Ref<uint64_t>(building + kFlags);
    if (special) flags |= kFlagSpecial;
    else flags &= ~kFlagSpecial;
  } else {
    flags &= ~kFlagSpecial;
  }
  Ref<uint64_t>(building + kFlags) = flags;
}

// ---- modes and the check ---------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's functions, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_CULL");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[cull-src] the culling routines 0x71b8f0, 0x10544e4, 0x11dac8c run %s\n",
          mode == 1 ? "from source" : "checked: source and the game's, compared");
  }
  return mode;
}

struct Stats {
  long diagonals = 0, boxes = 0, boxes_yes = 0, boxes_always = 0, buildings = 0, hidden = 0, shown = 0, skipped = 0;
  long different = 0;
  long reported_at = 0;
} g_stats;

void Different(const char* what, const char* text) {
  ++g_stats.different;
  if (g_stats.different <= 40) Log("[cull-src] DIFFERENT %s frame %ld: %s\n", what, FrameNumber(), text);
}

uint32_t Bits(float v) {
  uint32_t b;
  std::memcpy(&b, &v, 4);
  return b;
}

}  // namespace

// For camera.cpp RecacheDiagonal, which runs once a second: the totals, when they have grown.
void CullSourceReport() {
  if (Mode() != 2) return;
  const long total = g_stats.diagonals + g_stats.boxes + g_stats.buildings;
  if (total == g_stats.reported_at) return;
  g_stats.reported_at = total;
  Log("[cull-src] check: %ld diagonals, %ld on-screen tests (%ld yes, %ld always), %ld building checks (%ld hidden, "
      "%ld shown, %ld parts skipped), %ld different\n",
      g_stats.diagonals, g_stats.boxes, g_stats.boxes_yes, g_stats.boxes_always, g_stats.buildings, g_stats.hidden,
      g_stats.shown, g_stats.skipped, g_stats.different);
}

// 0x71b8f0, called by the port itself (camera.cpp RecacheDiagonal). False: the caller runs the game's.
bool CullDiagonalSource() {
  const int mode = Mode();
  if (mode == 0) return false;
  const float mine = DiagonalSquared();
  if (mode == 1) {
    Ref<float>(At(kDiagonalSquared)) = mine;
    return true;
  }
  Call(0x71b8f0);
  const float game = Ref<float>(At(kDiagonalSquared));
  ++g_stats.diagonals;
  if (Bits(mine) != Bits(game)) {
    char text[120];
    std::snprintf(text, sizeof text, "mine %08x (%g) game %08x (%g)", Bits(mine), static_cast<double>(mine),
                  Bits(game), static_cast<double>(game));
    Different("diagonal", text);
  }
  return true;
}

// 0x10544e4 (hooked in camera.cpp). False: the caller runs the game's. always_yes: the port's wide cull is on, so
// the answer is not used; in source mode the projections are then not made at all.
bool CullOnScreenSource(Hooked& h, bool always_yes) {
  const int mode = Mode();
  if (mode == 0) return false;
  if (mode == 1) {
    h.SetX(0, always_yes || BoxOnScreen(h.X(0), h.X(1)) ? 1 : 0);
    return true;
  }
  const uint64_t object = h.X(0), box = h.X(1);
  const bool mine = BoxOnScreen(object, box);
  h.Original();
  const bool game = (h.X(0) & 1) != 0;
  ++g_stats.boxes;
  if (game) ++g_stats.boxes_yes;
  const uint64_t link = Ref<uint64_t>(object + kObjectLink);
  if (link && Ref<uint64_t>(link + kLinkTarget) && (Ref<uint8_t>(Ref<uint64_t>(link + kLinkTarget) + kAlwaysOnScreen) & 1))
    ++g_stats.boxes_always;
  if (mine != game) {
    char text[120];
    std::snprintf(text, sizeof text, "object %llx mine %d game %d", static_cast<unsigned long long>(object), mine, game);
    Different("on-screen test", text);
  }
  return true;
}

// 0x11dac8c (hooked in camera.cpp). False: the caller runs the game's.
bool CullBuildingSource(Hooked& h) {
  const int mode = Mode();
  if (mode == 0) return false;
  const uint64_t building = h.X(0);
  if (mode == 1) {
    BuildingVisibility(building, nullptr);
    return true;
  }
  // The dry run rewrites the box and one flag bit through the game's helper; both are put back before the game's
  // own run, which then starts from the same bytes.
  uint8_t box_before[24];
  std::memcpy(box_before, reinterpret_cast<const void*>(building + kBox), sizeof box_before);
  const uint64_t flags_before = Ref<uint64_t>(building + kFlags);
  BuildingDry dry;
  BuildingVisibility(building, &dry);
  uint8_t box_mine[24];
  std::memcpy(box_mine, reinterpret_cast<const void*>(building + kBox), sizeof box_mine);
  const uint64_t flags_mine = Ref<uint64_t>(building + kFlags);
  std::memcpy(reinterpret_cast<void*>(building + kBox), box_before, sizeof box_before);
  Ref<uint64_t>(building + kFlags) = flags_before;
  h.Original();

  ++g_stats.buildings;
  if (dry.skipped) {
    ++g_stats.skipped;
    return true;
  }
  if (dry.verdict == 1) ++g_stats.hidden;
  else ++g_stats.shown;
  char text[200];
  const float game_distance = Ref<float>(building + kDistance);
  if (Bits(dry.distance) != Bits(game_distance)) {
    std::snprintf(text, sizeof text, "building %llx distance mine %08x (%g) game %08x (%g)",
                  static_cast<unsigned long long>(building), Bits(dry.distance), static_cast<double>(dry.distance),
                  Bits(game_distance), static_cast<double>(game_distance));
    Different("building check", text);
  }
  if (std::memcmp(box_mine, reinterpret_cast<const void*>(building + kBox), sizeof box_mine) != 0) {
    std::snprintf(text, sizeof text, "building %llx box differs", static_cast<unsigned long long>(building));
    Different("building check", text);
  }
  if ((flags_mine & kFlagBoxFresh) != (Ref<uint64_t>(building + kFlags) & kFlagBoxFresh)) {
    std::snprintf(text, sizeof text, "building %llx flag 0x10 mine %d game %d", static_cast<unsigned long long>(building),
                  (flags_mine & kFlagBoxFresh) != 0, (Ref<uint64_t>(building + kFlags) & kFlagBoxFresh) != 0);
    Different("building check", text);
  }
  // The verdict itself: the game's stored distance against the same limit must give the verdict the source reached.
  // (Not with the tenth flag set: a building hidden by the first distance stores it already divided.)
  const bool game_hides = Scaled(game_distance) > DiagonalLimit();
  if (Ref<uint8_t>(At(kDistanceTenth)) == 0 && game_hides != (dry.verdict == 1)) {
    std::snprintf(text, sizeof text, "building %llx verdict mine %s game %s", static_cast<unsigned long long>(building),
                  dry.verdict == 1 ? "hide" : "show", game_hides ? "hide" : "show");
    Different("building check", text);
  }
  return true;
}

}  // namespace mods::detail
