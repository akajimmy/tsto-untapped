// xml_src.cpp -- the XML attribute lookup from source (local, 2026-12-06, load step 4; docs\LOAD-ANALYSIS-2026-12-05.md).
//
// The game reads its XML with TinyXML-2. Load 1 (settings and the XML script programs, interpreter 0xe5fbdc) asks
// elements for attributes 11.7 million times; in the sampled load that lookup and what it calls were 29 percent of
// the frame. Most of that was not the work itself but its cost as lifted code: every attribute name visited is a
// call to StrPair::GetStr and a call out to the imported strncmp, and each of those calls goes through the
// recompiler's entry bookkeeping and, for strncmp, the import dispatcher (28 million strncmp calls in one frame).
//
// The game's routines (decompiles in _deps\decomp\xml1):
//
//   0xda31e0  XMLElement::Attribute(element, name, value): for each attribute (first at element +0x60, next at
//             attribute +0x38) take its name with GetStr(attribute +8); stop at the first that is the same pointer
//             as name or compares equal with strncmp(n, name, 0x7fffffff). None: 0. With value == 0 the answer is
//             GetStr(attribute +0x20); otherwise that, only when the value is the same pointer or equal, else 0.
//   0xd9fa8c  StrPair::GetStr(pair): flags at +0 (0x100 "still to finish", 1 entities, 2 newlines, 4 collapse
//             whitespace, 0x200 kept), start at +8, end at +0x10. When 0x100 is set it writes the end 0, decodes
//             in place, and keeps only flag 0x200. Either way the answer is the start.
//
// The rewrite walks the list in host code with the C library's strcmp (strncmp with that length is strcmp for
// equality). A name or value that still has 0x100 set is finished by the game's own GetStr, once, exactly where the
// game would have done it; after that it is a plain string. The answer and every write to the game's memory are the
// game's own.
//
// ARC_SRC_XML: unset or 1 from source; 0 off (no hook: the game's own code); check: both, the answers compared.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kAttribute = 0xda31e0;  // (element, name, value) -> the value text, or 0
constexpr uint64_t kGetStr = 0xd9fa8c;     // (pair) -> the text, finished on first use

struct Stats {
  std::atomic<long> calls{0}, finished{0}, checked{0}, different{0};
};
Stats g_xml;
std::atomic<long> g_xml_last_frame{0};

// The text of a StrPair, finished by the game's own GetStr if it has not been yet.
const char* Text(uint64_t pair) {
  if (Ref<uint32_t>(pair) & 0x100) {
    Bump(g_xml.finished);
    Call(kGetStr, {pair});
  }
  return reinterpret_cast<const char*>(Ref<uint64_t>(pair + 8));
}

bool Same(const char* a, const char* b) { return a == b || std::strcmp(a, b) == 0; }

// XMLElement::Attribute, as the game's 0xda31e0 does it.
uint64_t Attribute(uint64_t element, const char* name, const char* value) {
  for (uint64_t a = Ref<uint64_t>(element + 0x60); a; a = Ref<uint64_t>(a + 0x38)) {
    if (!Same(Text(a + 8), name)) continue;
    const char* v = Text(a + 0x20);
    if (value && !Same(v, value)) return 0;
    return Addr(v);
  }
  return 0;
}

bool CheckMode() {
  static const bool check = SettingIs("ARC_SRC_XML", 'c');
  return check;
}

void AttributeHook(Hooked& h) {
  Bump(g_xml.calls);
  const uint64_t element = h.X(0);
  const char* name = reinterpret_cast<const char*>(h.X(1));
  const char* value = reinterpret_cast<const char*>(h.X(2));
  const uint64_t mine = Attribute(element, name, value);
  if (CheckMode()) {
    h.Original();
    g_xml.checked.fetch_add(1, std::memory_order_relaxed);
    if (h.X(0) != mine) {
      const long n = g_xml.different.fetch_add(1, std::memory_order_relaxed);
      if (n < 20)
        Log("[xml-src] DIFFERENT: element %#llx name \"%.40s\": game %#llx, source %#llx\n",
            static_cast<unsigned long long>(element), name, static_cast<unsigned long long>(h.X(0)),
            static_cast<unsigned long long>(mine));
    }
  } else {
    h.SetX(0, mine);
  }
  g_xml_last_frame.store(FrameNumber(), std::memory_order_relaxed);
}

