// drawsort_src.cpp -- the order the town's objects are drawn in, without asking every object again for every other
// object (local, 2026-12-16; CODE-MAP "Frame time of a standing town").
//
// 0x1145008(scene) builds one linked list a frame, back to front: head at scene +0x598, next at object +0x58. It
// starts from the list of objects that stay in order by themselves, then puts each remaining one (characters and
// loose things, the vector scene +0x4d8 .. +0x4e0) in its place by walking the list from the head. At every step of
// every walk the game calls the list's object for its position, its kind and its type's size: objects times objects,
// several calls each, 41 percent of a frame in a town of 3,921 buildings.
//
// Here those answers are fetched once for each object and kept for the rest of the pass, in packed lists in drawing
// order, so a walk compares four objects at a time (2026-12-17: 264 walks and 540,000 steps a frame in a large town). The rules are the game's,
// written from its instructions 0x11464f4 to 0x1146868; everything before and after that loop is still the game's.
//
// How the loop is replaced: the last thing the routine does before it is a call to a method of scene +0x5b0 (slot
// +0xa8), returning to 0x11463c8. The vector's position and end are in x20 and x21 at that moment and the list's last
// object in x28. The hook on that method does the pass, then sets x20 = x21: the routine finds nothing left to place.
//
// ARC_SRC_SORT: unset or 1 this runs; 0 the game's own; check: the whole routine runs twice a frame, with the game's
// loop and with this one, and the two lists are compared ("[sort-src]"). ARC_SORT_TIME=1 logs times.

#include <emmintrin.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

#include "game.h"
#include "mods_internal.h"

#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kSortRoutine = 0x1145008;
constexpr uint64_t kAfterCall = 0x11463c8;     // where the method called just before the loop returns to
constexpr uint64_t kIsoHalf = 0x1af5b04;       // float s8
constexpr uint64_t kIsoOffset = 0x1af5b08;     // float s9
constexpr uint64_t kTileSlot = 0x1abcac8;      // -> float: one tile in town units
constexpr uint64_t kSizePartType = 0x1ad09a0;  // the part of a type that holds its size (ints +8 and +0xc)

constexpr uint64_t kHead = 0x598, kNext = 0x58;

// Methods of a drawn object, by vtable offset.
constexpr uint64_t kHidden = 0xa0, kKind = 0xb0, kGroupId = 0xb8, kPosition = 0xe8, kGroup = 0x100, kLoose = 0x108;

enum Mode { kOff, kOn, kCheck };
Mode g_mode = kOn;
bool g_time = false;
bool g_game_loop = false;  // check mode: this run of the routine uses the game's own loop
long g_frames = 0, g_different = 0, g_placed = 0, g_steps = 0;
double g_ms_all = 0, g_ms_pass = 0;

using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }

// Which functions answer (check mode and timing only): each is logged once, so the ones read for this file can be
// compared with the ones a town really uses.
std::set<std::pair<int, uint64_t>> g_seen;
uint64_t MethodAt(uint64_t object, uint64_t slot, int tag) {
  const uint64_t at = Ref<uint64_t>(Ref<uint64_t>(object) + slot);
  if (g_mode == kCheck && g_seen.insert({tag, at}).second)
    Log("[sort-src] method +0x%x is 0x%llx\n", tag, static_cast<unsigned long long>(at - Base()));
  return at;
}
uint64_t Ask(uint64_t object, uint64_t slot) { return CallHookedAt(MethodAt(object, slot, static_cast<int>(slot)), {object}).x0; }

struct Item {
  uint64_t object = 0;
  bool group_known = false;
  bool sized = false;  // a building whose type says how many tiles it covers
  float x = 0, z = 0;
  int32_t group = 0;
};
std::vector<Item> g_items;

