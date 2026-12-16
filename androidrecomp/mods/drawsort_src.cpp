// drawsort_src.cpp -- the order the town's objects are drawn in, without asking every object again for every other
// object (local, 2026-12-16; CODE-MAP "Frame time of a standing town").
//
// 0x1145008(scene) builds one linked list a frame, back to front: head at scene +0x598, next at object +0x58. It
// starts from the list of objects that stay in order by themselves, then puts each remaining one (characters and
// loose things, the vector scene +0x4d8 .. +0x4e0) in its place by walking the list from the head. At every step of
// every walk the game calls the list's object for its position, its kind and its type's size: objects times objects,
// several calls each, 41 percent of a frame in a town of 3,921 buildings.
//
// Here those answers are fetched once for each object and kept for the rest of the pass. The rules are the game's,
// written from its instructions 0x11464f4 to 0x1146868; everything before and after that loop is still the game's.
//
// How the loop is replaced: the last thing the routine does before it is a call to a method of scene +0x5b0 (slot
// +0xa8), returning to 0x11463c8. The vector's position and end are in x20 and x21 at that moment and the list's last
// object in x28. The hook on that method does the pass, then sets x20 = x21: the routine finds nothing left to place.
//
// ARC_SRC_SORT: unset or 1 this runs; 0 the game's own; check: the whole routine runs twice a frame, with the game's
// loop and with this one, and the two lists are compared ("[sort-src]"). ARC_SORT_TIME=1 logs times.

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
  int next = -1;
  bool placed = false;      // x and z are filled in
  bool known = false;       // the fields below them too
  bool group_known = false;
  bool building = false;    // kind 0
  bool sized = false;       // its type says how many tiles it covers
  float x = 0, z = 0;
  float min_x = 0, max_z = 0;  // sized: the corner something must be past to be in front of it
  int32_t low = 0, high = 0;   // building: the screen columns it covers, widened by 2
  int32_t group = 0;
};
std::vector<Item> g_items;

struct Place { float x, z; };
Place PositionOf(uint64_t object) {
  float out[4] = {0, 0, 0, 0};  // the game clears the first and third float (x and z)
  CallHookedAt(MethodAt(object, kPosition, kPosition), {object, Addr(out)});
  return {out[0], out[2]};
}

void Fill(Item& it, float tile) {
  if (!it.placed) {
    const Place p = PositionOf(it.object);
    it.x = p.x, it.z = p.z;
  }
  it.known = true;
  it.building = static_cast<uint32_t>(Ask(it.object, kKind)) == 0;
  if (!it.building) return;
  const uint64_t type = Ref<uint64_t>(it.object + 0x1f0);
  const uint64_t size = CallHookedAt(MethodAt(type, 0x18, 0x18), {type, At(kSizePartType)}).x0;
  if (size) {
    it.sized = true;
    it.min_x = it.x + tile * static_cast<float>(Ref<int32_t>(size + 8));
    it.max_z = it.z - tile * static_cast<float>(Ref<int32_t>(size + 0xc));
  }
  const auto i32 = [&](uint64_t f) { return Ref<uint32_t>(it.object + f); };
  it.low = static_cast<int32_t>(i32(0x16c) + i32(0x158) - 2);
  it.high = static_cast<int32_t>(i32(0x15c) + i32(0x160) + 2);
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
  for (uint64_t o = Ref<uint64_t>(scene + kHead); o; o = Ref<uint64_t>(o + kNext)) {
    Item it;
    it.object = o;
    it.next = static_cast<int>(g_items.size()) + 1;
    g_items.push_back(it);
  }
  if (!g_items.empty()) g_items.back().next = -1;
  int head = g_items.empty() ? -1 : 0;
  g_items.reserve(g_items.size() + (end - at) / 8);

  for (; at != end; at += 8) {
    const uint64_t mover = Ref<uint64_t>(at);
    if (Ask(mover, kHidden) & 1) continue;
    const Place p = PositionOf(mover);
    const uint64_t group_object = Ask(mover, kGroup);
    int32_t group = 0;
    if (group_object) group = static_cast<int32_t>(CallHookedAt(MethodAt(group_object, 0xb8, 0x1b8), {group_object}).x0);
    if (head < 0) continue;
    const int32_t column = ToInt(half * (offset + p.x) + half * (offset + p.z));

    // Put it after item `prev` (-1: at the head) and before item `next` (-1: at the end).
    const auto insert = [&](int prev, int next) {
      Item it;
      it.object = mover;
      it.x = p.x, it.z = p.z, it.placed = true;
      it.next = next;
      const int index = static_cast<int>(g_items.size());
      g_items.push_back(it);
      Ref<uint64_t>(mover + kNext) = next < 0 ? 0 : g_items[next].object;
      if (prev < 0) {
        head = index;
        Ref<uint64_t>(scene + kHead) = mover;
      } else {
        g_items[prev].next = index;
        Ref<uint64_t>(g_items[prev].object + kNext) = mover;
      }
      ++g_placed;
    };

    bool free = group == 0;  // not looking for its own group (any more): it may go in front of what it is before
    int prev = -1;
    for (int n = head; n >= 0;) {
      ++g_steps;
      Item& it = g_items[n];
      if (!it.known) Fill(it, tile);
      bool before;
      if (it.building && it.sized) before = p.x >= it.min_x && p.z <= it.max_z;
      else before = free && p.x >= it.x && p.z <= it.z;
      if (before && it.building && columns) before = it.low <= column && column <= it.high;
      if (before) {
        insert(prev, n);
        break;
      }
      const int next = it.next;
      if (next < 0 && it.object != mover) {
        insert(n, -1);
        tail = mover;
        break;
      }
      if (!free) {
        if (!it.group_known) {
          it.group = static_cast<int32_t>(Ask(it.object, kGroupId));
          it.group_known = true;
        }
        if (it.group == group) {
          // Beside its own group: behind this one, unless it stands in front of it.
          bool here = (Ask(mover, kLoose) & 1) != 0;
          if (!here) here = p.x - it.x >= 0.0f && p.z - it.z <= 0.0f;
          if (here && next >= 0) {
            const uint64_t own = Ask(mover, kGroup);
            if (own && own == Ask(g_items[next].object, kGroup)) {
              const Place q = PositionOf(g_items[next].object);
              here = p.x >= q.x && p.z <= q.z;
            }
            if (here) {
              insert(n, next);
              break;
            }
          }
          free = true;
        }
      }
      prev = n;
      n = next;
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
