// joblist.cpp -- the new character job list, and where a job list opens (local, 2026-12-16). Two separate options, both
// off until the player turns them on (F1 panel, Gameplay, Lists):
//
//   ARC_JOB_LIST=1 (settings.ini JobList = enhanced): a character's job list as a compact desktop list. Portrait, name
//   and number of jobs across the top, a sort button (the game's order, time, cash per hour), one 38-unit row per job
//   that is pressed anywhere on it, red name and time for a job that needs something first ("Go to"), faded for a
//   locked one. Design: docs\mockups\job-list-chosen.html (5F, Nick 2026-12-15).
//
//   ARC_JOB_LIST_CORNER=1 (JobListAtIdle = yes): the job list, this one or the game's own, opens just right of the idle
//   citizens button, so one after another can be given a job without following the list around the screen (Nick,
//   2026-12-16).
//
// The panel stays the game's: GameState_CharacterSelected (vtable 0x19f3388) gathers the jobs, its data provider
// (0x19f3598) gives every word and picture, menu 19's scrolling list holds the rows and the game's own press ids start
// a job. Replaced here are only the elements that are drawn: the two row builders (component 0x1f 0xc5d9b8 and the
// locked 9 0xc3ef20) and the frame around them. CODE-MAP "A character's job list".

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// ---- the game's routines and fields ---------------------------------------------------------------------------------

constexpr uint64_t kGetMenu = 0x1293234;         // MenuManager_GetMenu(manager, id, 1)
constexpr int kPanelMenu = 0x13, kHudMenu = 2, kHudBarMenu = 0x18;
constexpr uint64_t kProviderVt = 0x19f3598;      // the job list's data provider
constexpr uint64_t kWrapperVt = 0x19e9eb0;       // IconPositionResProvider around it (the provider at +8)
constexpr uint64_t kSetPosition = 0x13fb7f0, kSetSize = 0x13fb5b4, kMoveBy = 0x13fb638, kSetShown = 0x13fb900;
constexpr uint64_t kOperatorDeleteArr = 0x19bdd50;

// The provider.
constexpr uint64_t kProvCharacter = 0xa0, kProvLocked = 0xc8, kProvGoTo = 0xcc;
// The state.
constexpr uint64_t kStateRebuild = 0x190, kStatePlacing = 0x191;
// The menu: a component's number of instances is at +0x178 + 8 * component; these are the ones that matter here.
constexpr uint64_t kMenuCounts = 0x178, kMenuHeader = 0x308, kMenuRowTable = 0x400, kMenuLockedTable = 0x350;
constexpr uint64_t kMenuContentH = 0x4d0, kMenuStripShrink = 0x4e8, kMenuStripClosed = 0x500;
// The scrolling list.
constexpr uint64_t kListVisibleW = 0x100, kListVisibleH = 0x104, kListScrollY = 0x11c;

constexpr int32_t kIdStart = 0x662c, kIdBuy = 0x6243, kIdClose = 0x7e5, kIdSort = 0x7f10;

// Colours (RGBA).
constexpr uint32_t kBack = 0x16181cf0, kLine = 0x33373eff, kHeadLine = 0x777777ff, kButton = 0x33373eff,
                   kButtonHeld = 0x50565fff, kHover = 0x0a78ccff, kWhite = 0xffffffff, kGrey = 0xc9ccd2ff,
                   kDim = 0xa9adb5ff, kRed = 0xff6f61ff, kQuest = 0xffc82eff, kLockedName = 0x8a8b8dff,
                   kLockedText = 0x73757aff, kFaceBack = 0x555555ff;

bool g_log = false;
bool SettingOn(const char* name) {
  const char* v = Setting(name);
  return v && *v && *v != '0';
}

// ---- elements -------------------------------------------------------------------------------------------------------

inline Result Method(uint64_t object, uint64_t slot, const Regs& regs) {
  return CallHookedAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs);
}
inline int32_t Width(uint64_t e) { return static_cast<int32_t>(Method(e, 0x38, Regs{e}).x0); }
inline int32_t Height(uint64_t e) { return static_cast<int32_t>(Method(e, 0x40, Regs{e}).x0); }
inline int32_t Left(uint64_t e) { return static_cast<int32_t>(Method(e, 0x48, Regs{e}).x0); }
inline int32_t Top(uint64_t e) { return static_cast<int32_t>(Method(e, 0x50, Regs{e}).x0); }
inline void AddChild(uint64_t parent, uint64_t child) { Method(parent, 0xb0, Regs{parent, child}); }
inline void SetColour(uint64_t e, uint32_t colour) { Method(e, 0x80, Regs{e, colour}); }
inline void SetPosition(uint64_t e, float x, float y) { Call(kSetPosition, Regs{e}.S(0, x).S(1, y).S(2, 0.0f)); }
inline void MoveBy(uint64_t e, float x, float y) { Call(kMoveBy, Regs{e}.S(0, x).S(1, y).S(2, 0.0f)); }
inline void SetScale(uint64_t e, float x, float y) { Call(kSetSize, Regs{e}.S(0, x).S(1, y)); }
inline uint64_t Element(uint64_t menu, int page, int index) {
  return Method(menu, 0x40, Regs{menu, static_cast<uint64_t>(page), static_cast<uint64_t>(index)}).x0;
}
// Off, as the game switches off its measuring elements: not drawn, not pressed.
void Hide(uint64_t e) {
  if (!e) return;
  Ref<uint8_t>(e + 0xcd) = 0;
  Call(kSetShown, Regs{e, 0});
}
// A rectangle's own width and height (0x1404270, 0x1404250).
void RectWidth(uint64_t e, int w) { Call(0x1404270, Regs{e, static_cast<uint32_t>(w)}); }
void RectHeight(uint64_t e, int h) { Call(0x1404250, Regs{e, static_cast<uint32_t>(h)}); }

uint64_t GetMenu(int id) {
  const uint64_t manager = Ptr(At(detail::kMenuManager));
  return manager ? Call(kGetMenu, Regs{manager, static_cast<uint64_t>(id), 1}).x0 : 0;
}