// ---- the attribute helpers (2026-12-06 night, load step 9) ------------------------------------------------------------
// The game reads an attribute into a typed value through three helpers, called about 10 million times in load 1 alone
// (the script interpreter 0xe5fbdc asks every Attribute element for a dozen of them) and throughout the other loads:
//
//   0xe74adc(element, name, string* out, default)  string. Found: unless the substitution check 0xe754a8 takes it,
//            out = the value (string assign 0x6eed04); returns 1. Not found: out = default (cleared when default is
//            "", left alone when out already holds that very pointer); returns 0.
//   0xe7533c(element, name, bool* out, default)    *out = default; a value starting with "_" goes through 0xe754a8
//            first; then 0xe76594: 0 F N f n false, 1 T t y true, anything else leaves *out; returns whether it parsed.
//   0xe770d8(element, name, id* out, id* default, flags)  id of the text (0x13d39a4(text, length), or with flags bit
//            0 0x13d3a50(text)); not found: *out = *default, returns 0.
//
// 0xe754a8 returns false at once unless the value starts with "_" (its third argument is 0 from all three helpers),
// so a value starting with "_" is handed to the game's helper unchanged and everything else is done here. The game's
// string (24 bytes): text pointer +0; when it points at +9 the text is stored inline and its length is the signed byte
// at +8, otherwise +8 is the end pointer. An assign that fits in the current length is done in place exactly as 0x6eed04
// does it (copy, move the terminator, set the length); a longer one calls 0x6eed04, which may allocate.
// ARC_SRC_XML_HELPERS: unset or 1 on, 0 off, check (both; results compared).

constexpr uint64_t kGetString = 0xe74adc, kGetBool = 0xe7533c, kGetId = 0xe770d8;
constexpr uint64_t kAssign = 0x6eed04;       // (string*, begin, end)
constexpr uint64_t kIdOf = 0x13d39a4;        // (text, length) -> id, in the global table *0x1ae0258
constexpr uint64_t kIdOfFlag = 0x13d3a50;    // (text) -> id
constexpr uint64_t kIdTable = 0x1ae0258;

int HelperMode() {
  static const int mode = SettingOff("ARC_SRC_XML_HELPERS") ? 0 : SettingIs("ARC_SRC_XML_HELPERS", 'c') ? 2 : 1;
  return mode;
}

struct HelperStats {
  std::atomic<long> strings{0}, bools{0}, ids{0}, to_game{0}, checked{0}, different{0};
};
HelperStats g_helpers;

struct GameString {
  uint64_t at;
  bool Inline() const { return Ref<uint64_t>(at) == at + 9; }
  const char* Begin() const { return reinterpret_cast<const char*>(Ref<uint64_t>(at)); }
  size_t Length() const {
    return Inline() ? static_cast<size_t>(static_cast<int64_t>(Ref<int8_t>(at + 8)))
                    : static_cast<size_t>(Ref<uint64_t>(at + 8) - Ref<uint64_t>(at));
  }
  std::string_view View() const { return std::string_view(Begin(), Length()); }
};

