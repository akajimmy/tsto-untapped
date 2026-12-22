// town.cpp -- the town as the other mods and the host see it (local; moved from arc_boot.cpp 2026-12-02).

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// Animations freed by a building's hide (BuildingVisProbe below): animation -> {building, frame}.
std::unordered_map<uint64_t, std::array<uint64_t, 2>> g_hide_freed;

// BGSprite draw probe (tests only, ARC_SPRITE_PROBE=1; 2026-12-10). The clean-Windows sandbox crashed while Nick zoomed
// out to 0.3 in the tutorial: BGSprite's draw (class 8BGSprite method 3, 0x1439acc, through BGSceneSpriteNode's draw
// 0x1158f6c) called its frame draw 0x1439cf0, which reads sprite +0x60 (the animation), its +8 (the frames, one
// pointer per frame) and the frame at index sprite +0x80; that pointer was garbage (0xd47b315f1197c70a, frame 750).
// Static reading, not yet shown in a run: the animation or its frame list was freed while the sprite still drew it.
// The probe arms both blocks of every sprite it sees for frees, and reports a sprite that draws from a freed one,
// with the frame of the free; the free itself is logged with the call chain ([freewatch], tag = the sprite).
void SpriteDrawProbeHook(Hooked& h) {
  const uint64_t s = h.X(0);
  const uint64_t anim = Readable(s + 0x60, 8) ? Ptr(s + 0x60) : 0;
  const uint64_t frames = anim && Readable(anim + 8, 8) ? Ptr(anim + 8) : 0;
  static std::unordered_map<uint64_t, std::array<uint64_t, 2>> armed;  // sprite -> the blocks armed for it
  static std::unordered_map<uint64_t, bool> told;
  static long draws = 0;
  if (++draws == 1 || draws % 200000 == 0)
    Log("[spriteprobe] %ld sprite draws, %zu sprites seen (frame %ld)\n", draws, armed.size(), FrameNumber());
  const long fa = anim ? FreedAt(anim) : -1, ff = frames ? FreedAt(frames) : -1;
  if ((fa >= 0 || ff >= 0) && !told[s]) {
    told[s] = true;
    Log("[spriteprobe] frame %ld: BGSprite %#llx draws freed data: animation %#llx (freed at frame %ld), frames %#llx "
        "(freed at frame %ld), frame index %u\n", FrameNumber(), static_cast<unsigned long long>(s),
        static_cast<unsigned long long>(anim), fa, static_cast<unsigned long long>(frames), ff,
        Readable(s + 0x80, 4) ? Get<uint32_t>(s + 0x80) : 0u);
  }
  auto hf = anim ? g_hide_freed.find(anim) : g_hide_freed.end();
  if (hf != g_hide_freed.end()) {
    static std::unordered_map<uint64_t, bool> said_hide;
    if (!said_hide[s]) {
      said_hide[s] = true;
      Log("[spriteprobe] frame %ld: BGSprite %#llx draws animation %#llx that the hide of building %#llx FREED at frame "
          "%llu (frame index %u)\n", FrameNumber(), static_cast<unsigned long long>(s),
          static_cast<unsigned long long>(anim), static_cast<unsigned long long>(hf->second[0]),
          static_cast<unsigned long long>(hf->second[1]), Readable(s + 0x80, 4) ? Get<uint32_t>(s + 0x80) : 0u);
    }
  }
  auto& a = armed[s];
  if (anim && a[0] != anim) { WatchFree(anim, s); a[0] = anim; }
  if (frames && a[1] != frames) { WatchFree(frames, s | 1); a[1] = frames; }
  h.Original();
}

// Building hide / show probe (tests only, with ARC_SPRITE_PROBE=1; 2026-12-10). The sandbox crash's animation was
// freed by BuildingInstance's hide (vtable +0x1e8, 0x11e9c98) through its art release 0x11d77cc, which also runs
// 0x1158dd4 on the sprite node (building +0x50): every child sprite but the first is deleted (children vector
// +0xc0 / +0xc8). The first keeps its animation (+0x60) though the art was released. Logged here: each hide and show
// with that sprite's animation before and after, and whether the hide freed it; a later draw of a sprite with an
// animation a hide freed is reported by the draw probe above (exact addresses, not the free watch's near matches).
uint64_t FirstSprite(uint64_t building) {
  const uint64_t node = Readable(building + 0x50, 8) ? Ptr(building + 0x50) : 0;
  if (!node || !Readable(node + 0xc0, 16)) return 0;
  const uint64_t b = Ptr(node + 0xc0), e = Ptr(node + 0xc8);
  return b && e > b && Readable(b, 8) ? Ptr(b) : 0;
}
uint64_t AnimOf(uint64_t sprite) { return sprite && Readable(sprite + 0x60, 8) ? Ptr(sprite + 0x60) : 0; }
long NodeChildren(uint64_t building) {
  const uint64_t node = Readable(building + 0x50, 8) ? Ptr(building + 0x50) : 0;
  if (!node || !Readable(node + 0xc0, 16)) return -1;
  return static_cast<long>((Ptr(node + 0xc8) - Ptr(node + 0xc0)) / 8);
}