// A game string the host owns for the length of a call (as in store_src.cpp): whatever the game puts in it is freed.
struct TempString {
  uint64_t w[3];
  TempString() : w{Addr(this) + 9, 0, 0} {}
  ~TempString() {
    const uint64_t p = w[0];
    if (p && p != Addr(this) + 9 && static_cast<int64_t>(w[2] - p) >= 2) Call(kOperatorDeleteArr, Regs{p});
  }
};

// ---- the panel being built -------------------------------------------------------------------------------------------

struct Row {
  uint64_t touch = 0;  // 0 for a locked row
  float y = 0;
};
struct Pending {  // a picture whose file is not loaded yet: fitted when it is
  uint64_t e = 0;
  float x = 0, middle = 0, w = 0, h = 0;  // a box w wide and h high with its left edge at x
  bool centred = false;                   // in the box across, else at its left edge
};
struct Panel {
  bool on = false;  // the menu's present build is this list
  uint64_t menu = 0, root = 0, arg = 0, provider = 0, character = 0, info = 0;
  float k = 1.0f;   // the window against 2560x1440, for the sizes
  int width = 0, rows = 0, locked = 0, go_to = -1;
  float list_y = 0;  // the list's place in the frame
  uint64_t list = 0, foot = 0, foot_in = 0;
  // The back's pieces that follow the list's height (the costume strip opens and closes).
  uint64_t mid = 0, low = 0, corner_l = 0, corner_r = 0;
  float top = 0, bottom = 0, radius = 0;
  std::vector<Row> touch;
  std::vector<Pending> pending;
};
Panel g_p;

// Lengths are written in the mockup's units: 2 pixels each in a 2560x1440 window, fewer in a smaller one.
float P(float units) { return std::round(units * 2.0f * g_p.k); }

uint64_t Container(uint64_t parent) {
  const uint64_t e = Call(0x1280778, Regs{g_p.menu, g_p.arg}).x0;
  SetPosition(e, 0.0f, 0.0f);
  if (parent) AddChild(parent, e);
  return e;
}
uint64_t Rect(uint64_t parent, uint32_t colour, float x, float y, float w, float h) {
  const uint64_t e = Call(0x12807e4, Regs{g_p.menu, colour}.S(0, std::round(w)).S(1, std::round(h))).x0;
  AddChild(parent, e);
  SetScale(e, 1.0f, 1.0f);
  SetPosition(e, std::round(x), std::round(y));
  return e;
}
// One of the port's pictures (mods\art\pictures), drawn from its top left corner, w wide; its file is art_w wide.
uint64_t Art(uint64_t parent, const char* file, uint32_t colour, float x, float y, float w, float art_w) {
  const uint64_t e = Call(0x127f050, Regs{g_p.menu, Ptr(g_p.menu + 0x18), Ptr(g_p.menu + 0x38), Addr(file), 0, 0, 0, 0}
                                         .S(0, 0.0f).S(1, 0.0f)).x0;
  if (!e) return 0;
  AddChild(parent, e);
  SetScale(e, w / art_w, w / art_w);
  if (colour != kWhite) SetColour(e, colour);
  SetPosition(e, std::round(x), std::round(y));
  return e;
}
// A filled box with round corners of radius r.
void RoundRect(uint64_t parent, uint32_t colour, float x, float y, float w, float h, float r) {
  Rect(parent, colour, x + r, y, w - 2 * r, r);
  Rect(parent, colour, x, y + r, w, h - 2 * r);
  Rect(parent, colour, x + r, y + h - r, w - 2 * r, r);
  Art(parent, "mod_bar_corner_fill_tl.rgb", colour, x, y, r, 32.0f);
  Art(parent, "mod_bar_corner_fill_tr.rgb", colour, x + w - r, y, r, 32.0f);
  Art(parent, "mod_bar_corner_fill_bl.rgb", colour, x, y + h - r, r, 32.0f);
  Art(parent, "mod_bar_corner_fill_br.rgb", colour, x + w - r, y + h - r, r, 32.0f);
}
uint64_t Touch(uint64_t parent, int32_t id, float x, float y, float w, float h, uint64_t idle, uint64_t held) {
  const uint64_t e = Call(0x127f5c8, Regs{g_p.menu, g_p.arg, static_cast<uint32_t>(id)}.S(0, std::round(w)).S(1, std::round(h))).x0;
  Ref<uint64_t>(e + 0x138) = idle;
  Ref<uint64_t>(e + 0x140) = held;
  AddChild(parent, e);
  SetScale(e, 1.0f, 1.0f);
  SetPosition(e, std::round(x), std::round(y));
  return e;
}

// Words in the game's font. The two looks are borrowed from the job row's own text elements: 0x24 the name (bold) and
// 0x25 the word before the time (regular). units is the text's size; the line is fitted to it whatever the font.
struct Words {
  uint64_t e = 0;
  float w = 0;  // as drawn
};
// A line as the game lays it out runs from the top of its capitals to the lowest letter it has, so it is measured on a
// word with both (a name without a g or a y came out a fifth larger, run jl4): 0.93 of the text's size. It is drawn
// from its place down whatever its scale; a line's box in the mockup starts 0.21 of the size above the capitals.
constexpr float kLineHeight = 0.93f, kCapsDown = 0.21f;
constexpr char kProbe[] = "Hxg";
Words Text(uint64_t parent, std::string words, bool bold, float units, uint32_t colour, float x, float y, float most,
           bool right = false) {
  Words out;
  if (words.empty()) return out;
  const uint64_t e = detail::StorePlainText(g_p.menu, bold ? 0x24 : 0x25, 0x1f, 0, kProbe, 2000.0f, 4);
  if (!e) return out;
  AddChild(parent, e);
  const float line = detail::WordsHeight(e);
  Method(e, 0xb0, Regs{e, Addr(words.c_str()), words.size()});
  const float s = line > 0.0f ? units * 2.0f * g_p.k * kLineHeight / line : 1.0f;
  float w = detail::WordsWidth(e) * s;
  // Too long: a little smaller, then cut with three dots.
  float fit = s;
  if (most > 0.0f && w > most) {
    fit = std::max(s * 0.88f, s * most / w);
    w = detail::WordsWidth(e) * fit;
    while (w > most && words.size() > 4) {
      do words.pop_back();
      while (!words.empty() && (static_cast<uint8_t>(words.back()) & 0xc0) == 0x80);
      while (!words.empty() && words.back() == ' ') words.pop_back();
      const std::string cut = words + "...";
      Method(e, 0xb0, Regs{e, Addr(cut.c_str()), cut.size()});
      w = detail::WordsWidth(e) * fit;
    }
  }
  SetScale(e, fit, fit);
  SetColour(e, colour);
  const float slack = (s - fit) * line * 0.5f;
  SetPosition(e, std::round(right ? x - w : x), std::round(y + slack + units * 2.0f * g_p.k * kCapsDown));
  out.e = e, out.w = w;
  return out;
}

