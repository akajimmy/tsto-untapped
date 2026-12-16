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
// Each item's matrix gets the scale s = zoom / reference (only below 1: zoomed in they stay the game's size), and its
// translation moves so the anchor point stays where the game put it. The matrix is row-major from +0x8 (m00 +0x8,
// m11 +0x1c); children are drawn through it, so the whole bubble scales.
// Since 2026-12-05 this is done inside the game's own per-item call (PlaceHook on 0x12a10f4, a direct-call hook):
// that routine is the item's whole animation step (bob, the fly-to-collect curve, quest and progress updates;
// decompiled in _deps\decomp\indicators) and its last lines always write the translation afresh, on every path. So
// right after it returns the translation is the game's own, and the scale is applied once, there. Before that the
// scaling ran as a pass after the frame update and had to remember what it wrote last frame to undo it, and the click
// test had to run it again to measure icons where they are drawn.
// Which icons follow the zoom (Nick, 2026-12-05: "all/none/customize"): ARC_INDICATOR_SCALE unset or 1 = all, 0 =
// none, custom = by group, each on unless its setting is 0: ARC_INDICATOR_SCALE_QUEST (types 1 and 44, the quest
// marks), _JOB (43, the thumbs up), _GROUND (dropped pieces: 5, 6, 7, 8, 26, 45), _LAND (11, the price tags on land
// that can be bought) and _BUILDING (every other type: rent, a building's reward icon, timers). All are read live, once a frame (the F1 panel).
// ARC_INDICATOR_SCALE=0 turns this off; ARC_INDICATOR_ZOOM_REF (default 0.75, the game's starting zoom) is the zoom at
// which they have the game's size.

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

#include <vector>

#include "game.h"
#include "mods.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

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

// The icon scale for the camera's zoom now: 1 at or above ARC_INDICATOR_ZOOM_REF (0.75), zoom / ref below it; full_size
// forces 1. Negative when there is no town camera. *zoom_out: the zoom.
float IndicatorScale(bool full_size, float* zoom_out) {
  static const float ref = [] {
    const float v = SettingFloat("ARC_INDICATOR_ZOOM_REF", 0.75f);
    return v > 0.05f ? v : 0.75f;
  }();
  const uint64_t cam = detail::TownCamera();
  if (!cam || !Readable(cam + 0x84, 4)) return -1.f;
  const float zoom = Ref<float>(cam + 0x84);
  if (!(zoom > 0.01f && zoom < 10.f)) return -1.f;
  if (zoom_out) *zoom_out = zoom;
  return zoom < ref && !full_size ? zoom / ref : 1.f;
}

// A dropped piece, whatever it is: no size of its own, and a carrier (+0x140) with the reward it stands for. The rule
// instead of a list of types, so a drop nobody has listed follows the zoom too (Nick, 2026-12-15: Squidport tiles, type
// 22, dropped at full size; 35 and 38 are other consumables and inventory items).
bool IsDrop(uint64_t item) {
  return Ref<int32_t>(item + 0xb8) == 0 && Ref<int32_t>(item + 0xbc) == 0 && Ref<uint64_t>(item + 0x140) != 0;
}

