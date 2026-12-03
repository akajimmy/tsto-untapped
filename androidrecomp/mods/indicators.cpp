// indicators.cpp -- floating indicators follow the zoom (local, 2026-12-01; moved from arc_boot.cpp 2026-12-02).
//
// Nick: "keep the size of floating collect things relative to the buildings". The floating icons over buildings and
// characters (money ready, quest bubbles, job done) are IndicatorItems (vtable 0x1a425d0, subclasses 0x1a426a0,
// 0x1a42770): UI containers (BGMenuContainer) children of a BGMenuController, placed each frame in screen pixels, so
// they keep their screen size at any zoom. Found with run ind3 (hardware watch on an item's x): IndicatorManager's
// update 0x12a9f08 calls 0x12a10f4 per item, which projects the item's world anchor (0x105d7fc), takes the item's
// width (+0xb8) and height (+0xbc) and writes the matrix translation directly (x at +0x14, y at +0x24): x = anchor x
// - w/2 (type +0x164 == 0) or - w/4 (other types), y = anchor y - h; types 1, 28 and 44 are not offset. The game
// never sets their scale.
// The manager is [game + 0x20] (Game_UpdateFrame_dt 0x9d4f70's x0); its items are the values (node +0x28) of a
// std::map whose header is manager +0x28 and first node manager +0x30.
// After the game's frame update, each item's matrix gets the scale s = zoom / reference (only below 1: zoomed in they
// stay the game's size), and its translation moves so the anchor point stays where the game put it. The matrix is
// row-major from +0x8 (m00 +0x8, m11 +0x1c); children are drawn through it, so the whole bubble scales.
// ARC_INDICATOR_SCALE=0 turns this off; ARC_INDICATOR_ZOOM_REF (default 0.75, the game's starting zoom) is the zoom at
// which they have the game's size.

#include <cstdio>
#include <cstdlib>
#include <map>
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

struct IndicatorFix {
  float x, y, s;  // what was written last frame, so a frame the game skips is not offset twice
};
std::unordered_map<uint64_t, IndicatorFix> g_indicator_fix;
std::map<std::string, std::pair<int, std::string>> g_indicator_kinds;  // ARC_INDICATOR_DUMP, one walk's tally
uint64_t g_game = 0;  // Game_UpdateFrame_dt's object, from the last frame (IndicatorButtons)

bool IsIndicator(uint64_t item) {
  const uint64_t vt = Ptr(item), base = Base();
  return vt == base + 0x1a425d0 || vt == base + 0x1a426a0 || vt == base + 0x1a42770;
}

// The next node of the manager's tree, as the game's own step 0x1456dc4 takes it: right child at +0, left at +8,
// parent at +0x10, the header (manager +0x28) as the end. (Run ind4 hung with a libc++-style walk: wrong layout.)
uint64_t NextNode(uint64_t node) {
  uint64_t x = node;
  if (uint64_t r = Ptr(x)) {
    x = r;
    for (int g = 0; g < 4096; ++g) {
      const uint64_t l = Ptr(x + 8);
      if (!l) break;
      x = l;
    }
  } else {
    uint64_t y = Ptr(x + 0x10);
    for (int g = 0; y && x == Ptr(y) && g < 4096; ++g) {
      x = y;
      y = Ptr(y + 0x10);
    }
    if (Ptr(x) != y) x = y;
  }
  return x;
}