// ---- what the provider says -----------------------------------------------------------------------------------------

std::string Say(int index, int page, int instance) {
  TempString s;
  alignas(4) int32_t n = 0;
  const uint64_t p = Method(g_p.provider, 0x18, Regs{g_p.provider, static_cast<uint64_t>(index), static_cast<uint64_t>(page),
                                                     static_cast<uint64_t>(instance), Addr(&n), Addr(&s)}).x0;
  if (!p || n <= 0 || n > 400 || !Readable(p, static_cast<size_t>(n))) return std::string();
  while (n > 0 && Ref<uint8_t>(p + n - 1) <= ' ') --n;  // ("Requires: " ends in a space)
  return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
}
bool Part(int part, int page, int instance) {
  return Method(g_p.provider, 0x50, Regs{g_p.provider, static_cast<uint64_t>(part), static_cast<uint64_t>(page),
                                         static_cast<uint64_t>(instance)}).x0 & 1;
}
uint64_t JobAt(uint64_t provider, int i) {
  const uint64_t v = Ptr(provider + 0x98);
  if (!v || i < 0) return 0;
  const uint64_t b = Ref<uint64_t>(v), e = Ref<uint64_t>(v + 8);
  return b + 8ull * i < e ? Ref<uint64_t>(b + 8ull * i) : 0;
}

// Puts a picture in a box h high and at most w wide, its left edge at x (or centred), middle at height middle. False:
// its file is not loaded, so it is kept out of sight until it is (JobListFrame), at a scale that still has it drawn.
constexpr float kUnsized = 0.001f;
bool FitPicture(const Pending& p) {
  float w = static_cast<float>(Width(p.e)), h = static_cast<float>(Height(p.e));
  if ((w <= 0.0f || h <= 0.0f) && !detail::StorePictureSize(p.e, &w, &h)) return false;
  const float s = std::min(p.h / h, p.w / w);
  SetScale(p.e, s, s);
  SetPosition(p.e, std::round(p.centred ? p.x + (p.w - w * s) * 0.5f : p.x), std::round(p.middle - h * s * 0.5f));
  return true;
}
float Picture(uint64_t parent, int index, int instance, float x, float middle, float h) {
  const uint64_t e = Call(0x127eddc, Regs{g_p.menu, static_cast<uint64_t>(index), 0x1f, static_cast<uint64_t>(instance), 0, 0}).x0;
  if (!e) return 0.0f;
  AddChild(parent, e);
  const Pending p{e, x, middle, 1.6f * h, h, false};
  if (FitPicture(p)) {
    float w = static_cast<float>(Width(e)), eh = static_cast<float>(Height(e));
    if (w <= 0.0f || eh <= 0.0f) detail::StorePictureSize(e, &w, &eh);
    return eh > 0.0f ? w * std::min(h / eh, 1.6f * h / w) : h;
  }
  SetScale(e, kUnsized, kUnsized);
  g_p.pending.push_back(p);
  return 1.3f * h;
}

// ---- sorting --------------------------------------------------------------------------------------------------------

constexpr const char* kSortKeys[] = {"game", "time", "hour"};
constexpr const char* kSortNames[] = {"Game", "Time", "Per hour"};
int Sort() {
  const char* v = Setting("ARC_JOB_LIST_SORT");
  for (int i = 1; v && i < 3; ++i)
    if (!std::strcmp(v, kSortKeys[i])) return i;
  return 0;
}
int64_t JobSeconds(uint64_t job) { return std::llround(Call(0xec5bbc, Regs{job}).s0); }
// The cash one run of the job pays, as the row shows it (0x82d768: the job's reward 0xec24f4 with what changes it added
// by 0x82bbcc, the cash read by 0x103f500). -1 when it pays something else, or an amount drawn by chance (the getter
// would draw a number).
int64_t JobCash(uint64_t job, uint64_t info) {
  const uint64_t reward = Call(0xec24f4, Regs{job, info}).x0;
  if (!reward) return -1;
  const uint64_t changes = Call(0xec35ec, Regs{job, info}).x0;
  alignas(16) uint8_t r[0x60] = {};
  Call(0x82bbcc, Regs{reward, changes}.X(8, Addr(r)));  // (the result goes where x8 points)
  const int64_t cash = (r[0x4c] & 2) ? -1 : static_cast<int32_t>(CallHooked(0x103f500, Regs{Addr(r)}).x0);
  Call(0x103ef1c, Regs{Addr(r)});
  static int said = 0;
  if (g_log && said++ < 8)
    Log("[joblist] reward %#llx flags %#x cash %lld, %lld s\n", static_cast<unsigned long long>(reward), r[0x4c],
        static_cast<long long>(cash), static_cast<long long>(JobSeconds(job)));
  return cash > 0 ? cash : -1;
}
int64_t CashHour(uint64_t job, uint64_t info) {
  const int64_t cash = JobCash(job, info), t = JobSeconds(job);
  return cash > 0 && t > 0 ? (cash * 3600 + t / 2) / t : -1;
}
std::string Number(int64_t n) {
  std::string s = std::to_string(n);
  for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
  return s;
}