void Assign(uint64_t out, const char* src, size_t n) {
  const GameString s{out};
  const size_t cur = s.Length();
  if (n > cur) {
    Call(kAssign, {out, Addr(src), Addr(src) + n});
    return;
  }
  char* p = reinterpret_cast<char*>(Ref<uint64_t>(out));
  const bool small = s.Inline();
  char* old_end = small ? p + cur : reinterpret_cast<char*>(Ref<uint64_t>(out + 8));
  std::memmove(p, src, n);
  char* new_end = p + n;
  if (new_end == old_end) return;
  std::memmove(new_end, old_end, 1);  // the terminator
  if (small) Ref<int8_t>(out + 8) = static_cast<int8_t>(n);
  else Ref<uint64_t>(out + 8) = Addr(new_end);
}

// What the string helper does to "out" when the attribute is missing.
void Default(uint64_t out, const char* def) {
  if (!def || Ref<uint64_t>(out) == Addr(def)) return;
  if (*def) {
    Call(kAssign, {out, Addr(def), Addr(def) + std::strlen(def)});
    return;
  }
  char* p = reinterpret_cast<char*>(Ref<uint64_t>(out));
  const bool small = Ref<uint64_t>(out) == out + 9;
  char* end = small ? p + Ref<int8_t>(out + 8) : reinterpret_cast<char*>(Ref<uint64_t>(out + 8));
  if (p == end) return;
  *p = 0;
  if (small) Ref<int8_t>(out + 8) = 0;
  else Ref<uint64_t>(out + 8) = Addr(p);
}

// Census of the values handed to the game (they start with "_" and go through the substitution check 0xe754a8, which
// may build a whole attribute set with the script interpreter): how many, how many distinct, the most repeated.
std::mutex g_census_lock;
std::unordered_map<std::string, long> g_underscore;

void CountUnderscore(const char* v) {
  Bump(g_helpers.to_game);
  std::lock_guard<std::mutex> g(g_census_lock);
  ++g_underscore[v];
}

void ReportUnderscore() {
  std::lock_guard<std::mutex> g(g_census_lock);
  std::vector<std::pair<long, std::string>> top;
  for (const auto& kv : g_underscore) top.emplace_back(kv.second, kv.first);
  std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  Log("[xml-src] values starting with _: %ld, %zu distinct\n", g_helpers.to_game.load(), g_underscore.size());
  for (size_t i = 0; i < top.size() && i < 12; ++i)
    Log("[xml-src]   %6ld x \"%.70s\"\n", top[i].first, top[i].second.c_str());
}

void Differ(const char* what, const char* name) {
  const long n = g_helpers.different.fetch_add(1, std::memory_order_relaxed);
  if (n < 20) Log("[xml-src] DIFFERENT: %s \"%.40s\"\n", what, name);
}

void GetStringHook(Hooked& h) {
  const uint64_t element = h.X(0), out = h.X(2);
  const char* name = reinterpret_cast<const char*>(h.X(1));
  const char* def = reinterpret_cast<const char*>(h.X(3));
  const char* v = reinterpret_cast<const char*>(Attribute(element, name, nullptr));
  if (v && *v == '_') {
    CountUnderscore(v);
    return h.Original();
  }
  Bump(g_helpers.strings);
  uint64_t r;
  if (v) {
    Assign(out, v, std::strlen(v));
    r = 1;
  } else {
    Default(out, def);
    r = 0;
  }
  if (HelperMode() == 2) {
    const std::string mine(GameString{out}.View());
    h.Original();
    g_helpers.checked.fetch_add(1, std::memory_order_relaxed);
    if ((h.X(0) & 1) != r || GameString{out}.View() != mine) Differ("string", name);
    return;
  }
  h.SetX(0, r);
}

// 0xe76594: the first character decides.
uint64_t ParseBool(const char* v, uint8_t* out) {
  if (!v) return 0;
  switch (*v) {
    case '0': case 'F': case 'N': case 'f': case 'n': *out = 0; return 1;
    case '1': case 'T': case 't': case 'y': *out = 1; return 1;
    default: return 0;
  }
}

