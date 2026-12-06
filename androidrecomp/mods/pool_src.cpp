// pool_src.cpp -- the game's two shared requirement pools, rewritten as readable C++ with a lookup table in place of
// the walk (local, 2026-12-05). While jobs and quests load, every requirement they name is handed to one of two
// routines that keep a single shared copy of each distinct requirement:
//
//   0xec92b0  shared(requirement)   pool at global 0x1aedca8, duplicates at global 0x1aedca0   (jobs)
//   0xf905c4  shared(requirement)   pool at global 0x1af26e8, duplicates at global 0x1af26e0   (quests)
//
// Both do the same: walk the pool from the start asking the new requirement "are you equal to this one" (its virtual
// method +0x80); at the first yes, put the new one on the duplicates list, count one more use of the pooled one
// (int at +8) and return the pooled one; with no yes, append the new one to the pool, count a use and return it.
// With thousands of requirements the walk made 32 and 27 million comparisons in a town load, half of two of its
// longest frames (docs\LOAD-ANALYSIS-2026-12-05.md).
//
// Here the walk is replaced by a table beside the pool: pool entries by the values every equality routine compares
// first (the type number from method +0x50, the two 8-byte fields at +0x10 and +0x18, the three bytes at +0x20 to
// +0x22, the 8-byte field at +0x28). A new requirement is compared, with the game's own equality method, only with the entries that share
// those values, in pool order, so the first equal one is the one the walk would have found. A requirement whose
// equality routine is not one of the four read so far is compared with every entry of its type number instead.
// The table is checked against the pool on every call and rebuilt when anything else changed the pool.
//
// ARC_SRC_POOL: unset or 1, these run in place of the game's. 0, the game's own run. check: the table's answer is
// worked out first, then the game's own routine runs, and the two are compared ("[pool-src]").

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kNew = 0x19bdd80;          // operator new(size)                    (import stub)
constexpr uint64_t kDeleteArray = 0x19bdd50;  // operator delete[](p)                  (import stub)
constexpr uint64_t kAllocate = 0x12cbbb0;     // (bytes, 0, 0, 0, 0, 0) -> block: the game's array allocation
// The equality routines read so far: all compare the type number, +0x10, +0x18, the bytes +0x20 to +0x22 and +0x28.
constexpr uint64_t kKnownEquality[] = {0xfc77f4, 0x10d58f0, 0x11b4f9c, 0x11c2e3c};

struct Vec {  // the game's vector: three pointers
  uint64_t begin, end, cap;
};

struct Key {
  uint64_t type, a, b, bytes, c;
  bool operator==(const Key& o) const { return type == o.type && a == o.a && b == o.b && bytes == o.bytes && c == o.c; }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    uint64_t h = k.type * 0x9E3779B97F4A7C15ull;
    h = (h ^ k.a) * 0x9E3779B97F4A7C15ull;
    h = (h ^ k.b) * 0x9E3779B97F4A7C15ull;
    h = (h ^ k.bytes) * 0x9E3779B97F4A7C15ull;
    h = (h ^ k.c) * 0x9E3779B97F4A7C15ull;
    return static_cast<size_t>(h ^ (h >> 29));
  }
};

struct Stats {
  long calls = 0, found = 0, added = 0, compared = 0, rebuilt = 0, unknown_equality = 0, different = 0;
  size_t largest_bucket = 0;
};

struct Pool {
  const char* name;
  uint64_t routine, pool_global, duplicates_global;
  std::unordered_map<Key, std::vector<uint32_t>, KeyHash> exact;  // entries whose equality routine is known
  std::unordered_map<uint64_t, std::vector<uint32_t>> by_type;    // every entry, by type number
  uint64_t indexed = 0;    // how many pool entries are in the tables
  uint64_t last_entry = 0; // the pool entry at indexed - 1, to notice a pool changed by other code
  Stats stats;
};