void BuildingVisProbe(Hooked& h, bool hide) {
  const uint64_t bld = h.X(0);
  const uint64_t flags = Readable(bld + 0x1d0, 8) ? Get<uint64_t>(bld + 0x1d0) : 0;
  const uint64_t s0 = FirstSprite(bld), a0 = AnimOf(s0);
  const long n0 = NodeChildren(bld);
  h.Original();  // the hide's animation is armed (exactly) by BuildingHideHook
  const uint64_t flags1 = Readable(bld + 0x1d0, 8) ? Get<uint64_t>(bld + 0x1d0) : 0;
  const uint64_t s1 = FirstSprite(bld), a1 = AnimOf(s1);
  const long n1 = NodeChildren(bld);
  const bool freed = hide && a0 && FreedAt(a0) == FrameNumber();
  if (freed) g_hide_freed[a0] = {bld, static_cast<uint64_t>(FrameNumber())};
  static int said = 0;
  static long hides = 0, shows = 0, changed = 0;
  const bool acted = (flags ^ flags1) & 0x80;
  if (acted) ++(hide ? hides : shows);
  if (acted && a0 != a1) ++changed;
  if (acted && ((hides + shows) % 500 == 0))
    Log("[bldprobe] frame %ld: %ld hides, %ld shows, %ld changed the first sprite's animation\n", FrameNumber(), hides,
        shows, changed);
  // Not the town load (hundreds of hides at once); after it the first 300, and every one that frees or changes.
  if (acted && FrameNumber() > 500 && (said < 300 || freed || a0 != a1)) {
    ++said;
    Log("[bldprobe] frame %ld: %s building %#llx: sprites %ld -> %ld, first %#llx anim %#llx -> sprite %#llx anim %#llx%s\n",
        FrameNumber(), hide ? "hide" : "show", static_cast<unsigned long long>(bld), n0, n1,
        static_cast<unsigned long long>(s0), static_cast<unsigned long long>(a0), static_cast<unsigned long long>(s1),
        static_cast<unsigned long long>(a1), freed ? " (the hide FREED that animation)" : "");
    // Which building, and why: its class (vtable, image offset), its squared distance from the screen centre (+0x26c)
    // against the cull limit (the cached diagonal, squared), its flags.
    const uint64_t vt = Ptr(bld);
    Log("[bldprobe]   building vtable %#llx, distance^2 %.0f, limit %.0f, flags %#llx -> %#llx\n",
        static_cast<unsigned long long>(vt ? vt - At(0) : 0), static_cast<double>(Get<float>(bld + 0x26c)),
        static_cast<double>(Ref<float>(At(0x1adfb88))), static_cast<unsigned long long>(flags),
        static_cast<unsigned long long>(flags1));
  }
}
void BuildingShowProbeHook(Hooked& h) { BuildingVisProbe(h, false); }

// Sprite guard (always on; 2026-12-10, CODE-MAP "A crash in this sprite draw"). On a first start, the hide of the
// building being placed (culling, the frame after a placement tap) can free the art its surviving first sprite still
// points at (+0x60); the next draws after it is shown again read freed memory, and crash once that memory is reused.
// Seen in Nick's sandbox and in 1 of 5 hidden first-start replays; the culling source does what the game's own
// routine does, so the game has the same fault. Each hide that may act arms that animation for an exact free; if the
// hide freed it, the sprite is not drawn while it still points there (logged). ARC_SPRITE_GUARD_TEST=1 treats the
// first sprite drawn after frame 1000 as if its animation had been freed, to test the skip.
std::mutex g_dead_mu;
std::unordered_map<uint64_t, uint64_t> g_dead_anim;  // sprite -> the animation its building's hide freed
std::atomic<bool> g_any_dead{false};
bool g_probe = false;