// The provider's fill 0x892944(provider, character, jobs, costumes, first locked, first "Go to" or -1, job to show): the
// jobs are put in the chosen order before anything uses it, within the game's three groups (can be started, needs
// something first, locked), because the row numbers of the last two are what the game tells them apart by.
void ProviderFillHook(Hooked& h) {
  const int sort = Sort();
  const uint64_t character = h.X(1), jobs = h.X(2);
  if (sort && SettingOn("ARC_JOB_LIST") && character && jobs) {
    const uint64_t begin = Ref<uint64_t>(jobs), end = Ref<uint64_t>(jobs + 8), info = Ref<uint64_t>(character + 0x1b0);
    const int64_t n = static_cast<int64_t>(end - begin) / 8;
    const int64_t locked = static_cast<int32_t>(h.X(4)), go_to = static_cast<int32_t>(h.X(5));
    if (n > 1 && n < 2000 && locked >= 0 && locked <= n && go_to <= locked) {
      uint64_t* const v = reinterpret_cast<uint64_t*>(begin);
      const auto order = [&](int64_t from, int64_t to) {
        std::vector<std::pair<int64_t, uint64_t>> keyed;
        for (int64_t i = from; i < to; ++i) {
          if (!v[i]) return;
          keyed.emplace_back(sort == 1 ? JobSeconds(v[i]) : -CashHour(v[i], info), v[i]);
        }
        // (no cash an hour is -1, so its key is 1: after every job that pays cash)
        std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (size_t i = 0; i < keyed.size(); ++i) v[from + static_cast<int64_t>(i)] = keyed[i].second;
      };
      order(0, go_to >= 0 ? go_to : locked);
      if (go_to >= 0) order(go_to, locked);
    }
  }
  h.Original();
}

// ---- building -------------------------------------------------------------------------------------------------------

// The provider behind menu 19 when it shows a character's jobs (not a building, not an event's own list).
uint64_t JobProvider(uint64_t menu) {
  const uint64_t w = Ptr(menu + 0x28);
  if (!w) return 0;
  const uint64_t vt = Ptr(w);
  const uint64_t p = vt == At(kWrapperVt) ? Ptr(w + 8) : vt == At(kProviderVt) ? w : 0;
  if (!p || Ptr(p) != At(kProviderVt) || !Readable(p, 0xd0) || !Ref<uint64_t>(p + kProvCharacter)) return 0;
  // An event's own rows take the list's place (components 0x21, 6 and 0x15): the game's panel stays for those.
  for (const uint64_t at : {0x40, 0x58, 0x70})
    if (Ref<uint64_t>(p + at) != Ref<uint64_t>(p + at + 8)) return 0;
  return p;
}
int Count(uint64_t menu, int component) { return Ref<int32_t>(menu + kMenuCounts + 8 * component); }

// The panel's size routine 0xc253b8: how many bytes of elements the build may take. The own frame's and rows' are added.
void PanelSizeHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  h.Original();
  g_p = Panel();
  if (!SettingOn("ARC_JOB_LIST")) return;
  const uint64_t provider = JobProvider(menu);
  if (!provider) return;
  g_p.on = true;
  g_p.menu = menu, g_p.provider = provider;
  g_p.character = Ref<uint64_t>(provider + kProvCharacter);
  g_p.info = Ref<uint64_t>(g_p.character + 0x1b0);
  g_p.locked = Ref<int32_t>(provider + kProvLocked), g_p.go_to = Ref<int32_t>(provider + kProvGoTo);
  g_p.rows = Count(menu, 0x1f) + Count(menu, 9);
  Ref<int64_t>(menu + 8) += 0x6000 + 0x2800ll * g_p.rows;
  detail::PortPictures();
}

float RowHeight() { return P(38.0f); }
constexpr float kPad = 12.0f;

// One row's words and pictures. held: the copy that shows under the mouse, white on blue.
void RowContents(uint64_t parent, int row, int instance, bool locked, bool held) {
  const float w = static_cast<float>(g_p.width), h = RowHeight(), right = w - P(kPad);
  if (held) Rect(parent, kHover, 0, 0, w, h);
  if (locked) {
    const uint64_t lock = Call(0x127eb54, Regs{g_p.menu, Addr("ICO_GENR_LOCK"), 0}).x0;
    float lock_w = 0.0f;
    if (lock) {
      AddChild(parent, lock);
      const float lh = static_cast<float>(Height(lock)), s = lh > 0.0f ? P(18) / lh : 1.0f;
      lock_w = static_cast<float>(Width(lock)) * s;
      SetScale(lock, s, s);
      SetColour(lock, 0xffffff80);
      SetPosition(lock, std::round(right - lock_w), std::round((h - lh * s) * 0.5f));
    }
    const float most = right - lock_w - P(10) - P(kPad);
    Ref<uint64_t>(Ref<uint64_t>(g_p.menu + kMenuLockedTable) + 8 * 5) =
        Text(parent, Say(5, 9, instance), true, 14, kLockedName, P(kPad), P(4), most).e;
    const std::string what = Say(9, 9, instance);
    const Words needs = Text(parent, what.empty() ? std::string() : Say(8, 9, instance), false, 11.5f, kLockedText, P(kPad), P(21), most);
    Text(parent, what, true, 11.5f, kLockedText, P(kPad) + needs.w + (needs.w > 0 ? P(4) : 0), P(21), most - needs.w - P(4));
    return;
  }
  const uint64_t job = JobAt(g_p.provider, row);
  const bool go_to = g_p.go_to >= 0 && row >= g_p.go_to;
  const bool buy = !Part(7, 0x1f, instance);
  const bool quest = job && (Call(0xe234ec, Regs{job, g_p.info}).x0 & 1);

  // Right: the time, and under it what a press does. "Start" only under the mouse; a price or "Go to" always.
  const bool under = held || go_to || buy;
  const Words time = Text(parent, Say(0x26, 0x1f, instance), true, 16, held ? kWhite : go_to ? kRed : kWhite, right,
                          under ? P(3.5f) : P(10), 0, true);
  float side = time.w;
  if (buy) {
    const Words price = Text(parent, Say(0x13, 0x1f, instance), false, 11, held ? kWhite : kDim, right, P(21.5f), 0, true);
    const float ph = P(12);
    const float pw = Picture(parent, 0x19, instance, right - price.w - P(3) - 1.2f * ph, P(28), ph);
    side = std::max(side, price.w + P(3) + std::max(pw, 1.2f * ph));
  } else if (under) {
    const std::string act = Say(9, 0x1f, instance);
    side = std::max(side, Text(parent, act.empty() ? act : act + " \xe2\x80\xba", false, 11, held ? kWhite : kDim, right, P(21.5f), 0, true).w);
  }

  // Left: the name, and under it what the job pays, in the game's parts (any currency; separators for tiers).
  const float most = right - side - P(10) - P(kPad);
  const Words name = Text(parent, Say(0x24, 0x1f, instance), true, 14, held ? kWhite : go_to ? kRed : quest ? kQuest : kWhite,
                          P(kPad), P(4), most);
  if (!held) Ref<uint64_t>(Ref<uint64_t>(g_p.menu + kMenuRowTable) + 8 * 0x24) = name.e;
  const uint32_t grey = held ? kWhite : kGrey;
  float x = P(kPad);
  for (int n = 0; n < 3 && job; ++n) {
    if (!(Call(0x82bdec, Regs{job, g_p.info, static_cast<uint64_t>(n)}).x0 & 1)) continue;
    const float from = x;
    x += Picture(parent, 0x1c + 3 * n, instance, x, P(28), P(12)) + P(4);
    x += Text(parent, Say(0x1d + 3 * n, 0x1f, instance), false, 11.5f, grey, x, P(21), 0).w;
    if (n < 2 && (Call(0x82dcd8, Regs{job, g_p.info, static_cast<uint64_t>(n)}).x0 & 1)) {
      x += P(6);
      x += Text(parent, Say(0x1e + 3 * n, 0x1f, instance), false, 11.5f, grey, x, P(21), 0).w + P(6);
    } else {
      x = std::max(from + P(54), x + P(8));
    }
  }
  if (Sort() == 2 && job) {
    const int64_t hour = CashHour(job, g_p.info);
    if (hour >= 0) Text(parent, Number(hour) + " / hour", false, 11.5f, grey, x, P(21), std::max(P(20), P(kPad) + most - x));
  }
}