constexpr uint64_t kSharedJobs = 0xec92b0;    // shared(requirement), jobs
constexpr uint64_t kSharedQuests = 0xf905c4;  // shared(requirement), quests
Pool g_pools[2] = {{"jobs", kSharedJobs, 0x1aedca8, 0x1aedca0}, {"quests", kSharedQuests, 0x1af26e8, 0x1af26e0}};

uint64_t TypeNumber(uint64_t requirement) {
  return static_cast<uint32_t>(CallAt(Ref<uint64_t>(Ref<uint64_t>(requirement) + 0x50), {requirement}).x0);
}
bool KnownEquality(uint64_t requirement) {
  const uint64_t fn = Ref<uint64_t>(Ref<uint64_t>(requirement) + 0x80);
  for (uint64_t known : kKnownEquality)
    if (fn == At(known)) return true;
  return false;
}
Key KeyOf(uint64_t requirement, uint64_t type) {
  return Key{type, Ref<uint64_t>(requirement + 0x10), Ref<uint64_t>(requirement + 0x18),
             Ref<uint32_t>(requirement + 0x20) & 0xFFFFFFu, Ref<uint64_t>(requirement + 0x28)};
}
bool Equal(uint64_t requirement, uint64_t other) {
  return (CallAt(Ref<uint64_t>(Ref<uint64_t>(requirement) + 0x80), {requirement, other}).x0 & 1) != 0;
}

// Bring the tables in line with the pool: add entries appended since the last call; start again when the pool is
// not the one that was indexed (shorter, or its last indexed entry is another object).
void Sync(Pool& p, const Vec& pool) {
  const uint64_t count = (pool.end - pool.begin) / 8;
  const bool same = p.indexed <= count && (p.indexed == 0 || Ref<uint64_t>(pool.begin + (p.indexed - 1) * 8) == p.last_entry);
  if (!same) {
    p.exact.clear();
    p.by_type.clear();
    p.indexed = 0;
    ++p.stats.rebuilt;
  }
  for (; p.indexed < count; ++p.indexed) {
    const uint64_t entry = Ref<uint64_t>(pool.begin + p.indexed * 8);
    const uint64_t type = TypeNumber(entry);
    const uint32_t index = static_cast<uint32_t>(p.indexed);
    p.by_type[type].push_back(index);
    if (KnownEquality(entry)) p.exact[KeyOf(entry, type)].push_back(index);
    p.last_entry = entry;
  }
}

// The pool entry equal to this requirement that comes first in the pool, or 0.
uint64_t Find(Pool& p, const Vec& pool, uint64_t requirement) {
  const uint64_t type = TypeNumber(requirement);
  const std::vector<uint32_t>* bucket = nullptr;
  if (KnownEquality(requirement)) {
    const auto it = p.exact.find(KeyOf(requirement, type));
    if (it != p.exact.end()) bucket = &it->second;
  } else {
    ++p.stats.unknown_equality;
    const auto it = p.by_type.find(type);
    if (it != p.by_type.end()) bucket = &it->second;
  }
  if (!bucket) return 0;
  if (bucket->size() > p.stats.largest_bucket) p.stats.largest_bucket = bucket->size();
  for (uint32_t index : *bucket) {
    const uint64_t entry = Ref<uint64_t>(pool.begin + static_cast<uint64_t>(index) * 8);
    ++p.stats.compared;
    if (Equal(requirement, entry)) return entry;
  }
  return 0;
}

// The game's vector append: room doubles (one entry when empty), from the game's array allocator.
void Append(uint64_t vector, uint64_t value) {
  Vec& v = Ref<Vec>(vector);
  if (v.end < v.cap) {
    Ref<uint64_t>(v.end) = value;
    v.end += 8;
    return;
  }
  const uint64_t bytes = v.end - v.begin;
  const uint64_t room = bytes ? bytes >> 2 : 1;  // entries: twice the count
  const uint64_t block = room ? Call(kAllocate, {room << 3, 0, 0, 0, 0, 0}).x0 : 0;
  const uint64_t old = Ref<Vec>(vector).begin;
  memmove(reinterpret_cast<void*>(block), reinterpret_cast<void*>(old), bytes);
  Ref<uint64_t>(block + bytes) = value;
  if (old) Call(kDeleteArray, {old});
  Vec& now = Ref<Vec>(vector);
  now.begin = block;
  now.end = block + bytes + 8;
  now.cap = block + room * 8;
}