void BuildingHideHook(Hooked& h) {
  const uint64_t bld = h.X(0);
  const bool may_act = Readable(bld + 0x1d0, 8) && !(Get<uint64_t>(bld + 0x1d0) & 0x200080);
  const uint64_t s0 = may_act ? FirstSprite(bld) : 0, a0 = AnimOf(s0);
  if (a0) WatchFreeExact(a0, s0);
  if (g_probe) BuildingVisProbe(h, true);
  else h.Original();
  if (!a0) return;
  const bool freed = FreedAt(a0) == FrameNumber();
  if (!freed) {
    UnwatchFree(a0);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_dead_mu);
    g_dead_anim[s0] = a0;
    g_any_dead.store(true);
  }
  Log("[spriteguard] frame %ld: the hide of building %#llx freed the animation %#llx of its sprite %#llx; that sprite "
      "is not drawn while it points there\n", FrameNumber(), static_cast<unsigned long long>(bld),
      static_cast<unsigned long long>(a0), static_cast<unsigned long long>(s0));
}

void SpriteDrawHook(Hooked& h) {
  static const bool test = SettingIs("ARC_SPRITE_GUARD_TEST", '1');
  static bool tested = false;
  if (test && !tested && FrameNumber() > 1000 && AnimOf(h.X(0))) {
    // Test: the first sprite drawn after frame 1000 is treated as if a hide had freed its animation.
    tested = true;
    std::lock_guard<std::mutex> lock(g_dead_mu);
    g_dead_anim[h.X(0)] = AnimOf(h.X(0));
    g_any_dead.store(true);
    Log("[spriteguard] frame %ld: TEST: sprite %#llx treated as if its animation %#llx had been freed\n", FrameNumber(),
        static_cast<unsigned long long>(h.X(0)), static_cast<unsigned long long>(AnimOf(h.X(0))));
  }
  if (g_any_dead.load(std::memory_order_relaxed)) {
    const uint64_t s = h.X(0);
    std::lock_guard<std::mutex> lock(g_dead_mu);
    auto it = g_dead_anim.find(s);
    if (it != g_dead_anim.end()) {
      if (AnimOf(s) == it->second) {
        static long skipped = 0;
        if (++skipped == 1 || skipped % 100000 == 0)
          Log("[spriteguard] frame %ld: %ld draws skipped (sprite %#llx)\n", FrameNumber(), skipped,
              static_cast<unsigned long long>(s));
        return;  // the caller (BGSceneSpriteNode 0x1158f6c) does not use the result
      }
      g_dead_anim.erase(it);  // the sprite has other art now (or is another sprite at that address)
      g_any_dead.store(!g_dead_anim.empty());
    }
  }
  if (g_probe) SpriteDrawProbeHook(h);
  else h.Original();
}