void GetBoolHook(Hooked& h) {
  const uint64_t element = h.X(0);
  const char* name = reinterpret_cast<const char*>(h.X(1));
  uint8_t* out = reinterpret_cast<uint8_t*>(h.X(2));
  const uint8_t def = static_cast<uint8_t>(h.X(3) & 1);
  const char* v = reinterpret_cast<const char*>(Attribute(element, name, nullptr));
  if (v && *v == '_') {
    CountUnderscore(v);
    return h.Original();
  }
  Bump(g_helpers.bools);
  *out = def;
  const uint64_t r = ParseBool(v, out);
  if (HelperMode() == 2) {
    const uint8_t mine = *out;
    h.Original();
    g_helpers.checked.fetch_add(1, std::memory_order_relaxed);
    if ((h.X(0) & 1) != r || *out != mine) Differ("bool", name);
    return;
  }
  h.SetX(0, r);
}

void GetIdHook(Hooked& h) {
  const uint64_t element = h.X(0);
  const char* name = reinterpret_cast<const char*>(h.X(1));
  uint64_t* out = reinterpret_cast<uint64_t*>(h.X(2));
  const uint64_t* def = reinterpret_cast<const uint64_t*>(h.X(3));
  const uint64_t flags = h.X(4);
  const char* v = reinterpret_cast<const char*>(Attribute(element, name, nullptr));
  if (v && *v == '_') {
    CountUnderscore(v);
    return h.Original();
  }
  Bump(g_helpers.ids);
  uint64_t r = 0, id = 0;
  if (!v) {
    id = *def;
  } else {
    r = 1;
    if (flags & 1) {
      id = Call(kIdOfFlag, {Addr(v)}).x0;
    } else {
      const size_t n = std::strlen(v);
      if (!InternKnown(Ref<uint64_t>(At(kIdTable)), v, n, &id)) id = Call(kIdOf, {Addr(v), n}).x0;
    }
  }
  *out = id;
  if (HelperMode() == 2) {
    h.Original();
    g_helpers.checked.fetch_add(1, std::memory_order_relaxed);
    if ((h.X(0) & 1) != r || *out != id) Differ("id", name);
    return;
  }
  h.SetX(0, r);
}

// ---- load step 10: the substitution check 0xe754a8, its answer reused within one frame ----------------------------
//
// 0xe754a8(value, out, flags) (decompile _deps\decomp\load2): a value "__File:Section:Key__" is first looked up in two
// override maps, else split on ':' and answered from the attribute set of File.xml / Section, which 0xe5fa38 builds with
// the interpreter 0xe5fbdc. The game keeps a built set only when its section says cache="true"; otherwise every call
// rebuilds the whole set (the MiniEvents hub texts: about 900 builds each per load, 90 percent of the longest load
// frame). A set can hold formulas, local times, localised text and the player id, so an answer is not kept across
// frames; within one frame those do not change, and the same value gets the same answer. Only "__...__" values with
// exactly two ':' are reused; "_[...]_" (0xe2dab8) and flagged calls always go to the game.
// ARC_SRC_SUBST: default on, 0 off, check (the game asked every time, compared with the kept answer).

constexpr uint64_t kSubst = 0xe754a8;

int SubstMode() {
  static const int mode = SettingOff("ARC_SRC_SUBST") ? 0 : SettingIs("ARC_SRC_SUBST", 'c') ? 2 : 1;
  return mode;
}

struct SubstAnswer {
  uint64_t result;
  std::string text;  // what "out" held after the game's call
};

struct SubstStats {
  std::atomic<long> calls{0}, reused{0}, asked{0}, other{0}, not_kept{0}, checked{0}, different{0};
};
SubstStats g_subst;
std::mutex g_subst_lock;
long g_subst_frame = -1;
std::unordered_map<std::string, SubstAnswer> g_subst_answers;

bool Reusable(const char* v, size_t n) {
  if (n < 6 || v[0] != '_' || v[1] != '_' || v[n - 2] != '_' || v[n - 1] != '_') return false;
  return std::count(v, v + n, ':') == 2;
}