uint64_t NewVector() {
  const uint64_t v = Call(kNew, {0x18}).x0;
  Ref<Vec>(v) = Vec{0, 0, 0};
  return v;
}

// 0xec92b0 and 0xf905c4.
uint64_t Shared(Pool& p, uint64_t requirement) {
  uint64_t& pool_slot = Ref<uint64_t>(At(p.pool_global));
  if (!pool_slot) pool_slot = NewVector();
  const uint64_t pool = pool_slot;
  Sync(p, Ref<Vec>(pool));
  const uint64_t found = Find(p, Ref<Vec>(pool), requirement);
  if (found) {
    uint64_t& duplicates_slot = Ref<uint64_t>(At(p.duplicates_global));
    if (!duplicates_slot) duplicates_slot = NewVector();
    Append(duplicates_slot, requirement);
    Ref<int32_t>(found + 8) += 1;
    ++p.stats.found;
    return found;
  }
  Append(pool, requirement);
  // The new entry goes into the table at the next call: other code often takes it out of the pool again at once.
  Ref<int32_t>(requirement + 8) += 1;
  ++p.stats.added;
  return requirement;
}

// ---- hooks and the check ----------------------------------------------------------------------------------------------

int Mode() {
  static int mode = -1;  // 0 the game's routines, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_POOL");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[pool-src] the shared requirement pools run %s\n",
          mode == 1 ? "from source, with a lookup table" : "checked: the table's answer against the game's own walk");
  }
  return mode;
}

void Report(const Pool& p) {
  Log("[pool-src] %s %s: %ld calls, %ld found in the pool, %ld added, %ld comparisons, largest group %zu, "
      "%ld with an unread equality routine, table rebuilt %ld time(s), %ld different\n",
      Mode() == 2 ? "check" : "source", p.name, p.stats.calls, p.stats.found, p.stats.added, p.stats.compared,
      p.stats.largest_bucket, p.stats.unknown_equality, p.stats.rebuilt, p.stats.different);
}

void PoolHook(Hooked& h, Pool& p) {
  if (Mode() == 0) return h.Original();
  const uint64_t requirement = h.X(0);
  ++p.stats.calls;
  if (Mode() == 1) {
    h.SetX(0, Shared(p, requirement));
  } else {
    uint64_t ours = requirement;  // with no pool yet the game makes one and adds this requirement
    const uint64_t pool = Ref<uint64_t>(At(p.pool_global));
    if (pool) {
      Sync(p, Ref<Vec>(pool));
      const uint64_t found = Find(p, Ref<Vec>(pool), requirement);
      if (found) ours = found;
    }
    h.Original();
    const uint64_t games = h.X(0);
    if (games == requirement) ++p.stats.added; else ++p.stats.found;
    if (games != ours) {
      ++p.stats.different;
      if (p.stats.different <= 20)
        Log("[pool-src] DIFFERENT at frame %ld (%s): the table gives %#llx, the game's walk %#llx for %#llx\n",
            FrameNumber(), p.name, static_cast<unsigned long long>(ours), static_cast<unsigned long long>(games),
            static_cast<unsigned long long>(requirement));
    }
  }
  if (p.stats.calls % 5000 == 0) Report(p);
}

void JobsHook(Hooked& h) { PoolHook(h, g_pools[0]); }
void QuestsHook(Hooked& h) { PoolHook(h, g_pools[1]); }

}  // namespace

void PoolReport() {
  if (Mode() == 0) return;
  for (const Pool& p : g_pools)
    if (p.stats.calls) Report(p);
}

void InstallPool() {
  if (Mode() == 0) return;
  Hook(kSharedJobs, JobsHook);
  Hook(kSharedQuests, QuestsHook);
}

}  // namespace mods::detail