void ScaleIndicators(uint64_t game) {
  const uint64_t base = Base();
  static const float ref = [] {
    const float v = SettingFloat("ARC_INDICATOR_ZOOM_REF", 0.75f);
    return v > 0.05f ? v : 0.75f;
  }();
  const uint64_t cam = detail::TownCamera();
  if (!cam || !Readable(cam + 0x84, 4)) return;
  const float zoom = Ref<float>(cam + 0x84);
  if (!(zoom > 0.01f && zoom < 10.f)) return;
  const float s = zoom < ref ? zoom / ref : 1.f;
  const uint64_t mgr = Ptr(game ? game + 0x20 : 0);
  if (!mgr || !Readable(mgr, 0x38)) return;
  const uint64_t header = mgr + 0x28;
  uint64_t node = Ptr(mgr + 0x30);
  for (int guard = 0; node && node != header && guard < 4096; ++guard) {
    const uint64_t item = Ptr(node + 0x28);
    const uint64_t vt = Ptr(item);
    // ARC_INDICATOR_DUMP=1 (2026-12-01): every 300 frames, one line per kind of item in the manager's tree (class,
    // type, size, how many, one position), scaled or not -- to see which icons the scaling misses.
    static const bool dump = Setting("ARC_INDICATOR_DUMP") != nullptr;
    auto& kinds = g_indicator_kinds;
    if (dump && FrameNumber() % 300 == 0 && item && Readable(item, 0x180)) {
      char key[96], where[64];
      snprintf(key, sizeof key, "vtable +%#llx type %d size %dx%d", static_cast<unsigned long long>(vt - base),
               Ref<int32_t>(item + 0x164), Ref<int32_t>(item + 0xb8), Ref<int32_t>(item + 0xbc));
      snprintf(where, sizeof where, "at %.0f,%.0f m00 %.2f", Ref<float>(item + 0x14), Ref<float>(item + 0x24),
               Ref<float>(item + 0x8));
      auto& k = kinds[key];
      k.first++;
      k.second = where;
    }
    if (vt == base + 0x1a425d0 || vt == base + 0x1a426a0 || vt == base + 0x1a42770) {
      if (Readable(item, 0x180)) {
        float* m = &Ref<float>(item + 0x8);  // m[0] m00, m[3] x, m[5] m11, m[7] y
        const int32_t type = Ref<int32_t>(item + 0x164);
        const int32_t w = Ref<int32_t>(item + 0xb8);
        const int32_t h = Ref<int32_t>(item + 0xbc);
        // Dropped rewards (the XP sign, cash bill: types 5 and 7 in run ind9, size 0 x 0) hold only a tap button;
        // their picture is drawn by something else and keeps its size, so scaling them would only shrink the tap
        // area. They are left as the game has them.
        // Land price tags (type 11, 285 x 105, in land placing mode) sit under their own controller and are placed
        // differently; scaling and shifting them left their tap area off the tag (Nick, 2026-12-01: land could not
        // be bought; run land11: with scaling off a tap on a tag opens the buy confirmation). Left as the game has them.
        // Zero-size types that DO draw through their own matrix and so can be scaled (2026-12-01):
        // ARC_INDICATOR_ZERO_TYPES=43,NN lists them (default below, once confirmed by runs).
        static const std::set<int> zero_ok = [] {
          std::set<int> out;
          // Default 43 (job done, the thumbs up) and 44 (quest mark): runs ind21 / ind22 / ind23, 2026-12-01.
          // And 1: the quest-giver "!" bubble over a character (IndicatorItemWithJobCompletionListener, 0 x 0), which
          // Nick's Springfield town has and the local test town does not (run sf1, 2026-12-01).
          const char* e = Setting("ARC_INDICATOR_ZERO_TYPES");
          if (!e) e = "1,43,44";
          for (const char* p = e; *p;) {
            char* end = nullptr;
            const long v = strtol(p, &end, 10);
            if (end == p) break;
            out.insert(static_cast<int>(v));
            p = *end == ',' ? end + 1 : end;
          }
          return out;
        }();
        if ((w == 0 && h == 0 && !zero_ok.count(type)) || type == 11) {
          g_indicator_fix.erase(item);
          goto next;
        }
        {
          const bool unshifted = type == 1 || type == 28 || type == 44;
          const float offx = unshifted ? 0.f : static_cast<float>(static_cast<int32_t>((type == 0 ? 2.f : 1.f) * w * 0.25f));
          const float offy = unshifted ? 0.f : static_cast<float>(h);
          float sx = Ref<float>(item + 0x70), sy = Ref<float>(item + 0x74);
          if (!(sx > 0.f)) sx = 1.f;
          if (!(sy > 0.f)) sy = 1.f;
          auto it = g_indicator_fix.find(item);
          float gx = m[3], gy = m[7];  // the game's placement this frame
          if (it != g_indicator_fix.end() && m[3] == it->second.x && m[7] == it->second.y) {
            // Not moved by the game since our last write: undo our own shift first.
            gx = m[3] - (1.f - it->second.s) * offx;
            gy = m[7] - (1.f - it->second.s) * offy;
          }
          // At full size with nothing of ours to undo, the game's matrix is left as it is.
          if (s != 1.f || it != g_indicator_fix.end()) {
            m[0] = s * sx;
            m[5] = s * sy;
            m[3] = gx + (1.f - s) * offx;
            m[7] = gy + (1.f - s) * offy;
            g_indicator_fix[item] = {m[3], m[7], s};
          }
        }
      }
    }
  next:
    node = NextNode(node);
  }
  if (g_indicator_fix.size() > 4096) g_indicator_fix.clear();
  if (!g_indicator_kinds.empty()) {
    Log("[indicators] frame %ld, zoom %.2f, scale %.2f:\n", FrameNumber(), zoom, s);
    for (const auto& k : g_indicator_kinds)
      Log("[indicators]   %3d x %s, e.g. %s\n", k.second.first, k.first.c_str(), k.second.second.c_str());
    g_indicator_kinds.clear();
  }
}

// The game's frame update (Game_UpdateFrame_dt 0x9d4f70): the game places the indicators, then they are scaled.
void GameUpdateHook(Hooked& h) {
  const uint64_t game = h.X(0);
  h.Original();
  g_game = game;
  static const bool scale = !SettingOff("ARC_INDICATOR_SCALE");
  if (scale) ScaleIndicators(game);
}

}  // namespace