// GameState_BuildingSelected (vtable 0x19ed378) as last seen by its update (method 7, 0x805a04, called through the
// vtable): the resize code sets its refresh byte (+0x2d5) when the building panel is up (2026-12-01).
// 2026-12-16: menu 19 is also the window of three other states, and the dump's broke on a resize (the game's own too,
// run g15): GameState_SpecialEventJobList (the dump and depots; update 0x904ad4, its byte +0x9c), GameState_JobList
// (buildings with their own list of jobs; update 0x85ead4, its byte +0x438) and GameState_Census (update 0x8e09ec,
// empty: no byte of its own, so the window is hidden and shown again as its entry 0x8e012c does). The state that is open
// is the one whose update ran last.
std::atomic<uint64_t> g_panel_state{0};
std::atomic<long> g_panel_frame{-100};
std::atomic<bool> g_census_again{false};
void PanelStateUpdateHook(Hooked& h) {
  g_panel_state.store(h.X(0));
  g_panel_frame.store(FrameNumber());
  h.Original();
}
void CensusUpdateHook(Hooked& h) {
  const uint64_t state = h.X(0);
  PanelStateUpdateHook(h);
  if (!g_census_again.exchange(false)) return;
  const uint64_t mgr = Ref<uint64_t>(At(0x1ae0128));
  Call(0x1294380, Regs{mgr, 0x13});
  Call(0xc28c84, Regs{Call(0x1293234, Regs{mgr, 0x13, 1}).x0, 0});
  Call(0x1292e70, Regs{mgr, 0x13, state + 0x28, 0, 0, 0});
  Call(0x129467c, Regs{state + 0x30});
  // Then the entry centres it on the screen (0xe1b9dc: menu, and a box of x, y, z, width, height). Without that it stayed
  // at the left edge after a resize (2026-12-16, regression case building-windows).
  const uint64_t menu = Call(0x1293234, Regs{mgr, 0x13, 1}).x0, ui = Ref<uint64_t>(At(0x1ae46a8));
  if (!menu || !ui) return;
  alignas(8) float box[6] = {0, 0, 0, Ref<float>(menu + 0x94), Ref<float>(menu + 0x98), 0};
  Call(0xe1b9dc, Regs{Ref<uint64_t>(ui + 0xc0), menu, reinterpret_cast<uint64_t>(box)});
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

// A character's job list opens at the top (2026-12-03, Nick: "when clicking a character (or clicking the top left
// icon to select an idle character) their list of activities should load at the top of the scrollable list, not
// somewhere random in the middle. this should not take precedence over navigating to a task job from the task
// interface"). GameState_CharacterSelected's panel builder 0x891a10(state, mode) in mode 0 builds menu 19's job rows;
// when the state holds a job to show (+0x168, copied on entry from the job its caller passed to 0x123e0a8, as a quest
// task's "Do it" does) it scrolls that row to the top through the list's SetScroll (BGMenuScrollable method 27,
// vtable +0xd8, 0x1406a10). With no job (a click on the character, the idle-character button: 0x104bbe0 passes 0) it
// does not touch the scroll, and menu 19's list is reused between panels, so it opened wherever the previous list
// had been scrolled. Here, after the game's builder and only when it had no job: the same SetScroll with y 0.
// ARC_JOBLIST_TOP=0 turns it off.
void CharacterPanelHook(Hooked& h) {
  const uint64_t st = h.X(0);
  const uint64_t mode = h.X(1) & 0xffffffffu;
  h.Original();
  // Mode 1 is the busy character's panel (no job list; runs jt21 / jt22).
  if (mode != 0 || SettingOff("ARC_JOBLIST_TOP")) return;
  const uint64_t job = st && Readable(st + 0x160, 0x10) ? Ref<uint64_t>(st + 0x168) : 0;
  if (!st || !Readable(st + 0x160, 0x10) || job) return;  // a job to show: the game's scroll
  uint64_t mgr = 0;
  if (!Read(Base() + 0x1ae0128, &mgr) || !mgr) return;
  const uint64_t menu = Call(0x1293234, {mgr, 0x13, 1}).x0;  // MenuManager_GetMenu(mgr, 19, 1), as the builder does
  uint64_t mvt = 0, find = 0;
  if (!menu || !Read(menu, &mvt) || !Read(mvt + 0x40, &find) || !find) return;
  const uint64_t list = CallAt(find, {menu, 0, 0x31}).x0;  // the builder's lookup of the scrolling list (0x89208c)
  uint64_t lvt = 0, set_scroll = 0;
  if (!list || !Read(list, &lvt) || lvt != At(0x1a51e50) || !Readable(list + 0x118, 8)) return;
  if (!Read(lvt + 0xd8, &set_scroll) || !set_scroll) return;
  const float sx = Ref<float>(list + 0x118), sy = Ref<float>(list + 0x11c);
  // In every hidden run (2026-12-03, jt13-jt22: reopening, switching characters, the pan route) the game had
  // already put the list at 0 here, so this acts only in whatever case Nick saw the list open mid-way.
  if (sy == 0.0f) return;
  CallAt(set_scroll, {list, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int>(sx))) & 0xffffffffu, 0});
  static int said = 0;
  if (said++ < 20) Log("[joblist] character panel with no job to show: list scroll %.0f,%.0f -> %.0f,0\n", sx, sy, sx);
}

// The warning sound (2026-12-08, Nick: "when i hit the inventory button it works just fine but i hear the error
// noise"). 0x724abc plays the sound named uiwarning (the sound table 0x10a1420 maps it to 03_warning_open.wav), the
// same way 0x72497c plays uibutton: look the name up in the sound set and hand it to 0x7263b0. Its direct callers:
// 0xbbff14 (the need-more-money popup), 0x82a100 (group storage ungroup confirmation), 0x8b12d4, 0x88d764 and
// 0x9d0b60 (a Get More button, through a vtable). Each call is logged with its caller.
// Not played for the popups the port hides (Nick 2026-12-08, "only hidden popups"): the Kwik-E-Mart wait and
// connection-error popups (store.cpp KwikPopupHidden); every popup that is seen keeps its sound.
// ARC_WARNING_SOUND=0 skips it everywhere, =1 plays it everywhere.
void WarningSoundHook(Hooked& h) {
  const uint64_t from = h.X(30) - Base();
  static const bool off = SettingOff("ARC_WARNING_SOUND"), on = SettingIs("ARC_WARNING_SOUND", '1');
  const bool skip = off || (!on && detail::KwikPopupHidden());
  static int said = 0;
  if (said++ < 200)
    Log("[sound] uiwarning from %#llx%s\n", static_cast<unsigned long long>(from), off ? " (not played: switched off)" : skip ? " (not played: a hidden popup)" : "");
  if (!skip) h.Original();
}