uint64_t BuildRow(uint64_t menu, uint64_t arg, int instance, bool locked) {
  g_p.arg = arg;
  if (!g_p.width) {
    // The costume strip and an event's progress bar are the game's, made for its own wider panel: the list is as wide.
    const bool wide = Count(menu, 10) > 0 || Count(menu, 0x22) > 0;
    const float sw = Ref<float>(menu + 0x94), sh = Ref<float>(menu + 0x98);
    g_p.k = std::clamp(std::min(sw / 2560.0f, sh / 1440.0f), 0.7f, 1.0f);
    g_p.width = wide ? Width(Element(menu, 0, 6)) : static_cast<int>(P(360));
  }
  const int row = locked ? g_p.locked + instance : instance;
  uint64_t* const table = reinterpret_cast<uint64_t*>(Ref<uint64_t>(menu + (locked ? kMenuLockedTable : kMenuRowTable)));
  std::memset(table, 0, (locked ? 16 : 44) * sizeof(uint64_t));
  const float w = static_cast<float>(g_p.width), h = RowHeight();
  const uint64_t top = Container(0), body = Container(top);
  table[0] = top, table[1] = body;
  table[2] = Rect(body, 0, 0, 0, w, h);  // the game stacks the rows by the heights of 2 and 3 (0xc26710)
  table[3] = Rect(body, 0, 0, 0, w, 0);
  Hide(table[2]), Hide(table[3]);  // (their heights still count)
  if (row > 0) Rect(body, kLine, 0, 0, w, std::max(1.0f, P(1)));
  Row r;
  r.y = static_cast<float>(row) * h;
  if (locked) {
    RowContents(body, row, instance, true, false);
  } else {
    const uint64_t idle = Container(0), held = Container(0);
    RowContents(idle, row, instance, false, false);
    RowContents(held, row, instance, false, true);
    const bool buy = !Part(7, 0x1f, instance);
    r.touch = Touch(body, (buy ? kIdBuy : kIdStart) + instance, 0, 0, w, h, idle, held);
    table[4] = table[2];
    table[buy ? 0x18 : 0xe] = r.touch;
    // The tutorial points at the job it asks for (as the provider's method 9 does for the game's own row).
    const uint64_t tutorial = Ptr(At(0x1adfb98)), job = JobAt(g_p.provider, row);
    if (tutorial && job && static_cast<int32_t>(Call(0xd4ee08, Regs{tutorial}).x0) == 6 &&
        Call(0xd4ee48, Regs{tutorial, 0}).x0 == job) {
      Ref<uint64_t>(g_p.provider + 0x88) = table[2];
      Ref<uint64_t>(g_p.provider + 0x90) = r.touch;
    }
  }
  // A quest's "Do it" opened the list at this job: the game's outline, in its own colour.
  if (Part(0xb, locked ? 9 : 0x1f, instance)) {
    const uint64_t vars = Ptr(At(0x1ae0fd8));
    const uint32_t colour = vars ? Ref<uint32_t>(vars + 0x2d8) : kQuest;
    const float t = P(2);
    Rect(top, colour, 0, 0, w, t), Rect(top, colour, 0, h - t, w, t);
    Rect(top, colour, 0, t, t, h - 2 * t), Rect(top, colour, w - t, t, t, h - 2 * t);
  }
  g_p.touch.push_back(r);
  return top;
}
void RowHook(Hooked& h) {
  if (!g_p.on || h.X(0) != g_p.menu) return h.Original();
  h.SetX(0, BuildRow(h.X(0), h.X(1), static_cast<int32_t>(h.X(2)), false));
}
void LockedRowHook(Hooked& h) {
  if (!g_p.on || h.X(0) != g_p.menu) return h.Original();
  h.SetX(0, BuildRow(h.X(0), h.X(1), static_cast<int32_t>(h.X(2)), true));
}

// The HUD's bottom bar: how much of the window's height it takes, 0 when it is not showing.
float HudBar() {
  const uint64_t menu = GetMenu(kHudBarMenu);
  if (!detail::Showing(menu)) return 0.0f;
  const uint64_t root = Ptr(menu + 0x10);
  const float h = root ? static_cast<float>(Height(root)) : 0.0f;
  return h > 0.0f && h < Ref<float>(menu + 0x98) * 0.3f ? h : 0.0f;
}

