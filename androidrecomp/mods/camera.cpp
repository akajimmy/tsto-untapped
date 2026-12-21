// camera.cpp -- the town camera: zoom limits, wheel zoom, zoom memory, the HUD zoom buttons and zoom bar image, and
// key panning (local, 2026-11-30 .. 12-02; moved from arc_boot.cpp 2026-12-02). CODE-MAP "Zoom".

#include <list>
#include <vector>
#include <utility>
#include <map>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

#include "game.h"
#include "mods_internal.h"

namespace arc {
// runtime/shim_gl.cpp
int ShimGlVideoMemoryMb();
void ShimGlNextAtlasPicture(int w, int h);
}

namespace mods {

using namespace game;

namespace detail {

uint64_t TownCamera() {
  const uint64_t holder = Ptr(At(0x1adfb90));
  return holder ? Ptr(holder + 0xb8) : 0;
}

// What the game's own pinch does (gesture handler 0x123fea8): store the clamped zoom at +0x84, then call the zoom
// routine 0x71bc4c(zoom) -- it caches the screen diagonal, stores the global zoom 0x1adfba8, tells the renderer and
// broadcasts the zoom-changed event (0xd7). Writing the field alone changed nothing on screen (run wz1).
bool SetZoom(uint64_t cam, float zoom) {
  Ref<float>(cam + 0x84) = zoom;
  return Call(0x71bc4c, Regs().S(0, zoom)).ok;
}

// Read each frame (2026-12-03): the F1 panel's Zoom Limits change them while the game runs.
float ZoomMin() { return SettingFloat("ARC_ZOOM_MIN", 0.3f); }
float ZoomMax() { return SettingFloat("ARC_ZOOM_MAX", 1.5f); }

}  // namespace detail

namespace {

bool g_button_zoom = false;  // a zoom button was pressed since the last frame (ZoomMemory takes it)

// The HUD's press method (HUDHandler 0x125a36c, reached through the vtable from the press dispatcher 0x127e3c0;
// CODE-MAP "UI input"). Port buttons added to mainhud.mnt by tools\mod_scripts.py are recognised by name: the
// button's id (+0x90) is turned back into its name with the game's own 0x13d38f0(&id), as the press logger does.
// ZoomMinButton / ZoomDefaultButton / ZoomMaxButton set the town zoom to ARC_ZOOM_MIN (0.3) / 0.75 / ARC_ZOOM_MAX
// (1.5) through the game's zoom routine 0x71bc4c, as the wheel does. Every other press goes to the game.
void HudPressHook(Hooked& h) {
  const uint64_t button = h.X(1);
  uint64_t id = 0;
  if (button) Read(button + 0x90, &id);
  const char* name = nullptr;
  if (id) {
    static uint64_t idbox;
    idbox = id;
    const uint64_t s = Call(0x13d38f0, {Addr(&idbox)}).x0;
    if (s && Readable(s, 1)) name = reinterpret_cast<const char*>(s);
  }
  if (name && strcmp(name, "CensusButton") == 0) {  // tools\mod_scripts.py --census-button; hud.cpp
    detail::OpenCensus();
    return;
  }
  float want = -1;
  if (name) {
    if (strcmp(name, "ZoomMinButton") == 0) want = detail::ZoomMin();
    else if (strcmp(name, "ZoomDefaultButton") == 0) want = 0.75f;
    else if (strcmp(name, "ZoomMaxButton") == 0) want = detail::ZoomMax();
  }
  if (want < 0) {
    h.Original();
    return;
  }
  const uint64_t cam = detail::TownCamera();
  if (cam && Readable(cam + 0x84, 4)) {
    detail::SetZoom(cam, want);
    g_button_zoom = true;
  }
  Log("[ui] %s pressed: zoom %.2f%s\n", name, want, cam ? "" : " (no town camera)");
}

// The HUD's image provider (0x125c32c, reached through four vtables; returns the .rgb file name for a layer whose
// graphic is set at run time, e.g. "ICO_XPBoost.rgb" for XPBoostIcon, or 0). A .mnt "g NAME" only finds sprites of
// the menu atlas (scorpio_linear, checked 2026-12-01: every name in every .mnt is one), so the port's own art is a
// standalone file supplied here, the way the game supplies its runtime icons: layer ZoomBarImage (mainhud.mnt, added
// by tools\mod_scripts.py with "g align c c") -> MOD_ZoomBar.rgb (mods\art\zoombar.png, packed by mod_scripts.py).
// x1 = layer id, named with the game's 0x13d38f0(&id) as in the press hook; the id is cached once found.
void HudImageHook(Hooked& h) {
  const uint32_t id = static_cast<uint32_t>(h.X(1));
  h.Original();
  if (h.X(0)) return;
  static int64_t bar_id = -1, census_id = -1;
  static const char kBar[] = "MOD_ZoomBar.rgb";
  static const char kCensus[] = "cityhall_menu.rgb";  // the game's own picture, the one its census window shows
  if (census_id == static_cast<int64_t>(id)) {
    h.SetX(0, Addr(kCensus));
    return;
  }
  bool ours = bar_id == static_cast<int64_t>(id);
  if (!ours && (bar_id < 0 || census_id < 0) && id) {
    static uint64_t idbox;
    idbox = id;
    const uint64_t s = Call(0x13d38f0, {Addr(&idbox)}).x0;
    const char* name = (s && Readable(s, 1)) ? reinterpret_cast<const char*>(s) : nullptr;
    if (name && strcmp(name, "CensusButtonIcon") == 0) {
      census_id = id;
      Log("[ui] census button picture: layer id %u -> %s\n", id, kCensus);
      h.SetX(0, Addr(kCensus));
      return;
    }
    if (name && strcmp(name, "ZoomBarImage") == 0) {
      bar_id = id;
      ours = true;
      Log("[ui] zoom bar image: layer id %u -> %s\n", id, kBar);
    }
  }
  if (ours) {
    detail::PortPictures();
    h.SetX(0, Addr(kBar));
  }
}

// Zoom memory (2026-12-02, Nick: "current zoom should persist between sessions"; 2026-12-15: "zoom should persist
// throughout, from my town going into others, and from others coming back home"). The game makes a new camera at its own
// zoom (0.75) for every town it loads: his own, a friend's, and his own again after the friend map alone.
// So there is one current zoom, and every new town camera gets it through the game's zoom routine, whichever town it
// is. (Until 1.0.2 the port worked out which cameras were his: the first friend visited opened at 0.75, and so did his
// town after the friend map without a visit, which was then saved as his.) While a town is on screen (menu 2, the HUD,
// or menu 4, the friend HUD) the current zoom follows the camera. Between sessions it is kept in view.ini, written once
// a second when it changed, so it survives a crash too. File: ARC_VIEW_STATE, else view.ini beside ARC_WINDOW_STATE;
// never in a hidden test window unless ARC_VIEW_STATE is given. ARC_ZOOM_MEMORY=0: no file, the zoom still carries
// between towns. renewed: the game set this camera up again (its limits were the game's own). Returns the zoom as it
// is after this frame.
float ZoomMemory(uint64_t mgr, uint64_t cam, bool renewed, float z, bool zoomed, long frames) {
  static const std::string vpath = [] {
    const char* v = Setting("ARC_VIEW_STATE");
    if (v && *v) return std::string(v);
    const char* w = Setting("ARC_WINDOW_STATE");
    if (SettingIs("ARC_HIDDEN_WINDOW", '1') || !w || !*w) return std::string();
    std::string p(w);
    const size_t slash = p.find_last_of("\\/");
    return (slash == std::string::npos ? std::string() : p.substr(0, slash + 1)) + "view.ini";
  }();
  static float saved = [] {
    float v = 0;
    if (vpath.empty()) return v;
    if (FILE* f = fopen(vpath.c_str(), "rb")) {
      char line[128];
      while (fgets(line, sizeof line, f))
        if (sscanf(line, " zoom = %f", &v) == 1) break;
      fclose(f);
    }
    Log("[zoom] view state %s: saved zoom %.3f\n", vpath.c_str(), v);
    return v;
  }();
  // Read live (the F1 panel's Remember Zoom Between Sessions, 2026-12-03): off stops the saving and the restore at the
  // start of a session; the file is left as it is.
  const bool remember = !vpath.empty() && !SettingOff("ARC_ZOOM_MEMORY");
  // Set without a wait (Nick, 2026-12-02: no 1.5 s delay): on the first frame the new camera exists, still behind the
  // loading screen. For ARC_ZOOM_GUARD_FRAMES (default 300) after that, a zoom the game sets by itself (its camera
  // start-up undid an early zoom, run zb2) is set back, unless the wheel or a zoom button moved it in the meantime.
  static uint64_t seen_cam = 0;
  static float current = 0;  // 0: none yet, the game's own zoom stands
  static bool first = true;
  static long guard = 0;
  static const long guard_frames = SettingLong("ARC_ZOOM_GUARD_FRAMES", 300);
  const float zmin = detail::ZoomMin(), zmax = detail::ZoomMax();
  if (g_button_zoom) zoomed = true;
  g_button_zoom = false;
  if (cam != seen_cam || renewed) {
    seen_cam = cam;
    guard = 0;
    if (first && remember && saved >= zmin && saved <= zmax) current = saved;
    first = false;
    if (current > 0) {
      if (current < zmin) current = zmin;  // the limits may have changed since
      if (current > zmax) current = zmax;
      const float game = z;
      const bool ok = std::fabs(current - z) <= 0.001f || detail::SetZoom(cam, current);
      z = current;
      guard = guard_frames;
      Log("[zoom] new town camera at frame %ld: zoom %.3f carried over (the game's was %.3f): %s\n", frames, current,
          game, ok ? "done" : "FAILED");
    }
  }
  const uint64_t m2 = detail::Menu(mgr, 2), m4 = detail::Menu(mgr, 4);
  const bool town = detail::Showing(m2) || detail::Showing(m4);
  if (guard > 0) {
    --guard;
    if (zoomed) {
      guard = 0;  // the player zoomed: theirs from now on
      current = z;
    } else if (std::fabs(z - current) > 0.001f) {
      static int said = 0;
      if (said++ < 10)
        Log("[zoom] the game set zoom %.3f %ld frames after a new camera; set back to %.3f\n", z, guard_frames - guard,
            current);
      if (detail::SetZoom(cam, current)) z = current;
    }
  } else if (town || zoomed) {
    current = z;
  }
  if (remember && town && guard == 0 && (frames % 60) == 0 && std::fabs(current - saved) > 0.001f) {
    char text[160];
    snprintf(text, sizeof text,
             "# The town zoom when the game last saw it (written by the game; delete to reset).\r\nzoom = %.3f\r\n",
             current);
    if (SaveTextFile(vpath, text)) {
      static int said = 0;
      if (said++ < 20) Log("[zoom] saved zoom %.3f\n", current);
      saved = current;
    }
  }
  return z;
}

// WASD / arrow keys pan the town (2026-12-02, Nick). The camera update 0x12404c0 (every frame, no finger down: +0xd8
// clear) moves the position +0x3c/+0x40 by the velocity +0x24/+0x28 divided by the zoom, decays the velocity by
// powf(0.03, dt) and clamps to the town's edges -- the glide after a flick. While a key is held the velocity is set
// each frame, so the game's own update moves, clamps and, on release, glides to a stop. A drag to the left lowered
// +0x3c (run pan1), so looking right is a negative x velocity. ARC_PAN_SPEED (screen pixels a second, default 1400);
// ARC_PAN=0 turns it off. Only in town and never during a drag.
void Pan(uint64_t cam, bool town, int kx, int ky) {
  const bool pan_on = !SettingOff("ARC_PAN");  // live: the F1 panel's WASD Panning
  static const float pan_speed = SettingFloat("ARC_PAN_SPEED", 1400.f);
  static auto pan_last = std::chrono::steady_clock::now();
  const auto pan_now = std::chrono::steady_clock::now();
  float dt = std::chrono::duration<float>(pan_now - pan_last).count();
  pan_last = pan_now;
  if (dt > 0.1f) dt = 0.1f;
  const bool finger_down = !Readable(cam, 0xe0) || Ref<uint8_t>(cam + 0xd8) != 0;
  static bool was_panning = false;
  if (pan_on && town && (kx || ky) && !finger_down) {
    const float norm = (kx && ky) ? 0.70710678f : 1.f;
    float* vel = &Ref<float>(cam + 0x24);
    vel[0] = -static_cast<float>(kx) * pan_speed * dt * norm;
    vel[1] = -static_cast<float>(ky) * pan_speed * dt * norm;
    was_panning = true;
  } else if (was_panning) {
    // Key released: a quarter of the speed is left to glide on (the full glide carried the town about 360 px past
    // the release in run pan2), so it eases to a stop rather than drifting.
    if (!finger_down) {
      float* vel = &Ref<float>(cam + 0x24);
      vel[0] *= 0.25f;
      vel[1] *= 0.25f;
    }
    was_panning = false;
  }
}

// Building culling (2026-12-03, Nick: after zoom bar in then out, buildings missing until a pan; buildings popping out
// at the screen edge). The game hides a building whose footprint is farther from the camera point than the screen
// diagonal in town units (0x11dac8c; objects 0x1046cec), re-checked when the camera moves. That diagonal is cached at
// 0x1adfb88 by 0x71b8f0, which the zoom routine 0x71bc4c calls -- but it measures the screen through the camera as it
// was drawn last, i.e. at the OLD zoom. Small pinch steps hide that; a jump from 1.5 to 0.3 leaves a diagonal a fifth
// of the size it should be. So the game's own 0x71b8f0 is run again on the two frames after any zoom change, and once
// a second (a window resize leaves it stale too). ARC_DIAG_RECACHE=0 turns it off.
//
// A town just entered (2026-12-16, Nick: "it loads the center of buildings before everything else pops in a moment
// later"): the game measured its new camera at its own zoom, 0.75, and the zoom carried over is the one of the town
// before, so nothing looked changed and the middle of the town stood alone until the next once-a-second turn. Measuring
// now would still give the old zoom, so the range is worked out from the last one measured: it goes with 1 / zoom. The
// town's first frame is black, so all of it is there when it can be seen. drawn: the zoom the camera was drawn at last.
void RecacheDiagonal(float z, long frame, bool new_town, float drawn) {
  static const bool on = !SettingOff("ARC_DIAG_RECACHE");
  if (!on) return;
  static float last_z = -1;
  static int pending = 0;
  if (std::fabs(z - last_z) > 0.0001f) {
    last_z = z;
    pending = 2;
  }
  if (new_town) pending = 2;
  if (!pending && (frame % 60) != 0) return;
  if (!new_town) pending = pending ? pending - 1 : 0;
  // The diagonal is also the cull range (see WideCullHook): stored times ARC_CULL_RANGE (default 2, squared since
  // the game keeps it squared), so a building is drawn out to two screen diagonals from the centre.
  static const float range = [] {
    const float r = SettingFloat("ARC_CULL_RANGE", 2.f);
    return r >= 1.f && r <= 10.f ? r : 2.f;
  }();
  static float last_raw = 0, raw_z = 0;
  detail::CullSourceReport();
  if (new_town && last_raw > 0) {
    const float by = raw_z / z;
    Ref<float>(At(0x1adfb88)) = last_raw * by * by * range * range;
    Log("[zoom] new town: cull range %.0f town units from its first frame\n", std::sqrt(last_raw) * by * range);
    return;
  }
  if (!detail::CullDiagonalSource() && !Call(0x71b8f0).ok) return;  // from source (culling_src.cpp) or the game's own
  float raw = Ref<float>(At(0x1adfb88));
  if (new_town && drawn > 0) raw *= (drawn / z) * (drawn / z);
  raw_z = z;
  Ref<float>(At(0x1adfb88)) = raw * range * range;
  if (last_raw <= 0 || std::fabs(raw - last_raw) > last_raw * 0.01f) {
    static int said = 0;
    if (said++ < 40)
      Log("[zoom] screen diagonal at zoom %.3f: %.0f town units (was %.0f); cull range x%.1f = %.0f\n", z,
          std::sqrt(raw), last_raw > 0 ? std::sqrt(last_raw) : 0.0, range, std::sqrt(raw) * range);
  }
  last_raw = raw;
}

// Diagnostic for the edge pop-out: the building visibility check 0x11dac8c (from 0x11410a8) hides a building whose
// squared distance from the screen centre (it keeps it at +0x26c) is past the cached diagonal (squared, 0x1adfb88).
// Logs the first such hides and a count, so a session that still shows pop-outs says whether this check did it.
void BuildingCullHook(Hooked& h) {
  const uint64_t b = h.X(0);
  if (!detail::CullBuildingSource(h)) h.Original();  // from source (culling_src.cpp) or the game's own
  if (!b || !Readable(b + 0x26c, 4)) return;
  const float d2 = Get<float>(b + 0x26c), lim = Ref<float>(At(0x1adfb88));
  // ARC_CULL_TRACE=1 (tests): every change of a building's distance verdict, with the numbers.
  static const bool trace = [] { const char* v = Setting("ARC_CULL_TRACE"); return v && *v == '1'; }();
  if (trace) {
    static std::unordered_map<uint64_t, bool> was;
    const bool out = d2 > lim;
    auto it = was.find(b);
    if (it == was.end() || it->second != out) {
      if (it != was.end() || out)
        Log("[culltrace] building %#llx %s by distance: %.0f vs %.0f\n", static_cast<unsigned long long>(b),
            out ? "HIDDEN" : "shown", std::sqrt(d2), std::sqrt(lim));
      was[b] = out;
    }
  }
  if (!(d2 > lim)) return;
  static long hides = 0;
  ++hides;
  if (hides <= 20 || hides % 200000 == 0)
    Log("[cull] building %#llx hidden by distance: %.0f > %.0f town units (%ld so far)\n",
        static_cast<unsigned long long>(b), std::sqrt(d2), std::sqrt(lim), hides);
}

// Runtime art atlas pages (2026-12-03, Nick's buildings missing in the middle of the screen at zoom 0.3; static
// reading, being tested). 0xd7e3d8 makes one page per art size class with 0x143d298(manager, w1 width, w2 height,
// w3, w4, w5 from the device profile, w6 page number, w7 4, [sp] name): Character 0, Small 1, Medium 2, Large 4,
// Large Wide 5, Extra large 6, Huge 7. Art is loaded into a page by priority = distance from the screen centre
// (0x143d3e0); a page with no room takes nothing. Log only: the first pages are made before the mods are installed
// (run atl1 logged none), so this shows only pages made again later; RaiseAtlasLimits raises the limits of any page.
void AtlasPageHook(Hooked& h) {
  Log("[atlas] page %d made: largest image %dx%d, %d textures at first, %d images at most, padding %d\n",
      static_cast<int>(h.X(6)), static_cast<int>(h.X(1)), static_cast<int>(h.X(2)), static_cast<int>(h.X(3)),
      static_cast<int>(h.X(4)), static_cast<int>(h.X(5)));
  h.Original();
}

// Buildings vanishing anywhere on screen at deep zoom (2026-12-03, Nick: "something pops out on each side" when he
// moved a tiny bit; reproduced in run pop10 on his town: the fenced building by the power plant is drawn near the
// screen centre and missing further out, at zoom 0.3 only). Building art is kept in runtime atlas pages, one per
// size class (manager [0x1ae0118] +0x38 + 8 x class: Character, Small, Medium, -, Large, Large Wide, Extra large,
// Huge). A page holds images per texture (+0xad0) x textures (limit +0xae4, in use +0xae0); when it is full the
// least wanted art (priority = distance from the screen centre, 0x143d3e0) loses its place and is not drawn. The
// limits suit the phone's zoom (0.6 at most); at 0.3 four times the area is on screen and Large Wide was full
// (10 of 10) in Nick's town. So each page's limit is raised once with the game's own routine 0x1441204(page,
// images), which sets +0xae4 to at least images / per-texture. Textures are still only made when a page needs one.
// ARC_ATLAS_MORE = the factor (default 4, 1 = off).
void RaiseAtlasLimits() {
  static const float more = SettingFloat("ARC_ATLAS_MORE", 4.f);
  if (!(more > 1.f && more <= 16.f)) return;
  static uint64_t done[8] = {};
  const uint64_t mgr = Ref<uint64_t>(At(0x1ae0118));
  if (!mgr || !Readable(mgr + 0x38, 0x40)) return;
  for (int i = 0; i < 8; ++i) {
    const uint64_t page = Get<uint64_t>(mgr + 0x38 + 8 * i);
    if (!page || page == done[i] || !Readable(page + 0xac8, 0x40)) continue;
    done[i] = page;
    const int per_tex = Get<int32_t>(page + 0xad0), limit = Get<int32_t>(page + 0xae4);
    if (per_tex <= 0 || limit <= 0) continue;
    const int want = static_cast<int>(per_tex * limit * more);
    const bool ok = Call(0x1441204, Regs().X(0, page).X(1, static_cast<uint64_t>(want))).ok;
    Log("[atlas] page %d: %d images per texture, texture limit %d -> %d (asked for %d images)%s\n", i, per_tex, limit,
        Get<int32_t>(page + 0xae4), want, ok ? "" : " FAILED");
  }
}

// Animation pictures loaded again and again (2026-12-16). Each frame the page update 0x1441cc0(page) goes through the
// pictures asked for and not on the page. The places of pictures nobody shows now are in a list, oldest first, with
// their names: a picture still there is taken back as it is, otherwise the oldest place is given to it and the picture
// is unpacked and uploaded (0x1441f84). A texture is added (0x14412c4) only when no place is free at all. So a page
// holds little more than what is shown at one moment, and every walking character's next step is loaded anew: 12 a
// frame in a town with 275 characters, 8 percent of the frame, with 3 of 8 textures in use.
// Pages of every size do it (a level 101 town: medium pictures, 9 to a texture, went round in a cycle of 250 to 470
// with room for 81, at 1 MB a picture and as much again for the blank copied first).
// So a page that keeps loading gets more textures. Only pictures loaded AGAIN count (loaded before within kAgain
// frames, so a town's first loads do not): they come back in a cycle, and a page a little too small misses nearly all
// of them. Once a texture's worth of them was copied within kGrowEvery frames, a texture is added, so a crowd has its
// room in a second or two. A page may pass the game's own limit (8 for characters, 624 pictures) through the game's
// routine that raises it, 0x1441204. Nothing is added while the room is enough.
// At most ARC_ATLAS_GROW_MB in all (0 = off); without it 1/8 of the graphics card's memory, 96 to 1536 MB, and
// 192 MB when the driver does not say how much it has. More did not help: a busy town has more different pictures than
// any room (1.5 GB filled, the same frame time), so a picture loaded again is also made cheap, see PictureKeep.
// ARC_ATLAS_TRACE=1 logs the loads of every 60 frames and how many different pictures they were.
constexpr int kGrowEvery = 60, kMostTextures = 128;
constexpr long kAgain = 1200;
using PictureName = std::array<uint64_t, 3>;
struct PictureHash {
  size_t operator()(const PictureName& n) const {
    return static_cast<size_t>(((n[0] * 0x9E3779B97F4A7C15ull) ^ n[1]) * 0xC2B2AE3D27D4EB4Full ^ n[2]);
  }
};
struct PageLoads {
  long window = 0;  // the frame the count of pictures loaded again started at
  int again = 0;
  float grown_mb = 0;
  float placed_mb = 0;  // the part of it added for pictures without a place
  std::unordered_map<PictureName, long, PictureHash> seen;  // picture -> the frame it was last loaded
  long trace_from = 0;                                      // trace only, as the rest
  int trace_loads = 0, trace_again = 0;
  std::map<PictureName, int> trace_names;
};
std::map<uint64_t, PageLoads> g_page_loads;
int g_atlas_trace = 0;  // 1: every 60 frames; 2 (play): every 600, and only the pages that loaded something
bool g_loading_again = false;  // the picture being loaded was loaded before
float g_grow_mb = 0;

int PageIndex(uint64_t page) {
  const uint64_t mgr = Ptr(At(0x1ae0118));
  for (int i = 0; i < 8; ++i)
    if (Get<uint64_t>(mgr + 0x38 + 8 * i) == page) return i;
  return -1;
}

void CountAtlasLoad(uint64_t page, uint64_t at) {
  PageLoads& p = g_page_loads[page];
  const PictureName name{Ref<uint64_t>(at), Ref<uint64_t>(at + 8), Ref<uint32_t>(at + 0x10)};
  const long now = FrameNumber();
  if (p.seen.size() > 20000) p.seen.clear();
  const auto [it, fresh] = p.seen.try_emplace(name, now);
  const bool again = !fresh && now - it->second < kAgain;
  it->second = now;
  p.again += again;
  if (g_atlas_trace) {
    ++p.trace_loads;
    p.trace_again += again;
    ++p.trace_names[name];
  }
  g_loading_again = again;
}

void AtlasLoadHook(Hooked& h) {
  CountAtlasLoad(h.X(0), h.X(1));
  h.Original();
  arc::ShimGlNextAtlasPicture(0, 0);
}

// Unpacked pictures kept in memory (2026-12-16). 0x1442870(page, name, how, &size) opens the picture's file, unpacks it
// into the buffer at 0x1b009b8 (its size at 0x1b009c0) and gives its width and height; the caller copies it to the page.
// A picture that came back once is kept here, up to ARC_ATLAS_KEEP_MB (default 256; 0 = off), the one unused longest
// dropped first, and copied into that buffer the next time. Dropped when another town is loaded, so a picture that a
// download or the season changes is read anew. ARC_ATLAS_KEEP=check unpacks every kept picture as well and compares.
struct PictureKeep {
  using Key = std::array<uint64_t, 5>;
  struct Hash {
    size_t operator()(const Key& k) const {
      uint64_t v = 0;
      for (const uint64_t x : k) v = (v ^ x) * 0x9E3779B97F4A7C15ull ^ (v >> 29);
      return static_cast<size_t>(v);
    }
  };
  struct Picture {
    Key key;
    int w = 0, h = 0;
    std::vector<uint8_t> pixels;
  };
  std::list<Picture> all;  // used last first
  std::unordered_map<Key, std::list<Picture>::iterator, Hash> by_key;
  size_t bytes = 0, most = 0;
  bool check = false;
  long hits = 0, misses = 0, different = 0, dropped = 0;