// ---- load step 11: a section built once a frame (2026-12-16) ------------------------------------------------------
//
// Step 10 keeps answers, but most values are asked once a frame: LandBlockCosts:Row1, Row5, Row9 ... each built the
// whole section (0xe5fa38), read one key of it (0xe624b0) and destroyed it (method 1, 0xe5f390). So the built section
// (BGAttributes) is kept until the frame ends: the game's new, empty one stays empty, and its key is read from the kept
// one. What a section holds may depend on the clock or the player, as in step 10, so nothing is used past the frame.
// A section the game keeps itself (cache=true, +0x50) is left to it.
// ARC_SRC_SECTION: default on, 0 off, check (the game builds every one; its answer is compared with the kept one's).

constexpr uint64_t kBuildSection = 0xe5fa38;   // (section, file name, section name, 0)
constexpr uint64_t kSectionValue = 0xe624b0;   // (section, key, default) -> text
constexpr uint64_t kDeleteSection = 0xe5f390;  // (section): its destructor, through the vtable

int SectionMode() {
  static const int mode = SettingOff("ARC_SRC_SECTION") ? 0 : SettingIs("ARC_SRC_SECTION", 'c') ? 2 : 1;
  return mode;
}

struct SectionCall {  // one running 0xe754a8; they nest while a section is built
  SectionCall* outer;
  int step = 0;             // 0 nothing built yet, 1 building, 2 done
  uint64_t fresh = 0;       // the section the game made
  uint64_t kept = 0;        // the one to read from
  bool keep = false;        // fresh itself is now kept: the game must not destroy it
};
thread_local SectionCall* t_section = nullptr;
// Each thread its own, destroyed at its first substitution in a later frame.
thread_local std::unordered_map<std::string, uint64_t> g_sections;
thread_local long g_sections_frame = -1;
struct SectionStats {
  std::atomic<long> built{0}, reused{0}, checked{0}, different{0};
};
SectionStats g_section_stats;

void DropSections() {
  if (g_sections.empty()) return;
  std::unordered_map<std::string, uint64_t> old;
  old.swap(g_sections);
  for (const auto& s : old) Call(kDeleteSection, {s.second});
}

// ARC_TRACE_SECTIONS=1: the sections built outside a substitution, how often each and the time they took (with what
// they include), at the end of a load.
std::mutex g_others_lock;
std::unordered_map<std::string, std::pair<long, double>> g_others;
void TraceSection(Hooked& h) {
  std::string key(GameString{h.X(1)}.View());
  key += '|';
  key += GameString{h.X(2)}.View();
  const auto t0 = std::chrono::steady_clock::now();
  h.Original();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::lock_guard<std::mutex> g(g_others_lock);
  auto& o = g_others[key];
  ++o.first, o.second += ms;
}
void ReportSections() {
  std::lock_guard<std::mutex> g(g_others_lock);
  if (g_others.empty()) return;
  std::vector<std::pair<std::string, std::pair<long, double>>> v(g_others.begin(), g_others.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.second > b.second.second; });
  long n = 0;
  double ms = 0;
  for (const auto& e : v) n += e.second.first, ms += e.second.second;
  Log("[xml-src] other sections: %ld built, %zu different, %.0f ms\n", n, v.size(), ms);
  for (size_t i = 0; i < v.size() && i < 25; ++i)
    Log("[xml-src]   %5ld x %7.1f ms  %.90s\n", v[i].second.first, v[i].second.second, v[i].first.c_str());
}

