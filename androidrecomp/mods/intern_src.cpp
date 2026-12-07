// intern_src.cpp -- the game's string-to-id table answered from a host hash map (local, 2026-12-06, load step 5).
//
// The game gives each distinct name (XML attribute values, script symbols, type names) a number, its id, through
// 0x13cbf90(table, text, length, flags) (decompile _deps\decomp\xml1; wrappers 0x13cbd68 and 0x13cc264):
//
//   empty text      -> the id kept at *0x1abcab0 (the empty string's).
//   otherwise       hash the text (0x14add60, seed 0x21453453), take the table's lock (table[0xc], 0x13e4c7c), look
//                   in the tree at table +0x28 (root +0x18 within it; node: text +0x20, length +0x28, hash +0x30,
//                   id +0x38; order hash, then length, then bytes) with 0x13cc80c.
//   found           -> the node's id.
//   not found       insert a node (0x13cc938); unless flags bit 0 is set, copy the text and a 0 into the table's
//                   arena (64 KB calloc blocks, list at table[0xd..0xf], current block table[0x10], next free
//                   table[0x11]); push the text's address on the vector table[0..2]; the id is its index there.
//
// So an id is an index into the vector at table +0, and the table only grows. In load 1 the search was 20 percent
// of the frame (a tree of tens of thousands of names, each step a lifted call, under a lock).
//
// The change (ARC_SRC_INTERN, default on; 0 off; check: both, compared): a host hash map from (table, text) to id.
// A text seen before is answered from the map, after checking that the id is still inside the table's vector (a
// table freed and another made at its address would fail it). A text not in the map goes to the game's own routine,
// which does the insert exactly as before, and its answer is remembered. The game's table is never written here.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kIntern = 0x13cbf90;  // (table, text, length, flags) -> id

struct Table {
  std::deque<std::string> texts;  // the map's keys point into these
  std::unordered_map<std::string_view, uint64_t> ids;
};

std::mutex g_lock;
std::unordered_map<uint64_t, Table> g_tables;
struct Stats {
  std::atomic<long> calls{0}, hits{0}, asked{0}, stale{0}, checked{0}, different{0};
};
Stats g_in;
std::atomic<long> g_last_frame{0};

bool CheckMode() {
  static const bool check = SettingIs("ARC_SRC_INTERN", 'c');
  return check;
}

// The id is still an index of the table's vector (begin at +0, end at +8).
bool StillInTable(uint64_t table, uint64_t id) {
  const uint64_t b = Ref<uint64_t>(table), e = Ref<uint64_t>(table + 8);
  return b && e >= b && id < (e - b) / 8;
}

void InternHook(Hooked& h) {
  const uint64_t table = h.X(0);
  const char* text = reinterpret_cast<const char*>(h.X(1));
  const uint64_t length = h.X(2);
  Bump(g_in.calls);
  g_last_frame.store(FrameNumber(), std::memory_order_relaxed);
  if (!length || !text || !*text) return h.Original();  // the empty string: the game's answer
  const std::string_view key(text, length);

  bool have = false;
  uint64_t id = 0;
  {
    std::lock_guard<std::mutex> g(g_lock);
    Table& t = g_tables[table];
    const auto it = t.ids.find(key);
    if (it != t.ids.end()) {
      if (StillInTable(table, it->second)) {
        have = true;
        id = it->second;
      } else {
        g_in.stale.fetch_add(1, std::memory_order_relaxed);
        t.ids.clear();  // the table is not the one these ids came from
        t.texts.clear();
      }
    }
  }
  if (have && !CheckMode()) {
    Bump(g_in.hits);
    h.SetX(0, id);
    return;
  }
  h.Original();
  const uint64_t game_id = h.X(0);
  if (have) {
    g_in.checked.fetch_add(1, std::memory_order_relaxed);
    if (game_id != id) {
      const long n = g_in.different.fetch_add(1, std::memory_order_relaxed);
      if (n < 20)
        Log("[intern-src] DIFFERENT: \"%.40s\": game %llu, map %llu\n", std::string(key).c_str(),
            static_cast<unsigned long long>(game_id), static_cast<unsigned long long>(id));
    }
    return;
  }
  Bump(g_in.asked);
  std::lock_guard<std::mutex> g(g_lock);
  Table& t = g_tables[table];
  t.texts.emplace_back(key);
  t.ids.emplace(std::string_view(t.texts.back()), game_id);
}

}  // namespace

// For other host code (xml_src.cpp's attribute helpers): the id of a text already in the map, without going through
// the game's wrappers. False when the map is off or in check mode, the text is new, empty, or its id is stale; the
// caller then asks the game.
bool InternKnown(uint64_t table, const char* text, size_t length, uint64_t* id) {
  static const bool usable = !SettingOff("ARC_SRC_INTERN") && !CheckMode();
  if (!usable || !table || !text || !length || !*text) return false;
  std::lock_guard<std::mutex> g(g_lock);
  const auto t = g_tables.find(table);
  if (t == g_tables.end()) return false;
  const auto it = t->second.ids.find(std::string_view(text, length));
  if (it == t->second.ids.end() || !StillInTable(table, it->second)) return false;
  *id = it->second;
  Bump(g_in.calls);
  Bump(g_in.hits);
  return true;
}

void InternFrame() {
  // At the end of a load (quiet for 60 frames), and otherwise every 300 frames: in town the game keeps asking for
  // ids, so a quiet spell may never come.
  static long reported = -1, reported_at = 0;
  const long calls = g_in.calls.load();
  const long now = FrameNumber();
  if (calls != reported && (now - g_last_frame.load() > 60 || now - reported_at >= 300)) {
    reported_at = now;
    size_t texts = 0;
    {
      std::lock_guard<std::mutex> g(g_lock);
      for (const auto& kv : g_tables) texts += kv.second.ids.size();
    }
    Log("[intern-src] %ld lookups: %ld answered from the map, %ld asked of the game; %zu texts in %zu tables, %ld "
        "stale\n",
        calls, g_in.hits.load(), g_in.asked.load(), texts, g_tables.size(), g_in.stale.load());
    if (CheckMode())
      Log("[intern-src] check: %ld answers compared with the game's, %ld different\n", g_in.checked.load(),
          g_in.different.load());
    reported = calls;
  }
}

void InstallIntern() {
  if (SettingOff("ARC_SRC_INTERN")) {
    Log("[intern-src] string ids: the game's own (ARC_SRC_INTERN=0)\n");
    return;
  }
  Log("[intern-src] string ids: from a host map%s\n", CheckMode() ? ", checked against the game's" : "");
  Hook(kIntern, InternHook);
}

}  // namespace mods::detail