// The frame around the rows, once the game has built its own.
void Frame(uint64_t menu) {
  const uint64_t root = Ref<uint64_t>(menu + 0x10);
  uint64_t* const page = reinterpret_cast<uint64_t*>(Ref<uint64_t>(menu + kMenuHeader));
  g_p.root = root;
  const float w = static_cast<float>(g_p.width), over = P(9);  // the close button sticks out by over at the right
  const float top = P(14), head = P(50);                       // the portrait sticks out above the panel
  const uint64_t list = page[0x31], foot = page[0x28], foot_in = page[0x2b];
  if (!list || !foot || !foot_in || !page[3] || !page[5] || !page[6]) {
    Log("[joblist] the frame's elements are not as expected: left as the game's\n");
    return;
  }

  // Where the game put the list and the parts above it (the costume strip, the progress bar), all moved down together.
  const float game_base = static_cast<float>(Top(page[6]) + Height(page[6]));
  const float extra = std::max(0.0f, std::round(static_cast<float>(Top(list)) - game_base));
  const float down = top + head - game_base;
  const bool strip = Count(menu, 10) > 0, strip_open = strip && !Ref<uint8_t>(menu + kMenuStripClosed);
  if (strip) MoveBy(Element(menu, 10, 0), 0, down);
  if (Count(menu, 0x22) > 0) MoveBy(Element(menu, 0x22, 0), 0, down);
  const float list_y = top + head + extra;
  SetPosition(list, 0, list_y);

  // At most 15 rows at once, and never taller than the room between the window's top and the HUD's bottom bar.
  const float window = Ref<float>(menu + 0x98), content = static_cast<float>(Ref<int32_t>(menu + kMenuContentH) + 1);
  const float room = std::min(15.0f * RowHeight(), window - HudBar() - P(6) - top - head) - extra;
  const float strip_h = strip ? static_cast<float>(Height(Element(menu, 10, 2))) : 0.0f;
  const float open = std::max(RowHeight(), std::min(content, strip_open || !strip ? room : room - strip_h));
  const float closed = std::max(RowHeight(), std::min(content, strip_open ? room + strip_h : room));
  const float visible = strip && !strip_open ? closed : open;
  Ref<float>(list + kListVisibleW) = w;
  Method(list, 0xc8, Regs{list}.S(0, visible));
  Call(0x13fdd7c, Regs{list, list + 0xf4});
  Ref<int32_t>(list + 0x178) = static_cast<int32_t>(visible);
  Ref<int32_t>(menu + kMenuStripShrink) = static_cast<int32_t>(closed - open);
  if (page[0x2f]) {  // the scroll tab, on the right; none when every job shows
    SetPosition(page[0x2f], w - P(5), Ref<float>(page[0x2f] + 0x24));
    if (content <= open) Hide(page[0x2f]);
  }
  const float bottom = list_y + visible;

  // The game's frame goes; what its placing reads (0x8932a8: width of 5, height from 3 to the foot's 0x2b) tells the
  // new one's size.
  for (const int i : {2, 3, 4, 5, 6, 7, 10}) Hide(page[i]);
  Hide(foot);
  RectWidth(page[5], static_cast<int>(w + over));
  RectHeight(page[5], 1);
  SetPosition(foot_in, 0, 0);
  const float foot_h = static_cast<float>(Top(foot_in) + Height(foot_in));
  SetPosition(foot, 0, bottom - foot_h);
  Ref<int32_t>(menu + 0x9c) = static_cast<int32_t>(w + over);
  Ref<int32_t>(menu + 0xa0) = static_cast<int32_t>(bottom) - 2;

  // The back, behind everything: added last, then moved to the front of the root's children.
  const float r = P(6);
  const uint64_t back = Container(root);
  Rect(back, kBack, r, top, w - 2 * r, r);
  g_p.mid = Rect(back, kBack, 0, top + r, w, bottom - top - 2 * r);
  g_p.low = Rect(back, kBack, r, bottom - r, w - 2 * r, r);
  Art(back, "mod_bar_corner_fill_tl.rgb", kBack, 0, top, r, 32.0f);
  Art(back, "mod_bar_corner_fill_tr.rgb", kBack, w - r, top, r, 32.0f);
  g_p.corner_l = Art(back, "mod_bar_corner_fill_bl.rgb", kBack, 0, bottom - r, r, 32.0f);
  g_p.corner_r = Art(back, "mod_bar_corner_fill_br.rgb", kBack, w - r, bottom - r, r, 32.0f);
  const float line = std::max(1.0f, P(1));
  Rect(back, kHeadLine, 0, top + head - line, w, line);
  if (const uint64_t kids = Ptr(root + 0xe0)) {
    uint64_t* const b = reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids));
    uint64_t* const e = reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids + 8));
    if (e - b > 1 && e[-1] == back) std::rotate(b, e - 1, e);
  }

  // The sort button, then the game's costume and help buttons left of it when the character has them.
  const uint64_t front = Container(root);
  float x = w - P(24);
  if (g_p.rows > 1) {
    const std::string name = kSortNames[Sort()];
    const float bh = P(24), by = top + (head - bh) * 0.5f, icon = P(11);
    const uint64_t idle = Container(0), held = Container(0);
    const float words = Text(idle, name, true, 12, kWhite, P(9) + icon + P(5), P(5), 0).w;
    Text(held, name, true, 12, kWhite, P(9) + icon + P(5), P(5), 0);
    const float bw = std::round(P(9) + icon + P(5) + words + P(9));
    for (const uint64_t c : {idle, held}) {
      // (the box is made after its words, whose width it needs, and then put behind them)
      RoundRect(c, c == idle ? kButton : kButtonHeld, 0, 0, bw, bh, P(4));
      Art(c, "mod_job_sort.rgb", kWhite, P(9), (bh - icon) * 0.5f, icon, 32.0f);
      const uint64_t kids = Ptr(c + 0xe0);
      uint64_t* const b = kids ? reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids)) : nullptr;
      uint64_t* const e = kids ? reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids + 8)) : nullptr;
      if (b && e - b > 1) std::rotate(b, b + 1, e);
    }
    Touch(front, kIdSort, x - bw, by, bw, bh, idle, held);
    x -= bw + P(8);
  }
  for (const auto& [button, picture] : {std::pair<int, int>{0x1c, 0x16}, {0x14, 0xf}}) {
    const uint64_t e = page[button], in = page[picture];
    if (!e || !in) continue;
    const float iw = static_cast<float>(Width(in)), ih = static_cast<float>(Height(in));
    SetPosition(e, std::round(x - iw - Left(in)), std::round(top + (head - ih) * 0.5f - Top(in)));
    x -= iw + P(8);
  }

  // Name and number of jobs.
  Text(front, Say(7, 0, 0), true, 21, kWhite, P(78), top + P(5), x - P(78));
  Text(front, std::to_string(g_p.rows) + (g_p.rows == 1 ? " job" : " jobs"), false, 11.5f, kDim, P(78), top + P(31), x - P(78));

  // The portrait: the character's own picture (0xf80b3c gives its file) on a grey disc, under a white ring.
  const float d = P(62);
  Art(front, "mod_job_disc.rgb", kFaceBack, P(8), 0, d, 128.0f);
  {
    TempString file;
    Call(0xf80b3c, Regs{g_p.character, Addr(&file)});
    const char* const name = reinterpret_cast<const char*>(file.w[0]);
    if (name && *name) {
      if (g_log) Log("[joblist] portrait %s\n", name);
      const uint64_t e = Art(front, name, kWhite, 0, 0, 1.0f, 1.0f);
      const Pending p{e, P(8) + 0.1f * d, 0.5f * d, 0.8f * d, 0.8f * d, true};
      if (e && !FitPicture(p)) {
        SetScale(e, kUnsized, kUnsized);
        g_p.pending.push_back(p);
      }
    }
  }
  Art(front, "mod_job_ring.rgb", kWhite, P(8), 0, d, 128.0f);

  // Close, over the top right corner, with the game's own id for it.
  const float c = P(24), room_around = P(5);
  const uint64_t idle = Container(0), held = Container(0);
  Art(idle, "mod_job_close.rgb", kWhite, room_around, room_around, c, 96.0f);
  Art(held, "mod_job_close_on.rgb", kWhite, room_around, room_around, c, 96.0f);
  page[10] = Touch(front, kIdClose, w + over - c - room_around, top - over - room_around, c + 2 * room_around,
                   c + 2 * room_around, idle, held);

  g_p.list = list, g_p.foot = foot, g_p.foot_in = foot_in;
  g_p.list_y = list_y, g_p.top = top, g_p.bottom = bottom, g_p.radius = r;
  static int said = 0;
  if (g_log || said++ < 20)
    Log("[joblist] %d jobs (%d need something, %d locked), sort %s, %d wide, list %.0f of %.0f high, costumes %s, %lld bytes left\n",
        g_p.rows, g_p.go_to >= 0 ? g_p.locked - g_p.go_to : 0, g_p.rows - g_p.locked, kSortKeys[Sort()], g_p.width, visible,
        content, strip ? (strip_open ? "open" : "closed") : "none",
        static_cast<long long>(Ref<int64_t>(Ref<uint64_t>(menu + 0x18) + 0x18)));
}

void PanelBuildHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  h.Original();
  if (!g_p.on || menu != g_p.menu) return;
  if (!g_p.width) {  // no row was built: nothing to frame
    g_p = Panel();
    return;
  }
  Frame(menu);
}

// ---- where it opens ---------------------------------------------------------------------------------------------------

// The box of the idle citizens button in the window, drawn parts included (menu 2, IdleCharacterButton of mainhud.mnt).
// Where it is at 2560x1440 when it cannot be found.
std::array<float, 4> IdleButton() {
  std::array<float, 4> box{17.0f, 12.0f, 158.0f, 152.0f};
  const uint64_t menu = GetMenu(kHudMenu);
  const uint64_t root = menu ? Ptr(menu + 0x10) : 0;
  if (!root) return box;
  static const std::string kName = "IdleCharacterButton";
  const uint64_t id = Call(0x13d3948, Regs{Addr(kName.c_str()), kName.size()}).x0;
  const uint64_t page = Ptr(At(0x1abcd60));  // the component number the HUD's own elements are asked for with
  const uint64_t want = page ? Element(menu, Ref<int32_t>(page), static_cast<int32_t>(id)) : 0;
  if (!want) return box;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  std::function<void(uint64_t, int, float, float, bool)> walk = [&](uint64_t node, int depth, float px, float py, bool in) {
    if (depth > 20 || !Readable(node, 0xe8)) return;
    in = in || node == want;
    const float x = px + Ref<float>(node + 0x14), y = py + Ref<float>(node + 0x24);
    const int w = Ref<int32_t>(node + 0xb8), h = Ref<int32_t>(node + 0xbc);
    if (in && w > 0 && h > 0 && w < 400 && h < 400)
      x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + w), y1 = std::max(y1, y + h);
    const uint64_t kids = Ref<uint64_t>(node + 0xe0);
    uint64_t b = 0, e = 0;
    if (!kids || !Read(kids, &b) || !Read(kids + 8, &e) || !b || e < b || (e - b) % 8 || e - b > 8 * 2000) return;
    for (uint64_t p = b; p < e; p += 8) walk(Ptr(p), depth + 1, x, y, in);
  };
  walk(root, 0, 0.0f, 0.0f, false);
  if (x1 - x0 < 20.0f || x1 - x0 > 400.0f || x0 < -20.0f || y0 < -20.0f || x1 > 600.0f) {
    if (g_log) Log("[joblist] idle button box %.0f,%.0f-%.0f,%.0f not used\n", x0, y0, x1, y1);
    return box;
  }
  return {x0, y0, x1, y1};
}