// One indicator item put at scale s. Called right after the game has placed it (PlaceHook), so the translation in
// its matrix is the game's own for this call; nothing is remembered between calls. At s = 1 the game's scale is put
// back if this had changed it (the F1 panel's Keep Icons in Proportion switched off, or zoomed back in).
void ScaleItem(uint64_t item, float s) {
  if (!item || !Readable(item, 0x180) || !IsIndicator(item)) return;
  float* m = &Ref<float>(item + 0x8);  // m[0] m00, m[3] x, m[5] m11, m[7] y
  const int32_t type = Ref<int32_t>(item + 0x164);
  const int32_t w = Ref<int32_t>(item + 0xb8);
  const int32_t h = Ref<int32_t>(item + 0xbc);
  // Dropped rewards (cash 5, donut 6, XP 7, a special currency 8 and 26, bonus XP 45; size 0 x 0) follow the
  // zoom too since 2026-12-05 (Nick: "having the cash and XP pickups stay in proportion, just like the
  // indicators"). The picture builder 0x12a233c gives such an item one child, a BGMenuButton made by 0x12a6114
  // that holds the picture as a graphic at button +0x120; the button's draw 0x13ff6a8 pushes its own matrix on
  // the matrix stack and draws the graphic through it, so the item's scale reaches the picture and the tap area
  // alike (run pickup-scaled against pickup-plain, zoom 0.3, pictures). An earlier note here said the picture
  // kept its size; that was wrong.
  // Land price tags (type 11, 285 x 105, in land placing mode) follow the zoom too since 2026-12-13 (Nick: add them
  // to the Keep Icons in Proportion list; group Land). They were left out on 2026-12-01 because scaling them moved
  // their tap area off the tag (run land11), but the scaling then ran as a pass after the frame that undid itself
  // later; now it is applied right after the game's own placement (PlaceHook), whose last lines place a tag with the
  // same formula as other icons (x = anchor - w/4, y = anchor - h), and the tag's button test inverts the same
  // matrix the drawing uses (IconBox leaves type 11 to the game's test).
  // Zero-size types that DO draw through their own matrix and so can be scaled (2026-12-01):
  // ARC_INDICATOR_ZERO_TYPES=43,NN lists them (default below, once confirmed by runs).
  static const std::set<int> zero_ok = [] {
    std::set<int> out;
    // Default 43 (job done, the thumbs up) and 44 (quest mark): runs ind21 / ind22 / ind23, 2026-12-01.
    // And 1: the quest-giver "!" bubble over a character (IndicatorItemWithJobCompletionListener, 0 x 0), which
    // Nick's Springfield town has and the local test town does not (run sf1, 2026-12-01).
    const char* e = Setting("ARC_INDICATOR_ZERO_TYPES");
    if (!e) e = "1,43,44,5,6,7,8,26,45";
    for (const char* p = e; *p;) {
      char* end = nullptr;
      const long v = strtol(p, &end, 10);
      if (end == p) break;
      out.insert(static_cast<int>(v));
      p = *end == ',' ? end + 1 : end;
    }
    return out;
  }();
  if (w == 0 && h == 0 && !zero_ok.count(type) && !IsDrop(item)) return;
  const bool unshifted = type == 1 || type == 28 || type == 44;
  const float offx = unshifted ? 0.f : static_cast<float>(static_cast<int32_t>((type == 0 ? 2.f : 1.f) * w * 0.25f));
  const float offy = unshifted ? 0.f : static_cast<float>(h);
  float sx = Ref<float>(item + 0x70), sy = Ref<float>(item + 0x74);
  if (!(sx > 0.f)) sx = 1.f;
  if (!(sy > 0.f)) sy = 1.f;
  if (s == 1.f) {
    if (m[0] != sx) m[0] = sx;
    if (m[5] != sy) m[5] = sy;
    return;
  }
  m[0] = s * sx;
  m[5] = s * sy;
  m[3] += (1.f - s) * offx;
  m[7] += (1.f - s) * offy;
}

// The game's per-item step 0x12a10f4(manager, item, flag; s0 = dt), called for every item from the manager's update
// 0x12a9f08 and from three other places (0x12a03fc, 0x12a1f04, 0x12aad34).
// A collected piece's flight to its HUD counter. The game's flight step 0x129d520(flyer, out position, out scale,
// record), called for every flying element from the flyer's update 0x129d3a8, gives the element's scale as
// 1 + (end - 1) x f, where end is the record's +0x10 / +0x14 (the size of the counter's picture over the
// element's) and f the eased progress, then times record +0x18 / element +0xb8 when both sizes are set. So a
// piece the zoom had made small jumped to full size as it took off (run rg-drops-consolidated, picture). For an
// element registered by FlyStartScale the 1 is replaced by its start scale: start + (end - start) x f.
struct FlyStart {
  float scale;
  long frame;
};
std::map<uint64_t, FlyStart> g_fly;

