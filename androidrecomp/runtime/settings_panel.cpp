// settings_panel.cpp -- the F1 settings panel; see settings_panel.h.
//
// How it is drawn (2026-12-03): the same route as the cutscene video (window.cpp DrawVideo) -- textures of our own
// copied over the finished frame with glBlitFramebuffer, every binding put back -- so no shader, vertex or blend
// state of the game's is involved. The town behind is the game's own frame, shrunk to an eighth (a GPU copy into a
// small texture, then read back: 1/64 of the pixels), box-blurred and dimmed on the CPU, and stretched back over the
// window with linear filtering, which is the blur. It is read again every 15 frames, so changes that apply at once
// show behind the card. The card is drawn with GDI+ (antialiased shapes and text) into a bitmap, laid over the same
// blurred background on the CPU, and copied in place.

#include "settings_panel.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#if defined(ARC_HAVE_SDL2)
#include <SDL.h>
#endif
#if defined(_WIN32)
#include <windows.h>
#include <objidl.h>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>
#endif

namespace arc {

namespace {

std::mutex g_live_mu;
std::map<std::string, const std::string*> g_live;
std::deque<std::string> g_live_store;  // never shrinks: pointers handed out stay valid

void SetLive(const char* name, const std::string& value) {
  std::lock_guard<std::mutex> lock(g_live_mu);
  g_live_store.push_back(value);
  g_live[name] = &g_live_store.back();
}

}  // namespace

const char* LiveSetting(const char* name) {
  if (!name) return nullptr;
  {
    std::lock_guard<std::mutex> lock(g_live_mu);
    auto it = g_live.find(name);
    if (it != g_live.end()) return it->second->empty() ? nullptr : it->second->c_str();
  }
  return getenv(name);
}

#if defined(ARC_HAVE_SDL2) && defined(_WIN32)

namespace {

// ---- the settings ------------------------------------------------------------------------------------------------

enum Kind { kToggle, kChoice };
enum When { kNow, kNext, kQuiet };

struct Choice {
  const char* ini;
  const char* env;  // the live value; "" = unset
  const wchar_t* text;
};
constexpr Choice kFonts[] = {{"helvetica", "helvetica", L"Helvetica"},
                         {"game", "game", L"Simpsons cartoon"},
                         {"server", "", L"Let the server decide"}};
// Zoom limits (Nick, 2026-12-03: "vanilla, recommended, custom. recommended is what i have now. vanilla is the stock
// game values. custom shows two controls for entry of numbers"). Vanilla is the camera init's 0.6 / 1.4.
constexpr Choice kZooms[] = {{"vanilla", "", L"Vanilla (0.6 to 1.4)"},
                         {"recommended", "", L"Recommended (0.3 to 1.5)"},
                         {"custom", "", L"Custom"}};
// Keep Icons in Proportion (Nick, 2026-12-05: "all/none/customize", and under customize an on / off each for
// quest icons, job completion, building rewards and pickups on the ground). The ini words yes and no are the old
// toggle's, so an older settings.ini still reads right.
constexpr Choice kIcons[] = {{"yes", "1", L"All"}, {"no", "0", L"None"}, {"custom", "custom", L"Customize"}};
// Smooth Edges (2026-12-05): the game drawn into a larger target of the port's own and scaled down (shim_gl.cpp,
// ARC_RENDER_SCALE).
constexpr Choice kScales[] = {{"off", "1", L"Off"}, {"1.5", "1.5", L"1.5x"}, {"2", "2", L"2x (smoothest)"}};
// Mouse wheel zoom speed (Nick, 2026-12-05): what one wheel notch multiplies the zoom by (mods/camera.cpp, ARC_ZOOM_SPEED).
constexpr Choice kSpeeds[] = {{"slow", "1.05", L"Slow"}, {"normal", "1.1", L"Normal"}, {"fast", "1.2", L"Fast"}};
// Store UI Size (Nick, 2026-12-08: "make that a tweakable setting (Store UI Size, scales the whole thing)"): the new
// store's whole screen scaled about the centre (mods/store_src.cpp StoreUiSize, ARC_STORE_UI_SIZE, percent).
constexpr Choice kStoreSizes[] = {{"100", "100", L"Full"}, {"90", "90", L"90%"}, {"80", "80", L"80%"}, {"70", "70", L"70%"}};
// The HUD's sizes (Nick, 2026-12-17: a size for each group; mods/hud.cpp, percent). Over 100 since 2026-12-23 (Nick:
// "add hud sizes over 100"), for a large screen drawn at its own pixels, where the game's HUD is small.
constexpr Choice kHudSizes[] = {{"200", "200", L"200%"}, {"175", "175", L"175%"}, {"150", "150", L"150%"},
                                {"125", "125", L"125%"}, {"110", "110", L"110%"}, {"100", "100", L"Full"},
                                {"90", "90", L"90%"},    {"80", "80", L"80%"},    {"70", "70", L"70%"},
                                {"60", "60", L"60%"},    {"50", "50", L"50%"}};
// New Store (Nick, 2026-12-09: "Add the switch"): a toggle whose settings.ini words are these, off then on. play.ps1
// turns enhanced into ARC_STORE_GRID; the store's hooks go in while the game loads, so it is for the next start.
constexpr Choice kStoreLayouts[] = {{"vanilla", "", L""}, {"enhanced", "", L""}};
// New Job List (Nick, 2026-12-16: "behind an option like we did with shop"): the same words, used from the next list on.
constexpr Choice kJobLists[] = {{"vanilla", "", L""}, {"enhanced", "", L""}};
// Job Lists by the Idle Button (Nick, 2026-12-16: "three modes: never, always, only when using the idle
// button"). The ini words no and yes are the first version's toggle, so an older settings.ini still reads right.
constexpr Choice kIdleModes[] = {{"no", "", L"Never"}, {"yes", "1", L"Always"}, {"button", "button", L"Only from the idle button"}};
constexpr float kZoomPreset[2][2] = {{0.6f, 1.4f}, {0.3f, 1.5f}};
constexpr float kZoomOutLo = 0.2f, kZoomOutHi = 1.0f, kZoomInLo = 1.0f, kZoomInHi = 3.0f;

struct Item {
  const wchar_t* group;
  bool compact;
  Kind kind;
  const char* key;  // settings.ini; play.ps1 turns it into the environment at launch
  const char* env;  // the live value's name, nullptr when only the next start can use it
  const wchar_t* label;
  const wchar_t* sub;
  When when;
  bool def;     // a toggle's value when settings.ini and the environment say nothing; a choice's default index
  int depends;  // the toggle that must be on for this one to mean anything, -1 none
  const Choice* choices;  // a toggle with choices writes their words (off, on) in place of no and yes
  int nchoices;
  int def_choice;
  int under = -1;       // a row shown only while the choice row with this index has the value under_value
  int under_value = 0;
};

// The panel's tabs (Nick, 2026-12-13: "the F1 menu is getting crowded", then vertical tabs, no subtitles; mockup
// docs\mockups\settings-vertical-tabs.png). Each section heading (an Item's group) belongs to one tab; rows are
// listed tab by tab, section by section.
constexpr const wchar_t* kTabs[] = {L"Look", L"Controls", L"Store", L"Gameplay", L"Sound", L"Sizes"};
constexpr int kTabCount = static_cast<int>(sizeof(kTabs) / sizeof(kTabs[0]));
struct Section {
  const wchar_t* heading;
  int tab;
};
constexpr Section kSections[] = {{L"TOWN", 0},           {L"ICONS", 0}, {L"TEXT", 0},  {L"MOUSE AND KEYS", 1},
                                 {L"ZOOM", 1},           {L"STORE", 2}, {L"LISTS", 3}, {L"DROPS", 3},
                                 {L"START", 3},
                                 {L"EVENTS", 4},
                                 {L"TOWN SCREEN", 5}};

// Rows other rows point at (depends, under). The static_asserts after the table keep them right when a row is added.
constexpr int kRowIcons = 2, kRowMouse = 9, kRowNewStore = 15;

// Nick's wording (2026-12-03).
constexpr Item kItems[] = {
    // Look
    {L"TOWN", false, kToggle, "NoWinter", nullptr, L"Put the SPRING in Springfield!",
     L"No snow; grass + greenery", kNext, false, -1, nullptr, 0, 0},
    {L"TOWN", false, kChoice, "SmoothEdges", "ARC_RENDER_SCALE", L"Smooth Edges",
     L"Draws the town at a higher resolution, then scales it down", kNow, false, -1, kScales, 3, 0},
    {L"ICONS", false, kChoice, "ShrinkIndicatorsWithZoom", "ARC_INDICATOR_SCALE", L"Keep Icons in Proportion",
     L"Icons shrink as you zoom out instead of towering over buildings", kNow, false, -1, kIcons, 3, 0},
    {L"ICONS", true, kToggle, "IconsQuest", "ARC_INDICATOR_SCALE_QUEST", L"Quest icons", nullptr, kNow, true,
     -1, nullptr, 0, 0, kRowIcons, 2},
    {L"ICONS", true, kToggle, "IconsJob", "ARC_INDICATOR_SCALE_JOB", L"Job completion (thumbs up)", nullptr,
     kNow, true, -1, nullptr, 0, 0, kRowIcons, 2},
    {L"ICONS", true, kToggle, "IconsBuilding", "ARC_INDICATOR_SCALE_BUILDING", L"Building rewards", nullptr,
     kNow, true, -1, nullptr, 0, 0, kRowIcons, 2},
    {L"ICONS", true, kToggle, "IconsGround", "ARC_INDICATOR_SCALE_GROUND", L"Pickups on the ground", nullptr,
     kNow, true, -1, nullptr, 0, 0, kRowIcons, 2},
    // Nick, 2026-12-13: the land price tags too.
    {L"ICONS", true, kToggle, "IconsLand", "ARC_INDICATOR_SCALE_LAND", L"Land price tags", nullptr,
     kNow, true, -1, nullptr, 0, 0, kRowIcons, 2},
    {L"TEXT", false, kChoice, "Font", "ARC_FONT", L"Game Font", nullptr, kNext, false, -1, kFonts, 3, 2},
    // Controls
    {L"MOUSE AND KEYS", false, kToggle, "MouseStraightToUI", "ARC_MOUSE_UI", L"Desktop mouse mode",
     L"Left click presses, right drag pans", kNow, false, -1, nullptr, 0, 0},
    {L"MOUSE AND KEYS", false, kToggle, "RightClickMove", "ARC_RIGHT_CLICK_MOVE", L"Right Click to Move",
     L"Right click a building or decoration to pick it up", kNow, true, kRowMouse, nullptr, 0, 0},
    {L"MOUSE AND KEYS", false, kToggle, "WasdPan", "ARC_PAN", L"WASD Panning",
     L"W A S D and the arrow keys move the town", kNow, true, -1, nullptr, 0, 0},
    {L"ZOOM", false, kChoice, "ZoomLimits", "ARC_ZOOM_MIN", L"Zoom Limits", nullptr, kNow, false, -1, kZooms, 3, 1},
    {L"ZOOM", false, kChoice, "WheelZoomSpeed", "ARC_ZOOM_SPEED", L"Mouse Wheel Zoom Speed",
     L"Each notch zooms by the same share, with a short glide", kNow, false, -1, kSpeeds, 3, 1},
    {L"ZOOM", true, kToggle, "ZoomMemory", "ARC_ZOOM_MEMORY", L"Remember Zoom Between Sessions", nullptr, kQuiet,
     true, -1, nullptr, 0, 0},
    // Store
    {L"STORE", false, kToggle, "StoreLayout", nullptr, L"New Store",
     L"Category column, a grid of cards and a detail pane", kNext, false, -1, kStoreLayouts, 2, 0},
    {L"STORE", false, kChoice, "StoreUISize", "ARC_STORE_UI_SIZE", L"Store UI Size",
     L"Scales the whole new store; shows the next time a store page opens", kNow, false, kRowNewStore, kStoreSizes,
     4, 0},
    {L"STORE", true, kToggle, "StoreOpenLeft", "ARC_STORE_OPEN_LEFT", L"Always Start Store at First Page", nullptr,
     kNow, true, -1, nullptr, 0, 0},
    // Gameplay
    {L"LISTS", false, kToggle, "JobList", "ARC_JOB_LIST", L"New Job List",
     L"Compact, sortable lists for jobs, buildings and the Town Census", kNow, false, -1, kJobLists, 2, 0},
    {L"LISTS", false, kChoice, "JobListAtIdle", "ARC_JOB_LIST_CORNER", L"Job Lists by the Idle Button",
     L"In one place, for giving out one job after another", kNow, false, -1, kIdleModes, 3, 0},
    {L"LISTS", true, kToggle, "JobListTop", "ARC_JOBLIST_TOP", L"Always Start at Top of Job Lists", nullptr, kNow,
     true, -1, nullptr, 0, 0},
    // Nick, 2026-12-21: "put the whole thing under a switch in the f1 menu -- Census Quick Access Button".
    // mods\hud.cpp shows the button while this is on and the Town Hall stands in the town.
    {L"LISTS", false, kToggle, "CensusButton", "ARC_CENSUS_BUTTON", L"Census Quick Access Button",
     L"Opens the Town Census from the top left corner. Shown once the Town Hall is built.", kNow, true, -1, nullptr,
     0, 0},
    {L"DROPS", true, kToggle, "ConsolidateDrops", "ARC_CONSOLIDATE_DROPS", L"Consolidate Drops (one pile per reward)",
     nullptr, kNow, true, -1, nullptr, 0, 0},
    {L"DROPS", true, kToggle, "AutoCollectDrops", "ARC_AUTO_COLLECT_DROPS", L"Auto-Collect Drops (no wait)", nullptr,
     kNow, true, -1, nullptr, 0, 0},
    // Nick, 2026-12-20: off unless chosen, so a new online player sees the title screen, the only place the game
    // offers its login before the tutorial. play.ps1 turns the line into ARC_SKIP_TITLE (mods\title.cpp).
    {L"START", false, kToggle, "SkipLoginScreen", "ARC_SKIP_TITLE", L"Skip Login Screen",
     L"Automatically skip past the \"tap to play\" screen. Note: for online play, do not enable until logged in.",
     kNext, false, -1, nullptr, 0, 0},
    // Sound (Nick, 2026-12-16: "add a "sound" tab to the f1 settings and put the merrymaker mute toggle there")
    {L"EVENTS", false, kToggle, "MuteMerrymakers", "ARC_MUTE_MERRYMAKERS", L"Mute Merrymakers",
     L"No sound when you click one (winter event)", kNow, false, -1, nullptr, 0, 0},
    // Sizes (Nick, 2026-12-17)
    {L"TOWN SCREEN", false, kChoice, "HudSizeBar", "ARC_HUD_SIZE_BAR", L"Level and Money Bar", L"With the task book", kNow, false, -1,
     kHudSizes, 11, 5},
    {L"TOWN SCREEN", false, kChoice, "HudSizeRound", "ARC_HUD_SIZE_ROUND", L"Top Buttons",
     L"Idle citizens, daily and event buttons, zoom bar", kNow, false, -1, kHudSizes, 11, 5},
    {L"TOWN SCREEN", false, kChoice, "HudSizeBottom", "ARC_HUD_SIZE_BOTTOM", L"Bottom Buttons", L"Friends, move and build",
     kNow, false, -1, kHudSizes, 11, 5},
    {L"TOWN SCREEN", false, kChoice, "HudSizeTasks", "ARC_HUD_SIZE_TASKS", L"Task List",
     L"Smaller shows more tasks at once", kNow, false, -1, kHudSizes, 11, 5},
};
constexpr int kCount = static_cast<int>(sizeof(kItems) / sizeof(kItems[0]));
static_assert(std::string_view(kItems[kRowIcons].key) == "ShrinkIndicatorsWithZoom");
static_assert(std::string_view(kItems[kRowNewStore].key) == "StoreLayout");
static_assert(std::string_view(kItems[kRowMouse].key) == "MouseStraightToUI");

// The tab a row is on, from its section heading (0 for a heading missing from kSections).
int TabOf(int i) {
  for (const Section& s : kSections)
    if (wcscmp(s.heading, kItems[i].group) == 0) return s.tab;
  return 0;
}

bool IsZoom(int i) { return kItems[i].choices == kZooms; }
bool IsFont(int i) { return kItems[i].choices == kFonts; }
bool IsIcons(int i) { return kItems[i].choices == kIcons; }
bool IsScale(int i) { return kItems[i].choices == kScales; }
bool IsSpeed(int i) { return kItems[i].choices == kSpeeds; }
bool IsIdle(int i) { return kItems[i].choices == kIdleModes; }

int g_value[kCount];
float g_zoom[2] = {0.3f, 1.5f};  // the custom limits: furthest out, closest in
bool g_loaded = false;
std::atomic<bool> g_open{false};
std::atomic<bool> g_font_change{false};

std::string IniPath() {
  const char* p = getenv("ARC_SETTINGS_INI");
  return p && *p ? std::string(p) : std::string();
}

std::string Trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

bool SameKey(const std::string& a, const char* b) { return _stricmp(a.c_str(), b) == 0; }

std::vector<std::string> ReadLines(const std::string& path) {
  std::vector<std::string> out;
  FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
  if (!f) return out;
  std::string cur;
  int c;
  while ((c = fgetc(f)) != EOF) {
    if (c == '\n') {
      if (!cur.empty() && cur.back() == '\r') cur.pop_back();
      out.push_back(cur);
      cur.clear();
    } else {
      cur += static_cast<char>(c);
    }
  }
  if (!cur.empty()) out.push_back(cur);
  fclose(f);
  return out;
}

bool IniValue(const std::vector<std::string>& lines, const char* key, std::string* v) {
  for (const auto& l : lines) {
    const std::string t = Trim(l);
    if (t.empty() || t[0] == '#') continue;
    const size_t eq = t.find('=');
    if (eq != std::string::npos && SameKey(Trim(t.substr(0, eq)), key)) {
      *v = Trim(t.substr(eq + 1));
      return true;
    }
  }
  return false;
}

float ClampOut(float v) { return std::clamp(v, kZoomOutLo, kZoomOutHi); }
float ClampIn(float v) { return std::clamp(v, kZoomInLo, kZoomInHi); }

void Load() {
  const auto lines = ReadLines(IniPath());
  for (int i = 0; i < kCount; ++i) {
    const Item& it = kItems[i];
    std::string v;
    if (it.kind == kChoice) {
      int idx = it.def_choice;
      if (IniValue(lines, it.key, &v)) {
        for (int c = 0; c < it.nchoices; ++c)
          if (_stricmp(v.c_str(), it.choices[c].ini) == 0) idx = c;
      } else if ((IsFont(i) || IsIcons(i) || IsScale(i) || IsSpeed(i) || IsIdle(i)) && getenv(it.env)) {
        for (int c = 0; c < it.nchoices; ++c)
          if (*it.choices[c].env && _stricmp(getenv(it.env), it.choices[c].env) == 0) idx = c;
      } else if (IsZoom(i) && (getenv("ARC_ZOOM_MIN") || getenv("ARC_ZOOM_MAX"))) {
        const float lo = getenv("ARC_ZOOM_MIN") ? static_cast<float>(atof(getenv("ARC_ZOOM_MIN"))) : 0.3f;
        const float hi = getenv("ARC_ZOOM_MAX") ? static_cast<float>(atof(getenv("ARC_ZOOM_MAX"))) : 1.5f;
        idx = 2;
        for (int p = 0; p < 2; ++p)
          if (std::fabs(lo - kZoomPreset[p][0]) < 0.001f && std::fabs(hi - kZoomPreset[p][1]) < 0.001f) idx = p;
        g_zoom[0] = ClampOut(lo);
        g_zoom[1] = ClampIn(hi);
      }
      g_value[i] = idx;
    } else if (it.choices) {
      g_value[i] = IniValue(lines, it.key, &v) ? _stricmp(v.c_str(), it.choices[1].ini) == 0 : it.def;
    } else if (IniValue(lines, it.key, &v)) {
      g_value[i] = _stricmp(v.c_str(), "yes") == 0 ? 1 : _stricmp(v.c_str(), "no") == 0 ? 0 : (it.def ? 1 : 0);
    } else if (it.env && getenv(it.env)) {
      g_value[i] = *getenv(it.env) != '0' ? 1 : 0;
    } else {
      g_value[i] = it.def ? 1 : 0;
    }
  }
  std::string v;
  if (IniValue(lines, "ZoomMin", &v)) g_zoom[0] = ClampOut(static_cast<float>(atof(v.c_str())));
  if (IniValue(lines, "ZoomMax", &v)) g_zoom[1] = ClampIn(static_cast<float>(atof(v.c_str())));
  g_loaded = true;
}

// Replace the key's line (not a comment), or add one at the end; the file's other lines are kept. Written beside the
// file and moved over it, so a crash mid-write cannot leave half a file.
bool SaveKeys(const std::vector<std::pair<std::string, std::string>>& kv) {
  const std::string path = IniPath();
  if (path.empty()) return false;
  auto lines = ReadLines(path);
  for (const auto& [key, value] : kv) {
    bool done = false;
    for (auto& l : lines) {
      const std::string t = Trim(l);
      if (t.empty() || t[0] == '#') continue;
      const size_t eq = t.find('=');
      if (eq != std::string::npos && SameKey(Trim(t.substr(0, eq)), key.c_str())) {
        l = key + " = " + value;
        done = true;
        break;
      }
    }
    if (!done) lines.push_back(key + " = " + value);
  }
  const std::string tmp = path + ".panel-tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  for (const auto& l : lines) {
    fputs(l.c_str(), f);
    fputs("\r\n", f);
  }
  const bool ok = fclose(f) == 0;
  return ok && MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::string Num(float v) {
  char b[32];
  snprintf(b, sizeof b, "%.2f", v);
  return b;
}

void Apply(int i) {
  const Item& it = kItems[i];
  std::vector<std::pair<std::string, std::string>> kv;
  std::string shown;
  if (IsZoom(i)) {
    const int c = g_value[i];
    const float lo = c < 2 ? kZoomPreset[c][0] : g_zoom[0], hi = c < 2 ? kZoomPreset[c][1] : g_zoom[1];
    kv = {{it.key, it.choices[c].ini}, {"ZoomMin", Num(g_zoom[0])}, {"ZoomMax", Num(g_zoom[1])}};
    SetLive("ARC_ZOOM_MIN", Num(lo));
    SetLive("ARC_ZOOM_MAX", Num(hi));
    shown = std::string(it.choices[c].ini) + " " + Num(lo) + " to " + Num(hi);
  } else if (it.kind == kChoice) {
    kv = {{it.key, it.choices[g_value[i]].ini}};
    // Game Font is next start (2026-12-03): a live font rebuild left the town's existing labels in the old font.
    if (it.when != kNext) {
      SetLive(it.env, it.choices[g_value[i]].env);
      if (IsFont(i)) g_font_change = true;
    }
    shown = it.choices[g_value[i]].ini;
  } else {
    shown = it.choices ? it.choices[g_value[i] ? 1 : 0].ini : g_value[i] ? "yes" : "no";
    kv = {{it.key, shown}};
    if (it.env) SetLive(it.env, g_value[i] ? "1" : "0");
  }
  const bool saved = SaveKeys(kv);
  fprintf(stderr, "[panel] %s = %s (%s%s)\n", it.key, shown.c_str(), it.env && it.when != kNext ? "applied now" : "next start",
          saved ? ", saved" : ", settings.ini not written");
  fflush(stderr);
}

// ---- layout and drawing -------------------------------------------------------------------------------------------

// Card units: 1 unit = 1 pixel at a 1440-pixel-high window. The card is the tab column (kTabW) and the open tab's
// rows to its right (kBodyW); kX0 is where the rows' text starts.
constexpr float kTabW = 250.f, kBodyW = 820.f, kCardW = kTabW + kBodyW;
constexpr float kPad = 44.f;
constexpr float kX0 = kTabW + kPad;
constexpr float kTabY0 = 128.f, kTabH = 64.f;  // the first tab's top and each tab's height in the column
constexpr float kMargin = 30.f;  // around the card in its bitmap, for the shadow
constexpr float kBoxW = 330.f, kBoxH = 46.f, kItemH = 48.f;
constexpr float kFieldW = 92.f, kStepW = 40.f, kFieldH = 40.f;

struct Geom {
  float y0 = 0, y1 = 0;                       // the row, card units
  float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;   // a choice's box
  float fy = 0;                               // the zoom fields' top, 0 when not shown
  float fx[2] = {0, 0};                       // each field group's left edge (minus button)
};
Geom g_geom[kCount];
float g_card_h = 600.f;

int g_tab = 0;            // the open tab (kept while the game runs, so F1 reopens where it was)
int g_hover_tab = -1;
int g_list = -1;          // the item whose dropdown is open
float g_list_y0 = 0;
int g_hover = -1, g_hover_item = -1, g_hover_part = -1;
int g_press = -100000;
int g_focus = -1;         // zoom field being typed into (0 out, 1 in)
std::string g_edit;
bool g_card_dirty = true, g_bg_dirty = true;
int g_frames = 0;

float g_k = 1.f;          // pixels per card unit
int g_bw = 0, g_bh = 0, g_bx = 0, g_by = 0;  // the card bitmap and where it goes in the window
int g_w = 0, g_h = 0;     // window pixels at the last draw
std::vector<uint32_t> g_card;  // premultiplied BGRA, top row first
std::vector<uint32_t> g_bg;    // the blurred town, g_sw x g_sh, top row first
int g_sw = 0, g_sh = 0;
ULONG_PTR g_gdiplus = 0;

bool Enabled(int i) { return kItems[i].depends < 0 || g_value[kItems[i].depends] != 0; }
bool ShowsFields(int i) { return IsZoom(i) && g_value[i] == 2; }
bool Visible(int i) { return kItems[i].under < 0 || g_value[kItems[i].under] == kItems[i].under_value; }
bool Shown(int i) { return Visible(i) && TabOf(i) == g_tab; }  // drawn and hit: visible and on the open tab

Gdiplus::Color C(int r, int g, int b, int a = 255) {
  return Gdiplus::Color(static_cast<BYTE>(a), static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b));
}

void RoundRect(Gdiplus::GraphicsPath* p, float x, float y, float w, float h, float r) {
  r = std::min(r, std::min(w, h) / 2);
  const float d = 2 * r;
  p->AddArc(x, y, d, d, 180, 90);
  p->AddArc(x + w - d, y, d, d, 270, 90);
  p->AddArc(x + w - d, y + h - d, d, d, 0, 90);
  p->AddArc(x, y + h - d, d, d, 90, 90);
  p->CloseFigure();
}

void FillRound(Gdiplus::Graphics& g, const Gdiplus::Color& c, float x, float y, float w, float h, float r) {
  Gdiplus::GraphicsPath p;
  RoundRect(&p, x, y, w, h, r);
  Gdiplus::SolidBrush b(c);
  g.FillPath(&b, &p);
}

Gdiplus::Color Fade(const Gdiplus::Color& c, bool on) {
  return on ? c : C(c.GetR(), c.GetG(), c.GetB(), c.GetA() * 2 / 5);
}

void Switch(Gdiplus::Graphics& g, float x, float y, float w, float h, bool on, bool enabled) {
  const Gdiplus::Color accent = C(255, 207, 32), off = C(70, 76, 88);
  FillRound(g, Fade(on ? accent : off, enabled), x, y, w, h, h / 2);
  const float r = h / 2 - 4;
  const float cx = on ? x + w - h / 2 : x + h / 2;
  Gdiplus::SolidBrush knob(Fade(C(255, 255, 255), enabled));
  g.FillEllipse(&knob, cx - r, y + h / 2 - r, 2 * r, 2 * r);
}

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

void RenderCard() {
  if (!g_gdiplus) {
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&g_gdiplus, &in, nullptr);
  }
  Gdiplus::FontFamily ui(L"Segoe UI"), semi(L"Segoe UI Semibold");
  Gdiplus::Font title(&ui, 40, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
  Gdiplus::Font head(&semi, 22, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  Gdiplus::Font item(&ui, 30, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  Gdiplus::Font item_small(&ui, 26, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  Gdiplus::Font sub(&ui, 22, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  const Gdiplus::Color text = C(240, 242, 245), grey = C(150, 158, 170), accent = C(255, 207, 32);

  // Layout first (heights depend on wrapped subtitles), on a scratch surface.
  Gdiplus::Bitmap scratch(4, 4, PixelFormat32bppPARGB);
  Gdiplus::Graphics m(&scratch);
  const float inner = kBodyW - 2 * kPad;
  auto text_h = [&](const wchar_t* s, const Gdiplus::Font& f, float width) {
    Gdiplus::RectF box;
    m.MeasureString(s, -1, &f, Gdiplus::RectF(0, 0, width, 10000), &box);
    return box.Height;
  };
  // Every tab is laid out from the same top, so the card can take the tallest one's height and keep its size when
  // the tab changes; only the open tab's rows are drawn and hit.
  float y = 112, tallest = 0;
  for (int i = 0; i < kCount; ++i) {
    const Item& it = kItems[i];
    const bool first_of_tab = i == 0 || TabOf(i - 1) != TabOf(i);
    if (first_of_tab) {
      if (i) tallest = std::max(tallest, y);
      y = 112;
    }
    if (first_of_tab || wcscmp(kItems[i - 1].group, it.group) != 0) {
      if (!first_of_tab) y += 30;  // after the divider
      y += 40;                     // the heading
    }
    Geom& gm = g_geom[i];
    gm.y0 = y - 8;
    if (!Visible(i)) {  // no height: nothing is drawn and nothing can be hit
      gm.y1 = gm.y0;
      gm.fy = 0;
      continue;
    }
    if (it.compact) {
      y += 46;
      if (it.under >= 0 && (i + 1 >= kCount || kItems[i + 1].under < 0)) y += 14;  // after the last of a set of sub rows
    } else {
      y += 42;
      if (it.sub) y += text_h(it.sub, sub, inner - 80) + 4;
      y += 16;
    }
    gm.fy = 0;
    if (it.kind == kChoice) {
      gm.bx1 = kCardW - kPad;
      gm.bx0 = gm.bx1 - kBoxW;
      gm.by0 = gm.y0 + 6;
      gm.by1 = gm.by0 + kBoxH;
      if (ShowsFields(i)) {
        gm.fy = y + 2;
        gm.fx[0] = kX0;
        gm.fx[1] = kX0 + inner / 2 + 8;
        y += kFieldH + 50;
      }
    }
    gm.y1 = y - 8;
  }
  tallest = std::max(tallest, y);
  tallest = std::max(tallest, kTabY0 + kTabCount * kTabH + 20);  // the tab column fits too
  const float footer_y = tallest + 14;
  g_card_h = footer_y + 64;

  // Size: 1440-high windows get the card at 1:1; smaller ones scale down, and it always fits.
  g_k = std::max(0.45f, std::min(2.0f, g_h / 1440.f));
  g_k = std::min(g_k, 0.96f * g_h / (g_card_h + 2 * kMargin));
  g_k = std::min(g_k, 0.96f * g_w / (kCardW + 2 * kMargin));
  g_bw = std::max(8, static_cast<int>(std::ceil((kCardW + 2 * kMargin) * g_k)));
  g_bh = std::max(8, static_cast<int>(std::ceil((g_card_h + 2 * kMargin) * g_k)));
  g_bx = (g_w - g_bw) / 2;
  g_by = (g_h - g_bh) / 2;
  {  // each tab's centre in window pixels, once per opening (for the tests' clicks)
    static int logged_at = -1;
    if (logged_at != g_bx + g_by * 10000) {
      logged_at = g_bx + g_by * 10000;
      for (int t = 0; t < kTabCount; ++t)
        fprintf(stderr, "[panel-tab] %ls at %d,%d\n", kTabs[t], g_bx + static_cast<int>((kMargin + kTabW / 2) * g_k),
                g_by + static_cast<int>((kMargin + kTabY0 + (t + 0.5f) * kTabH) * g_k));
    }
  }
  if (g_list >= 0) {  // opens downwards when it fits in the card, else upwards
    const Geom& gm = g_geom[g_list];
    const float down = gm.by1 + 6, h = kItemH * kItems[g_list].nchoices + 4;
    g_list_y0 = down + h < g_card_h - 8 ? down : gm.by0 - h - 6;
  }

  Gdiplus::Bitmap bmp(g_bw, g_bh, PixelFormat32bppPARGB);
  {
    Gdiplus::Graphics g(&bmp);
    g.Clear(C(0, 0, 0, 0));
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.ScaleTransform(g_k, g_k);
    g.TranslateTransform(kMargin, kMargin);
    for (int s = 8; s >= 1; --s)  // the shadow: widening, faint rounded rectangles under the card
      FillRound(g, C(0, 0, 0, 14), -s * 1.5f, 12 - s * 1.5f, kCardW + s * 3.f, g_card_h + s * 3.f, 28 + s * 1.5f);
    FillRound(g, C(24, 28, 36, 238), 0, 0, kCardW, g_card_h, 28);
    Gdiplus::SolidBrush b_text(text), b_grey(grey), b_accent(accent);
    Gdiplus::StringFormat right, centre;
    right.SetAlignment(Gdiplus::StringAlignmentFar);
    centre.SetAlignment(Gdiplus::StringAlignmentCenter);
    centre.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::Pen line(C(255, 255, 255, 28), 2);
    // The tab column: a darker strip (rounded on the card's left corners only), Settings at its top, one row per tab;
    // the open tab on a lighter band with a yellow bar at the card's edge.
    {
      Gdiplus::GraphicsPath col;
      RoundRect(&col, 0, 0, kTabW + 28, g_card_h, 28);
      Gdiplus::Region clip(Gdiplus::RectF(0, 0, kTabW, g_card_h));
      g.SetClip(&clip);
      Gdiplus::SolidBrush b_col(C(16, 19, 25, 150));
      g.FillPath(&b_col, &col);
      for (int t = 0; t < kTabCount; ++t) {
        const float ty = kTabY0 + t * kTabH;
        if (t == g_tab) {
          Gdiplus::SolidBrush band(C(255, 255, 255, 18));
          g.FillRectangle(&band, 0.f, ty, kTabW, kTabH);
          g.FillRectangle(&b_accent, 0.f, ty, 6.f, kTabH);
        } else if (t == g_hover_tab) {
          Gdiplus::SolidBrush band(C(255, 255, 255, 8));
          g.FillRectangle(&band, 0.f, ty, kTabW, kTabH);
        }
        g.DrawString(kTabs[t], -1, &item, Gdiplus::PointF(kPad - 6, ty + 13), t == g_tab ? &b_text : &b_grey);
      }
      g.ResetClip();
      g.DrawLine(&line, kTabW, 0.f, kTabW, g_card_h);
    }
    g.DrawString(L"Settings", -1, &title, Gdiplus::PointF(kPad - 9, 30), &b_text);
    g.DrawString(kTabs[g_tab], -1, &title, Gdiplus::PointF(kX0 - 3, 30), &b_text);
    g.DrawString(L"F1", -1, &sub, Gdiplus::RectF(kX0, 50, inner, 30), &right, &b_grey);
    for (int i = 0; i < kCount; ++i) {
      const Item& it = kItems[i];
      const Geom& gm = g_geom[i];
      const bool en = Enabled(i);
      if (!Shown(i)) continue;
      const bool first_of_tab = i == 0 || TabOf(i - 1) != TabOf(i);
      if (first_of_tab || wcscmp(kItems[i - 1].group, it.group) != 0) {
        if (!first_of_tab) g.DrawLine(&line, kX0, gm.y0 - 54, kCardW - kPad, gm.y0 - 54);
        g.DrawString(it.group, -1, &head, Gdiplus::PointF(kX0 - 1, gm.y0 - 32), &b_accent);
      }
      if (i == g_hover && en && g_list < 0 && g_hover_part < 0)
        FillRound(g, C(255, 255, 255, 12), kX0 - 16, gm.y0 - 2, inner + 32,
                  (gm.fy > 0 ? gm.fy - 12 : gm.y1) - gm.y0 + 4, 12);
      Gdiplus::SolidBrush b_label(Fade(text, en)), b_sub(Fade(grey, en));
      const Gdiplus::Font& lf = it.compact ? item_small : item;
      const float ly = gm.y0 + (it.compact ? 8 : 6);
      g.DrawString(it.label, -1, &lf, Gdiplus::PointF(kX0 - 2 + (it.under >= 0 ? 30 : 0), ly), &b_label);
      if (it.when == kNext) {
        Gdiplus::RectF lb;
        g.MeasureString(it.label, -1, &lf, Gdiplus::PointF(0, 0), &lb);
        g.DrawString(L"next start", -1, &sub, Gdiplus::PointF(kX0 + lb.Width + 6, ly + 8), &b_sub);
      }
      if (it.sub && !it.compact)
        g.DrawString(it.sub, -1, &sub, Gdiplus::RectF(kX0 - 1, ly + 42, inner - 80, 200), nullptr, &b_sub);
      if (it.kind == kToggle) {
        const float tw = it.compact ? 44.f : 52.f, th = it.compact ? 24.f : 28.f;
        Switch(g, kCardW - kPad - tw, ly + 7, tw, th, g_value[i] != 0, en);
        continue;
      }
      FillRound(g, C(44, 50, 62), gm.bx0, gm.by0, gm.bx1 - gm.bx0, gm.by1 - gm.by0, 12);
      g.DrawString(it.choices[g_value[i]].text, -1, &sub, Gdiplus::PointF(gm.bx0 + 16, gm.by0 + 10), &b_text);
      const float ax = gm.bx1 - 30, ay = gm.by0 + 19;
      Gdiplus::PointF tri[3] = {{ax, ay}, {ax + 14, ay}, {ax + 7, ay + 9}};
      g.FillPolygon(&b_grey, tri, 3);
      if (gm.fy > 0) {
        static const wchar_t* const kName[2] = {L"Furthest out", L"Closest in"};
        for (int f = 0; f < 2; ++f) {
          const float fx = gm.fx[f], fy = gm.fy;
          g.DrawString(kName[f], -1, &sub, Gdiplus::PointF(fx - 1, fy), &b_sub);
          const float rowy = fy + 32;
          const bool hm = g_hover == i && g_hover_part == f * 3, hp = g_hover == i && g_hover_part == f * 3 + 2;
          FillRound(g, C(44, 50, 62, hm ? 255 : 200), fx, rowy, kStepW, kFieldH, 10);
          FillRound(g, g_focus == f ? C(60, 66, 80) : C(44, 50, 62), fx + kStepW + 6, rowy, kFieldW, kFieldH, 10);
          FillRound(g, C(44, 50, 62, hp ? 255 : 200), fx + kStepW + 12 + kFieldW, rowy, kStepW, kFieldH, 10);
          if (g_focus == f) {
            Gdiplus::Pen ring(accent, 2);
            Gdiplus::GraphicsPath p;
            RoundRect(&p, fx + kStepW + 6, rowy, kFieldW, kFieldH, 10);
            g.DrawPath(&ring, &p);
          }
          g.DrawString(L"−", -1, &item, Gdiplus::RectF(fx, rowy - 2, kStepW, kFieldH), &centre, &b_text);
          g.DrawString(L"+", -1, &item, Gdiplus::RectF(fx + kStepW + 12 + kFieldW, rowy - 2, kStepW, kFieldH),
                       &centre, &b_text);
          const std::wstring v = g_focus == f ? Wide(g_edit) + L"|" : Wide(Num(g_zoom[f]));
          g.DrawString(v.c_str(), -1, &sub, Gdiplus::RectF(fx + kStepW + 6, rowy, kFieldW, kFieldH), &centre,
                       &b_text);
        }
      }
    }
    g.DrawString(IniPath().empty() ? L"settings.ini not found: changes last until the game closes.  F1 or Esc to close."
                                   : L"Changes save straight away.  F1 or Esc to close.",
                 -1, &sub, Gdiplus::RectF(kTabW, footer_y + 10, kBodyW, 40), &centre, &b_grey);
    if (g_list >= 0) {  // the open dropdown, on top of everything
      const Item& it = kItems[g_list];
      const Geom& gm = g_geom[g_list];
      const float h = kItemH * it.nchoices + 4;
      FillRound(g, C(0, 0, 0, 80), gm.bx0 - 2, g_list_y0 + 3, gm.bx1 - gm.bx0 + 4, h + 2, 14);
      FillRound(g, C(36, 41, 52, 252), gm.bx0, g_list_y0, gm.bx1 - gm.bx0, h, 12);
      for (int c = 0; c < it.nchoices; ++c) {
        const float iy = g_list_y0 + 2 + c * kItemH;
        if (c == g_hover_item)
          FillRound(g, C(255, 255, 255, 18), gm.bx0 + 4, iy + 2, gm.bx1 - gm.bx0 - 8, kItemH - 4, 9);
        g.DrawString(it.choices[c].text, -1, &sub, Gdiplus::PointF(gm.bx0 + 16, iy + 11),
                     c == g_value[g_list] ? &b_accent : &b_text);
      }
    }
  }
  Gdiplus::BitmapData d;
  Gdiplus::Rect r(0, 0, g_bw, g_bh);
  g_card.assign(static_cast<size_t>(g_bw) * g_bh, 0);
  if (bmp.LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &d) == Gdiplus::Ok) {
    for (int yy = 0; yy < g_bh; ++yy)
      memcpy(&g_card[static_cast<size_t>(yy) * g_bw],
             static_cast<const char*>(d.Scan0) + static_cast<ptrdiff_t>(yy) * d.Stride, static_cast<size_t>(g_bw) * 4);
    bmp.UnlockBits(&d);
  }
}

// What is at window pixel x, y. Encoded: row i; 1000 + i*10 + part for a zoom field part (0 minus, 1 field, 2 plus;
// 3..5 the second field); 2000 + n a dropdown entry; 3000 + t a tab; -1 the card's empty space; -2 outside the card.
struct Hit {
  int row = -1, part = -1, entry = -1, tab = -1;
  bool outside = false;
  int Code() const {
    if (outside) return -2;
    if (entry >= 0) return 2000 + entry;
    if (tab >= 0) return 3000 + tab;
    if (row >= 0 && part >= 0) return 1000 + row * 10 + part;
    return row;
  }
};

Hit HitTest(int x, int y) {
  Hit h;
  if (g_bw <= 0) {
    h.outside = true;
    return h;
  }
  const float ux = (x - g_bx) / g_k - kMargin, uy = (y - g_by) / g_k - kMargin;
  if (g_list >= 0) {
    const Geom& gm = g_geom[g_list];
    const int n = kItems[g_list].nchoices;
    if (ux >= gm.bx0 && ux < gm.bx1 && uy >= g_list_y0 && uy < g_list_y0 + kItemH * n + 4) {
      h.entry = std::clamp(static_cast<int>((uy - g_list_y0 - 2) / kItemH), 0, n - 1);
      return h;
    }
  }
  if (ux < 0 || ux >= kCardW || uy < 0 || uy >= g_card_h) {
    h.outside = true;
    return h;
  }
  if (ux < kTabW) {  // the tab column
    const int t = static_cast<int>(std::floor((uy - kTabY0) / kTabH));
    if (uy >= kTabY0 && t >= 0 && t < kTabCount) h.tab = t;
    return h;
  }
  for (int i = 0; i < kCount; ++i) {
    if (!Shown(i)) continue;
    const Geom& gm = g_geom[i];
    if (gm.fy > 0) {
      const float rowy = gm.fy + 32;
      if (uy >= rowy && uy < rowy + kFieldH)
        for (int f = 0; f < 2; ++f) {
          const float fx = gm.fx[f];
          if (ux >= fx && ux < fx + kStepW) h.part = f * 3;
          else if (ux >= fx + kStepW + 6 && ux < fx + kStepW + 6 + kFieldW) h.part = f * 3 + 1;
          else if (ux >= fx + kStepW + 12 + kFieldW && ux < fx + 2 * kStepW + 12 + kFieldW) h.part = f * 3 + 2;
          if (h.part >= 0) {
            h.row = i;
            return h;
          }
        }
      if (uy >= gm.fy - 12 && uy < gm.y1) return h;  // the fields' row, between controls
    }
    if (uy >= gm.y0 && uy < gm.y1 && ux >= kX0 - 16 && ux < kCardW - kPad + 16) {
      h.row = i;
      return h;
    }
  }
  return h;
}

int ZoomItem() {
  for (int i = 0; i < kCount; ++i)
    if (IsZoom(i)) return i;
  return -1;
}

// The custom limits after a change: each in its range, and closest-in at least 0.1 above furthest-out.
void SetZoomField(int f, float v) {
  g_zoom[f] = f == 0 ? ClampOut(v) : ClampIn(v);
  if (g_zoom[1] < g_zoom[0] + 0.1f) {
    if (f == 0) g_zoom[1] = ClampIn(g_zoom[0] + 0.1f);
    else g_zoom[0] = ClampOut(g_zoom[1] - 0.1f);
  }
  g_zoom[0] = std::round(g_zoom[0] * 100) / 100;
  g_zoom[1] = std::round(g_zoom[1] * 100) / 100;
  const int zi = ZoomItem();
  if (zi >= 0) Apply(zi);
  g_bg_dirty = true;
}

void CommitEdit() {
  if (g_focus < 0) return;
  const int f = g_focus;
  g_focus = -1;
  char* end = nullptr;
  const float v = static_cast<float>(strtod(g_edit.c_str(), &end));
  if (end && end != g_edit.c_str()) SetZoomField(f, v);
  g_card_dirty = true;
}

// Open tab t (a click on it, Up / Down, or a test's panelrow for a row on another tab). Logged for the tests.
void SetTab(int t) {
  t = (t % kTabCount + kTabCount) % kTabCount;
  if (t == g_tab) return;
  CommitEdit();
  g_tab = t;
  g_list = -1;
  g_hover = g_hover_item = g_hover_part = -1;
  g_card_dirty = true;
  fprintf(stderr, "[panel-tab] %ls\n", kTabs[t]);
  fflush(stderr);
}

void Activate(const Hit& h) {
  if (g_focus >= 0 && !(h.part == g_focus * 3 + 1)) CommitEdit();
  if (h.tab >= 0) {
    SetTab(h.tab);
  } else if (h.entry >= 0 && g_list >= 0) {
    const int i = g_list;
    g_list = -1;
    if (h.entry != g_value[i]) {
      g_value[i] = h.entry;
      Apply(i);
      g_bg_dirty = true;
    }
  } else if (g_list >= 0) {
    g_list = -1;  // a click anywhere else closes the list
  } else if (h.outside) {
    g_open = false;  // outside the card: close, as Esc does
    fprintf(stderr, "[panel] closed (click outside)\n");
  } else if (h.row >= 0 && h.part >= 0) {
    const int f = h.part / 3, p = h.part % 3;
    if (p == 1) {
      g_focus = f;
      g_edit.clear();
    } else {
      SetZoomField(f, g_zoom[f] + (p == 0 ? -0.05f : 0.05f));
    }
  } else if (h.row >= 0 && Enabled(h.row)) {
    if (kItems[h.row].kind == kChoice) {
      g_list = h.row;
      g_hover_item = -1;
    } else {
      g_value[h.row] = !g_value[h.row];
      Apply(h.row);
      g_bg_dirty = true;
    }
  }
  g_card_dirty = true;
}

void Box3(std::vector<uint32_t>& img, int w, int h) {
  // One horizontal and one vertical box pass, radius 2, per channel.
  std::vector<uint32_t> tmp(img.size());
  auto pass = [&](const std::vector<uint32_t>& src, std::vector<uint32_t>& dst, bool horiz) {
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        unsigned s[4] = {0, 0, 0, 0}, n = 0;
        for (int k = -2; k <= 2; ++k) {
          const int xx = horiz ? std::clamp(x + k, 0, w - 1) : x, yy = horiz ? y : std::clamp(y + k, 0, h - 1);
          const uint32_t p = src[static_cast<size_t>(yy) * w + xx];
          for (int c = 0; c < 4; ++c) s[c] += (p >> (8 * c)) & 0xff;
          ++n;
        }
        dst[static_cast<size_t>(y) * w + x] = (s[0] / n) | ((s[1] / n) << 8) | ((s[2] / n) << 16) | ((s[3] / n) << 24);
      }
  };
  pass(img, tmp, true);
  pass(tmp, img, false);
}

std::vector<uint32_t> Compose() {
  // The card over the blurred town, at full size, for the card's rectangle only.
  std::vector<uint32_t> out(static_cast<size_t>(g_bw) * g_bh);
  const float sx = static_cast<float>(g_sw) / g_w, sy = static_cast<float>(g_sh) / g_h;
  for (int y = 0; y < g_bh; ++y) {
    const float fy = std::clamp((g_by + y + 0.5f) * sy - 0.5f, 0.f, g_sh - 1.f);
    const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, g_sh - 1);
    const float ty = fy - y0;
    for (int x = 0; x < g_bw; ++x) {
      const float fx = std::clamp((g_bx + x + 0.5f) * sx - 0.5f, 0.f, g_sw - 1.f);
      const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, g_sw - 1);
      const float tx = fx - x0;
      const uint32_t p00 = g_bg[static_cast<size_t>(y0) * g_sw + x0], p01 = g_bg[static_cast<size_t>(y0) * g_sw + x1];
      const uint32_t p10 = g_bg[static_cast<size_t>(y1) * g_sw + x0], p11 = g_bg[static_cast<size_t>(y1) * g_sw + x1];
      const uint32_t card = g_card[static_cast<size_t>(y) * g_bw + x];
      const unsigned a = card >> 24;
      uint32_t o = 0xff000000u;
      for (int c = 0; c < 3; ++c) {
        auto ch = [c](uint32_t p) { return static_cast<float>((p >> (8 * c)) & 0xff); };
        const float bgc = (ch(p00) * (1 - tx) + ch(p01) * tx) * (1 - ty) + (ch(p10) * (1 - tx) + ch(p11) * tx) * ty;
        const float v = ((card >> (8 * c)) & 0xff) + bgc * (255 - a) / 255.f;
        o |= static_cast<uint32_t>(std::min(255.f, v + 0.5f)) << (8 * c);
      }
      out[static_cast<size_t>(y) * g_bw + x] = o;
    }
  }
  return out;
}

using GLuint = unsigned int;
using GLint = int;
using GLenum = unsigned int;
struct Gl {
  void(APIENTRY* GenTextures)(int, GLuint*);
  void(APIENTRY* BindTexture)(GLenum, GLuint);
  void(APIENTRY* TexImage2D)(GLenum, GLint, GLint, int, int, GLint, GLenum, GLenum, const void*);
  void(APIENTRY* TexParameteri)(GLenum, GLenum, GLint);
  void(APIENTRY* PixelStorei)(GLenum, GLint);
  void(APIENTRY* GetIntegerv)(GLenum, GLint*);
  unsigned char(APIENTRY* IsEnabled)(GLenum);
  void(APIENTRY* Enable)(GLenum);
  void(APIENTRY* Disable)(GLenum);
  void(APIENTRY* ColorMask)(unsigned char, unsigned char, unsigned char, unsigned char);
  void(APIENTRY* BindBuffer)(GLenum, GLuint);
  void(APIENTRY* GenFramebuffers)(int, GLuint*);
  void(APIENTRY* BindFramebuffer)(GLenum, GLuint);
  void(APIENTRY* FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
  void(APIENTRY* BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, unsigned, GLenum);
  void(APIENTRY* ActiveTexture)(GLenum);
  void(APIENTRY* ReadPixels)(GLint, GLint, int, int, GLenum, GLenum, void*);
};

}  // namespace

bool SettingsPanelOpen() { return g_open.load(); }

void SettingsPanelToggle() {
  if (!g_loaded) Load();
  if (g_open.load()) CommitEdit();
  const bool now = !g_open.load();
  g_open = now;
  g_list = -1;
  g_focus = -1;
  g_hover = g_hover_item = g_hover_part = g_hover_tab = -1;
  g_press = -100000;
  g_card_dirty = g_bg_dirty = true;
  fprintf(stderr, "[panel] %s\n", now ? "opened (F1)" : "closed");
  fflush(stderr);
}

bool SettingsPanelTakeFontChange() { return g_font_change.exchange(false); }

bool SaveSetting(const char* key, const char* env, const char* value) {
  if (!key || !env || !value) return false;
  SetLive(env, value);
  const bool saved = SaveKeys({{key, value}});
  fprintf(stderr, "[settings] %s = %s (%s)\n", key, value, saved ? "saved" : "settings.ini not written");
  fflush(stderr);
  return saved;
}

void SettingsPanelClick(int x, int y) {
  if (g_open) Activate(HitTest(x, y));
}

bool SettingsPanelRow(const char* key, const char* choice) {
  if (!g_open || !key) return false;
  for (int i = 0; i < kCount; ++i) {
    const Item& it = kItems[i];
    if (_stricmp(it.key, key) != 0) continue;
    if (!Visible(i) || !Enabled(i)) return false;
    SetTab(TabOf(i));  // as a player would: open the row's tab first
    Hit h;
    if (it.kind == kChoice) {
      int entry = -1;
      for (int c = 0; choice && c < it.nchoices; ++c)
        if (_stricmp(it.choices[c].ini, choice) == 0) entry = c;
      if (entry < 0) return false;
      g_list = i;  // as after a click on the list's box
      h.entry = entry;
    } else {
      h.row = i;
    }
    Activate(h);
    return true;
  }
  return false;
}

bool SettingsPanelEvent(const void* ev, int, int) {
  const SDL_Event& e = *static_cast<const SDL_Event*>(ev);
  if (!g_open) {
    if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_F1 && !e.key.repeat) {
      SettingsPanelToggle();
      return true;
    }
    return false;
  }
  switch (e.type) {
    case SDL_KEYDOWN: {
      const SDL_Keycode k = e.key.keysym.sym;
      if (g_focus >= 0) {  // typing a zoom limit
        if ((k >= SDLK_0 && k <= SDLK_9) || (k >= SDLK_KP_1 && k <= SDLK_KP_0) || k == SDLK_PERIOD ||
            k == SDLK_KP_PERIOD || k == SDLK_COMMA) {
          char c = '.';
          if (k >= SDLK_0 && k <= SDLK_9) c = static_cast<char>('0' + (k - SDLK_0));
          else if (k == SDLK_KP_0) c = '0';
          else if (k >= SDLK_KP_1 && k <= SDLK_KP_9) c = static_cast<char>('1' + (k - SDLK_KP_1));
          if (g_edit.size() < 5 && !(c == '.' && g_edit.find('.') != std::string::npos)) g_edit += c;
        } else if (k == SDLK_BACKSPACE) {
          if (!g_edit.empty()) g_edit.pop_back();
        } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_TAB) {
          CommitEdit();
        } else if (k == SDLK_ESCAPE) {
          g_focus = -1;  // cancel the typing only
        }
        g_card_dirty = true;
        return true;
      }
      if (g_list < 0 && (k == SDLK_UP || k == SDLK_DOWN)) {  // Up / Down: the tab above or below
        SetTab(g_tab + (k == SDLK_DOWN ? 1 : -1));
        return true;
      }
      if (!e.key.repeat && (k == SDLK_F1 || k == SDLK_ESCAPE)) {
        if (g_list >= 0 && k == SDLK_ESCAPE) {
          g_list = -1;
          g_card_dirty = true;
        } else {
          SettingsPanelToggle();
        }
      }
      return true;
    }
    case SDL_KEYUP:
    case SDL_TEXTINPUT:
    case SDL_TEXTEDITING:
    case SDL_MOUSEWHEEL:
      return true;
    case SDL_MOUSEMOTION: {
      const Hit h = HitTest(e.motion.x, e.motion.y);
      if (h.row != g_hover || h.entry != g_hover_item || h.part != g_hover_part || h.tab != g_hover_tab) {
        g_hover_tab = h.tab;
        g_hover = h.row;
        g_hover_item = h.entry;
        g_hover_part = h.part;
        g_card_dirty = true;
      }
      return true;
    }
    case SDL_MOUSEBUTTONDOWN:
      if (e.button.button == SDL_BUTTON_LEFT) g_press = HitTest(e.button.x, e.button.y).Code();
      return true;
    case SDL_MOUSEBUTTONUP:
      if (e.button.button == SDL_BUTTON_LEFT) {
        const Hit h = HitTest(e.button.x, e.button.y);
        if (h.Code() == g_press) Activate(h);
        g_press = -100000;
      }
      return true;
    default:
      return false;
  }
}