// The state's per-frame update 0x8932a8. For five frames after a build it puts the panel beside the character (or in the
// middle); after it, the list goes beside the idle button, or is kept clear of the HUD's bottom bar.
uint64_t g_state = 0;      // the state whose update ran last, and when
long g_state_frame = -10;
void StateUpdateHook(Hooked& h) {
  const uint64_t state = h.X(0);
  g_state = state, g_state_frame = FrameNumber();
  const bool placing = Ref<int8_t>(state + kStatePlacing) > 0;
  h.Original();
  if (!placing || Ref<int32_t>(state + 0x60) != 0) return;  // (mode 0: the job list; 1 is a busy character's panel)
  const bool corner = SettingOn("ARC_JOB_LIST_CORNER");
  const uint64_t menu = GetMenu(kPanelMenu);
  if (!detail::Showing(menu) || !JobProvider(menu)) return;
  const bool own = g_p.on && g_p.menu == menu && g_p.list;
  if (!corner && !own) return;
  const uint64_t root = Ref<uint64_t>(menu + 0x10);
  if (!root) return;
  const float x = Ref<float>(root + 0x14), y = Ref<float>(root + 0x24);
  if (corner) {
    const std::array<float, 4> b = IdleButton();
    const float nx = std::round(b[2] + 12.0f), ny = std::round(b[1]);
    if (nx != x || ny != y) SetPosition(root, nx, ny);
    static int said = 0;
    if (g_log && said++ < 10) Log("[joblist] beside the idle button (%.0f,%.0f-%.0f,%.0f): %.0f,%.0f to %.0f,%.0f\n", b[0], b[1], b[2], b[3], x, y, nx, ny);
    return;
  }
  const float most = Ref<float>(menu + 0x98) - HudBar() - P(4) - g_p.bottom;
  const float ny = std::max(0.0f, std::min(y, most));
  if (ny != y) SetPosition(root, x, std::round(ny));
}

// ---- presses --------------------------------------------------------------------------------------------------------

// The sort button: the next order, and the game's own flag for building the panel again (+0x190, read by its update).
bool SortPress(uint64_t state, uint64_t id) {
  if (static_cast<int32_t>(id) != kIdSort) return false;
  const int next = (Sort() + 1) % 3;
  SaveSetting("JobListSort", "ARC_JOB_LIST_SORT", kSortKeys[next]);
  Ref<uint8_t>(state + kStateRebuild) = 1;
  Log("[joblist] sort %s\n", kSortKeys[next]);
  return true;
}
void PressHook(Hooked& h) {
  if (!SortPress(h.X(0), h.X(1))) h.Original();
}
void PressSecondHook(Hooked& h) {  // the same handler through the state's second base, at +0x28
  if (!SortPress(h.X(0) - 0x28, h.X(1))) h.Original();
}

}  // namespace

namespace detail {

void InstallJobList() {
  g_log = SettingIs("ARC_JOB_LIST_LOG", '1');
  Hook(0x892944, ProviderFillHook);
  Hook(0xc253b8, PanelSizeHook);
  Hook(0xc25924, PanelBuildHook);
  Hook(0xc5d9b8, RowHook);
  Hook(0xc3ef20, LockedRowHook);
  Hook(0x8932a8, StateUpdateHook);
  Hook(0x89485c, PressHook);
  Hook(0x8956b8, PressSecondHook);
}

// Once a frame: the row under the mouse shows its blue copy, pictures whose files have arrived are fitted, and the back
// follows the list when the costume strip opens or closes.
void JobListFrame(uint64_t mgr, const FrameIn& in) {
  if (!g_p.on || !g_p.list) return;
  if (!mgr || Menu(mgr, kPanelMenu) != g_p.menu || !Showing(g_p.menu) || Ptr(g_p.menu + 0x10) != g_p.root) return;
  for (size_t i = 0; i < g_p.pending.size();) {
    if (FitPicture(g_p.pending[i])) {
      if (g_log) Log("[joblist] picture %zu of %zu fitted, frame %ld\n", i + 1, g_p.pending.size(), FrameNumber());
      g_p.pending.erase(g_p.pending.begin() + static_cast<long long>(i));
    } else {
      ++i;
    }
  }
  const float bottom = std::round(Ref<float>(g_p.foot + 0x24) + static_cast<float>(Ref<float>(g_p.foot_in + 0xe4)));
  if (bottom > g_p.top + 2 * g_p.radius && std::fabs(bottom - g_p.bottom) >= 1.0f) {
    g_p.bottom = bottom;
    RectHeight(g_p.mid, static_cast<int>(bottom - g_p.top - 2 * g_p.radius));
    SetPosition(g_p.low, g_p.radius, bottom - g_p.radius);
    if (g_p.corner_l) SetPosition(g_p.corner_l, 0, bottom - g_p.radius);
    if (g_p.corner_r) SetPosition(g_p.corner_r, static_cast<float>(g_p.width) - g_p.radius, bottom - g_p.radius);
  }
  const float x = static_cast<float>(in.mouse_x) - Ref<float>(g_p.root + 0x14) - Ref<float>(g_p.list + 0x14);
  const float y = static_cast<float>(in.mouse_y) - Ref<float>(g_p.root + 0x24) - Ref<float>(g_p.list + 0x24);
  const bool over = in.mouse_x >= 0 && x >= 0 && x < static_cast<float>(g_p.width) && y >= 0 && y < Ref<float>(g_p.list + kListVisibleH);
  const float at = y - Ref<float>(g_p.list + kListScrollY);
  for (const Row& r : g_p.touch)
    if (r.touch) Ref<uint8_t>(r.touch + 0x170) = over && at >= r.y && at < r.y + RowHeight();
}

}  // namespace detail

// The window changed size: an open job list, this one or the game's, is built again by the game's own flag, at the new
// size. False when none is open. (The host moves other open menus' parts instead, which took this one apart, run jl16.)
bool JobListResized() {
  if (!g_state || FrameNumber() - g_state_frame > 3 || Ref<int32_t>(g_state + 0x60) != 0) return false;
  const uint64_t menu = GetMenu(kPanelMenu);
  if (!detail::Showing(menu) || !JobProvider(menu)) return false;
  Ref<uint8_t>(g_state + kStateRebuild) = 1;
  return true;
}

}  // namespace mods