void FlyStepHook(Hooked& h) {
  const uint64_t out = h.X(2), record = h.X(3);
  h.Original();
  if (g_fly.empty() || !record || !out) return;
  const uint64_t element = Ref<uint64_t>(record + 0x20);
  const auto it = g_fly.find(element);
  if (it == g_fly.end()) return;
  if (FrameNumber() - it->second.frame > 1200) {  // an element that never flew, or an address used again
    g_fly.erase(it);
    return;
  }
  const float start = it->second.scale;
  bool done = false;
  for (int axis = 0; axis < 2; ++axis) {
    const float end = Ref<float>(record + 0x10 + 4 * axis);
    const int32_t rs = Ref<int32_t>(record + 0x18 + 4 * axis), es = Ref<int32_t>(element + 0xb8 + 4 * axis);
    const bool sized = Ref<int32_t>(record + 0x18) >= 1 && Ref<int32_t>(record + 0x1c) >= 1 && es != 0;
    const float ratio = sized ? static_cast<float>(rs) / static_cast<float>(es) : 1.f;
    float& v = Ref<float>(out + 4 * axis);
    const float plain = ratio != 0.f ? v / ratio : v;
    const float span = end - 1.f;
    const float f = span > 1e-4f || span < -1e-4f ? (plain - 1.f) / span : 0.f;
    v = (start + (end - start) * f) * ratio;
    if (f >= 0.999f) done = true;
  }
  if (done) g_fly.erase(it);
}

// The group of icons a type belongs to, for the F1 panel's Customize: 0 quest, 1 job done, 2 building, 3 ground,
// 4 land price tags.
int IconGroup(uint64_t item) {
  switch (Ref<int32_t>(item + 0x164)) {
    case 1:
    case 44:
      return 0;
    case 43:
      return 1;
    case 5:
    case 6:
    case 7:
    case 8:
    case 26:
    case 45:
      return 3;
    case 11:
      return 4;
    default:
      return IsDrop(item) ? 3 : 2;
  }
}

// Whether a group's icons follow the zoom now. The settings are live (the F1 panel) and read once a frame.
bool GroupOn(int group) {
  static long frame = -1;
  static bool on[5] = {true, true, true, true, true};
  if (frame != FrameNumber()) {
    frame = FrameNumber();
    const char* all = Setting("ARC_INDICATOR_SCALE");
    const bool custom = all && (*all == 'c' || *all == 'C');
    const bool every = !all || (!custom && *all != '0');
    static const char* const kNames[5] = {"ARC_INDICATOR_SCALE_QUEST", "ARC_INDICATOR_SCALE_JOB",
                                          "ARC_INDICATOR_SCALE_BUILDING", "ARC_INDICATOR_SCALE_GROUND",
                                          "ARC_INDICATOR_SCALE_LAND"};
    for (int g = 0; g < 5; ++g) on[g] = custom ? !SettingOff(kNames[g]) : every;
  }
  return on[group];
}

void PlaceHook(Hooked& h) {
  const uint64_t item = h.X(1);
  if (!detail::IndicatorStepSource(h)) h.Original();
  if (!item || !Readable(item, 0x180) || !IsIndicator(item)) return;
  const float s = IndicatorScale(!GroupOn(IconGroup(item)), nullptr);
  if (s >= 0) ScaleItem(item, s);
}

// ARC_INDICATOR_DUMP=1 (2026-12-01): every 300 frames, one line per kind of item in the manager's tree (class, type,
// size, how many, one position).
void DumpIndicators(uint64_t game) {
  const uint64_t base = Base();
  float zoom = 0;
  const float s = IndicatorScale(false, &zoom);
  if (s < 0) return;
  const uint64_t mgr = Ptr(game ? game + 0x20 : 0);
  if (!mgr || !Readable(mgr, 0x38)) return;
  const uint64_t header = mgr + 0x28;
  uint64_t node = Ptr(mgr + 0x30);
  for (int guard = 0; node && node != header && guard < 4096; ++guard) {
    const uint64_t item = Ptr(node + 0x28);
    const uint64_t vt = Ptr(item);
    auto& kinds = g_indicator_kinds;
    if (item && Readable(item, 0x180)) {
      char key[96], where[64];
      snprintf(key, sizeof key, "vtable +%#llx type %d size %dx%d", static_cast<unsigned long long>(vt - base),
               Ref<int32_t>(item + 0x164), Ref<int32_t>(item + 0xb8), Ref<int32_t>(item + 0xbc));
      snprintf(where, sizeof where, "at %.0f,%.0f m00 %.2f", Ref<float>(item + 0x14), Ref<float>(item + 0x24),
               Ref<float>(item + 0x8));
      auto& k = kinds[key];
      k.first++;
      k.second = where;
    }
    node = NextNode(node);
  }
  if (!g_indicator_kinds.empty()) {
    Log("[indicators] frame %ld, zoom %.2f, scale %.2f:\n", FrameNumber(), zoom, s);
    for (const auto& k : g_indicator_kinds)
      Log("[indicators]   %3d x %s, e.g. %s\n", k.second.first, k.first.c_str(), k.second.second.c_str());
    g_indicator_kinds.clear();
  }
}