// The list in drawing order: which item, and the four numbers a mover is compared with. It goes in front of the first
// item where x >= min_x, z <= max_z and low <= column <= high.
struct Order {
  std::vector<int> item;
  std::vector<float> min_x, max_z;
  std::vector<int32_t> low, high;
  size_t size() const { return item.size(); }
  void clear() { item.clear(), min_x.clear(), max_z.clear(), low.clear(), high.clear(); }
  void Insert(size_t at, int i, float x, float z, int32_t lo, int32_t hi) {
    item.insert(item.begin() + at, i);
    min_x.insert(min_x.begin() + at, x);
    max_z.insert(max_z.begin() + at, z);
    low.insert(low.begin() + at, lo);
    high.insert(high.begin() + at, hi);
  }
  bool Before(size_t n, float x, float z, int32_t column) const {
    return x >= min_x[n] && z <= max_z[n] && low[n] <= column && column <= high[n];
  }
  size_t First(size_t n, float x, float z, int32_t column) const {
    const size_t end = size();
    const __m128 px = _mm_set1_ps(x), pz = _mm_set1_ps(z);
    const __m128i pc = _mm_set1_epi32(column);
    for (; n + 4 <= end; n += 4) {
      const __m128 in = _mm_and_ps(_mm_cmpge_ps(px, _mm_loadu_ps(&min_x[n])), _mm_cmple_ps(pz, _mm_loadu_ps(&max_z[n])));
      const __m128i out = _mm_or_si128(_mm_cmpgt_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(&low[n])), pc),
                                       _mm_cmpgt_epi32(pc, _mm_loadu_si128(reinterpret_cast<const __m128i*>(&high[n]))));
      int hit = _mm_movemask_ps(_mm_andnot_ps(_mm_castsi128_ps(out), in));
      if (!hit) continue;
      while (!(hit & 1)) hit >>= 1, ++n;
      return n;
    }
    while (n < end && !Before(n, x, z, column)) ++n;
    return n;
  }
};
Order g_order;

struct Place { float x, z; };
Place PositionOf(uint64_t object) {
  float out[4] = {0, 0, 0, 0};  // the game clears the first and third float (x and z)
  CallHookedAt(MethodAt(object, kPosition, kPosition), {object, Addr(out)});
  return {out[0], out[2]};
}

// The part of a type that holds its size: asked once for each type in a pass (a town has many buildings of a type).
struct SizeOf { uint64_t type = 0, size = 0; long pass = 0; };
SizeOf g_sizes[4096];
long g_pass = 0;
uint64_t SizePart(uint64_t type) {
  SizeOf& s = g_sizes[((type >> 4) ^ (type >> 16)) & 4095];
  if (s.pass == g_pass && s.type == type) return s.size;
  const uint64_t size = CallHookedAt(MethodAt(type, 0x18, 0x18), {type, At(kSizePartType)}).x0;
  s = {type, size, g_pass};
  return size;
}

// The two kind methods seen so far only return a number; any other one is called.
uint32_t KindOf(uint64_t object) {
  const uint64_t at = MethodAt(object, kKind, kKind) - Base();
  if (at == 0xeee0c4) return 0;
  if (at == 0x105682c) return 1;
  return static_cast<uint32_t>(Ask(object, kKind));
}

// Asks a new object its questions and puts it in the order at `at`.
void Add(size_t at, uint64_t object, const Place& p, float tile, bool columns) {
  Item it;
  it.object = object;
  it.x = p.x, it.z = p.z;
  float min_x = p.x, max_z = p.z;
  int32_t low = INT32_MIN, high = INT32_MAX;
  if (KindOf(object) == 0) {  // a building
    const uint64_t type = Ref<uint64_t>(object + 0x1f0);
    const uint64_t size = SizePart(type);
    if (size) {  // the corner something must be past to be in front of it
      it.sized = true;
      min_x = p.x + tile * static_cast<float>(Ref<int32_t>(size + 8));
      max_z = p.z - tile * static_cast<float>(Ref<int32_t>(size + 0xc));
    }
    if (columns) {  // the screen columns it covers, widened by 2
      const auto i32 = [&](uint64_t f) { return Ref<uint32_t>(object + f); };
      low = static_cast<int32_t>(i32(0x16c) + i32(0x158) - 2);
      high = static_cast<int32_t>(i32(0x15c) + i32(0x160) + 2);
    }
  }
  g_order.Insert(at, static_cast<int>(g_items.size()), min_x, max_z, low, high);
  g_items.push_back(it);
}