// Mute Merrymakers (2026-12-16, the F1 panel's Sound tab, MuteMerrymakers in settings.ini, live). Every sound effect the
// game starts goes through 0x13e9c38(player, category, sound), and no sound (0) is an answer it already takes: it plays
// nothing and returns 0. A tap on a merrymaker runs a script whose sound action names Merrymaker_Tap; a sound keeps the id
// of its name at +0x88 (0x13e4e78 makes it, 0x13d3a50 the id), so the events and files that carry it do not matter.
// ARC_TRACE_SOUND=1 also logs each time it is played.
void PlaySoundHook(Hooked& h) {
  static const bool trace = SettingIs("ARC_TRACE_SOUND", '1');
  const bool mute = SettingIs("ARC_MUTE_MERRYMAKERS", '1');
  if (h.X(2) && (mute || trace)) {
    static const uint64_t name = Call(0x13d3a50, {Addr("Merrymaker_Tap")}).x0;
    if (name && Ptr(h.X(2) + 0x88) == name) {
      static int said = 0;
      if (said++ < 20) Log("[sound] a merrymaker's sound was %splayed\n", mute ? "not " : "");
      if (mute) h.SetX(2, 0);
    }
  }
  h.Original();
}

// A menu picture is handed its place in the art atlas each frame (0x1400b7c(element, place)) and measures it only when the
// place is another one than before. A place that was given up and filled with another picture keeps its address, so the
// element went on with the old picture's size and offset: the idle citizens button showed some portraits low and to the
// right until the HUD had been hidden once (Nick, 2026-12-17). A place whose size changed counts as a new one.
// ARC_PICTURE_PLACE=0 leaves the game's way and only logs.
void PicturePlaceHook(Hooked& h) {
  const uint64_t element = h.X(0), place = h.X(1);
  if (place && !Ref<uint64_t>(element + 0x140) && Ref<uint64_t>(element + 0x148) == place) {
    const float w = Ref<float>(place + 0x18) * static_cast<float>(Ref<int32_t>(place + 0x28));
    const float high = Ref<float>(place + 0x1c) * static_cast<float>(Ref<int32_t>(place + 0x2c));
    if (w != Ref<float>(element + 0xe0) || high != Ref<float>(element + 0xe4)) {
      static const bool off = SettingOff("ARC_PICTURE_PLACE");
      static long said = 0;
      if (++said <= 200)
        Log("[picture] frame %ld: a place was filled with another picture: %.0f x %.0f, now %.0f x %.0f%s\n", FrameNumber(),
            Ref<float>(element + 0xe0), Ref<float>(element + 0xe4), w, high, off ? " (left as it is)" : "");
      if (!off) Ref<uint64_t>(element + 0x148) = 0;
    }
  }
  h.Original();
}

// ARC_TRACE_GOTO=1: logs every gotoState step a game script runs (GotoStateAction, vtable 0x1a2c4f8, method 4
// 0x10a7be4): the state now, the state already asked for and its rank (machine +0x7c), and whether the step asked for
// a change. The step does nothing when a change of rank above 0 is still waiting.
const char* StateName(uint64_t state) {
  if (!state || !Readable(state, 8)) return "(none)";
  const uint64_t s = CallAt(Ref<uint64_t>(Ref<uint64_t>(state) + 0xa8), Regs{state}).x0;
  return s && Readable(s, 1) ? reinterpret_cast<const char*>(s) : "(?)";
}
void GotoStateTraceHook(Hooked& h) {
  const uint64_t action = h.X(0), machine = Call(0xe26364, Regs{}).x0;
  const bool ok = machine && Readable(machine, 0x80);
  const uint64_t now = ok ? Ptr(machine + 0x28) : 0, asked = ok ? Ptr(machine + 0x30) : 0;
  const int rank = ok ? Ref<int32_t>(machine + 0x7c) : -1;
  h.Original();
  const uint64_t after = ok ? Ptr(machine + 0x30) : 0;
  Log("[goto] frame %ld: step %#llx force %d wait %d; now %s, asked %s rank %d; after the step asked %s%s\n", FrameNumber(),
      static_cast<unsigned long long>(action), Ref<uint8_t>(action + 0x5c), Ref<uint8_t>(action + 0x5d), StateName(now),
      StateName(asked), rank, StateName(after), after == asked ? " (no change)" : "");
}