// The game's frame update (Game_UpdateFrame_dt 0x9d4f70): keeps the game object for IndicatorButtons.
void GameUpdateHook(Hooked& h) {
  const uint64_t game = h.X(0);
  h.Original();
  g_game = game;
  static const bool dump = Setting("ARC_INDICATOR_DUMP") != nullptr;
  if (dump && FrameNumber() % 300 == 0) DumpIndicators(game);
}

// The mouse hit box's margins around the icon, as fractions of the icon's width (left, right) and height (top,
// bottom). ARC_INDICATOR_HIT_MARGINS = "left top right bottom" in percent (settings.ini IndicatorClickMargins);
// default 50 50 50 50 (Nick, 2026-12-02, after trying 10 10 30 30 and 20 20 50 50). Read once at the first lookup.
const float* HitMargins() {
  static float m[4] = {0.50f, 0.50f, 0.50f, 0.50f};
  static bool read = false;
  if (!read) {
    read = true;
    if (const char* v = Setting("ARC_INDICATOR_HIT_MARGINS")) {
      float p[4];
      if (sscanf(v, "%f%*[ ,/]%f%*[ ,/]%f%*[ ,/]%f", &p[0], &p[1], &p[2], &p[3]) == 4)
        for (int k = 0; k < 4; ++k) m[k] = p[k] / 100.f;
      else
        Log("[mods] ARC_INDICATOR_HIT_MARGINS '%s' not understood (want four percentages); using 20 20 50 50\n", v);
    }
    Log("[mods] indicator click margins: left %.0f%% top %.0f%% right %.0f%% bottom %.0f%%\n", m[0] * 100,
        m[1] * 100, m[2] * 100, m[3] * 100);
  }
  return m;
}