// fcvtzs: towards zero, held at the ends, 0 for not-a-number.
int32_t ToInt(float v) {
  if (v != v) return 0;
  if (v >= 2147483648.0f) return INT32_MAX;
  if (v <= -2147483648.0f) return INT32_MIN;
  return static_cast<int32_t>(v);
}

// The loop: put every object of [at, end) in its place. Returns the list's last object.
uint64_t PlaceAll(uint64_t scene, uint64_t at, uint64_t end, uint64_t tail, bool columns) {
  const float half = Ref<float>(At(kIsoHalf)), offset = Ref<float>(At(kIsoOffset));
  const float tile = Ref<float>(Ref<uint64_t>(At(kTileSlot)));
  g_items.clear();
  g_order.clear();
  ++g_pass;
  for (uint64_t o = Ref<uint64_t>(scene + kHead); o; o = Ref<uint64_t>(o + kNext))
    Add(g_order.size(), o, PositionOf(o), tile, columns);

  for (; at != end; at += 8) {
    const uint64_t mover = Ref<uint64_t>(at);
    if (Ask(mover, kHidden) & 1) continue;
    const Place p = PositionOf(mover);
    const uint64_t group_object = Ask(mover, kGroup);
    int32_t group = 0;
    if (group_object) group = static_cast<int32_t>(CallHookedAt(MethodAt(group_object, 0xb8, 0x1b8), {group_object}).x0);
    if (!g_order.size()) continue;
    const int32_t column = ToInt(half * (offset + p.x) + half * (offset + p.z));

    // Puts it at place n of the order.
    const auto insert = [&](size_t n) {
      Ref<uint64_t>(mover + kNext) = n < g_order.size() ? g_items[g_order.item[n]].object : 0;
      Ref<uint64_t>(n ? g_items[g_order.item[n - 1]].object + kNext : scene + kHead) = mover;
      Add(n, mover, p, tile, columns);
      ++g_placed;
    };

    bool free = group == 0;  // not looking for its own group (any more): it may go in front of what it is before
    size_t n = 0;
    // Looking for its own group: one at a time.
    bool done = false;
    for (; !free && n < g_order.size(); ++n) {
      ++g_steps;
      Item& it = g_items[g_order.item[n]];
      if (it.sized && g_order.Before(n, p.x, p.z, column)) {
        insert(n);
        done = true;
        break;
      }
      if (n + 1 == g_order.size()) break;  // the end of the list: the rule below
      if (!it.group_known) {
        it.group = static_cast<int32_t>(Ask(it.object, kGroupId));
        it.group_known = true;
      }
      if (it.group != group) continue;
      // Beside its own group: behind this one, unless it stands in front of it.
      bool here = (Ask(mover, kLoose) & 1) != 0;
      if (!here) here = p.x - it.x >= 0.0f && p.z - it.z <= 0.0f;
      if (here) {
        const uint64_t own = Ask(mover, kGroup);
        const uint64_t after = g_items[g_order.item[n + 1]].object;
        if (own && own == Ask(after, kGroup)) {
          const Place q = PositionOf(after);
          here = p.x >= q.x && p.z <= q.z;
        }
        if (here) {
          insert(n + 1);
          done = true;
          break;
        }
      }
      free = true;
    }
    if (done) continue;
    if (free) {
      const size_t from = n;
      n = g_order.First(n, p.x, p.z, column);
      g_steps += static_cast<long>(n - from);
      if (n < g_order.size()) {
        insert(n);
        continue;
      }
    }
    // In front of nothing: last, unless it is the last one already.
    if (g_items[g_order.item.back()].object != mover) {
      insert(g_order.size());
      tail = mover;
    }
  }
  return tail;
}