// With it, the steps before it in the scripts seen so far: runScript (0x1200318) and pantoobject (PanToObjectAction,
// vtable 0x1a18990: run 0xf241bc, each frame 0xf26698, cut short 0xf26ac0). A step is over when its +0x28 is 2.
template <int N>
void StepTraceHook(Hooked& h) {
  static const char* const kNames[] = {"runScript", "pan run", "pan frame", "pan cut short"};
  const uint64_t action = h.X(0);
  const int before = Ref<int32_t>(action + 0x28);
  h.Original();
  const int after = Ref<int32_t>(action + 0x28);
  static uint64_t last = 0;
  if (N == 2 && before == after && last == action) return;  // one line a pan, and one when it ends
  last = action;
  Log("[goto] frame %ld: %s %#llx state %d to %d\n", FrameNumber(), kNames[N], static_cast<unsigned long long>(action),
      before, after);
}

// And every script start: ScriptManager_Run 0xf78110(manager, script reference, x2, variables, w4, w5, w6, x7). The
// reference holds the script name (+0) and its package (+0x18). The manager holds one script at a time that the others
// wait for (+0xb0) and its state (+0xe0: 0 none); while that is not 0 a new script is put in line or dropped.
void ScriptRunTraceHook(Hooked& h) {
  const uint64_t manager = h.X(0), ref = h.X(1);
  const int w4 = static_cast<int>(h.X(4)), w5 = static_cast<int>(h.X(5)), w6 = static_cast<int>(h.X(6));
  auto text = [](uint64_t p) { return p && Readable(p, 1) ? reinterpret_cast<const char*>(p) : "(?)"; };
  const std::string name = ref && Readable(ref, 0x20) ? text(Ptr(ref)) : "(?)";
  const std::string package = ref && Readable(ref, 0x20) ? text(Ptr(ref + 0x18)) : "(?)";
  const uint64_t caller = h.X(30) - At(0);
  const int before = Ref<int32_t>(manager + 0xe0);
  const uint64_t held = Ptr(manager + 0xb0);
  static std::unordered_map<uint64_t, std::string> names;
  h.Original();
  const int after = Ref<int32_t>(manager + 0xe0);
  const uint64_t held_after = Ptr(manager + 0xb0);
  if (held_after && held_after != held) names[held_after] = package + ":" + name;
  Log("[goto] frame %ld: from %#llx run %s:%s (%d %d %d): hold %d by %s, then %d%s\n", FrameNumber(),
      static_cast<unsigned long long>(caller), package.c_str(), name.c_str(), w4,
      w5, w6, before, held ? (names.count(held) ? names[held].c_str() : "an earlier script") : "none", after,
      held_after != held ? " (this one now holds)" : "");
}

