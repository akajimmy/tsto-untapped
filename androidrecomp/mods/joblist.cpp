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
//   2026-12-16). ARC_JOB_LIST_CORNER=button (JobListAtIdle = button): only when that button opened it; a citizen clicked
//   in town, or a quest's Do it, still opens the list where the game puts it (Nick, 2026-12-16).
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
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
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

constexpr int32_t kIdStart = 0x662c, kIdBuy = 0x6243, kIdClose = 0x7e5, kIdSort = 0x7f10, kIdHide = 0x7f11;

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
void Show(uint64_t e) {
  if (!e) return;
  Ref<uint8_t>(e + 0xcd) = 1;
  Call(kSetShown, Regs{e, 1});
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
  float x = 0, w = 0, h = 0;  // 0 wide: the whole row
};
struct Pending {  // a picture whose file is not loaded yet: fitted when it is
  uint64_t e = 0;
  float x = 0, middle = 0, w = 0, h = 0;  // a box w wide and h high with its left edge at x
  bool centred = false;                   // in the box across, else at its left edge
};
struct Panel {
  bool on = false;  // the menu's present build is this list
  bool own_rows = false;  // ... and some of its rows are the game's own
  bool general = false;  // ... a window of any other rows (kKinds), not a character's jobs
  uint64_t menu = 0, root = 0, arg = 0, provider = 0, character = 0, info = 0;
  float k = 1.0f;   // the window against 2560x1440, for the sizes
  int width = 0, rows = 0, locked = 0, go_to = -1;
  int cannot = 0, hidden = 0;  // rows that cannot be started, and how many of them are left out
  bool can_hide = false;       // the switch changes something here: some can be started or are running, and some cannot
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
// The character window's font method: a building's window answers the same two elements with one bold font. For a row of
// this type it reads nothing of its provider.
constexpr uint64_t kRowFonts = 0x89602c;
Words Text(uint64_t parent, std::string words, bool bold, float units, uint32_t colour, float x, float y, float most,
           bool right = false) {
  Words out;
  if (words.empty()) return out;
  const uint64_t e = detail::StorePlainText(g_p.menu, bold ? 0x24 : 0x25, 0x1f, 0, kProbe, 2000.0f, 4, kRowFonts);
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
      // One whole character: its continuation bytes, then its first byte (2026-12-18: it was the other way round
      // and left half an accented letter before the dots).
      while (words.size() > 1 && (static_cast<uint8_t>(words.back()) & 0xc0) == 0x80) words.pop_back();
      words.pop_back();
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
float PlacePicture(uint64_t parent, uint64_t e, float x, float middle, float h);
float Picture(uint64_t parent, int index, int instance, float x, float middle, float h, int page = 0x1f) {
  const uint64_t e = Call(0x127eddc, Regs{g_p.menu, static_cast<uint64_t>(index), static_cast<uint64_t>(page),
                                          static_cast<uint64_t>(instance), 0, 0}).x0;
  return e ? PlacePicture(parent, e, x, middle, h) : 0.0f;
}
float PlaceChild(uint64_t e, float x, float middle, float h);
float PlacePicture(uint64_t parent, uint64_t e, float x, float middle, float h) {
  AddChild(parent, e);
  return PlaceChild(e, x, middle, h);
}
float PlaceChild(uint64_t e, float x, float middle, float h) {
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

// The pictures the game puts beside a job's time for what the job is: jobsettings.xml gives flags of a job a picture each
// (IconForJobFlag; only "animated" has one, the walking figures: the job is seen being done in the town). The job manager
// (0x1ae33a8) keeps the list at +0xc8, an entry: the flag's name at +0, the picture at +8 and +0x10, the one for a locked
// job at +0x18 and +0x20, all string ids; 0xec70e8(job, flag) asks the job. (0x8e89f4 does this for the game's own rows.)
std::vector<std::string> JobBadges(uint64_t job, bool locked) {
  std::vector<std::string> out;
  const uint64_t manager = Ptr(At(0x1ae33a8));
  uint64_t b = 0, e = 0;
  if (!job || !manager || !Read(manager + 0xc8, &b) || !Read(manager + 0xd0, &e) || !b || e < b || e - b > 8 * 200) return out;
  const auto words = [](uint64_t id) {
    const uint64_t p = Ref<uint64_t>(id) ? Call(0x13d38f0, Regs{id}).x0 : 0;
    return p && Readable(p, 1) ? std::string(reinterpret_cast<const char*>(p)) : std::string();
  };
  for (; b < e; b += 8) {
    const uint64_t entry = Ref<uint64_t>(b);
    if (!entry || !Readable(entry, 0x48)) continue;
    const std::string flag = words(entry);
    if (flag.empty() || !(Call(0xec70e8, Regs{job, Addr(flag.c_str())}).x0 & 1)) continue;
    const uint64_t at = entry + (locked ? 0x18 : 0x08);
    const std::string file = words(at) + words(at + 8);
    if (!file.empty()) out.push_back(file);
  }
  return out;
}
// Draws them from x, middle at height middle, and returns how wide they all are with a gap after each.
float DrawBadges(uint64_t parent, const std::vector<std::string>& files, float x, float middle, float h, float gap) {
  float w = 0.0f;
  for (const std::string& file : files)
    if (const uint64_t e = Art(parent, file.c_str(), kWhite, 0, 0, 1.0f, 1.0f)) w += PlaceChild(e, x + w, middle, h) + gap;
  return w;
}
// A row's pictures, ending at right: left of the time, where the game has them (Nick, 2026-12-17: "Beside the time").
// Returns how wide they are with the gap after each.
float RowBadges(uint64_t parent, int row, uint64_t job, bool locked, bool held, float right, float middle) {
  const std::vector<std::string> badges = JobBadges(job, locked);
  if (badges.empty()) return 0.0f;
  if (g_log && !held) Log("[joblist] row %d has the picture %s\n", row, badges[0].c_str());
  const float bh = P(16), bw = static_cast<float>(badges.size()) * (1.6f * bh + P(5));  // (PlaceChild: at most 1.6 wide)
  DrawBadges(parent, badges, right - bw, middle, bh, P(5));
  return bw;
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
// What a press does, with an arrow after it, up to x = right. The arrow is a picture: the Simpsons font has no such
// character and drew a box (Nick, 2026-12-16). Returns how wide it all is.
float Act(uint64_t parent, const std::string& words, uint32_t colour, float right, float y) {
  if (words.empty()) return 0.0f;
  const float a = P(8);
  Art(parent, "mod_job_arrow.rgb", colour, right - a, y + P(3.2f), a, 32.0f);
  return Text(parent, words, false, 11, colour, right - a - P(1), y, 0, true).w + a + P(1);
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
// The switch for jobs that cannot be started now, whatever the reason (Nick, 2026-12-16: "does not distinguish between
// character busy, building not owned, etc"). They are the last two groups, so the state's own list is cut short: the
// rows, their numbers and the state's later passes over them all follow from it. All stay when nothing can be started,
// or when a quest asked for one of them.
bool HideCannot() {
  const char* v = Setting("ARC_JOB_LIST_CANNOT");
  return v && !std::strcmp(v, "hide");
}
int g_cannot = 0, g_hidden = 0;  // of the list filled last
bool g_can_hide = false;
void ProviderFillHook(Hooked& h) {
  const int sort = Sort();
  const uint64_t character = h.X(1), jobs = h.X(2);
  g_cannot = g_hidden = 0, g_can_hide = false;
  if (SettingOn("ARC_JOB_LIST") && character && jobs) {
    const uint64_t begin = Ref<uint64_t>(jobs), end = Ref<uint64_t>(jobs + 8), asked = h.X(6);
    const int64_t n = static_cast<int64_t>(end - begin) / 8;
    const int64_t locked = static_cast<int32_t>(h.X(4)), go_to = static_cast<int32_t>(h.X(5));
    const int64_t can = go_to >= 0 ? go_to : locked;
    if (n > 0 && n < 2000 && can >= 0 && can <= locked && locked <= n) {
      g_cannot = static_cast<int>(n - can);
      const uint64_t* const v = reinterpret_cast<const uint64_t*>(begin);
      const bool wanted = asked && std::any_of(v + can, v + n, [&](uint64_t job) {
        return job && Ref<int32_t>(job + 0x48) == Ref<int32_t>(asked + 0x48);
      });
      g_can_hide = can > 0 && can < n && !wanted;
      if (HideCannot() && g_can_hide) {
        g_hidden = g_cannot;
        Ref<uint64_t>(jobs + 8) = begin + 8 * can;
        h.SetX(4, static_cast<uint64_t>(can));
        h.SetX(5, 0xffffffffull);
      }
    }
  }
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

// ARC_JOB_LIST_LOG=1: which row types (components) a window of menu 19 is made of, and whose words it shows.
void LogRowTypes(uint64_t menu) {
  std::string what;
  for (int c = 0; c <= 0x31; ++c) {
    char b[32];
    const int n = Count(menu, c);
    if (n > 0 && n < 100000) snprintf(b, sizeof b, " %#x:%d", c, n), what += b;
  }
  const uint64_t w = Ptr(menu + 0x28), vt = w ? Ptr(w) : 0, p = vt == At(kWrapperVt) ? Ptr(w + 8) : w;
  Log("[menu19] provider vtable %#llx, rows%s\n", static_cast<unsigned long long>(p ? Ptr(p) - At(0) : 0), what.c_str());
}

int GeneralRows(uint64_t menu);
uint64_t AnyProvider(uint64_t menu);
void ForgetGeneral();
void HideRows(uint64_t menu);

// The panel's size routine 0xc253b8: how many bytes of elements the build may take. The own frame's and rows' are added.
void PanelSizeHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  h.Original();
  if (g_log) LogRowTypes(menu);
  g_p = Panel();
  ForgetGeneral();
  if (!SettingOn("ARC_JOB_LIST")) return;
  const uint64_t provider = JobProvider(menu);
  if (!provider) {
    const int rows = GeneralRows(menu);
    if (!rows || !AnyProvider(menu)) return;
    g_p.on = g_p.general = true;
    g_p.menu = menu, g_p.provider = AnyProvider(menu), g_p.rows = rows;
    HideRows(menu);
    if (Ptr(g_p.provider) == At(kProviderVt)) g_p.character = Ref<uint64_t>(g_p.provider + kProvCharacter);  // (an event's list)
    Ref<int64_t>(menu + 8) += 0x8000 + 0x3800ll * rows;
    detail::PortPictures();
    return;
  }
  g_p.on = true;
  g_p.cannot = g_cannot, g_p.hidden = g_hidden, g_p.can_hide = g_can_hide;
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

constexpr uint32_t kPink = 0xd6338aff, kBlue = 0x0a78ccff, kIdle = 0x7ed957ff;
constexpr uint32_t kPinkHeld = 0xf05aa8ff, kBlueHeld = 0x2f9cf0ff, kCancelHeld = 0x6d7480ff;  // under the mouse
struct Words;
float Tab(uint64_t parent, const std::string& words, uint32_t colour, float edge, float row_h, const char* icon = nullptr,
          Words* said = nullptr);

// The game's words for one of its text keys, in the player's language.
std::string GameWords(const char* key, const char* otherwise) {
  const uint64_t p = Call(0xe24a7c, Regs{Addr(key), 0}).x0;
  const char* const s = reinterpret_cast<const char*>(p);
  return p && Readable(p, 1) && *s && std::strcmp(s, key) ? s : otherwise;
}
// What is missing for a "Go to" job (0x11cb7b0: a building or a character that can be had) is either for sale or in
// the inventory already; the press handler 0x895180 asks the same question and opens the one or the other.
bool InInventory(uint64_t job) {
  const uint64_t missing = job ? Call(0x11cb7b0, Regs{g_p.character, job}).x0 : 0;
  const uint64_t inventory = Ref<uint64_t>(At(0x1ae10e8));
  if (!missing || !inventory) return false;
  const bool building = static_cast<int32_t>(Method(missing, 0x48, Regs{missing}).x0) == 1;
  const int32_t n = static_cast<int32_t>(building ? Call(0xfba1c8, Regs{inventory, missing + 0x68}).x0
                                                  : Call(0xfba824, Regs{inventory, missing}).x0);
  return n > 0;
}
// The button of a row that needs something the player can get (Nick, 2026-12-16: "Store", in the pink of "Get Now").
float StoreTab(uint64_t parent, bool inventory, float h) {
  std::string words = inventory ? GameWords("UI_Inventory", "Inventory") : GameWords("UI_Store", "Store");
  if (words == "The Store") words = "Store";  // (the game's English; its other languages have the bare word or their own)
  return Tab(parent, words, inventory ? kBlue : kPink, static_cast<float>(g_p.width), h);
}
// Who a job waits for, when all it needs is a character who is in town but busy: the job's partners for this character
// (0xec35ec: entries with the partner's definition at +0x10), one of them at work, and the game names that one as what
// the job requires. Empty otherwise.
std::string WaitsFor(uint64_t job, const std::string& required) {
  const uint64_t list = job && !required.empty() ? Call(0xec35ec, Regs{job, g_p.info}).x0 : 0;
  uint64_t b = 0, e = 0;
  if (!list || !Read(list, &b) || !Read(list + 8, &e) || !b || e < b || e - b > 8 * 100) return std::string();
  const uint64_t town = Call(0x105d988, Regs{}).x0;
  for (; town && b < e; b += 8) {
    const uint64_t entry = Ref<uint64_t>(b), who = entry ? Ref<uint64_t>(entry + 0x10) : 0;
    if (!who) continue;
    const uint64_t citizen = Call(0x113dbe8, Regs{town, static_cast<uint64_t>(Ref<uint32_t>(who + 0x48))}).x0;
    if (!citizen || !Ref<uint64_t>(citizen + 0x1d0)) continue;
    const char* const n = reinterpret_cast<const char*>(Method(who, 0x28, Regs{who}).x0);
    if (n && Readable(Addr(n), 1) && required == n) return required;
  }
  return std::string();
}

// One row's words and pictures. held: the copy that shows under the mouse, white on blue.
void RowContents(uint64_t parent, int row, int instance, bool locked, bool held) {
  const float w = static_cast<float>(g_p.width), h = RowHeight(), right = w - P(kPad);
  if (held) Rect(parent, kHover, 0, 0, w, h);
  const std::string waits = locked ? WaitsFor(JobAt(g_p.provider, row), Say(9, 9, instance)) : std::string();
  if (!waits.empty()) {  // nothing to unlock and nothing to press: somebody has to finish first
    if (g_log) Log("[joblist] row %d waits for somebody busy\n", row);
    const float most = right - RowBadges(parent, row, JobAt(g_p.provider, row), true, held, right, h * 0.5f) - P(kPad);
    Ref<uint64_t>(Ref<uint64_t>(g_p.menu + kMenuLockedTable) + 8 * 5) =
        Text(parent, Say(5, 9, instance), true, 14, kLockedName, P(kPad), P(4), most).e;
    Text(parent, "Needs " + waits, false, 11.5f, kGrey, P(kPad), P(21), most);
    return;
  }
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
    const float badge_w = RowBadges(parent, row, JobAt(g_p.provider, row), true, held, right - lock_w - P(6), h * 0.5f);
    const float most = right - lock_w - badge_w - P(10) - P(kPad);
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

  // Right: the time, and under it what a press does: "Start" under the mouse, or a price. A job that needs something
  // has the store's button there, and its time beside that.
  const bool under = !go_to && (held || buy);
  const float edge = go_to ? StoreTab(parent, InInventory(job), h) - P(8) : right;
  const Words time = Text(parent, Say(0x26, 0x1f, instance), true, 16, held ? kWhite : go_to ? kRed : kWhite, edge,
                          under ? P(3.5f) : P(10), 0, true);
  float side = right - edge + time.w;
  if (buy && !go_to) {
    const Words price = Text(parent, Say(0x13, 0x1f, instance), false, 11, held ? kWhite : kDim, right, P(21.5f), 0, true);
    const float ph = P(12);
    const float pw = Picture(parent, 0x19, instance, right - price.w - P(3) - 1.2f * ph, P(28), ph);
    side = std::max(side, price.w + P(3) + std::max(pw, 1.2f * ph));
  } else if (under) {
    const std::string act = Say(9, 0x1f, instance);
    side = std::max(side, Act(parent, act, held ? kWhite : kDim, right, P(21.5f)));
  }

  // Left: the name, and under it what the job pays, in the game's parts (any currency; separators for tiers).
  side += RowBadges(parent, row, job, false, held, right - side, P(under ? 10 : 19));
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

// ---- the other windows of menu 19 -------------------------------------------------------------------------------------

// The dump, the railyard's depots, the Town Census and a building's small windows are all this menu with other row types
// (Nick, 2026-12-16: "find the general case here"; "a generic layout that any building with an action button can take
// advantage of"). Two cases, and nothing in either knows a building, a currency or an event:
//   - any building's window: the new frame (picture, name, close) around the rows as the game builds them, its own
//     buttons included (Nick, 2026-12-16: "the buttons can keep the vanilla style").
//   - the list of people and their work (kKinds): the few row types that are about a person or a job under way, which
//     have a face, a time and an order of their own, like the character's job list.
struct Kind {
  int component;
  int face, name, sub;  // sub: a line under the name
  int time;
  int act, id;          // the button's words and press id (+ the row's number)
  int lock_part, buy_part;      // the provider's part number: locked; the button is act (else a price)
  int price, price_icon, buy_id;
  int more_part;                // the provider's part for the second and third reward (-1: none asked)
  int rewards[3][2];            // picture, amount
  uint32_t button;              // the button's colour on a row without a time
  int group;                    // where the row goes in its window
  int tip = 0;                  // a line of its own ("Earns extra Metal, Plastic, and Glass!")
};
constexpr uint64_t kVtButton = 0x1a518b0, kVtGraphic = 0x1a51a80, kVtRect = 0x1a51b78, kVtContainer = 0x1a51c48;
constexpr int kSlot = 0x29, kPaidJob = 0x2c, kLevel = 0x17;
uint64_t g_game_row = 0;  // the game's row of the row being made: some of its parts stay (kSlot)
constexpr Kind kKinds[] = {
    // component, face, name, sub, time, act, id, lock, buy, price, icon, buy id, more, rewards, colour, group
    {0x06, 0x29, 0x2a, 0, 0x2e, 8, 0x662c, 6, 7, 0x13, 0x19, 0x5e5a, 9, {{0x24, 0x23}, {0x25, 0x26}, {0x27, 0x28}}, kBlue, 0},
    {0x07, 0x29, 0x2a, 0, 0x2c, 8, 0x662c, 6, 7, 0x13, 0x19, 0x5e5a, 9, {{0x26, 0x25}, {0x27, 0x28}}, kBlue, 0},
    {0x0d, 4, 5, 7, 0, 0, 0, -2, -1, 0, 0, 0, -1, {}, kBlue, 3},
    {0x15, 0x0e, 0x0f, 0x0d, 0, 7, 0x9bf2, -1, -1, 0, 0, 0, -1, {}, kBlue, 2},
    {0x1d, 0x1a, 0x1b, 0, 0x19, 0x0c, 0x2b1f, -1, -1, 0, 0, 0, -1, {}, kBlue, 1},
    {0x21, 0x2a, 0x2b, 0, 0x30, 9, 0xaaa3, 6, 7, 0x14, 0x1a, 0x13a8, 0x19, {{0x25, 0x24}, {0x26, 0x27}, {0x28, 0x29}}, kPink, 4, 0x2d},
    // A place for one more worker (kSlot): what it takes to open, or what must come first. Its button says what its press
    // does (0x26: Unlock, or Get Now when something is missing); part 0x1f is on while it is locked.
    {kSlot, 3, 4, 0, 0, 0x26, 0xaaa3, 0x1f, -1, 0, 0, 0, -1, {}, kBlue, 5},
    // A building's next level to buy (kLevel): its picture, the level it has, the next one, and a line for each thing
    // that one gives (0x26, 0x29). Its button carries the price (0x36) and the picture of what is paid (0x39), or words
    // (0x37) where there is no price; the press is 0xa8ed + row. It is the window's first row, as in the game.
    {kLevel, 0x3a, 0x2c, 0x25, 0, 0, 0xa8ed, -1, -1, 0, 0, 0, -1, {}, kBlue, -1},
    // A job that takes things to start (kPaidJob): its time, what it gives, and under that what it costs. Its button
    // (0x9 Start, press 0xaa30 + row) is all that takes the press.
    {kPaidJob, 3, 4, 0, 0x2e, 9, 0xaa30, -1, -1, 0, 0, 0, -1, {{0x1d, 0x1e}, {0x1f, 0x20}}, kBlue, 0},
};
// Not rows: the header, the costume strip, the words under the header, and the money above the window.
constexpr int kAround[] = {0, 0x0a, 0x19, 0x1a, 0x28, 0x2d, 0x2e};
// The people's windows by whose words they show; only the people behind their rows are read from them.
constexpr uint64_t kResourceVt = 0x19f2ac0, kBuildingJobsVt = 0x19f1578, kCensusVt = 0x19f72c0,
                   kBuildingVt = 0x19ef168, kFarmVt = 0x19ef5b8;

// The elements of a row type whose heights the menu adds up to place the next row (0xc26710, and the same in 0xc27a44 and
// 0xc27e94); the first one always counts. This is how the menu stacks, not how a row looks: the new row's height goes in
// the first, nothing in the others.
constexpr int kTypes = 0x2d;
constexpr int kHeights[kTypes][5] = {
    {}, {}, {}, {1}, {1, 2}, {1, 2}, {2, 3}, {2, 3}, {2, 3}, {}, {}, {2, 3}, {7, 2, 3, 4, 5}, {2, 3}, {1, 2}, {1, 2},       // 0x00
    {2, 3}, {5}, {1}, {1}, {1}, {1}, {1, 2}, {1, 0x3b}, {1}, {}, {}, {1, 2}, {1}, {5, 6}, {2, 3, 4, 6}, {},                // 0x10
    {1}, {2}, {}, {2}, {5}, {1}, {1}, {1, 2}, {}, {1}, {1, 2}, {1, 2}, {1, 2},                                            // 0x20
};
bool CanRestyle(int component) { return component >= 0 && component < kTypes && kHeights[component][0]; }

const Kind* KindOf(int component) {
  for (const Kind& k : kKinds)
    if (k.component == component) return &k;
  return nullptr;
}
uint64_t AnyProvider(uint64_t menu) {
  const uint64_t w = Ptr(menu + 0x28);
  return w && Ptr(w) == At(kWrapperVt) ? Ptr(w + 8) : w;
}
// The number of rows of a window this is for: a building's, the census, an event's list of a character's jobs. 0 for the
// menu's other uses (the languages, power-ups, the unemployment office), and for a row type the menu stacks by itself.
int GeneralRows(uint64_t menu) {
  const uint64_t provider = AnyProvider(menu), vt = provider ? Ptr(provider) - At(0) : 0;
  if (vt != kBuildingVt && vt != kResourceVt && vt != kFarmVt && vt != kBuildingJobsVt && vt != kCensusVt && vt != kProviderVt) return 0;
  int rows = 0;
  for (int c = 0; c <= 0x31; ++c) {
    const int n = Count(menu, c);
    if (n <= 0 || std::find(std::begin(kAround), std::end(kAround), c) != std::end(kAround)) continue;
    if (n > 5000 || !CanRestyle(c)) {
      static uint64_t said = 0;
      if (!(said >> c & 1)) Log("[joblist] a window with rows of type %#x stays the game's\n", c);
      said |= 1ull << c;
      return 0;
    }
    rows += n;
  }
  return rows;
}

struct Person {
  std::string name;
  uint64_t job = 0;   // the job they are doing
  std::string work;   // the job they would do here, where the window knows it
  bool in_town = false, full = false;
};
// Who a row is about, where the window keeps its people (the game's words give only the job's name on most rows).
Person WhoIs(int component, int instance) {
  Person out;
  const uint64_t p = g_p.provider, vt = Ptr(p) - At(0);
  uint64_t who = 0, what = 0;  // the citizen in town, and what they are (their definition)
  const auto pair = [&](uint64_t vector, int i) -> uint64_t {
    uint64_t b = 0, e = 0;
    return Read(vector, &b) && Read(vector + 8, &e) && b && i >= 0 && b + 16ull * i < e ? b + 16ull * i : 0;
  };
  if (vt == kResourceVt) {
    uint64_t b = 0, e = 0;
    if (!Read(p + 0x10, &b) || !Read(p + 0x18, &e) || !b || b + 0x48ull * instance + 0x48 > e) return out;
    const uint64_t row = b + 0x48ull * instance;
    who = Ref<uint64_t>(row + 0x18), what = Ref<uint64_t>(row + 0x10);
    out.full = Ref<int32_t>(row + 4) == 3;
    if (const uint64_t job = Ref<uint64_t>(row + 8); job && Readable(job, 0x50)) {
      const char* const n = reinterpret_cast<const char*>(Method(job, 0x28, Regs{job}).x0);
      if (n && Readable(Addr(n), 1)) out.work = n;
    }
  } else if (vt == kCensusVt) {
    if (const uint64_t a = pair(p - 0x28 + 0x70, instance)) who = Ref<uint64_t>(a);
  } else if (vt == kBuildingJobsVt) {
    const uint64_t s = p - 0x28;
    uint64_t a = 0;
    if (component == 0x15) a = pair(s + 0x330, instance);
    if (component == 6) {
      const int first = static_cast<int>((Ref<uint64_t>(s + 0x320) - Ref<uint64_t>(s + 0x318)) / 16);
      a = instance < first ? pair(s + 0x318, instance) : pair(s + 0x378, instance - first);
    }
    if (a) who = Ref<uint64_t>(a);
    uint64_t b = 0, e = 0;  // a job under way here: the window keeps the jobs themselves
    if (component == 0x1d && Read(s + 0x348, &b) && Read(s + 0x350, &e) && b && instance >= 0 && b + 8ull * instance < e)
      out.job = Ref<uint64_t>(b + 8ull * instance);
  }
  if (who && Readable(who, 0x1d8)) {
    out.in_town = true;
    out.job = Ref<uint64_t>(who + 0x1d0);
    if (!what) what = Ref<uint64_t>(who + 0x1b0);
  }
  if (what && Readable(what, 8)) {
    const char* const n = reinterpret_cast<const char*>(Method(what, 0x28, Regs{what}).x0);
    if (n && Readable(Addr(n), 1)) out.name = n;
  }
  return out;
}
// The time left of a job under way, in the game's words (0x8e6d50 gives a row of type 0x1d its words).
std::string TimeLeft(uint64_t job) {
  if (!job || !Readable(job, 0x40)) return std::string();
  TempString s;
  alignas(4) int32_t n = 0;
  const uint64_t p = Call(0x8e6d50, Regs{job, 0x19, Addr(&n), Addr(&s)}).x0;
  return p && n > 0 && n < 100 && Readable(p, static_cast<size_t>(n)) ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n))
                                                                      : std::string();
}
// How much of a job under way is done, 0 to 1 (0xfab338: all its seconds, 0xfab350: those gone by).
float Done(uint64_t job) {
  if (!job || !Readable(job, 0x40)) return 0.0f;
  const float all = Call(0xfab338, Regs{job}).s0, gone = Call(0xfab350, Regs{job}).s0;
  return all > 0.0f ? std::clamp(gone / all, 0.0f, 1.0f) : 0.0f;
}
// Donuts just spent on a job make it run through in a few seconds, and until it is through the same press takes them
// back. The press (0x9650dc) tells the two apart by the job's method +0x10 (job, 0): an object with something in it while
// the rush runs (then it calls +0x30, which undoes it; otherwise +0x20, which starts it). The time gone by, 0xfab350,
// already runs at the rush's speed.
bool Rushing(uint64_t job) {
  if (!job || !Readable(job, 0x40)) return false;
  const uint64_t rush = Method(job, 0x10, Regs{job, 0}).x0;
  return rush && Readable(rush, 8) && Ref<uint64_t>(rush);
}
// What a press on a job under way does: start the rush, take it back, or, once the job is over (its state at +0xb0 is 2 or
// 3), go to it in the town: 0x9650dc only moves the camera there (0xfb0458) and never asks for donuts.
// A rush that costs nothing (0xe227ac, the donuts it takes now) is the game's "Free": blue, and no donut beside it
// (0x962b28; Nick, 2026-12-17).
enum Press { kSpeedUp, kCancel, kGoTo, kFree, kPresses };
constexpr const char* kPressNames[] = {"Speed Up", "Cancel", "Go To", "Free"};
float SecondsLeft(uint64_t job);
int PressOf(uint64_t job) {
  if (Rushing(job)) return kCancel;
  if (!job || !Readable(job, 0xb4)) return kSpeedUp;
  if ((Ref<uint32_t>(job + 0xb0) & ~1u) == 2) return kGoTo;
  // ARC_TEST_RUSH_FREE=SECONDS (test tooling): shown as free from then on. The game's own rule (rushrulesdefaults.xml) is
  // the last tenth of a job, two hours at most, and not for the jobs at the dump, the only short ones of the test town.
  static const float free_from = getenv("ARC_TEST_RUSH_FREE") ? static_cast<float>(atof(getenv("ARC_TEST_RUSH_FREE"))) : 0.0f;
  if (free_from > 0.0f && SecondsLeft(job) <= free_from) return kFree;
  return static_cast<int32_t>(Call(0xe227ac, Regs{job}).x0) == 0 ? kFree : kSpeedUp;
}
std::string SpeedUpWords(const std::string& price) { return price.empty() ? "Speed Up" : "Speed Up  " + price; }
float SecondsLeft(uint64_t job) {
  return job && Readable(job, 0x40) ? std::max(0.0f, Call(0xfab338, Regs{job}).s0 - Call(0xfab350, Regs{job}).s0) : 0.0f;
}

// A time that runs: said again now and then while the window is open.
struct Clock {
  uint64_t job = 0;               // the job, or 0: the provider's own words for it
  int component = 0, instance = 0, element = 0;
  uint64_t e[2] = {};             // the plain and the pressed copy
  float right = 0, scale = 1.0f;
  std::string said;
  uint64_t bar[2] = {};           // the filled part of a progress bar, plain and pressed
  float bar_w = 0;                // the whole bar
  uint64_t tab[kPresses] = {};    // its buttons, by Press; one of them shows
  int press = kSpeedUp;
  Words price[2];                 // the words of Speed Up, plain and pressed: the price falls as the time runs
  float price_right = 0;
  std::string price_said;
};
struct GeneralRow {
  uint64_t top = 0;
  std::vector<Row> touch;       // what can be pressed in it, against its top
  const Kind* kind = nullptr;   // null: the generic layout
  float h = 0;
  std::string tip;
  int instance = 0;
  Person who;
  std::string name;
  float left = 0;
};
std::vector<GeneralRow> g_rows;
std::vector<Clock> g_clocks;
uint64_t g_sort_words[2] = {};   // the census's sort button: its words, plain and pressed
uint64_t g_building = 0;         // the building last selected (0x80e4c8)

std::string ClockWords(const Clock& c) { return c.job ? TimeLeft(c.job) : Say(c.element, c.component, c.instance); }

// The census's order.
constexpr const char* kCensusKeys[] = {"idle", "idle-last", "name", "time"};
constexpr const char* kCensusNames[] = {"Idle first", "Idle last", "A to Z", "Time left"};
int CensusSort() {
  const char* v = Setting("ARC_CENSUS_SORT");
  for (int i = 1; v && i < static_cast<int>(std::size(kCensusKeys)); ++i)
    if (!std::strcmp(v, kCensusKeys[i])) return i;
  return 0;
}
bool Census() { return g_p.provider && Ptr(g_p.provider) == At(kCensusVt); }

uint64_t NamedIcon(uint64_t parent, const char* name, float right, float middle, float h, float* w);
// A button as the game draws them: a tab from the panel's right edge with its point to the left. Returns its left edge.
float Tab(uint64_t parent, const std::string& words, uint32_t colour, float edge, float row_h, const char* icon, Words* said) {
  const float h = P(24), y = std::round((row_h - h) * 0.5f), end = edge - P(10) - (icon ? P(20) : 0.0f);
  const Words t = Text(parent, words, false, 14, kWhite, end, y + P(3), P(130), true);
  if (said) *said = t;
  const float left = std::round(end - t.w - P(6));
  float tip_w = 0.0f;
  const uint64_t box = Container(parent);
  Rect(box, colour, left, y, edge - left, h);
  if (const uint64_t tip = NamedIcon(box, "BUT_GENR_HORIZONTALARROW_SM", left, y + h * 0.5f, h, &tip_w)) SetColour(tip, colour);
  if (const uint64_t kids = Ptr(parent + 0xe0)) {  // (made after its words, whose width it needs: the words go last)
    uint64_t* const b = reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids));
    uint64_t* const e = reinterpret_cast<uint64_t*>(Ref<uint64_t>(kids + 8));
    if (t.e && e - b > 1) std::swap(e[-1], e[-2]);
  }
  float icon_w = 0.0f;
  if (icon && *icon) NamedIcon(parent, icon, edge - P(8), y + h * 0.5f, P(17), &icon_w);  // ("": room for one only)
  return left - tip_w;
}
uint64_t NamedIcon(uint64_t parent, const char* name, float right, float middle, float h, float* w) {
  const uint64_t e = Call(0x127eb54, Regs{g_p.menu, Addr(name), 0}).x0;
  if (!e) return 0;
  AddChild(parent, e);
  const float eh = static_cast<float>(Height(e)), s = eh > 0.0f ? h / eh : 1.0f;
  *w = static_cast<float>(Width(e)) * s;
  SetScale(e, s, s);
  SetPosition(e, std::round(right - *w), std::round(middle - eh * s * 0.5f));
  return e;
}

// A slot's row (kSlot): the game's own row stays in place under the new one with everything in it hidden but what the
// new row has no other way to: the picture of what a locked one requires (element 6), and the costs of an open one
// (element 9: one line of amounts with a picture over each gap in it, 0xb), which is moved and sized as a whole. A line
// of the game's words has its place at its lower left corner.
void SlotParts(uint64_t parent, GeneralRow& r, bool locked, float x, float end, uint32_t grey) {
  const uint64_t old = g_game_row;
  const int c = r.kind->component, i = r.instance;
  const bool slot = c == kSlot;  // (else a job with a cost: the word for its costs is 0x2c)
  if (!old) return;
  uint64_t* const table = reinterpret_cast<uint64_t*>(Ref<uint64_t>(g_p.menu + kMenuHeader + 8 * c));
  const auto each = [](uint64_t e, const auto& f) {
    const uint64_t kids = e && Readable(e, 0xe8) && Ref<uint64_t>(e) - At(0) == kVtContainer ? Ref<uint64_t>(e + 0xe0) : 0;
    uint64_t b = 0, n = 0;
    if (!kids || !Read(kids, &b) || !Read(kids + 8, &n) || !b || n < b || n - b > 8 * 500) return;
    for (; b < n; b += 8) f(Ref<uint64_t>(b));
  };
  // (a job's costs: element 0x34 in the layout seen, 0x21 in the builder's other one)
  uint64_t keep = table ? table[!slot ? 0x34 : locked ? 6 : 9] : 0;
  if (!slot && table) {
    bool there = false;
    each(old, [&](uint64_t e) { there = there || e == keep; });
    if (!there) keep = table[0x21];
  }
  bool found = false;
  if (g_log && table) {
    std::string d;
    each(old, [&](uint64_t e) {
      int at = -1;
      for (int n = 0; n < 0x40 && at < 0; ++n) at = table[n] == e ? n : at;
      char b[16];
      snprintf(b, sizeof b, " %x", at), d += b;
    });
    Log("[joblist] kept row type %#x: its parts by element:%s\n", c, d.c_str());
  }
  each(old, [&](uint64_t e) { e == keep ? void(found = true) : Hide(e); });
  if (locked) {
    // The picture goes with an amount (money); a requirement by name has none, and the game leaves its place empty.
    const std::string what = Say(7, c, i);
    const bool amount = !what.empty() && what[0] >= '0' && what[0] <= '9';
    if (found && amount) x += PlaceChild(keep, x, P(28), P(13)) + P(4);
    else if (found) Hide(keep);
    Text(parent, what, false, 11.5f, grey, x, P(21), std::max(P(16), end - x));
    return;
  }
  x += Text(parent, Say(slot ? 5 : 0x2c, c, i), false, 11.5f, grey, x, P(37), end - x).w + P(6);
  if (!found) {
    if (slot) Text(parent, Say(0xb, c, i), false, 11.5f, grey, x, P(37), std::max(P(16), end - x));
    return;
  }
  float tx = 0, ty = 0, tw = 0, th = 0;
  each(keep, [&](uint64_t e) {
    if (Ref<uint64_t>(e) - At(0) == kVtGraphic || Width(e) <= 0 || Height(e) <= 0 || tw > 0) return;
    tx = Ref<float>(e + 0x14), ty = Ref<float>(e + 0x24), tw = static_cast<float>(Width(e)), th = static_cast<float>(Height(e));
  });
  if (tw <= 0) return;
  const float s = std::min(P(10.0f) / th, std::max(0.2f, (end - x) / (tw + 8.0f)));
  SetScale(keep, s, s);
  SetPosition(keep, std::round(x - s * (tx - 8.0f)), std::round(P(44.5f) - s * (ty - th * 0.5f)));
  if (g_log) Log(slot ? "[joblist] a slot's costs: the game's line %.0f,%.0f %.0fx%.0f at scale %.2f\n" : "[joblist] a job's costs: the game's line %.0f,%.0f %.0fx%.0f at scale %.2f\n", tx, ty, tw, th, s);
}

void GeneralContents(uint64_t parent, GeneralRow& r, bool held, Clock* clock) {
  const Kind& k = *r.kind;
  const int c = k.component, i = r.instance;
  const float w = static_cast<float>(g_p.width), h = r.h, right = w - P(kPad);
  if (held) Rect(parent, kHover, 0, 0, w, h);
  const bool locked = k.lock_part == -2 || (k.lock_part >= 0 && Part(k.lock_part, c, i));
  const bool buy = !locked && k.buy_part >= 0 && !Part(k.buy_part, c, i);
  const bool person = c == 0x15, working = c == 0x1d;
  const bool census = Census(), idle = person && r.who.in_town && !r.who.job;
  const bool waits = person && !census;        // somebody busy elsewhere
  const bool store = c == 0x21 && !buy;         // somebody the player does not have yet
  const uint32_t white = held ? kWhite : locked ? kLockedName : kWhite, grey = held ? kWhite : locked ? kLockedText : kGrey,
                 dim = held ? kWhite : kDim;

  // Right: the time, and under it what a press does; a button where the row has no time of its own.
  float side = 0.0f;
  const std::string act = k.act && !locked && !buy ? Say(k.act, c, i) : std::string();
  if (locked) {
    if (const uint64_t lock = NamedIcon(parent, "ICO_GENR_LOCK", right, h * 0.5f, P(18), &side)) SetColour(lock, 0xffffff80);
  } else if (store) {  // as a job that needs a building: the store's button, and the time beside it
    const float edge = StoreTab(parent, false, RowHeight()) - P(8);
    side = right - edge + Text(parent, Say(k.time, c, i), true, 16, held ? kWhite : kRed, edge, P(10), 0, true).w;
  } else if (waits) {
  } else if (c == kLevel) {  // the button alone: the price and what it is paid in, or the game's words
    const std::string price = Say(0x36, c, i), words = price.empty() ? Say(0x37, c, i) : price;
    if (!words.empty()) {
      const char* const room = price.empty() ? nullptr : "";
      const uint64_t plain = Container(0), under = Container(0);
      const float left = std::floor(std::min(Tab(plain, words, kBlue, w, h, room), Tab(under, words, kBlueHeld, w, h, room)));
      if (room)
        for (const uint64_t box : {plain, under}) Picture(box, 0x39, i, w - P(8) - P(17), h * 0.5f, P(17), c);
      const uint64_t e = Touch(parent, k.id + i, left, 0, w - left, h, plain, under);
      SetPosition(plain, -left, 0), SetPosition(under, -left, 0);
      r.touch.push_back(Row{e, 0, left, w - left, h});
      side = right - left;
    }
    if (g_log) Log("[joblist] a level row: price '%s', button '%s'\n", price.c_str(), words.c_str());
  } else if (c == kPaidJob) {  // as a slot: the button alone, and the job's time beside it
    const uint64_t plain = Container(0), under = Container(0);
    const float left = std::floor(std::min(Tab(plain, act, kBlue, w, h), Tab(under, act, kBlueHeld, w, h)));
    const uint64_t e = Touch(parent, k.id + i, left, 0, w - left, h, plain, under);
    SetPosition(plain, -left, 0), SetPosition(under, -left, 0);
    r.touch.push_back(Row{e, 0, left, w - left, h});
    const float edge = left - P(8);
    side = right - edge + Text(parent, Say(k.time, c, i), true, 16, kWhite, edge, std::round(h * 0.5f - P(9)), 0, true).w;
  } else if (c == kSlot) {  // only the button takes the press: it spends things
    // Two presses (the provider's handler 0x87a35c): 0xaaa3 + row asks for donuts for what is missing, 0x529f + row
    // opens the slot with what the player has. ARC_TEST_SLOT_UNLOCK=1: the second in any case, for a test.
    static const bool test_unlock = SettingIs("ARC_TEST_SLOT_UNLOCK", '1');
    const bool donuts = act == GameWords("UI_GetNow", "Get Now") && !test_unlock;
    const int press = donuts ? k.id : 0x529f;
    const uint64_t plain = Container(0), under = Container(0);
    const float left = std::floor(std::min(Tab(plain, act, donuts ? kPink : kBlue, w, h), Tab(under, act, donuts ? kPinkHeld : kBlueHeld, w, h)));
    const uint64_t e = Touch(parent, press + i, left, 0, w - left, h, plain, under);
    SetPosition(plain, -left, 0), SetPosition(under, -left, 0);
    r.touch.push_back(Row{e, 0, left, w - left, h});
    side = right - left;
  } else if (working) {  // a press finishes it now for donuts, so the row says so (Nick, 2026-12-16: "more obvious")
    // ... and while that runs the same press takes it back (Nick: "useful when misclicking").
    // ... and a job that is over has nothing left to speed up (Nick, 2026-12-16: "should change to go to").
    // Only the button takes the press, the rest of the row none (Nick, 2026-12-17): a stray click costs no donuts.
    const int press = PressOf(r.who.job);
    if (g_log) Log("[joblist] a job under way offers %s\n", kPressNames[press]);
    struct Look { std::string words; uint32_t colour, under_mouse; const char* icon; };
    const Look looks[kPresses] = {{SpeedUpWords(act), kPink, kPinkHeld, "ICO_GENR_DONUT_MD"},
                                  {Say(0x0d, c, i), kButtonHeld, kCancelHeld, nullptr},
                                  {GameWords("UI_GoTo", "Go To"), kBlue, kBlueHeld, nullptr},
                                  {SpeedUpWords(GameWords("UI_Free", "Free")), kBlue, kBlueHeld, nullptr}};
    for (int n = 0; n < kPresses; ++n) {
      const uint64_t plain = Container(0), under = Container(0);
      Words said[2];
      const float left = std::floor(std::min(Tab(plain, looks[n].words, looks[n].colour, w, h, looks[n].icon, &said[0]),
                                             Tab(under, looks[n].words, looks[n].under_mouse, w, h, looks[n].icon, &said[1])));
      const uint64_t e = Touch(parent, k.id + i, left, 0, w - left, h, plain, under);
      SetPosition(plain, -left, 0), SetPosition(under, -left, 0);  // (drawn against the row, as the other parts)
      r.touch.push_back(Row{e, 0, left, w - left, h});
      side = std::max(side, right - left);
      if (n != press) Hide(e);
      if (!clock) continue;
      clock->tab[n] = e;
      if (n == kSpeedUp) {
        clock->price[0] = said[0], clock->price[1] = said[1], clock->price_said = act;
        if (said[0].e) clock->price_right = Ref<float>(said[0].e + 0x14) + said[0].w;
      }
    }
    if (clock) clock->press = press;
  } else if (!k.time && !person) {
    if (!act.empty()) side = right - Tab(parent, act, k.button, w, h);
  } else {
    std::string t;
    uint32_t colour = white;
    if (person) {
      if (idle && census) t = held ? std::string() : "Idle", colour = kIdle;
      if (r.who.job) t = TimeLeft(r.who.job), colour = grey;
    } else {
      t = Say(k.time, c, i);
      if (r.who.full) colour = dim;
    }
    const bool under = buy || held || r.who.full;
    const bool alone = t.empty();
    const float size = idle ? 14.0f : 16.0f;
    const Words time = Text(parent, t, !(person && r.who.job), size, colour, right, under ? P(3.5f) : P(38 * 0.5f - size * 0.56f), 0, true);
    side = time.w;
    if (clock && time.e && r.who.job) {
      clock->job = person ? r.who.job : 0;
      clock->component = c, clock->instance = i, clock->element = k.time;
      clock->e[held ? 1 : 0] = time.e, clock->right = right, clock->said = t;
      const float natural = detail::WordsWidth(time.e);
      if (natural > 0.0f) clock->scale = time.w / natural;
    }
    const float y = alone ? P(12) : P(21.5f), middle = alone ? P(18.5f) : P(28);
    if (buy) {
      const Words price = Text(parent, Say(k.price, c, i), false, 11, dim, right, y, 0, true);
      const float ph = P(12), pw = Picture(parent, k.price_icon, i, right - price.w - P(3) - 1.2f * ph, middle, ph, c);
      side = std::max(side, price.w + P(3) + std::max(pw, 1.2f * ph));
    } else if (under) {
      side = std::max(side, r.who.full ? Text(parent, act, false, 11, dim, right, y, 0, true).w : Act(parent, act, dim, right, y));
    }
  }

  // Left: the face, then the name over what there is to say about it.
  float x = P(kPad);
  if (k.face) {
    const float box = P(34);
    const uint64_t e = Call(0x127eddc, Regs{g_p.menu, static_cast<uint64_t>(k.face), static_cast<uint64_t>(c), static_cast<uint64_t>(i), 0, 0}).x0;
    if (e) {
      AddChild(parent, e);
      if (locked) SetColour(e, 0xffffff60);
      const Pending p{e, P(6), h * 0.5f, box, box, true};
      if (!FitPicture(p)) SetScale(e, kUnsized, kUnsized), g_p.pending.push_back(p);
    }
    x = P(6) + box + P(8);
  }
  const float start = x, most = right - side - P(10) - x;
  std::string name = Say(k.name, c, i), sub = k.sub ? Say(k.sub, c, i) : std::string();
  if (name.empty() && c == 6) name = Say(0x2b, c, i);
  if (c == 0x0d) {  // "Requires:" and what
    const std::string a = Say(6, c, i);
    sub = a.empty() ? sub : sub.empty() ? a : a + " " + sub;
  }
  if (!person && !r.who.name.empty()) sub = r.who.name;
  if (c == kSlot) sub = Say(locked ? 5 : 0x15, c, i);  // "Requires:", or what it adds
  if (c == kLevel && sub.empty() && side == 0.0f) sub = Say(6, c, i);  // (nothing left to buy: the game's words for that)
  if (waits) {
    name = r.who.work, sub = "Needs " + (r.who.name.empty() ? Say(k.name, c, i) : r.who.name);
    if (name.empty()) std::swap(name, sub);
  }
  r.name = name;
  if (working) {  // the game's progress bar, with the time left on it
    const std::string t = Say(k.time, c, i);
    const float bw = std::round(most), bh = P(13), by = P(21.5f);
    Text(parent, name, true, 14, kWhite, x, P(3), most);
    Rect(parent, 0xffffff30, x, by, bw, bh);
    const uint64_t fill = Rect(parent, kBlue, x, by, std::max(1.0f, bw * Done(r.who.job)), bh);
    const Words time = Text(parent, t, true, 11, kWhite, x + P(5), by + P(0.5f), bw - P(10));
    if (clock && time.e) {
      clock->job = r.who.job;
      clock->component = c, clock->instance = i, clock->element = k.time, clock->said = t;
      clock->e[held ? 1 : 0] = time.e, clock->bar[held ? 1 : 0] = fill, clock->bar_w = bw;
    }
    return;
  }
  bool second = !sub.empty();
  for (const auto& q : k.rewards) second = second || (q[1] && !locked && !Say(q[1], c, i).empty());
  Text(parent, name, true, 14, held ? kWhite : store ? kRed : waits ? kLockedName : white, x, second ? P(4) : P(10.5f), most);
  if (!sub.empty()) x += Text(parent, sub, false, 11.5f, grey, x, P(21), most).w + P(10);
  if (!r.tip.empty()) Text(parent, r.tip, false, 11.5f, held ? kWhite : kQuest, start, P(37), right - start);
  if (c == kSlot) SlotParts(parent, r, locked, locked ? x - P(6) : start, start + most, grey);
  if (c == kPaidJob) SlotParts(parent, r, false, start, start + most, grey);
  if (c == kLevel) {
    float y = P(37);
    for (const int e : {0x26, 0x29}) {
      const std::string line = Say(e, c, i);
      if (line.empty()) continue;
      Text(parent, line, false, 11.5f, grey, start, y, right - start);
      y += P(16);
    }
  }
  for (int n = 0; n < 3 && !locked; ++n) {
    const int pic = k.rewards[n][0], amount = k.rewards[n][1];
    if (!amount || (n > 0 && k.more_part >= 0 && !Part(k.more_part, c, i))) continue;
    const std::string what = Say(amount, c, i);
    if (what.empty() || what == "0" || x > start + most - P(24)) continue;
    if (pic) {
      x += Picture(parent, pic, i, x, P(28), P(12), c) + P(4);
    } else {
      float iw = 0.0f;
      NamedIcon(parent, "ICO_GENR_MONEY_XS", x + P(16), P(28), P(11), &iw);
      x += P(20);
    }
    x += Text(parent, what, false, 11.5f, grey, x, P(21), std::max(P(16), start + most - x)).w + P(10);
  }
}

void SetWidth(uint64_t menu) {
  if (g_p.width) return;
  // The costume strip and an event's progress bar are the game's, made for its own wider panel: the list is as wide.
  bool wide = Count(menu, 10) > 0 || Count(menu, 0x22) > 0;
  for (int c = 3; g_p.general && c < kTypes; ++c) wide = wide || (Count(menu, c) > 0 && CanRestyle(c) && !KindOf(c));
  const float sw = Ref<float>(menu + 0x94), sh = Ref<float>(menu + 0x98);
  g_p.k = std::clamp(std::min(sw / 2560.0f, sh / 1440.0f), 0.7f, 1.0f);
  g_p.width = wide ? Width(Element(menu, 0, 6)) : static_cast<int>(P(360));
}

// ---- where the game drew something ---------------------------------------------------------------------------------------

// The box of everything drawn in an element, against its own place: x0, y0, x1, y1 (x1 < x0: nothing).
void DrawnBox(uint64_t e, float px, float py, float sx, float sy, std::array<float, 4>& box, int depth = 0) {
  if (!e || depth > 12 || !Readable(e, 0xe8)) return;
  const uint64_t vt = Ref<uint64_t>(e) - At(0);
  const float x = depth ? px + sx * Ref<float>(e + 0x14) : 0.0f, y = depth ? py + sy * Ref<float>(e + 0x24) : 0.0f;
  const float kx = sx * Ref<float>(e + 0x08), ky = sy * Ref<float>(e + 0x1c);  // (its matrix's two scales)
  if (vt == kVtButton) return DrawnBox(Ref<uint64_t>(e + 0x138), x, y, kx, ky, box, depth + 1);
  if (vt == kVtContainer) {
    const uint64_t kids = Ref<uint64_t>(e + 0xe0);
    uint64_t b = 0, n = 0;
    if (!kids || !Read(kids, &b) || !Read(kids + 8, &n) || !b || n < b || n - b > 8 * 500) return;
    for (; b < n; b += 8) DrawnBox(Ref<uint64_t>(b), x, y, kx, ky, box, depth + 1);
    return;
  }
  if (vt != kVtGraphic) return;
  float w = static_cast<float>(Width(e)), h = static_cast<float>(Height(e));
  if ((w <= 0.0f || h <= 0.0f) && !detail::StorePictureSize(e, &w, &h)) return;
  w *= kx, h *= ky;
  box[0] = std::min(box[0], x), box[1] = std::min(box[1], y), box[2] = std::max(box[2], x + w), box[3] = std::max(box[3], y + h);
}

// Hides a game row's dark back: its first rectangle as wide as the panel, and every other piece in that colour (a row
// with a progress bar has its back in pieces around the bar). Their heights still count.
void HideBacks(uint64_t e, float sx, uint32_t* back, int depth = 0) {
  if (!e || depth > 12 || !Readable(e, 0xe8)) return;
  const uint64_t vt = Ref<uint64_t>(e) - At(0);
  const float kx = sx * Ref<float>(e + 0x08);
  if (vt == kVtRect) {
    const uint32_t colour = Ref<uint32_t>(e + 0xb4);
    if (!*back && static_cast<float>(Width(e)) * kx >= 0.9f * static_cast<float>(g_p.width) && static_cast<float>(Height(e)) > P(4))
      *back = colour;
    if (*back && colour == *back) Hide(e);
    return;
  }
  if (vt != kVtContainer) return;
  const uint64_t kids = Ref<uint64_t>(e + 0xe0);
  uint64_t b = 0, n = 0;
  if (!kids || !Read(kids, &b) || !Read(kids + 8, &n) || !b || n < b || n - b > 8 * 500) return;
  for (; b < n; b += 8) HideBacks(Ref<uint64_t>(b), kx, back, depth + 1);
}

// Every row builder of the menu: its method (component + 10), (menu, handler, instance). The game builds its row
// first, so what its provider does to the parts of it still has them; that row is kept out of sight beside the new one.
// ARC_JOB_LIST_LOG=1: a row the game keeps, part by part (its words, what its provider shows, its elements).
const uint64_t* g_log_table;  // (the menu's elements of the row kind being listed, to name each part of the tree)
void LogRowParts(uint64_t e, int depth) {
  if (!e || depth > 8 || !Readable(e, 0xe8)) return;
  int at = -1;
  for (int n = 0; g_log_table && n < 0x40 && at < 0; ++n) at = g_log_table[n] == e ? n : at;
  Log("[menu19]   %*selement %x +%#llx id %#x drawn %d at %.0f,%.0f scale %.2f size %dx%d\n", depth * 2, "", at,
      static_cast<unsigned long long>(Ref<uint64_t>(e) - At(0)), Ref<uint32_t>(e + 0x90), Ref<uint8_t>(e + 0xd1), Ref<float>(e + 0x14),
      Ref<float>(e + 0x24), Ref<float>(e + 0x08), Width(e), Height(e));
  if (Ref<uint64_t>(e) - At(0) != kVtContainer) return;
  const uint64_t kids = Ref<uint64_t>(e + 0xe0);
  uint64_t b = 0, n = 0;
  if (!kids || !Read(kids, &b) || !Read(kids + 8, &n) || !b || n < b || n - b > 8 * 500) return;
  for (; b < n; b += 8) LogRowParts(Ref<uint64_t>(b), depth + 1);
}
void LogKeptRow(uint64_t row, int component, int instance) {
  std::string shown;
  for (int e = 0; e <= 0x3f; ++e) {
    char b[8];
    if (Part(e, component, instance)) snprintf(b, sizeof b, " %x", e), shown += b;
    const std::string w = Say(e, component, instance);
    if (!w.empty() && w != "*ERROR") Log("[menu19] row type %#x number %d words %#x: %s\n", component, instance, e, w.c_str());
  }
  Log("[menu19] row type %#x number %d parts on:%s\n", component, instance, shown.c_str());
  LogRowParts(row, 0);
}

void GeneralRowHook(Hooked& h, int component) {
  const uint64_t menu = h.X(0), arg = h.X(1);
  const int instance = static_cast<int32_t>(h.X(2));
  h.Original();
  if (!g_p.on || !g_p.general || menu != g_p.menu || !h.X(0)) return;
  const uint64_t old = h.X(0);
  g_p.arg = arg;
  SetWidth(menu);
  const float w = static_cast<float>(g_p.width);
  const Kind* const k = KindOf(component);
  if (!k) {  // the game's own row stays; its dark back goes, the frame's shows (and its round corners)
    g_p.own_rows = true;
    // A row kind the list does not draw yet is listed once a run, switch or no switch: its words, the parts that
    // are on and its tree, which is what writing it needs. Event rows cannot be opened in a hidden run.
    static bool listed[0x40];
    if (g_log || (component >= 0 && component < 0x40 && !listed[component])) {
      if (component >= 0 && component < 0x40) listed[component] = true;
      g_log_table = reinterpret_cast<const uint64_t*>(Ref<uint64_t>(menu + kMenuHeader + 8 * component));
      LogKeptRow(old, component, instance);
      g_log_table = nullptr;
    }
    uint32_t back = 0;
    HideBacks(old, 1.0f, &back);
    return;
  }
  uint64_t* const table = reinterpret_cast<uint64_t*>(Ref<uint64_t>(menu + kMenuHeader + 8 * component));
  GeneralRow r;
  r.kind = k, r.instance = instance;
  const uint64_t top = Container(0);
  AddChild(top, old);
  Rect(top, kLine, 0, 0, w, std::max(1.0f, P(1)));
  r.h = RowHeight();
  // What a paid worker brings extra is a line of its own.
  r.tip = k->tip ? Say(k->tip, component, instance) : std::string();
  if (!r.tip.empty()) r.h += P(16);
  const bool slot = component == kSlot || component == kPaidJob;  // (rows that keep part of the game's row)
  if (component == kPaidJob || (component == kSlot && !Part(k->lock_part, component, instance))) r.h += P(16);  // (its costs are a line of their own)
  const bool level = component == kLevel;
  if (level)
    for (const int e : {0x26, 0x29}) r.h += Say(e, component, instance).empty() ? 0.0f : P(16);
  g_game_row = slot ? old : 0;
  r.who = WhoIs(component, instance);
  r.left = SecondsLeft(r.who.job);
  const bool locked = k->lock_part == -2 || (k->lock_part >= 0 && Part(k->lock_part, component, instance));
  Clock clock;
  if (component == 0x1d || slot || level) {
    GeneralContents(top, r, false, &clock);  // (its button is all there is to press)
  } else if (locked || !k->id || (component == 0x15 && !Census())) {
    GeneralContents(top, r, false, nullptr);
  } else {
    const bool buy = k->buy_part >= 0 && !Part(k->buy_part, component, instance);
    const uint64_t idle = Container(0), held = Container(0);
    GeneralContents(idle, r, false, &clock);
    GeneralContents(held, r, true, &clock);
    r.touch.push_back(Row{Touch(top, (buy ? k->buy_id : k->id) + instance, 0, 0, w, r.h, idle, held), 0, 0, w, r.h});
  }
  if (clock.e[0]) g_clocks.push_back(clock);
  if (!slot) SetPosition(old, -30000.0f, 0.0f), Hide(old);
  g_game_row = 0;
  for (int n = 0; n < 5 && kHeights[component][n]; ++n) {
    const uint64_t e = Rect(top, 0, 0, 0, w, n ? 0 : r.h);
    Hide(e);
    table[kHeights[component][n]] = e;
  }
  r.top = top;
  g_rows.push_back(r);
  h.SetX(0, top);
}
template <size_t N>
void GeneralRowHookAt(Hooked& h) { GeneralRowHook(h, static_cast<int>(N)); }

// The same switch in a window of other rows: those busy elsewhere, locked or for sale. The menu builds as many rows of
// each type as it has counted, so the count is what changes, before it builds; of the rows that can be started (0x06 and
// 0x07) the locked ones are the last. The dump and the depots number their rows through the whole list instead, whatever
// their types (0x87c638: a record of 0x48 bytes each at provider +0x10, its state at +4; 3 and 8 are the rows that can be
// started), so there each record is asked for itself.
void HideRows(uint64_t menu) {
  if (Census()) return;
  int can = Count(menu, 0x1d), cut[2] = {};
  for (int n = 0; n < 2; ++n) {
    const int c = 6 + n, all = Count(menu, c);
    const Kind* const k = KindOf(c);
    int open = all;
    if (Ptr(g_p.provider) == At(kResourceVt)) {
      const uint64_t v = Ref<uint64_t>(g_p.provider + 0x10), e = Ref<uint64_t>(g_p.provider + 0x18);
      int locked = 0, i = 0;
      for (uint64_t r = v; c == 6 && r && r + 0x48 <= e && i < 5000; r += 0x48, ++i) {
        const int32_t state = Ref<int32_t>(r + 4);
        locked += (state == 3 || state == 8) && Part(k->lock_part, c, i);
      }
      cut[n] = all, can += all - locked, g_p.cannot += locked;  // (MakeRowHook leaves them out one by one)
      continue;
    }
    while (open > 0 && Part(k->lock_part, c, open - 1)) --open;
    cut[n] = open, can += open, g_p.cannot += all - open;
  }
  for (const int c : {0x0d, 0x15, 0x21}) g_p.cannot += Count(menu, c);
  can += Count(menu, kPaidJob);
  g_p.can_hide = g_p.cannot && can;
  if (!g_p.can_hide || !HideCannot()) return;
  for (const int c : {0x0d, 0x15, 0x21}) Ref<int32_t>(menu + kMenuCounts + 8 * c) = 0;
  for (int n = 0; n < 2; ++n) Ref<int32_t>(menu + kMenuCounts + 8 * (6 + n)) = cut[n];
  g_p.hidden = g_p.cannot;
  g_p.rows -= g_p.hidden;
}
// Every row is made by 0xc26710(menu, type, instance, height so far, parent), which returns the new height. Some windows
// give it a list of types instead of going by the counts (the dump's paid worker), so a left out row is refused here, by
// what it is and not by its number: in such a list the number is the row's place in it (Nick, 2026-12-16: the dump's last
// worker was gone with the one for sale).
void MakeRowHook(Hooked& h) {
  const int c = static_cast<int32_t>(h.X(1)), instance = static_cast<int32_t>(h.X(2));
  const bool elsewhere = c == 0x0d || c == 0x15 || c == 0x21;
  if (g_p.on && g_p.general && g_p.hidden && h.X(0) == g_p.menu &&
      (elsewhere || ((c == 6 || c == 7) && Part(KindOf(c)->lock_part, c, instance)))) {
    h.SetX(0, h.X(3));
    return;
  }
  h.Original();
}
// The button's press there: the other way round, and the window built again by its state.
bool HidePress(uint64_t id) {
  if (static_cast<int32_t>(id) != kIdHide) return false;
  const char* const next = HideCannot() ? "show" : "hide";
  SaveSetting("JobListCannot", "ARC_JOB_LIST_CANNOT", next);
  Log("[joblist] jobs that cannot be started: %s\n", next);
  return true;
}
void WindowPressHook(Hooked& h) {
  if (HidePress(h.X(1))) RequestBuildingPanelRefresh();
  else h.Original();
}

// Puts the rows in the window's order: those that can be started, under way, busy elsewhere, locked, for sale; the
// census by its sort button.
void OrderRows() {
  const bool census = Census();
  const int sort = CensusSort();
  if (g_p.own_rows) {  // among the game's rows, each stays where the game put it
    g_p.touch.clear();
    for (const GeneralRow& r : g_rows)
      for (Row t : r.touch) t.y += Ref<float>(r.top + 0x24), g_p.touch.push_back(t);
    return;
  }
  std::vector<size_t> at(g_rows.size());
  for (size_t i = 0; i < at.size(); ++i) at[i] = i;
  std::stable_sort(at.begin(), at.end(), [&](size_t a, size_t b) {
    const GeneralRow &x = g_rows[a], &y = g_rows[b];
    if (!census) return (x.kind ? x.kind->group : 0) < (y.kind ? y.kind->group : 0);
    if (sort == 2) return false;  // (the game's own order is by name)
    const auto key = [&](const GeneralRow& r) {
      if (!r.who.in_town) return 1e12f;
      // Time left (2026-12-18, Nick: "Longest first"; it gave the order of Idle first): the longest job first, idle after.
      if (sort == 3) return r.who.job ? -r.left : 1.0f;
      return r.who.job ? r.left + 1.0f : sort == 1 ? 2e12f : 0.0f;
    };
    return key(x) < key(y);
  });
  g_p.touch.clear();
  float y = 0.0f;
  for (const size_t i : at) {
    const GeneralRow& r = g_rows[i];
    SetPosition(r.top, 0, y);
    for (Row t : r.touch) t.y += y, g_p.touch.push_back(t);
    y += r.h;
  }
}

// The line under the window's name.
std::string GeneralCount() {
  int people = 0, idle = 0, ready = 0, working = 0, workers = 0;
  for (const GeneralRow& r : g_rows) {
    if (!r.kind) continue;
    workers += r.kind->face != 0;
    const int c = r.kind->component;
    if (c == 0x15) ++people, idle += r.who.in_town && !r.who.job;
    if ((c == 6 || c == 7 || c == kPaidJob) && !r.touch.empty() && !r.who.full) ++ready;
    if (c == 0x1d) ++working;
  }
  if (Census()) return std::to_string(people) + (people == 1 ? " person, " : " people, ") + std::to_string(idle) + " idle";
  if (workers < 2) return std::string();
  std::string s = std::to_string(ready) + " ready";
  if (working && !g_p.hidden) s += ", " + std::to_string(working) + " working here";  // (no room beside "1 hidden")
  return s;
}

// The picture of the window's building: its definition's sprite name (0xfdc48c) and _Menu.rgb, as the store's cards.
std::string BuildingPicture() {
  if (Census()) return "cityhall_menu.rgb";
  const uint64_t vt = Ptr(g_p.provider) - At(0);
  if (vt != kResourceVt && vt != kBuildingJobsVt && vt != kBuildingVt && vt != kFarmVt) return std::string();
  const uint64_t what = g_building && Readable(g_building, 0x1f8) ? Ref<uint64_t>(g_building + 0x1f0) : 0;
  if (!what || !Readable(what, 0x1f8)) return std::string();
  uint64_t id = Call(0xfdc48c, Regs{what, 0xffffffffull}).x0;
  if (!id) return std::string();
  const uint64_t p = Call(0x13d38f0, Regs{Addr(&id)}).x0;
  if (!p || !Readable(p, 1)) return std::string();
  return std::string(reinterpret_cast<const char*>(p)) + "_Menu.rgb";
}
void SelectBuildingHook(Hooked& h) {
  g_building = h.X(1);
  h.Original();
}

// The census's sort button, from the state's press method: the rows change places at once.
bool CensusPress(uint64_t id) {
  if (static_cast<int32_t>(id) != kIdSort || !g_p.general || !Census()) return false;
  const int next = (CensusSort() + 1) % static_cast<int>(std::size(kCensusKeys));
  SaveSetting("CensusSort", "ARC_CENSUS_SORT", kCensusKeys[next]);
  for (const uint64_t e : g_sort_words)
    if (e) Method(e, 0xb0, Regs{e, Addr(kCensusNames[next]), std::strlen(kCensusNames[next])});
  OrderRows();
  if (g_p.list) Call(0x1406a10, Regs{g_p.list, 0, 0});  // back to the top
  Log("[joblist] census sort %s\n", kCensusKeys[next]);
  return true;
}
void CensusPressHook(Hooked& h) {
  if (!CensusPress(h.X(1))) h.Original();
}

template <size_t... N>
void HookGeneralRows(std::index_sequence<N...>) {
  constexpr uint64_t kMenuVt = 0x1a09ea8;
  ((CanRestyle(static_cast<int>(N)) ? Hook(Ref<uint64_t>(At(kMenuVt) + 8 * (N + 10)) - At(0), GeneralRowHookAt<N>) : void()), ...);
}
void ForgetGeneral() {
  g_rows.clear(), g_clocks.clear();
  g_sort_words[0] = g_sort_words[1] = 0;
}

uint64_t BuildRow(uint64_t menu, uint64_t arg, int instance, bool locked) {
  g_p.arg = arg;
  SetWidth(menu);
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
  return h > 0.0f && h < Ref<float>(menu + 0x98) * 0.3f ? h * detail::HudMenuSize(kHudBarMenu) : 0.0f;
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
  float extra = std::max(0.0f, std::round(static_cast<float>(Top(list)) - game_base));
  if (Count(menu, 0x28) > 0) {  // the words under the header ("Send characters on jobs to produce"): its amount goes in the header
    extra = std::max(0.0f, extra - static_cast<float>(Height(Element(menu, 0x28, 1))));
    Hide(Element(menu, 0x28, 0));
    SetPosition(Element(menu, 0x28, 0), -30000.0f, 0.0f);
  }
  if (g_p.general) {
    // The money above the window: the left part clear of the picture, the right part to the new right edge.
    const float was = static_cast<float>(Width(page[6]));
    const uint64_t kids = Ptr(root + 0xe0);
    uint64_t b = kids ? Ref<uint64_t>(kids) : 0, e = kids ? Ref<uint64_t>(kids + 8) : 0;
    for (; b && b < e; b += 8) {
      const uint64_t child = Ref<uint64_t>(b);
      if (Ref<float>(child + 0x24) >= -P(4)) continue;
      const bool right = Ref<float>(child + 0x14) > was * 0.6f;
      MoveBy(child, right ? w - was : P(78), top - P(3));
    }
    OrderRows();
  }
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
  // The game built the list for its own wider panel (864 against 720 here), so a drag could pull it sideways by the
  // difference (Nick, 2026-12-16, the census). +0x192 is the game's own flag for holding the list still across.
  Ref<uint8_t>(list + 0x192) = 1;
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
  if (g_p.general ? Census() && g_p.rows > 1 : g_p.rows > 1) {
    const bool census = g_p.general;
    const std::string name = census ? kCensusNames[CensusSort()] : kSortNames[Sort()];
    const float bh = P(24), by = top + (head - bh) * 0.5f, icon = P(11);
    const uint64_t idle = Container(0), held = Container(0);
    const Words said = Text(idle, name, true, 12, kWhite, P(9) + icon + P(5), P(5), 0);
    const Words said_on = Text(held, name, true, 12, kWhite, P(9) + icon + P(5), P(5), 0);
    if (census) g_sort_words[0] = said.e, g_sort_words[1] = said_on.e;
    const float words = census ? std::max(said.w, P(58)) : said.w;  // (the census's words change in place)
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
  // An eye: what cannot be started, shown or not. On every list of jobs; where a press would change nothing (all can be
  // started, or none can, and then all stay) it is dim and takes no press (Nick, 2026-12-16).
  if (g_p.general ? g_p.can_hide || (!Census() && !GeneralCount().empty()) : g_p.rows > 0) {
    const float bh = P(24), by = top + (head - bh) * 0.5f, icon = P(17);
    const char* const art = HideCannot() ? "mod_job_eye_off.rgb" : "mod_job_eye.rgb";
    const auto draw = [&](uint64_t c, uint32_t back_colour, uint32_t colour) {
      RoundRect(c, back_colour, 0, 0, bh, bh, P(4));
      Art(c, art, colour, (bh - icon) * 0.5f, (bh - icon) * 0.5f, icon, 64.0f);
    };
    if (g_p.can_hide) {
      const uint64_t idle = Container(0), held = Container(0);
      draw(idle, kButton, kWhite), draw(held, kButtonHeld, kWhite);
      Touch(front, kIdHide, x - bh, by, bh, bh, idle, held);
    } else {
      const uint64_t off = Container(front);
      draw(off, (kButton & 0xffffff00u) | ((kButton & 0xffu) / 2), 0xffffff48);
      SetPosition(off, std::round(x - bh), std::round(by));
    }
    if (g_log) Log("[joblist] eye button %s: %d cannot be started, %d hidden\n", g_p.can_hide ? "on" : "dim", g_p.cannot, g_p.hidden);
    x -= bh + P(8);
  }
  for (const auto& [button, picture] : {std::pair<int, int>{0x1c, 0x16}, {0x14, 0xf}}) {
    const uint64_t e = page[button], in = page[picture];
    if (!e || !in) continue;
    float iw = static_cast<float>(Width(in)), ih = static_cast<float>(Height(in));
    float ix = static_cast<float>(Left(in)), iy = static_cast<float>(Top(in));
    if (g_p.general) {
      std::array<float, 4> d{1e9f, 1e9f, -1e9f, -1e9f};
      DrawnBox(e, 0, 0, 1, 1, d);
      const float x0 = d[0], y0 = d[1], x1 = d[2], y1 = d[3];
      if (x1 > x0) {
        ix = x0, iy = y0, iw = x1 - x0, ih = y1 - y0;
      } else {  // a picture whose file is not loaded yet: fitted to its place when it is, with its pressed copy beside it
        iw = ih = P(24);
        for (const uint64_t q : {in, page[picture + 1]}) {
          if (!q || Ref<uint64_t>(q) != At(kVtGraphic)) continue;
          const Pending p{q, ix, iy + P(12), P(24), P(24), true};
          if (!FitPicture(p)) SetScale(q, kUnsized, kUnsized), g_p.pending.push_back(p);
        }
      }
    }
    SetPosition(e, std::round(x - iw - ix), std::round(top + (head - ih) * 0.5f - iy));
    x -= iw + P(8);
  }

  // Name and number of jobs.
  const std::string building = g_p.general && !g_p.character ? BuildingPicture() : std::string();
  const bool disc = g_p.character || !building.empty();
  const float name_x = disc ? P(78) : P(kPad);
  std::string under = g_p.general ? GeneralCount() : std::to_string(g_p.rows) + (g_p.rows == 1 ? " job" : " jobs");
  if (g_p.hidden) under += (under.empty() ? "" : ", ") + std::to_string(g_p.hidden) + " hidden";
  Text(front, Say(7, 0, 0), true, g_p.general ? 19 : 21, kWhite, name_x, top + (under.empty() && Count(menu, 0x28) <= 0 ? P(14) : P(5)), x - name_x);
  const Words counted = Text(front, under, false, 11.5f, kDim, name_x, top + P(31), x - name_x);
  if (g_p.general && Count(menu, 0x28) > 0) {  // what the building holds, after the count
    float sx = name_x + counted.w + (counted.w > 0.0f ? P(10) : 0.0f);
    sx += Text(front, Say(3, 0x28, 0), true, 11.5f, kWhite, sx, top + P(31), P(120)).w + P(4);
    Picture(front, 5, 0, sx, top + P(38), P(14), 0x28);
  }

  // The portrait: the character's own picture (0xf80b3c gives its file) on a grey disc, under a white ring.
  const float d = P(62);
  if (disc) {
    Art(front, "mod_job_disc.rgb", kFaceBack, P(8), 0, d, 128.0f);
    TempString file;
    if (g_p.character) Call(0xf80b3c, Regs{g_p.character, Addr(&file)});
    const char* const name = g_p.character ? reinterpret_cast<const char*>(file.w[0]) : building.c_str();
    if (name && *name) {
      if (g_log) Log("[joblist] portrait %s\n", name);
      const uint64_t e = Art(front, name, kWhite, 0, 0, 1.0f, 1.0f);
      const Pending p{e, P(8) + 0.1f * d, 0.5f * d, 0.8f * d, 0.8f * d, true};
      if (e && !FitPicture(p)) {
        SetScale(e, kUnsized, kUnsized);
        g_p.pending.push_back(p);
      }
    }
    Art(front, "mod_job_ring.rgb", kWhite, P(8), 0, d, 128.0f);
  }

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
  if (g_p.general) {
    Log("[joblist] window of %d rows (%s), %d wide, list %.0f of %.0f high, %lld bytes left\n", g_p.rows, GeneralCount().c_str(),
        g_p.width, visible, content, static_cast<long long>(Ref<int64_t>(Ref<uint64_t>(menu + 0x18) + 0x18)));
    return;
  }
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
  // k: how large the node's parents draw it (the HUD sizes, hud.cpp).
  std::function<void(uint64_t, int, float, float, float, bool)> walk = [&](uint64_t node, int depth, float px, float py, float k, bool in) {
    if (depth > 20 || !Readable(node, 0xe8)) return;
    in = in || node == want;
    const float x = px + k * Ref<float>(node + 0x14), y = py + k * Ref<float>(node + 0x24);
    const float w = k * static_cast<float>(Ref<int32_t>(node + 0xb8)), h = k * static_cast<float>(Ref<int32_t>(node + 0xbc));
    if (in && w > 0 && h > 0 && w < 400 && h < 400)
      x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + w), y1 = std::max(y1, y + h);
    const uint64_t kids = Ref<uint64_t>(node + 0xe0);
    uint64_t b = 0, e = 0;
    if (!kids || !Read(kids, &b) || !Read(kids + 8, &e) || !b || e < b || (e - b) % 8 || e - b > 8 * 2000) return;
    for (uint64_t p = b; p < e; p += 8) walk(Ptr(p), depth + 1, x, y, k * Ref<float>(node + 8), in);
  };
  walk(root, 0, 0.0f, 0.0f, 1.0f, false);
  if (x1 - x0 < 20.0f || x1 - x0 > 400.0f || x0 < -20.0f || y0 < -20.0f || x1 > 600.0f) {
    if (g_log) Log("[joblist] idle button box %.0f,%.0f-%.0f,%.0f not used\n", x0, y0, x1, y1);
    return box;
  }
  return {x0, y0, x1, y1};
}

// Who opened the panel. A press on the idle citizens button reaches the HUD's press method 0x125a3e4(handler, id), which
// picks the next citizen and selects them within the same call (0xf081c8, the citizen's touch method 0x104bbe0). Every
// route to a citizen's panel, that one included, goes through 0x123e0a8(state machine, params), so the note is taken
// there: each opening replaces the last one's.
constexpr uint64_t kIdleButtonId = 0x1ae7234;  // the id of IdleCharacterButton, filled in when the library starts
bool g_idle_press = false, g_from_idle = false;
void HudPressHook(Hooked& h) {
  if (static_cast<int32_t>(h.X(1)) != Ref<int32_t>(At(kIdleButtonId))) {
    h.Original();
    return;
  }
  g_idle_press = true;
  h.Original();
  g_idle_press = false;
}
void SelectHook(Hooked& h) {
  g_from_idle = g_idle_press;
  if (g_log) Log("[joblist] a citizen's panel opens, %s\n", g_from_idle ? "from the idle button" : "not from the idle button");
  h.Original();
}

// Whether this list goes beside the idle button: never, always, or only when that button opened it.
bool AtIdleButton() {
  const char* const v = Setting("ARC_JOB_LIST_CORNER");
  if (!v || !*v || *v == '0') return false;
  return strcmp(v, "button") != 0 || g_from_idle;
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
  const bool corner = AtIdleButton();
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
  if (HidePress(id)) {
    Ref<uint8_t>(state + kStateRebuild) = 1;
    return true;
  }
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
  HookGeneralRows(std::make_index_sequence<kTypes>{});
  Hook(0x80e4c8, SelectBuildingHook);
  Hook(0x8e0a10, CensusPressHook);
  Hook(0x8e0c20, CensusPressHook);
  Hook(0xc26710, MakeRowHook);
  Hook(0x85ee54, WindowPressHook);  // buildings with their own jobs, and the same through the state's second base
  Hook(0x85f6a0, WindowPressHook);
  Hook(0x904b70, WindowPressHook);  // the dump and the depots
  Hook(0x905014, WindowPressHook);
  Hook(0x8932a8, StateUpdateHook);
  Hook(0x89485c, PressHook);
  Hook(0x8956b8, PressSecondHook);
  Hook(0x125a3e4, HudPressHook);
  Hook(0x123e0a8, SelectHook);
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
  if (g_p.general) {
    for (Clock& c : g_clocks) {
      if (c.press != kCancel && FrameNumber() % (c.bar[0] ? 4 : 20) != 0) continue;
      if (c.job) c.job = WhoIs(c.component, c.instance).job;  // (asked again: a job that is over is gone)
      if (c.bar[0] && c.job) {
        for (const uint64_t e : c.bar)
          if (e) RectWidth(e, std::max(1, static_cast<int>(c.bar_w * Done(c.job))));
        const int press = PressOf(c.job);
        if (press != c.press) {
          for (int n = 0; n < kPresses; ++n)
            if (c.tab[n]) n == press ? Show(c.tab[n]) : Hide(c.tab[n]);
          if (g_log && (press == kCancel || c.press == kCancel))
            Log("[joblist] row %d: speeding up %s\n", c.instance, press == kCancel ? "started" : "ended");
          if (g_log) Log("[joblist] row %d now offers %s\n", c.instance, kPressNames[press]);
          c.press = press;
        }
        if (const std::string price = press == kSpeedUp ? Say(0x0c, c.component, c.instance) : std::string();
            !price.empty() && price != c.price_said) {
          const std::string words = SpeedUpWords(price);
          for (const Words& q : c.price) {
            const float was = q.e ? WordsWidth(q.e) : 0.0f;
            if (was <= 0.0f) continue;
            const float scale = Ref<float>(q.e + 0x08);
            Method(q.e, 0xb0, Regs{q.e, Addr(words.c_str()), words.size()});
            SetPosition(q.e, std::round(c.price_right - WordsWidth(q.e) * scale), Ref<float>(q.e + 0x24));
          }
          if (g_log) Log("[joblist] row %d price %s, was %s\n", c.instance, price.c_str(), c.price_said.c_str());
          c.price_said = price;
        }
      }
      const std::string now = ClockWords(c);
      if (now.empty() || now == c.said) continue;
      for (const uint64_t e : c.e) {
        if (!e) continue;
        Method(e, 0xb0, Regs{e, Addr(now.c_str()), now.size()});
        if (c.right > 0.0f) SetPosition(e, std::round(c.right - WordsWidth(e) * c.scale), Ref<float>(e + 0x24));
      }
      c.said = now;
    }
  }
  if (g_p.general) {
    const float y = Ref<float>(g_p.root + 0x24), most = Ref<float>(g_p.menu + 0x98) - HudBar() - P(4) - g_p.bottom;
    const float ny = std::round(std::max(0.0f, std::min(y, most)));
    if (ny != y) SetPosition(g_p.root, Ref<float>(g_p.root + 0x14), ny);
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
    if (r.touch)
      Ref<uint8_t>(r.touch + 0x170) = over && at >= r.y && at < r.y + (r.h > 0.0f ? r.h : RowHeight()) &&
                                      (r.w <= 0.0f || (x >= r.x && x < r.x + r.w));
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