// Scene +0x5b0's method +0xa8: does a building count only for the screen columns it covers?
void ColumnsHook(Hooked& h) {
  const uint64_t back = h.X(30);
  h.Original();
  if (g_mode == kOff || g_game_loop || back != At(kAfterCall)) return;
  const uint64_t at = h.X(20), end = h.X(21);
  if (at == end) return;
  const auto t0 = Clock::now();
  const uint64_t answer = h.X(0);
  const uint64_t tail = PlaceAll(h.X(19), at, end, h.X(28), (answer & 1) != 0);
  h.SetX(0, answer);
  h.SetX(28, tail);
  h.SetX(20, end);
  if (g_time) g_ms_pass += Ms(t0);
}

void Chain(uint64_t scene, std::vector<uint64_t>* out) {
  out->clear();
  for (uint64_t o = Ref<uint64_t>(scene + kHead); o && out->size() < 200000; o = Ref<uint64_t>(o + kNext)) out->push_back(o);
}

void SortHook(Hooked& h) {
  const uint64_t scene = h.X(0);
  if (g_mode == kCheck) {
    static std::vector<uint64_t> theirs, ours;
    static bool told = false;
    if (!told) {
      told = true;
      const uint64_t m = Ref<uint64_t>(scene + 0x5b0);
      Log("[sort-src] the method before the loop is 0x%llx\n",
          static_cast<unsigned long long>(Ref<uint64_t>(Ref<uint64_t>(m) + 0xa8) - Base()));
    }
    const uint64_t link = h.X(30);
    g_game_loop = true;
    h.Original();
    g_game_loop = false;
    Chain(scene, &theirs);
    h.SetX(0, scene);
    h.SetX(30, link);
    const long placed = g_placed;
    h.Original();
    Chain(scene, &ours);
    if (theirs != ours) {
      size_t i = 0;
      while (i < theirs.size() && i < ours.size() && theirs[i] == ours[i]) ++i;
      if (++g_different <= 20)
        Log("[sort-src] frame %ld: DIFFERENT at %zu: %zu objects in the game's list, %zu in ours\n", FrameNumber(), i,
            theirs.size(), ours.size());
    }
    if (++g_frames % 200 == 0)
      Log("[sort-src] %ld frames checked, %ld different; the last: %zu objects, %ld placed\n", g_frames, g_different,
          ours.size(), g_placed - placed);
    return;
  }
  if (!g_time) {
    h.Original();
    return;
  }
  const auto t0 = Clock::now();
  h.Original();
  g_ms_all += Ms(t0);
  if (++g_frames % 100 == 0) {
    Log("[sort-src] frame %ld: %.2f ms a frame, the pass %.2f; %ld placed, %ld steps a frame\n", FrameNumber(),
        g_ms_all / 100, g_ms_pass / 100, g_placed / 100, g_steps / 100);
    g_ms_all = g_ms_pass = 0;
    g_placed = g_steps = 0;
  }
}

}  // namespace

constexpr uint64_t kColumnsMethod = 0x1072190;  // scene +0x5b0, vtable +0xa8

void InstallDrawSort() {
  if (SettingOff("ARC_SRC_SORT")) g_mode = kOff;
  if (SettingIs("ARC_SRC_SORT", 'c')) g_mode = kCheck;
  g_time = SettingIs("ARC_SORT_TIME", '1');
  if (g_mode == kCheck || g_time) Hook(kSortRoutine, SortHook);
  if (g_mode != kOff && kColumnsMethod) Hook(kColumnsMethod, ColumnsHook);
}

}  // namespace mods::detail