// Every indicator's tap button with its screen box (mouse to the UI, 2026-12-02): an item's children are a button
// (the tap area) and a picture; the button's box is 0..+0xb8 x 0..+0xbc through the item's matrix and its own, the
// same composition the drawing uses (the port's zoom scaling included, since it writes the item's matrix).
void IndicatorButtons(std::vector<IndicatorButton>* out) {
  out->clear();
  const uint64_t mgr = Ptr(g_game ? g_game + 0x20 : 0);
  if (!mgr || !Readable(mgr, 0x38)) return;
  const uint64_t header = mgr + 0x28;
  uint64_t node = Ptr(mgr + 0x30);
  for (int guard = 0; node && node != header && guard < 4096; ++guard, node = NextNode(node)) {
    const uint64_t item = Ptr(node + 0x28);
    if (!item || !Readable(item, 0x180) || !IsIndicator(item)) continue;
    const float A[6] = {Get<float>(item + 0x8), Get<float>(item + 0xc), Get<float>(item + 0x18),
                        Get<float>(item + 0x1c), Get<float>(item + 0x14), Get<float>(item + 0x24)};
    const uint64_t list = Ptr(item + 0xe0);
    if (!list || !Readable(list, 16)) continue;
    const uint64_t b = Ptr(list), e = Ptr(list + 8);
    if (!b || e < b || e - b > 8 * 64 || (e - b) % 8) continue;
    for (uint64_t q = b; q < e; q += 8) {
      const uint64_t child = Ptr(q);
      if (!child || !Readable(child, 0x150)) continue;
      if ((Get<uint32_t>(child + 0xb0) & 0x24) != 0x24 || !Ptr(child + 0x148)) continue;
      const float L[6] = {Get<float>(child + 0x8), Get<float>(child + 0xc), Get<float>(child + 0x18),
                          Get<float>(child + 0x1c), Get<float>(child + 0x14), Get<float>(child + 0x24)};
      // World = item o child: x' = a x + b y + tx, y' = c x + d y + ty.
      const float W[6] = {A[0] * L[0] + A[1] * L[2], A[0] * L[1] + A[1] * L[3], A[2] * L[0] + A[3] * L[2],
                          A[2] * L[1] + A[3] * L[3], A[0] * L[4] + A[1] * L[5] + A[4],
                          A[2] * L[4] + A[3] * L[5] + A[5]};
      const float w = static_cast<float>(Get<int32_t>(child + 0xb8)), h = static_cast<float>(Get<int32_t>(child + 0xbc));
      IndicatorButton ib{child, item, Get<int32_t>(item + 0x164), 1e9f, 1e9f, -1e9f, -1e9f,
                         Get<uint8_t>(item + 0xd1) == 1 && Get<uint8_t>(child + 0xd1) == 1};
      // The game's own world matrix for the button (0x13fb318 after identity 0x13de444): what its contains-point test
      // (element method 6, 0x13fb398) inverts to map a touch into the button. Row-major 4x4: x' = m0 x + m1 y + m3,
      // y' = m4 x + m5 y + m7. The composition above (item o button) missed part of it: run mui5 / tapboxes.png.
      alignas(16) static float wm[16];
      const bool world = Call(0x13de444, Regs{reinterpret_cast<uint64_t>(wm)}).ok &&
                         Call(0x13fb318, Regs{child, reinterpret_cast<uint64_t>(wm)}).ok;
      float M[6] = {W[0], W[1], W[2], W[3], W[4], W[5]};
      if (world) {
        M[0] = wm[0]; M[1] = wm[1]; M[2] = wm[4]; M[3] = wm[5]; M[4] = wm[3]; M[5] = wm[7];
      }
      const float raw[16] = {A[0], A[3], A[4], A[5], L[0], L[3], L[4], L[5],
                             world ? 1.f : 0.f, M[0], M[3], 0, M[4], M[5], w, h};
      for (int k = 0; k < 16; ++k) ib.raw[k] = raw[k];
      const float cx[4] = {0, w, 0, w}, cy[4] = {0, 0, h, h};
      for (int k = 0; k < 4; ++k) {
        const float sx = M[0] * cx[k] + M[1] * cy[k] + M[4], sy = M[2] * cx[k] + M[3] * cy[k] + M[5];
        if (sx < ib.x0) ib.x0 = sx;
        if (sx > ib.x1) ib.x1 = sx;
        if (sy < ib.y0) ib.y0 = sy;
        if (sy > ib.y1) ib.y1 = sy;
      }
      out->push_back(ib);
    }
  }
}

namespace detail {

void InstallIndicators() {
  // Always: IndicatorButtons needs the game object; the scaling inside stays under ARC_INDICATOR_SCALE.
  Hook(0x9d4f70, GameUpdateHook);
}

}  // namespace detail
}  // namespace mods