void SettingsPanelDraw(int w, int h) {
  if (!g_open || w <= 0 || h <= 0) return;
  static Gl gl = [] {
    Gl g{};
    auto get = [](const char* n) { return SDL_GL_GetProcAddress(n); };
    g.GenTextures = reinterpret_cast<decltype(g.GenTextures)>(get("glGenTextures"));
    g.BindTexture = reinterpret_cast<decltype(g.BindTexture)>(get("glBindTexture"));
    g.TexImage2D = reinterpret_cast<decltype(g.TexImage2D)>(get("glTexImage2D"));
    g.TexParameteri = reinterpret_cast<decltype(g.TexParameteri)>(get("glTexParameteri"));
    g.PixelStorei = reinterpret_cast<decltype(g.PixelStorei)>(get("glPixelStorei"));
    g.GetIntegerv = reinterpret_cast<decltype(g.GetIntegerv)>(get("glGetIntegerv"));
    g.IsEnabled = reinterpret_cast<decltype(g.IsEnabled)>(get("glIsEnabled"));
    g.Enable = reinterpret_cast<decltype(g.Enable)>(get("glEnable"));
    g.Disable = reinterpret_cast<decltype(g.Disable)>(get("glDisable"));
    g.ColorMask = reinterpret_cast<decltype(g.ColorMask)>(get("glColorMask"));
    g.BindBuffer = reinterpret_cast<decltype(g.BindBuffer)>(get("glBindBuffer"));
    g.GenFramebuffers = reinterpret_cast<decltype(g.GenFramebuffers)>(get("glGenFramebuffers"));
    g.BindFramebuffer = reinterpret_cast<decltype(g.BindFramebuffer)>(get("glBindFramebuffer"));
    g.FramebufferTexture2D = reinterpret_cast<decltype(g.FramebufferTexture2D)>(get("glFramebufferTexture2D"));
    g.BlitFramebuffer = reinterpret_cast<decltype(g.BlitFramebuffer)>(get("glBlitFramebuffer"));
    g.ActiveTexture = reinterpret_cast<decltype(g.ActiveTexture)>(get("glActiveTexture"));
    g.ReadPixels = reinterpret_cast<decltype(g.ReadPixels)>(get("glReadPixels"));
    return g;
  }();
  if (!gl.GenTextures || !gl.BindTexture || !gl.TexImage2D || !gl.TexParameteri || !gl.PixelStorei ||
      !gl.GetIntegerv || !gl.IsEnabled || !gl.Enable || !gl.Disable || !gl.ColorMask || !gl.BindBuffer ||
      !gl.GenFramebuffers || !gl.BindFramebuffer || !gl.FramebufferTexture2D || !gl.BlitFramebuffer ||
      !gl.ActiveTexture || !gl.ReadPixels) {
    static bool said = false;
    if (!said) fprintf(stderr, "[panel] a GL function is missing; the panel cannot be drawn\n");
    said = true;
    return;
  }
  constexpr GLenum kTexture2D = 0x0DE1, kTextureBinding2D = 0x8069, kRgba8 = 0x8058, kBgra = 0x80E1,
                   kUnsignedByte = 0x1401, kUnpackAlignment = 0x0CF5, kUnpackRowLength = 0x0CF2,
                   kPackAlignment = 0x0D05, kPackRowLength = 0x0D02, kPixelUnpackBuffer = 0x88EC,
                   kPixelUnpackBufferBinding = 0x88EF, kPixelPackBuffer = 0x88EB, kPixelPackBufferBinding = 0x88ED,
                   kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9, kReadFramebufferBinding = 0x8CAA,
                   kDrawFramebufferBinding = 0x8CA6, kColorAttachment0 = 0x8CE0, kScissorTest = 0x0C11,
                   kColorBufferBit = 0x4000, kLinear = 0x2601, kNearest = 0x2600, kTexMinFilter = 0x2801,
                   kTexMagFilter = 0x2800, kColorWritemask = 0x0C23, kFramebufferSrgb = 0x8DB9,
                   kActiveTexture = 0x84E0, kTexture0 = 0x84C0;
  static GLuint tex_small = 0, tex_bg = 0, tex_card = 0, fbo_a = 0, fbo_b = 0;

  GLint old_active = 0, old_tex = 0, old_unpack_buf = 0, old_pack_buf = 0, old_ua = 0, old_ur = 0, old_pa = 0,
        old_pr = 0, old_read = 0, old_draw = 0;
  GLint old_mask[4] = {1, 1, 1, 1};
  gl.GetIntegerv(kActiveTexture, &old_active);
  gl.ActiveTexture(kTexture0);
  gl.GetIntegerv(kTextureBinding2D, &old_tex);
  gl.GetIntegerv(kPixelUnpackBufferBinding, &old_unpack_buf);
  gl.GetIntegerv(kPixelPackBufferBinding, &old_pack_buf);
  gl.GetIntegerv(kUnpackAlignment, &old_ua);
  gl.GetIntegerv(kUnpackRowLength, &old_ur);
  gl.GetIntegerv(kPackAlignment, &old_pa);
  gl.GetIntegerv(kPackRowLength, &old_pr);
  gl.GetIntegerv(kReadFramebufferBinding, &old_read);
  gl.GetIntegerv(kDrawFramebufferBinding, &old_draw);
  gl.GetIntegerv(kColorWritemask, old_mask);
  const bool old_scissor = gl.IsEnabled(kScissorTest) != 0;
  const bool old_srgb = gl.IsEnabled(kFramebufferSrgb) != 0;
  gl.BindBuffer(kPixelUnpackBuffer, 0);
  gl.BindBuffer(kPixelPackBuffer, 0);
  gl.PixelStorei(kUnpackAlignment, 4);
  gl.PixelStorei(kUnpackRowLength, 0);
  gl.PixelStorei(kPackAlignment, 4);
  gl.PixelStorei(kPackRowLength, 0);
  gl.Disable(kScissorTest);
  gl.Disable(kFramebufferSrgb);
  gl.ColorMask(1, 1, 1, 1);
  if (!tex_small) {
    gl.GenTextures(1, &tex_small);
    gl.GenTextures(1, &tex_bg);
    gl.GenTextures(1, &tex_card);
    gl.GenFramebuffers(1, &fbo_a);
    gl.GenFramebuffers(1, &fbo_b);
  }
  auto tex_set = [&](GLuint t, int tw, int th, const void* px, GLint filter) {
    gl.BindTexture(kTexture2D, t);
    gl.TexParameteri(kTexture2D, kTexMinFilter, filter);
    gl.TexParameteri(kTexture2D, kTexMagFilter, filter);
    gl.TexImage2D(kTexture2D, 0, kRgba8, tw, th, 0, kBgra, kUnsignedByte, px);
  };

  bool compose = false;
  if (w != g_w || h != g_h) {
    g_w = w;
    g_h = h;
    g_card_dirty = g_bg_dirty = true;
  }
  if (g_bg_dirty || ++g_frames % 15 == 0) {
    // The town as the game just drew it, an eighth the size, then blurred and dimmed.
    g_sw = std::max(1, w / 8);
    g_sh = std::max(1, h / 8);
    tex_set(tex_small, g_sw, g_sh, nullptr, kLinear);
    gl.BindFramebuffer(kDrawFramebuffer, fbo_a);
    gl.FramebufferTexture2D(kDrawFramebuffer, kColorAttachment0, kTexture2D, tex_small, 0);
    gl.BindFramebuffer(kReadFramebuffer, 0);
    gl.BlitFramebuffer(0, 0, w, h, 0, 0, g_sw, g_sh, kColorBufferBit, kLinear);
    gl.BindFramebuffer(kReadFramebuffer, fbo_a);
    std::vector<uint32_t> up(static_cast<size_t>(g_sw) * g_sh);
    gl.ReadPixels(0, 0, g_sw, g_sh, kBgra, kUnsignedByte, up.data());
    gl.FramebufferTexture2D(kDrawFramebuffer, kColorAttachment0, kTexture2D, 0, 0);
    g_bg.assign(up.size(), 0);
    for (int y = 0; y < g_sh; ++y)  // GL's rows run upwards
      memcpy(&g_bg[static_cast<size_t>(y) * g_sw], &up[static_cast<size_t>(g_sh - 1 - y) * g_sw], g_sw * 4u);
    Box3(g_bg, g_sw, g_sh);
    Box3(g_bg, g_sw, g_sh);
    for (auto& p : g_bg) {
      const unsigned b = (p & 0xff) * 62 / 100, gg = ((p >> 8) & 0xff) * 62 / 100, r = ((p >> 16) & 0xff) * 62 / 100;
      p = 0xff000000u | (r << 16) | (gg << 8) | b;
    }
    tex_set(tex_bg, g_sw, g_sh, g_bg.data(), kLinear);
    g_bg_dirty = false;
    compose = true;
  }
  if (g_card_dirty) {
    RenderCard();
    g_card_dirty = false;
    compose = true;
  }
  if (compose && !g_bg.empty() && !g_card.empty()) {
    const auto px = Compose();
    tex_set(tex_card, g_bw, g_bh, px.data(), kNearest);
  }
  // Rows top first in both textures, GL's y upwards: each copy flips.
  gl.BindFramebuffer(kDrawFramebuffer, 0);
  gl.BindFramebuffer(kReadFramebuffer, fbo_b);
  gl.FramebufferTexture2D(kReadFramebuffer, kColorAttachment0, kTexture2D, tex_bg, 0);
  gl.BlitFramebuffer(0, 0, g_sw, g_sh, 0, h, w, 0, kColorBufferBit, kLinear);
  gl.FramebufferTexture2D(kReadFramebuffer, kColorAttachment0, kTexture2D, tex_card, 0);
  gl.BlitFramebuffer(0, 0, g_bw, g_bh, g_bx, h - g_by, g_bx + g_bw, h - g_by - g_bh, kColorBufferBit, kNearest);
  gl.FramebufferTexture2D(kReadFramebuffer, kColorAttachment0, kTexture2D, 0, 0);

  gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(old_read));
  gl.BindFramebuffer(kDrawFramebuffer, static_cast<GLuint>(old_draw));
  gl.ColorMask(old_mask[0] != 0, old_mask[1] != 0, old_mask[2] != 0, old_mask[3] != 0);
  if (old_scissor) gl.Enable(kScissorTest);
  if (old_srgb) gl.Enable(kFramebufferSrgb);
  gl.PixelStorei(kUnpackAlignment, old_ua);
  gl.PixelStorei(kUnpackRowLength, old_ur);
  gl.PixelStorei(kPackAlignment, old_pa);
  gl.PixelStorei(kPackRowLength, old_pr);
  gl.BindBuffer(kPixelUnpackBuffer, static_cast<GLuint>(old_unpack_buf));
  gl.BindBuffer(kPixelPackBuffer, static_cast<GLuint>(old_pack_buf));
  gl.BindTexture(kTexture2D, static_cast<GLuint>(old_tex));
  gl.ActiveTexture(static_cast<GLenum>(old_active));
}

#else  // no SDL window or not Windows: no panel

bool SettingsPanelOpen() { return false; }
void SettingsPanelToggle() {}
bool SettingsPanelEvent(const void*, int, int) { return false; }
void SettingsPanelDraw(int, int) {}
bool SettingsPanelTakeFontChange() { return false; }
void SettingsPanelClick(int, int) {}
bool SettingsPanelRow(const char*, const char*) { return false; }
bool SaveSetting(const char*, const char* env, const char* value) {
  if (env && value) SetLive(env, value);
  return false;
}

#endif

}  // namespace arc