void BuildSectionHook(Hooked& h) {
  SectionCall* const c = t_section;
  static const bool trace = SettingIs("ARC_TRACE_SECTIONS", '1');
  if (!c || c->step != 0) return trace ? TraceSection(h) : h.Original();
  const uint64_t fresh = h.X(0);
  std::string key(GameString{h.X(1)}.View());
  key += '|';
  key += GameString{h.X(2)}.View();
  const auto it = g_sections.find(key);
  if (it != g_sections.end()) {
    c->kept = it->second;
    if (SectionMode() == 1) {
      c->fresh = fresh;
      c->step = 2;
      Bump(g_section_stats.reused);
      h.SetX(0, 1);  // (the caller does not look at it)
      return;
    }
  }
  c->step = 1;
  h.Original();
  c->fresh = fresh;
  c->step = 2;
  if (c->kept) return;
  Bump(g_section_stats.built);
  if (!Ref<uint8_t>(fresh + 0x50)) c->keep = g_sections.emplace(std::move(key), fresh).second;
}

void SectionValueHook(Hooked& h) {
  SectionCall* const c = t_section;
  if (!c || c->step != 2 || !c->kept || h.X(0) != c->fresh) return h.Original();
  if (SectionMode() == 1) {
    h.SetX(0, c->kept);
    return h.Original();
  }
  const uint64_t key = h.X(1), none = h.X(2);
  h.Original();
  const char* const game = reinterpret_cast<const char*>(h.X(0));
  const char* const kept = reinterpret_cast<const char*>(Call(kSectionValue, {c->kept, key, none}).x0);
  g_section_stats.checked.fetch_add(1, std::memory_order_relaxed);
  if (std::strcmp(game, kept) != 0 && g_section_stats.different.fetch_add(1, std::memory_order_relaxed) < 20)
    Log("[xml-src] DIFFERENT: section value %.60s: game \"%.60s\", kept \"%.60s\"\n", reinterpret_cast<const char*>(none), game, kept);
}

void DeleteSectionHook(Hooked& h) {
  const SectionCall* const c = t_section;
  if (c && c->step == 2 && c->keep && h.X(0) == c->fresh) return;
  h.Original();
}

// The game's own substitution, with the sections kept around it.
void AskGame(Hooked& h) {
  if (!SectionMode()) return h.Original();
  if (!t_section && g_sections_frame != FrameNumber()) {
    DropSections();
    g_sections_frame = FrameNumber();
  }
  SectionCall c{t_section};
  t_section = &c;
  h.Original();
  t_section = c.outer;
}

void SubstHook(Hooked& h) {
  const char* v = reinterpret_cast<const char*>(h.X(0));
  const uint64_t out = h.X(1), flags = h.X(2);
  Bump(g_subst.calls);
  if (!v || (flags & 1) || *v != '_') return h.Original();
  const size_t n = std::strlen(v);
  if (!Reusable(v, n)) {
    Bump(g_subst.other);
    return h.Original();
  }
  const std::string key(v, n);
  const long frame = FrameNumber();
  bool have = false;
  SubstAnswer kept;
  {
    std::lock_guard<std::mutex> g(g_subst_lock);
    if (g_subst_frame != frame) {
      g_subst_answers.clear();
      g_subst_frame = frame;
    }
    const auto it = g_subst_answers.find(key);
    if (it != g_subst_answers.end()) {
      have = true;
      kept = it->second;
    }
  }
  if (have && SubstMode() == 1) {
    Assign(out, kept.text.data(), kept.text.size());
    h.SetX(0, kept.result);
    Bump(g_subst.reused);
    return;
  }
  AskGame(h);
  const uint64_t r = h.X(0) & 1;
  const std::string text(GameString{out}.View());
  if (have) {
    g_subst.checked.fetch_add(1, std::memory_order_relaxed);
    if (r != kept.result || text != kept.text) {
      const long d = g_subst.different.fetch_add(1, std::memory_order_relaxed);
      if (d < 20)
        Log("[xml-src] DIFFERENT: substitution \"%.60s\": game %llu \"%.40s\", kept %llu \"%.40s\"\n", key.c_str(),
            static_cast<unsigned long long>(r), text.c_str(), static_cast<unsigned long long>(kept.result),
            kept.text.c_str());
    }
    return;
  }
  Bump(g_subst.asked);
  // The game always writes "out" on this path except when the value did not split into three parts (then it returns
  // false and leaves "out" alone); keep only answers that show the write: true, or "out" now holding the value.
  if (!r && text != key) {
    Bump(g_subst.not_kept);
    return;
  }
  std::lock_guard<std::mutex> g(g_subst_lock);
  if (g_subst_frame == frame) g_subst_answers.emplace(key, SubstAnswer{r, text});
}

}  // namespace