// A touched building whose own script did not start (2026-12-18; Nick: the Exotic Petting Zoo showed only its name bar,
// the Best Snowman Ever nothing to do). The game runs one script at a time on an object: the event starter 0x107ace8
// asks 0xf78c70 and the script starter ScriptManager_Run 0xf78110 asks again, both through 0xf79374(manager, object,
// script, flag), and both with no script, so that ANY script running on the object counts. An event's script is then
// not started at all, and a script started another way is put in line and tried again every frame. A building with a
// looping idle script (the petting zoo's animals: 3 to 5 seconds of every 10 or so) therefore ignored about one touch
// in three: the plain building window stayed up with only its name, and the level panel came seconds later or never.
// The idle script is marked parallel="true" in the game's data (bit 0 of the flags byte, +0x60 of the script a running
// entry points to at +0x78), and for a parallel script the starter itself only looks for the same script. The rule
// here, for those two questions: a parallel script that is running on the object does not keep another script from
// starting. The running entries are the manager's list at +0x90 (next at +0); each has its objects at +0x58 / +0x60,
// 16 bytes each: a pointer and its kind (0 the object, 3 a handle that 0x10a7418 turns into one).
// ARC_PARALLEL_SCRIPTS=0: the game's own.
// True only when the walk itself finds what made the game say yes: at least one entry on the object that the game
// counts, and every such entry parallel. With no object the game counts every running entry, and an entry whose script
// has bit 0x40 it does not count at all; in both cases, and whenever the walk finds nothing, the game's answer stands.
bool OnlyParallelScriptsOn(uint64_t manager, uint64_t object) {
  if (!object) return false;
  const uint64_t head = manager + 0x90;
  int steps = 0, counted = 0;
  for (uint64_t node = Ptr(head); node && node != head; node = Ptr(node)) {
    if (++steps > 4096 || !Readable(node, 0x80)) return false;
    const uint64_t first = Ptr(node + 0x58), last = Ptr(node + 0x60);
    if (first == last || last < first || last - first > 0x10000 || !Readable(first, last - first)) continue;
    bool here = false;
    for (uint64_t e = first; e + 0x10 <= last && !here; e += 0x10) {
      const int kind = Ref<int32_t>(e + 8);
      const uint64_t p = Ptr(e);
      if (kind == 0) here = p == object;
      else if (kind == 3) here = p && Call(0x10a7418, Regs{p}).x0 == object;
      else break;  // the game stops at the first entry of another kind
    }
    if (!here) continue;
    const uint64_t script = Ptr(node + 0x78);
    if (!script || !Readable(script, 0x68)) return false;  // the game says busy for an entry with no script
    const uint8_t flags = Ref<uint8_t>(script + 0x60);
    if (flags & 0x40) continue;      // the game does not count this one
    if (!(flags & 1)) return false;  // one that does block
    ++counted;
  }
  return counted > 0;
}
void ScriptBusyHook(Hooked& h) {
  constexpr uint64_t kAfterStartAsk = 0xf784a0, kAfterEventAsk = 0xf78d38;  // where the two questions return to
  const uint64_t manager = h.X(0), object = h.X(1), from = h.X(30);
  const bool ours = !h.X(2) && (from == At(kAfterStartAsk) || from == At(kAfterEventAsk));
  h.Original();
  if (!ours || !(h.X(0) & 1) || !manager || !Readable(manager, 0xa0) || !OnlyParallelScriptsOn(manager, object)) return;
  static long said = 0;
  if (++said <= 20 || Setting("ARC_TRACE_GOTO"))
    Log("[scripts] frame %ld: only a parallel script runs on the object: the new script may start\n", FrameNumber());
  h.SetX(0, 0);
}

}  // namespace