// An indicator item's icon on screen: every drawn picture child (flags & 0x8, not a button), and their picture
// children one level down, each through the game's world matrix for it (0x13fb318 after identity 0x13de444); the
// union of those boxes as x0, y0, x1, y1. False when the item has no drawn picture (job done and dropped rewards are
// drawn elsewhere). *pictures: how many went in.
bool IconBox(uint64_t item, float box[4], int* pictures) {
  *pictures = 0;
  box[0] = box[1] = 1e9f;
  box[2] = box[3] = -1e9f;
  // Land price tags (type 11, 285 x 105: button, cash picture, price text) keep the game's own tap area, the whole
  // tag (2026-12-02, Nick: "i can't buy the plot for 9100 to the left of the volcano base, it keeps clicking the
  // building instead"). Their only picture is the cash pile at the tag's right end, so the icon box missed the
  // price text and ContainsPointHook refused the game's tap there, which then went to the building behind.
  if (Get<int32_t>(item + 0x164) == 11) return false;
  const uint64_t list = Ptr(item + 0xe0);
  if (!list || !Readable(list, 16)) return false;
  const uint64_t b = Ptr(list), e = Ptr(list + 8);
  if (!b || e < b || e - b > 8 * 64 || (e - b) % 8) return false;
  auto add_picture = [&](uint64_t el) {
    if (!el || !Readable(el, 0x150)) return;
    const uint32_t fl = Get<uint32_t>(el + 0xb0);
    if (!(fl & 0x8) || (fl & 0x24) == 0x24 || Get<uint8_t>(el + 0xd1) != 1) return;
    const float pw = static_cast<float>(Get<int32_t>(el + 0xb8)), ph = static_cast<float>(Get<int32_t>(el + 0xbc));
    if (pw <= 0 || ph <= 0 || pw > 4096 || ph > 4096) return;
    alignas(16) static float pm[16];
    if (!Call(0x13de444, Regs{reinterpret_cast<uint64_t>(pm)}).ok ||
        !Call(0x13fb318, Regs{el, reinterpret_cast<uint64_t>(pm)}).ok)
      return;
    // Drawn bottom-centre on its origin, not from it: measured on run mui6b (a 70x118 dollar sign whose origin is
    // 960,394 is drawn at 925..995 x 276..394; a 138x132 cash pile the same way). The element has no anchor field
    // in +0x90..+0xef (only flags, size, scale 1), so the anchor likely comes from the sprite; not found yet.
    const float cx[4] = {-pw / 2, pw / 2, -pw / 2, pw / 2}, cy[4] = {-ph, -ph, 0, 0};
    for (int k = 0; k < 4; ++k) {
      const float sx = pm[0] * cx[k] + pm[1] * cy[k] + pm[3], sy = pm[4] * cx[k] + pm[5] * cy[k] + pm[7];
      if (sx < box[0]) box[0] = sx;
      if (sx > box[2]) box[2] = sx;
      if (sy < box[1]) box[1] = sy;
      if (sy > box[3]) box[3] = sy;
    }
    ++*pictures;
  };
  for (uint64_t q = b; q < e; q += 8) {
    const uint64_t child = Ptr(q);
    if (!child || !Readable(child, 0x150)) continue;
    add_picture(child);
    const uint64_t sub = Ptr(child + 0xe0);
    if (!sub || !Readable(sub, 16)) continue;
    const uint64_t sb = Ptr(sub), se = Ptr(sub + 8);
    if (!sb || se < sb || se - sb > 8 * 64 || (se - sb) % 8) continue;
    for (uint64_t r = sb; r < se; r += 8) add_picture(Ptr(r));
  }
  return *pictures > 0;
}

// The click box: the icon box plus the margins (HitMargins).
void AddMargins(const float icon[4], float hit[4]) {
  const float iw = icon[2] - icon[0], ih = icon[3] - icon[1];
  const float* m = HitMargins();
  hit[0] = icon[0] - m[0] * iw;
  hit[1] = icon[1] - m[1] * ih;
  hit[2] = icon[2] + m[2] * iw;
  hit[3] = icon[3] + m[3] * ih;
}