// Totals once the lookups have gone quiet for a second (the end of a load), so every run reports them.
void XmlFrame() {
  static long reported = -1;
  const long calls = g_xml.calls.load();
  if (calls != reported && FrameNumber() - g_xml_last_frame.load() > 60) {
    Log("[xml-src] %ld attribute lookups from source; %ld names or values finished by the game's GetStr\n", calls,
        g_xml.finished.load());
    if (CheckMode())
      Log("[xml-src] check: %ld answers compared with the game's, %ld different\n", g_xml.checked.load(),
          g_xml.different.load());
    if (HelperMode())
      Log("[xml-src] helpers: %ld strings, %ld bools, %ld ids from source, %ld handed to the game (value starts "
          "with _)\n",
          g_helpers.strings.load(), g_helpers.bools.load(), g_helpers.ids.load(), g_helpers.to_game.load());
    if (HelperMode()) ReportUnderscore();
    if (HelperMode() == 2)
      Log("[xml-src] helpers check: %ld compared with the game's, %ld different\n", g_helpers.checked.load(),
          g_helpers.different.load());
    if (SubstMode())
      Log("[xml-src] substitutions: %ld calls; %ld reused within their frame, %ld asked of the game, %ld other forms, "
          "%ld not kept\n",
          g_subst.calls.load(), g_subst.reused.load(), g_subst.asked.load(), g_subst.other.load(),
          g_subst.not_kept.load());
    ReportSections();
    if (SubstMode() && SectionMode())
      Log("[xml-src] sections: %ld built, %ld reused within their frame; check: %ld compared, %ld different\n",
          g_section_stats.built.load(), g_section_stats.reused.load(), g_section_stats.checked.load(),
          g_section_stats.different.load());
    if (SubstMode() == 2)
      Log("[xml-src] substitutions check: %ld compared with the game's, %ld different\n", g_subst.checked.load(),
          g_subst.different.load());
    reported = calls;
  }
}

void InstallXml() {
  if (SubstMode()) {
    Log("[xml-src] substitutions: reused within a frame%s\n", SubstMode() == 2 ? ", checked against the game's" : "");
    Hook(kSubst, SubstHook);
    if (SectionMode()) {
      Log("[xml-src] sections: built once a frame%s\n", SectionMode() == 2 ? ", checked against the game's" : "");
      Hook(kBuildSection, BuildSectionHook);
      Hook(kSectionValue, SectionValueHook);
      Hook(kDeleteSection, DeleteSectionHook);
    }
  } else {
    Log("[xml-src] substitutions: the game's own every time (ARC_SRC_SUBST=0)\n");
  }
  if (SettingOff("ARC_SRC_XML")) {
    Log("[xml-src] attribute lookup: the game's own (ARC_SRC_XML=0)\n");
    return;
  }
  Log("[xml-src] attribute lookup: from source%s\n", CheckMode() ? ", checked against the game's" : "");
  Hook(kAttribute, AttributeHook);
  if (HelperMode()) {
    Log("[xml-src] attribute helpers: from source%s\n", HelperMode() == 2 ? ", checked against the game's" : "");
    Hook(kGetString, GetStringHook);
    Hook(kGetBool, GetBoolHook);
    Hook(kGetId, GetIdHook);
  }
}

}  // namespace mods::detail