namespace detail {

void InstallTown() {
  Hook(0x1400b7c, PicturePlaceHook);
  Hook(0x13e9c38, PlaySoundHook);
  Hook(0x724abc, WarningSoundHook);
  Hook(0x805a04, PanelStateUpdateHook);
  Hook(0x904ad4, PanelStateUpdateHook);
  Hook(0x85ead4, PanelStateUpdateHook);
  Hook(0x8e09ec, CensusUpdateHook);
  Hook(0xdd66d0, LandSessionUpdateHook);
  Hook(0x891a10, CharacterPanelHook);
  g_probe = SettingIs("ARC_SPRITE_PROBE", '1');
  Hook(0x1439acc, SpriteDrawHook);    // BGSprite method 3: the guard, and the probe when on
  Hook(0x11e9c98, BuildingHideHook);  // BuildingInstance +0x1e8; also called directly from 0xeed5ac
  if (g_probe) Hook(0x11e9d0c, BuildingShowProbeHook);  // +0x1f0; also called directly from 0xeed4d0
  if (!SettingOff("ARC_PARALLEL_SCRIPTS")) Hook(0xf79374, ScriptBusyHook);
  if (Setting("ARC_TRACE_GOTO")) {
    Hook(0x10a7be4, GotoStateTraceHook);
    Hook(0x1200318, StepTraceHook<0>), Hook(0xf241bc, StepTraceHook<1>), Hook(0xf26698, StepTraceHook<2>);
    Hook(0xf26ac0, StepTraceHook<3>);
    Hook(0xf78110, ScriptRunTraceHook);
  }
}

// Wheel mode (2026-11-30): zoom (a two-finger pinch) when the town is what is on screen -- the MenuManager shows only
// HUD-family menus -- otherwise scroll, which menus with lists need.
bool TownShowing(uint64_t mgr) {
  bool hud = false, other = false;
  int other_id = -1;
  for (int id = 0; id < kMenuCount && !other; ++id) {
    const uint64_t menu = Menu(mgr, id);
    if (!menu || !Ref<uint8_t>(menu + 0xa5)) continue;
    // Also the town's own panels (2026-12-01, Nick: in move mode the wheel panned instead of zooming): 19,
    // eMenu_Status (a selected building's or character's panel), and 7, eMenu_PlaceLand (placing a land
    // expansion). The town is still what is on screen with these up.
    // And (2026-12-01 late, Nick: no wheel zoom in move mode or in the friend town; menus from his log): move mode
    // (GameState_Rearrange) shows 5 eMenu_Decoration, 123 eMenu_TipText and, with a building picked up, 6
    // eMenu_ReorganizeOptions; a friend's town (FriendState) shows 4 eMenu_FriendHUD.
    // And (2026-12-22, Nick: while placing a building the wheel pans; menus from his logs): placing a building that
    // is paid for on the spot (GameState_PlaceBuilding) shows 6 and 135, eMenu_BuildingPlacementCurrencyMenu, the
    // strip with what it costs. In 3 of his 7 placements it was up; without it the wheel already zoomed.
    const bool hud_family = id == 2 || id == 3 || id == 24 || id == 25 || id == 71 || id == 75 || id == 19 ||
                            id == 7 || id == 4 || id == 5 || id == 6 || id == 123 || id == 135;
    (hud_family ? hud : other) = true;
    if (!hud_family) other_id = id;
  }
  // What keeps the wheel from zooming, said when it changes (tests and play logs).
  static int last_other = -2;
  const int now_other = hud ? other_id : -1;
  if (now_other != last_other) {
    last_other = now_other;
    static int said = 0;
    if (now_other >= 0 && said++ < 200) Log("[wheel] the town HUD is up with menu %d over it: the wheel scrolls\n", now_other);
  }
  return hud && !other;
}

// The friends map alone on screen (2026-12-22, Nick: the wheel should scroll it left and right): menu 0,
// eMenu_FriendMap, with nothing but its own company showing (24 the bottom buttons, 75 the friend points box; menus
// from his log of that day). Any other menu over it (the Friends list, a popup) keeps the wheel a scroll down a list.
bool FriendMapShowing(uint64_t mgr) {
  const uint64_t map = Menu(mgr, 0);
  if (!map || !Ref<uint8_t>(map + 0xa5)) return false;
  for (int id = 1; id < kMenuCount; ++id) {
    const uint64_t menu = Menu(mgr, id);
    if (menu && Ref<uint8_t>(menu + 0xa5) && id != 24 && id != 75) return false;
  }
  static bool said = false;
  if (!said) said = true, Log("[wheel] the friends map is on screen: the wheel drags across\n");
  return true;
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
// menu 19, rebuilds the rows and shows it again, at the new size. The other states with this window: see g_panel_state.
bool RequestBuildingPanelRefresh() {
  const uint64_t st = g_panel_state.load();
  const long ago = FrameNumber() - g_panel_frame.load();
  // Each kind by its own size (2026-12-16, case building-windows: the census, a smaller object, was asked for 0x2d8
  // bytes like the building's, and now and then was refused).
  const uint64_t vt = st && ago <= 3 && Readable(st, 8) ? Ref<uint64_t>(st) : 0;
  const auto set = [&](uint64_t off) {
    if (!Readable(st + off, 1)) return false;
    Ref<uint8_t>(st + off) = 1;
    return true;
  };
  bool done = false;
  if (vt == At(0x19ed378)) done = set(0x2d5);
  else if (vt == At(0x19f8088)) done = set(0x9c);
  else if (vt == At(0x19f13f0)) done = set(0x438);
  else if (vt == At(0x19f7168)) done = g_census_again = true;
  if (!done) {
    Log("[window] building panel: state %#llx, last update %ld frames ago, vtable +%#llx, 0x2d8 bytes readable %d\n",
        static_cast<unsigned long long>(st), ago, static_cast<unsigned long long>(vt ? vt - At(0) : 0), st ? Readable(st, 0x2d8) : 0);
    return false;
  }
  return true;
}

bool SaveNow() {
  const uint64_t s = g_land_session.load();
  if (!s || !Readable(s + 0xb00, 0x70) || !Readable(s + 0xf58, 8)) return false;
  float& t1 = Ref<float>(s + 0xf58);
  float& t2 = Ref<float>(s + 0xf5c);
  const uint8_t armed = Ref<uint8_t>(s + 0xb05);
  Log("[save] exit: save timers %.1f s and %.1f s (armed %u) set to 0\n", t1, t2, armed);
  t1 = 0.f;
  t2 = 0.f;
  // Not armed: the game's update counts the timers down but posts no save (2026-12-04; was reported as asked).
  return armed != 0;
}

}  // namespace mods