// A BGMenuButton's own contains-point test (button vtable 0x1a518b0 method 6, 0x13fde34(this, int x, int y, slop
// flag); the generic element one 0x13fb398 is not used by buttons). It needs drawable +0xd1 and +0x78, inverts the
// button's world matrix, tests the local point against the bounds +0xdc..+0xec (the slop flag widens them by 10 % of
// the screen) and stores the local point at +0x10c / +0x110. With the mouse going straight to the UI (ARC_MOUSE_UI),
// an indicator's tap button answers with the click box instead, after the game's own test has run (so its stored
// point stays as the game sets it). A click the mouse path passes on to the touch layer (outside every click box) then
// reaches the building under it, not the indicator: runs mui7 / mui8 showed a click inside the old box but outside the
// new one still collecting rent. Buttons without an icon (job done, dropped rewards) keep the game's test.
void ContainsPointHook(Hooked& h) {
  const uint64_t self = h.X(0);
  const uint64_t item = Readable(self, 0x150) ? Ptr(self + 0x80) : 0;
  if (!item || !Readable(item, 0x180) || !IsIndicator(item) || (Get<uint32_t>(self + 0xb0) & 0x24) != 0x24 ||
      !Get<uint8_t>(self + 0xd1)) {
    h.Original();
    return;
  }
  float icon[4], hit[4];
  int pictures = 0;
  if (!IconBox(item, icon, &pictures)) {
    h.Original();
    return;
  }
  AddMargins(icon, hit);
  const int32_t xi = static_cast<int32_t>(h.X(1)), yi = static_cast<int32_t>(h.X(2));
  const int slop = static_cast<int>(h.X(3) & 1);
  const float x = static_cast<float>(xi), y = static_cast<float>(yi);
  const bool inside = x >= hit[0] && x <= hit[2] && y >= hit[1] && y <= hit[3];
  h.Original();  // the game's answer, for the log only
  const bool game = (h.X(0) & 1) != 0;
  static int logged = 0;
  if ((game != inside || SettingIs("ARC_TRACE_INDICATOR_HIT", '1')) && logged < 40) {
    ++logged;
    Log("[mods] indicator %#llx at %d,%d (slop %d): game says %s (bounds x %.0f..%.0f y %.0f..%.0f, point %.0f,%.0f), "
        "click box %.0f,%.0f-%.0f,%.0f says %s\n",
        static_cast<unsigned long long>(item), xi, yi, slop, game ? "in" : "out",
        Get<float>(self + 0xdc), Get<float>(self + 0xe8), Get<float>(self + 0xe0), Get<float>(self + 0xec),
        Get<float>(self + 0x10c), Get<float>(self + 0x110), hit[0], hit[1], hit[2], hit[3], inside ? "in" : "out");
  }
  h.SetX(0, inside ? 1 : 0);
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
    float ibox[4];
    int pictures = 0;
    const bool icon = IconBox(item, ibox, &pictures);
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
      IndicatorButton ib;
      ib.button = child;
      ib.item = item;
      ib.type = Get<int32_t>(item + 0x164);
      ib.x0 = ib.y0 = 1e9f;
      ib.x1 = ib.y1 = -1e9f;
      ib.drawn = Get<uint8_t>(item + 0xd1) == 1 && Get<uint8_t>(child + 0xd1) == 1;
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
      // The button's own tap bounds (+0xdc x0, +0xe0 y0, +0xe8 x1, +0xec y1, local), what its contains-point test
      // 0x13fde34 checks: -w/2..w/2 x -h/2..h/2 for indicators, centred on the item's origin (run mui8). Not 0..w x
      // 0..h: that was the generic element test 0x13fb398, which buttons do not use.
      const float bx0 = Get<float>(child + 0xdc), by0 = Get<float>(child + 0xe0);
      const float bx1 = Get<float>(child + 0xe8), by1 = Get<float>(child + 0xec);
      const float cx[4] = {bx0, bx1, bx0, bx1}, cy[4] = {by0, by0, by1, by1};
      for (int k = 0; k < 4; ++k) {
        const float sx = M[0] * cx[k] + M[1] * cy[k] + M[4], sy = M[2] * cx[k] + M[3] * cy[k] + M[5];
        if (sx < ib.x0) ib.x0 = sx;
        if (sx > ib.x1) ib.x1 = sx;
        if (sy < ib.y0) ib.y0 = sy;
        if (sy > ib.y1) ib.y1 = sy;
      }
      ib.icon = icon;
      ib.pictures = pictures;
      if (icon) {
        float hit[4];
        AddMargins(ibox, hit);
        ib.ix0 = ibox[0]; ib.iy0 = ibox[1]; ib.ix1 = ibox[2]; ib.iy1 = ibox[3];
        ib.hx0 = hit[0]; ib.hy0 = hit[1]; ib.hx1 = hit[2]; ib.hy1 = hit[3];
      } else {
        ib.hx0 = ib.x0; ib.hy0 = ib.y0; ib.hx1 = ib.x1; ib.hy1 = ib.y1;
      }
      out->push_back(ib);
    }
  }
}

namespace detail {
void FlyStartScale(uint64_t element, float scale) {
  if (g_fly.size() > 512) g_fly.clear();
  g_fly[element] = {scale, FrameNumber()};
}


void InstallIndicators() {
  // Always: IndicatorButtons needs the game object.
  Hook(0x9d4f70, GameUpdateHook);
  Hook(0x129d520, FlyStepHook);  // a collected piece keeps its zoom scale as it takes off
  // The zoom scaling, inside the game's own per-item placement (live under ARC_INDICATOR_SCALE).
  Hook(0x12a10f4, PlaceHook);
  // Only with the mouse going straight to the UI: a touch screen keeps the game's own finger-sized boxes.
  const char* mouse = Setting("ARC_MOUSE_UI");
  if (mouse && *mouse == '1') Hook(0x13fde34, ContainsPointHook);
}

}  // namespace detail
}  // namespace mods