  void Clear() {
    all.clear();
    by_key.clear();
    bytes = 0;
  }
  void Add(const Key& key, int w, int h, const uint8_t* from, size_t n) {
    if (n > most / 8) return;
    all.push_front({key, w, h, std::vector<uint8_t>(from, from + n)});
    by_key[key] = all.begin();
    bytes += n;
    while (bytes > most) {
      bytes -= all.back().pixels.size();
      by_key.erase(all.back().key);
      all.pop_back();
      ++dropped;
    }
  }
};
PictureKeep g_keep;
size_t PixelSize(int type) {
  switch (type) {
    case 0x1401: return 4;                             // GL_UNSIGNED_BYTE
    case 0x8033: case 0x8034: case 0x8363: return 2;   // 4444, 5551, 565
    default: return 0;
  }
}

void PictureUnpackHook(Hooked& h) {
  const uint64_t page = h.X(0), name = h.X(1), how = h.X(2), size = h.X(3);
  const size_t pixel = PixelSize(Get<int32_t>(page + 0xad8));
  static const bool edge_only = !SettingOff("ARC_ATLAS_EDGE");
  if (!g_keep.most || !pixel) {
    h.Original();
    if (edge_only && Get<int32_t>(size) > 0) arc::ShimGlNextAtlasPicture(Get<int32_t>(size), Get<int32_t>(size + 4));
    return;
  }
  const PictureKeep::Key key{Get<uint64_t>(name), Get<uint64_t>(name + 8), Get<uint32_t>(name + 0x10),
                             Get<uint64_t>(how + 8), (static_cast<uint64_t>(pixel) << 8) | Get<uint8_t>(how + 0x10)};
  const auto found = g_keep.by_key.find(key);
  if (found != g_keep.by_key.end()) {
    const auto it = found->second;
    const size_t n = it->pixels.size();
    g_keep.all.splice(g_keep.all.begin(), g_keep.all, it);
    if (g_keep.check) {
      h.Original();
      const bool same = Get<int32_t>(size) == it->w && Get<int32_t>(size + 4) == it->h &&
                        memcmp(reinterpret_cast<const void*>(Ptr(At(0x1b009b8))), it->pixels.data(), n) == 0;
      if (!same && ++g_keep.different <= 20)
        Log("[atlas] kept picture %#llx frame %#llx is DIFFERENT from its file\n", static_cast<unsigned long long>(key[0]),
            static_cast<unsigned long long>(key[1]));
    } else if (Ptr(At(0x1b009b8)) && Ref<uint32_t>(At(0x1b009c0)) >= n) {
      memcpy(reinterpret_cast<void*>(Ptr(At(0x1b009b8))), it->pixels.data(), n);
      Ref<int32_t>(size) = it->w;
      Ref<int32_t>(size + 4) = it->h;
    } else {
      h.Original();
    }
    ++g_keep.hits;
  } else {
    h.Original();
    ++g_keep.misses;
    const int w = Get<int32_t>(size), high = Get<int32_t>(size + 4);
    const uint64_t pixels = Ptr(At(0x1b009b8));
    const size_t n = w > 0 && high > 0 ? pixel * static_cast<size_t>(w) * static_cast<size_t>(high) : 0;
    if (g_loading_again && n && pixels && n <= Ref<uint32_t>(At(0x1b009c0)))
      g_keep.Add(key, w, high, reinterpret_cast<const uint8_t*>(pixels), n);
  }
  if (edge_only && Get<int32_t>(size) > 0) arc::ShimGlNextAtlasPicture(Get<int32_t>(size), Get<int32_t>(size + 4));
  if (g_atlas_trace == 1 && (g_keep.hits + g_keep.misses) % 2000 == 0)
    Log("[atlas] kept pictures: %zu, %.0f MB; %ld used again, %ld unpacked, %ld dropped, %ld different\n", g_keep.all.size(),
        static_cast<double>(g_keep.bytes) / 1048576.0, g_keep.hits, g_keep.misses, g_keep.dropped, g_keep.different);
}

void AtlasTrace(uint64_t page, PageLoads& p, long now) {
  if (now - p.trace_from < (g_atlas_trace == 2 ? 600 : kGrowEvery)) return;
  if (g_atlas_trace == 2 && p.trace_loads == 0) {
    p.trace_from = now;
    return;
  }
  Log("[atlas] frames %ld-%ld page %d: %d loads, %d again, %zu pictures; %d per texture of %dx%d, %d of %d textures\n",
      p.trace_from, now, PageIndex(page), p.trace_loads, p.trace_again, p.trace_names.size(), Get<int32_t>(page + 0xad0),
      Get<int32_t>(page + 0xaf0), Get<int32_t>(page + 0xaf4), Get<int32_t>(page + 0xae0), Get<int32_t>(page + 0xae4));
  p.trace_from = now;
  p.trace_loads = p.trace_again = 0;
  p.trace_names.clear();
}

// One more texture for a page, also past its limit, while the room for pictures lasts. `placing`: for pictures asked
// for that have no place at all (buildings not drawn). Those get at most two thirds of the room: with little of it
// they took everything, and the characters' steps were loaded again all the time (10 a frame instead of 2).
bool AddTexture(uint64_t page, PageLoads& p, int pictures, bool placing, long frames) {
  const int per_tex = Get<int32_t>(page + 0xad0), used = Get<int32_t>(page + 0xae0);
  if (g_grow_mb == 0 || per_tex <= 0) return false;
  const float mb =
      static_cast<float>(Get<int32_t>(page + 0xaf0)) * static_cast<float>(Get<int32_t>(page + 0xaf4)) * 4.f / 1048576.f;
  float grown = 0, placed = 0;
  for (const auto& [address, loads] : g_page_loads) grown += loads.grown_mb, placed += loads.placed_mb;
  if (g_grow_mb < 0) {
    const int card = arc::ShimGlVideoMemoryMb();
    g_grow_mb = card ? std::clamp(card / 8.f, 96.f, 1536.f) : 192.f;
    Log("[atlas] the graphics card has %d MB (0 = it does not say): up to %.0f MB more room for pictures\n", card, g_grow_mb);
  }
  if (used >= kMostTextures || grown + mb > g_grow_mb) return false;
  if (placing && placed + mb > g_grow_mb * 2.f / 3.f) return false;
  if (used >= Get<int32_t>(page + 0xae4))
    Call(0x1441204, Regs().X(0, page).X(1, static_cast<uint64_t>(per_tex * (used + 1))));
  if (used >= Get<int32_t>(page + 0xae4)) return false;
  Call(0x14412c4, {page});
  p.grown_mb += mb;
  if (placing) p.placed_mb += mb;
  Log("[atlas] page %d: %d pictures %s in %ld frames, a texture added: %d of %d (%.0f MB added so far)\n", PageIndex(page),
      pictures, placing ? "without a place" : "loaded again", frames, Get<int32_t>(page + 0xae0), Get<int32_t>(page + 0xae4), grown + mb);
  return true;
}

void AtlasUpdateHook(Hooked& h) {
  const uint64_t page = h.X(0);
  detail::AtlasUpdateSource(h);
  const auto found = g_page_loads.find(page);
  if (found == g_page_loads.end()) return;
  PageLoads& p = found->second;
  const long now = FrameNumber();
  if (g_atlas_trace) AtlasTrace(page, p, now);
  const int per_tex = Get<int32_t>(page + 0xad0);
  if (g_grow_mb == 0 || per_tex <= 0) return;
  if (now - p.window >= kGrowEvery) {
    p.window = now;
    p.again = 0;
    return;
  }
  if (p.again < per_tex) return;
  const int again = p.again;
  p.again = 0;
  AddTexture(page, p, again, false, now - p.window);
}

// Objects popping out at the screen edge (2026-12-03, Nick: "as soon as a building's square begins to go offscreen,
// the whole building pops out"; "find a way to extend whatever the range is beyond the screen size"). A town
// object's visibility update 0x1046cec (13 callers) hides it unless it is within the screen diagonal of the screen
// centre (squared distance vs 0x1adfb88) AND this on-screen test 0x10544e4 passes: four corners of its box, widened
// by half its size, projected (0x105d7fc) and compared with 0 and the renderer size. Answering yes here leaves only
// the distance test, so anything within the cull range of the centre (ARC_CULL_RANGE screen diagonals, default 2,
// see RecacheDiagonal) stays drawn. ARC_WIDE_CULL=0 gives the game's own test back.
void WideCullHook(Hooked& h) {
  static const bool on = !SettingOff("ARC_WIDE_CULL");
  // From source (culling_src.cpp), which does not project anything when the answer is yes anyway, or the game's.
  if (!detail::CullOnScreenSource(h, on)) h.Original();
  if (!on || (h.X(0) & 1)) return;
  h.SetX(0, 1);
  static long overruled = 0;
  ++overruled;
  if (overruled == 1 || overruled == 100 || overruled == 1000 || overruled % 10000 == 0)
    Log("[cull] on-screen test said no %ld times; kept drawn (ARC_WIDE_CULL)\n", overruled);
}

}  // namespace

namespace detail {

bool AtlasMoreRoom(uint64_t page, int missing) { return AddTexture(page, g_page_loads[page], missing, true, 1); }

// Pictures asked for that got no place this frame, so what they belong to is not drawn. Counted every 600 frames.
void AtlasLeftOut(uint64_t page, int left_out, int over, float nearest) {
  struct Count {
    long from = -1, frames = 0, frames_seen = 0, pictures = 0, most = 0, over = 0;
  };
  static std::map<uint64_t, Count> counts;
  Count& c = counts[page];
  const long now = FrameNumber();
  if (c.from < 0) c.from = now;
  // In sight, roughly: nearer to the middle than half the screen's diagonal. The cached one is the cull range, squared.
  static const float range = SettingFloat("ARC_CULL_RANGE", 2.f);
  const bool seen = left_out > 0 && nearest < Ref<float>(At(0x1adfb88)) / (range * range) / 4.0f;
  c.frames += left_out > 0, c.frames_seen += seen, c.pictures += left_out, c.over += over;
  if (left_out > c.most) c.most = left_out;
  if (now - c.from < 600) return;
  Log("[atlas] frames %ld-%ld page %d: pictures left out in %ld frames (%ld in sight), at most %ld; %ld took a farther one's place\n",
      c.from, now, PageIndex(page), c.frames, c.frames_seen, c.most, c.over);
  c = Count{};
}

// atlas_src.cpp loads a picture by calling the game's routine, which goes past AtlasLoadHook.
void AtlasPictureLoad(uint64_t page, uint64_t name, uint32_t place, uint64_t how) {
  if (g_atlas_trace || g_grow_mb != 0) CountAtlasLoad(page, name);
  Call(0x1441f84, {page, name, place, how});
  arc::ShimGlNextAtlasPicture(0, 0);
}

void InstallCamera() {
  Hook(0x125a36c, HudPressHook);
  Hook(0x125c32c, HudImageHook);
  Hook(0x10544e4, WideCullHook);
  Hook(0x11dac8c, BuildingCullHook);
  Hook(0x143d298, AtlasPageHook);
  g_atlas_trace = SettingIs("ARC_ATLAS_TRACE", '1') ? 1 : SettingIs("ARC_ATLAS_TRACE", '2') ? 2 : 0;
  g_grow_mb = SettingFloat("ARC_ATLAS_GROW_MB", -1.f);
  if (g_atlas_trace || g_grow_mb != 0) Hook(0x1441f84, AtlasLoadHook);
  Hook(0x1441cc0, AtlasUpdateHook);
  const float keep = SettingFloat("ARC_ATLAS_KEEP_MB", 256.f);
  g_keep.most = keep > 0 && !SettingOff("ARC_ATLAS_KEEP") ? static_cast<size_t>(keep * 1048576.f) : 0;
  g_keep.check = SettingIs("ARC_ATLAS_KEEP", 'c');
  Hook(0x1442870, PictureUnpackHook);
}

// Zoom limits (2026-11-30; CODE-MAP "Zoom"). The town camera keeps its zoom at +0x84 and its limits at +0x44
// (zoom-out) and +0x48 (zoom-in): 0.6 and 1.4 from the camera init fallback, as on the phone. Set every frame to
// ARC_ZOOM_MIN / ARC_ZOOM_MAX (default 0.3 / 1.5, Nick's MuMu setting) -- the camera is rebuilt on every town entry.
// The weather sprite-grid fix is what makes a deeper zoom-out safe. The host is told which limit the zoom is at, so
// wheel notches past it are dropped instead of turning into a pan.
bool CameraFrame(uint64_t mgr, const FrameIn& in, FrameOut* out) {
  const float zmin = ZoomMin(), zmax = ZoomMax();
  const uint64_t cam = TownCamera();
  bool ok = true;
  if (cam && Readable(cam + 0x44, 0x44)) {
    float* lim = &Ref<float>(cam + 0x44);
    const float zoom = Ref<float>(cam + 0x84);
    // Only a camera that looks initialised (sane limits) is touched.
    if (lim[0] > 0.05f && lim[0] < 5.0f && lim[1] > lim[0] && lim[1] < 10.0f && zmin > 0 && zmax > zmin) {
      // The game's own limits on a camera whose limits were set before: the game has set the camera up again, even if
      // it is at the same address. Limits changed in the F1 panel are not that.
      static float set_min = 0, set_max = 0;
      static uint64_t kept_for = 0;
      const bool new_cam = kept_for != cam;
      if (new_cam) g_keep.Clear();
      kept_for = cam;
      bool renewed = false;
      if (lim[0] != zmin || lim[1] != zmax) {
        renewed = set_min == zmin && set_max == zmax;
        set_min = zmin;
        set_max = zmax;
        static int said = 0;
        if (said++ < 4)
          Log("[zoom] camera %#llx limits %.2f..%.2f set to %.2f..%.2f (zoom %.3f)\n",
              static_cast<unsigned long long>(cam), lim[0], lim[1], zmin, zmax, zoom);
        lim[0] = zmin;
        lim[1] = zmax;
        // New limits from the F1 panel with the zoom outside them: brought inside through the zoom routine.
        if (zoom < zmin - 0.001f || zoom > zmax + 0.001f) {
          const float zc = zoom < zmin ? zmin : zmax;
          Log("[zoom] zoom %.3f outside the new limits: set to %.3f\n", zoom, zc);
          if (!SetZoom(cam, zc)) ok = false;
        }
      }
      // Wheel notches since last frame (town only). No synthetic fingers, so nothing for the game to read as a drag.
      // Since 2026-12-05 (Nick: "the zoom doesn't feel smooth and, frequently, feels like I can't get the level I
      // want"): a notch multiplies the zoom by ARC_ZOOM_SPEED (default 1.1; the F1 panel's Mouse Wheel Zoom Speed,
      // read when the wheel moves) instead of adding 0.1, which was 7% of the view at zoom 1.5 and 33% at 0.3. And
      // the wheel sets a target the zoom glides to through the game's zoom routine, a little each frame (most of the
      // way in about a tenth of a second; ARC_ZOOM_GLIDE=0 jumps as before), so notches blend into one motion. The
      // glide ends early when anything else moves the zoom (a zoom button, the camera's own start-up, a new camera).
      const int notches = in.zoom_notches;
      float z = zoom;
      static float target = 0, last_set = 0;
      static uint64_t target_cam = 0;
      static int glide_frames = 0;
      static auto last_time = std::chrono::steady_clock::now();
      const auto now = std::chrono::steady_clock::now();
      float dt = std::chrono::duration<float>(now - last_time).count();
      last_time = now;
      if (!(dt > 0.002f)) dt = 0.002f;
      if (dt > 0.05f) dt = 0.05f;
      if (target > 0 && (cam != target_cam || std::fabs(zoom - last_set) > 0.0015f)) target = 0;
      if (notches) {
        float speed = SettingFloat("ARC_ZOOM_SPEED", 1.1f);
        if (!(speed > 1.005f && speed <= 2.0f)) speed = 1.1f;
        float t = (target > 0 ? target : zoom) * std::pow(speed, static_cast<float>(notches));
        if (t < zmin) t = zmin;
        if (t > zmax) t = zmax;
        if (target <= 0) glide_frames = 0;
        target = t;
        target_cam = cam;
        Log("[zoom] wheel %+d at zoom %.3f: target %.3f (x %.2f a notch)\n", notches, zoom, target, speed);
      }
      const bool gliding = target > 0;
      if (gliding) {
        float next = SettingOff("ARC_ZOOM_GLIDE") ? target : zoom + (target - zoom) * (1.0f - std::exp(-dt / 0.045f));
        if (std::fabs(target - next) < 0.004f * target) next = target;
        ++glide_frames;
        if (SetZoom(cam, next)) {
          z = last_set = Ref<float>(cam + 0x84);
          if (next == target || glide_frames > 240) {
            Log("[zoom] wheel: zoom %.3f reached in %d frame(s)\n", z, glide_frames);
            target = 0;
          }
        } else {
          Log("[zoom] zoom routine 0x71bc4c FAILED\n");
          ok = false;
          target = 0;
        }
      }
      z = ZoomMemory(mgr, cam, renewed, z, notches || gliding, in.frame);
      RecacheDiagonal(z, in.frame, new_cam || renewed, zoom);
      RaiseAtlasLimits();
      if (z <= zmin + 0.001f) out->zoom_limit = -1;
      else if (z >= zmax - 0.001f) out->zoom_limit = 1;
      Pan(cam, out->town, in.pan_x, in.pan_y);
    }
  }
  return ok;
}

}  // namespace detail
}  // namespace mods
