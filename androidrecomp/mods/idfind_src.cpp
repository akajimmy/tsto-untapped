// idfind_src.cpp -- the game's "which object has this id" lookup, 0x1036c78, rewritten as readable C++ (local,
// 2026-12-06). The manager at global 0x1ae0fd8 answers it in two steps:
//
//   1. a cache tree (anchor at manager +0x10, root at +0x20; key at node +0x20, answer at node +0x28);
//   2. else a walk over the set of objects anchored at manager +0xb8 (first node at +0xc0), asking each object
//      "is this your id" through its virtual method +0x90(object, id); the first object that answers with a
//      non-zero value is put in the cache tree and returned.
//
// An id that no object of the set has is not cached, so every such lookup walks the whole set again: 24 million
// steps in the first frame of a town, each one two calls through the port's dispatcher
// (docs\LOAD-ANALYSIS-2026-12-05.md).
//
// Here the same walk runs as host code. For the one class whose method is 0x116c778 ("return me when my id at +0x160
// is the one asked") the id is read directly; any other class is asked through its own method as before. Nothing is
// remembered between calls, so the answer cannot go stale. An answer the walk finds is put in the cache tree with the
// game's own insert 0x1038774, as the game's routine does (once per id).
//
// ARC_SRC_IDFIND: unset or 1, this runs in place of the game's. 0, the game's own. check: this one's answer is
// worked out first, then the game's routine runs, and the two are compared ("[idfind-src]").

#include <cstdint>
#include <cstdio>
#include <map>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kFind = 0x1036c78;       // (manager, id) -> the object's answer, or 0
constexpr uint64_t kIsYourId = 0x116c778;   // (object, id) -> object when its id at +0x160 equals id, else 0
constexpr uint64_t kCacheInsert = 0x1038774;  // (tree = manager + 8, -, place, &id), x8 = &node: a node for the id

struct Node {  // the game's tree node (EASTL red-black tree)
  uint64_t right, left, parent, colour;
  uint64_t key;    // cache tree: the id.  set: the object
  uint64_t value;  // cache tree: the answer
};

struct Stats {
  long calls = 0, cached = 0, walked_found = 0, walked_missed = 0, steps = 0, asked = 0, different = 0;
};
Stats g_stats;

// The next node in order; the anchor comes after the last one.
uint64_t Next(uint64_t node) {
  if (Ref<Node>(node).right) {
    node = Ref<Node>(node).right;
    while (Ref<Node>(node).left) node = Ref<Node>(node).left;
    return node;
  }
  uint64_t parent = Ref<Node>(node).parent;
  while (node == Ref<Node>(parent).right) {
    node = parent;
    parent = Ref<Node>(parent).parent;
  }
  return Ref<Node>(node).right != parent ? parent : node;
}

// Step 1: the cache tree. True when the id is there; the answer in *answer.
bool Cached(uint64_t manager, uint64_t id, uint64_t* answer, uint64_t* place = nullptr) {
  const uint64_t anchor = manager + 0x10;
  uint64_t best = anchor;
  for (uint64_t node = Ref<uint64_t>(manager + 0x20); node;) {
    const bool here_or_left = id <= Ref<Node>(node).key;
    if (here_or_left) best = node;
    node = here_or_left ? Ref<Node>(node).left : Ref<Node>(node).right;
  }
  if (place) *place = best;  // where the game's insert starts looking: the first node not below the id, or the anchor
  if (best == anchor || Ref<Node>(best).key > id) return false;
  *answer = Ref<Node>(best).value;
  return true;
}

// "Is this your id", asked of one object (its virtual +0x90), in host code for the classes read so far (2026-12-06
// night; decompiles _deps\decomp\idother). Besides the common class, the other objects in the set are containers that
// ask their children the same question and give the first non-zero answer:
//   0x106f7c4  two children, pointers at +0x48 and +0x50 (either may be 0)
//   0x107d928  a tree of children: anchor at +0x70, first node at +0x78, the child at node +0x20, in order
//   0x1100f28  a vector of child pointers, begin +0x30, end +0x38
//   0x11bbb18  a vector of 32-byte entries, begin +0x48, end +0x50, the child pointer first in each (0 skipped)
// Any other method, or a nesting deeper than 32, is called through the dispatcher as before. Read live on every
// lookup, so nothing can go stale.
constexpr uint64_t kAskTwo = 0x106f7c4, kAskTree = 0x107d928, kAskVector = 0x1100f28, kAskEntries = 0x11bbb18;

uint64_t Ask(uint64_t object, uint64_t id, int depth = 0) {
  const uint64_t method = Ref<uint64_t>(Ref<uint64_t>(object) + 0x90);
  const uint64_t m = method - Base();
  if (m == kIsYourId) return Ref<uint64_t>(object + 0x160) == id ? object : 0;
  if (depth < 32) {
    if (m == kAskTwo) {
      for (const uint64_t at : {object + 0x48, object + 0x50}) {
        const uint64_t child = Ref<uint64_t>(at);
        if (child)
          if (const uint64_t r = Ask(child, id, depth + 1)) return r;
      }
      return 0;
    }
    if (m == kAskTree) {
      for (uint64_t node = Ref<uint64_t>(object + 0x78); node != object + 0x70; node = Next(node))
        if (const uint64_t r = Ask(Ref<uint64_t>(node + 0x20), id, depth + 1)) return r;
      return 0;
    }
    if (m == kAskVector) {
      const uint64_t b = Ref<uint64_t>(object + 0x30), e = Ref<uint64_t>(object + 0x38);
      for (uint64_t at = b; at != e; at += 8)
        if (const uint64_t r = Ask(Ref<uint64_t>(at), id, depth + 1)) return r;
      return 0;
    }
    if (m == kAskEntries) {
      const uint64_t b = Ref<uint64_t>(object + 0x48), e = Ref<uint64_t>(object + 0x50);
      for (uint64_t at = b; at != e; at += 32) {
        const uint64_t child = Ref<uint64_t>(at);
        if (child)
          if (const uint64_t r = Ask(child, id, depth + 1)) return r;
      }
      return 0;
    }
  }
  ++g_stats.asked;
  return CallAt(method, {object, id}).x0;
}

// Step 2 with an index (2026-12-06 night, load step 6). The set is a tree of object pointers, so the walk visits the
// objects in address order and the answer is the lowest-address object that says yes. The index keeps, for the
// common class (method 0x116c778, id at +0x160), the lowest-address object of each id, and the other objects in
// address order. A lookup asks only the other objects below the index's candidate (through their own methods, as
// the walk does), and takes the candidate when none says yes. The index is rebuilt whenever the set's size (at
// manager +0xd8, after the anchor) has changed, and a candidate whose id no longer matches sends that lookup to the
// full walk. ARC_SRC_IDFIND_INDEX=0: the plain walk.
struct Index {
  uint64_t manager = 0, size = ~0ull;
  bool ordered = true;
  std::unordered_map<uint64_t, uint64_t> first;  // id -> lowest-address object of the common class
  std::vector<uint64_t> others;                  // other classes' objects, in address order
  long builds = 0, from_index = 0, fallbacks = 0;
  std::map<uint64_t, long> other_methods;        // census: which methods the other objects use
};
Index g_index;

bool IndexOn() {
  static const bool on = !SettingOff("ARC_SRC_IDFIND_INDEX");
  return on;
}

void Build(uint64_t manager) {
  Index& x = g_index;
  x.manager = manager;
  x.size = Ref<uint64_t>(manager + 0xd8);
  x.first.clear();
  x.others.clear();
  x.other_methods.clear();
  x.ordered = true;
  ++x.builds;
  const uint64_t anchor = manager + 0xb8;
  const uint64_t is_your_id = At(kIsYourId);
  uint64_t last = 0, count = 0;
  for (uint64_t node = Ref<uint64_t>(manager + 0xc0); node != anchor; node = Next(node)) {
    const uint64_t object = Ref<Node>(node).key;
    if (object < last) x.ordered = false;
    last = object;
    ++count;
    const uint64_t method = Ref<uint64_t>(Ref<uint64_t>(object) + 0x90);
    if (method == is_your_id) {
      x.first.emplace(Ref<uint64_t>(object + 0x160), object);
    } else {
      x.others.push_back(object);
      ++x.other_methods[method - Base()];  // census of the latest build
    }
  }
  if (count != x.size) {
    x.ordered = false;  // the size field is not what it was read to be: no index
    Log("[idfind-src] index: the set has %llu objects but +0xd8 says %llu; index off\n",
        static_cast<unsigned long long>(count), static_cast<unsigned long long>(x.size));
  }
}

uint64_t Walk(uint64_t manager, uint64_t id);

uint64_t IndexedWalk(uint64_t manager, uint64_t id) {
  Index& x = g_index;
  if (x.manager != manager || x.size != Ref<uint64_t>(manager + 0xd8)) Build(manager);
  if (!x.ordered) return Walk(manager, id);
  const auto it = x.first.find(id);
  const uint64_t candidate = it == x.first.end() ? 0 : it->second;
  if (candidate && Ref<uint64_t>(candidate + 0x160) != id) {
    ++x.fallbacks;
    return Walk(manager, id);
  }
  for (const uint64_t object : x.others) {
    if (candidate && object > candidate) break;
    ++g_stats.steps;
    if (const uint64_t answer = Ask(object, id)) return answer;
  }
  ++x.from_index;
  return candidate;
}

// Step 2: the walk. The first non-zero answer, or 0.
uint64_t Walk(uint64_t manager, uint64_t id) {
  const uint64_t anchor = manager + 0xb8;
  for (uint64_t node = Ref<uint64_t>(manager + 0xc0); node != anchor; node = Next(node)) {
    const uint64_t object = Ref<Node>(node).key;
    ++g_stats.steps;
    if (const uint64_t answer = Ask(object, id)) return answer;
  }
  return 0;
}

// What the game does with an answer the walk found: a node for the id in the cache tree, from the game's own
// insert (given the place the id belongs, looked up again after the walk), and the answer stored in it.
void Remember(uint64_t manager, uint64_t id, uint64_t answer) {
  uint64_t place = 0, already = 0;
  if (Cached(manager, id, &already, &place)) {  // the walk's calls put it there meanwhile
    Ref<Node>(place).value = answer;
    return;
  }
  uint64_t key = id, node = 0;
  Call(kCacheInsert, Regs{manager + 8, 0, place, Addr(&key)}.X(8, Addr(&node)));
  if (node) Ref<Node>(node).value = answer;
}

int Mode() {
  static int mode = -1;  // 0 the game's routine, 1 the rewrite, 2 check
  if (mode < 0) {
    const char* v = Setting("ARC_SRC_IDFIND");
    mode = !v ? 1 : *v == '0' ? 0 : *v == 'c' ? 2 : 1;
    if (mode)
      Log("[idfind-src] the lookup by id runs %s\n",
          mode == 1 ? "from source" : "checked: the source's answer against the game's own");
  }
  return mode;
}

void Report() {
  Log("[idfind-src] %s: %ld calls, %ld from the cache tree, %ld found by the walk, %ld not found, %ld steps, "
      "%ld asked through another class's method, %ld different\n",
      Mode() == 2 ? "check" : "source", g_stats.calls, g_stats.cached, g_stats.walked_found, g_stats.walked_missed,
      g_stats.steps, g_stats.asked, g_stats.different);
  if (IndexOn() && g_index.builds) {
    Log("[idfind-src] index: %ld builds, %zu ids, %zu other objects, %ld answered from the index, %ld fallbacks to "
        "the walk%s\n",
        g_index.builds, g_index.first.size(), g_index.others.size(), g_index.from_index, g_index.fallbacks,
        g_index.ordered ? "" : " (index off: set not in address order)");
    static bool census_done = false;
    if (!census_done && g_stats.calls >= 10000) {
      census_done = true;
      for (const auto& kv : g_index.other_methods)
        Log("[idfind-src]   other class method +%#llx: %ld objects\n", static_cast<unsigned long long>(kv.first),
            kv.second);
    }
  }
}

void FindHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  const uint64_t manager = h.X(0), id = h.X(1);
  ++g_stats.calls;
  uint64_t ours = 0;
  const bool cached = Cached(manager, id, &ours);
  if (cached) ++g_stats.cached;
  else ours = IndexOn() ? IndexedWalk(manager, id) : Walk(manager, id);
  if (!cached) ++(ours ? g_stats.walked_found : g_stats.walked_missed);

  if (Mode() == 1) {
    // Found by the walk: put it in the cache tree with the game's own insert, as its routine does.
    if (!cached && ours) Remember(manager, id, ours);
    h.SetX(0, ours);
  } else {
    h.Original();
    const uint64_t games = h.X(0);
    if (games != ours) {
      ++g_stats.different;
      if (g_stats.different <= 20)
        Log("[idfind-src] DIFFERENT at frame %ld: source %#llx, the game %#llx for id %#llx\n", FrameNumber(),
            static_cast<unsigned long long>(ours), static_cast<unsigned long long>(games),
            static_cast<unsigned long long>(id));
    }
  }
  // Often at first, so a short run reports too; then rarely.
  if (g_stats.calls == 100 || g_stats.calls == 1000 || g_stats.calls == 10000 || g_stats.calls % 100000 == 0) Report();
}

// The first building of a type, 0x113dec8(scene, &type id) (2026-12-16): a walk over every building and decoration of
// the town from the first on. Conditions in the game's data ask it ("is there a ..., in what state"), and buildings
// whose look depends on one ask it every frame: 2.6 percent of a frame in a town of 3,921 buildings, for the same few
// types again and again. Here an answer is kept until the frame ends. It is worked out again at once when the list
// changed (a building added or removed) or the building no longer answers the question.
//
// The list is the double-ended queue inside [scene + 0x5b0] + 8: first entry +0x18, end of its block +0x28, the
// block's place in the map +0x30, end of the list +0x38; 32 buildings a block. A building counts when its type
// (+0x1f0) has the id asked (+0x40) and neither bit 1 of +0x1d1 nor bit 0 of +0x64 is set.
//
// ARC_SRC_TYPEFIND: unset or 1 this runs; 0 the game's own; check: both, compared ("[typefind-src]").
constexpr uint64_t kFirstOfType = 0x113dec8;

struct TypeAnswers {
  long frame = -1;
  uint64_t list = 0, begin = 0, end = 0;
  std::unordered_map<uint64_t, uint64_t> first;  // type id -> building, or 0
};
thread_local TypeAnswers t_types;
long g_type_calls = 0, g_type_walks = 0, g_type_different = 0;
int g_type_mode = 1;  // 0 the game's routine, 1 this, 2 check

bool IsOfType(uint64_t building, uint64_t type_id) {
  return building && Ref<uint64_t>(Ref<uint64_t>(building + 0x1f0) + 0x40) == type_id &&
         !(Ref<uint8_t>(building + 0x1d1) & 2) && !(Ref<uint8_t>(building + 0x64) & 1);
}

uint64_t FirstOfType(uint64_t scene, uint64_t type_id) {
  const uint64_t list = Ref<uint64_t>(Ref<uint64_t>(scene + 0x5b0) + 8);
  const uint64_t begin = Ref<uint64_t>(list + 0x18), end = Ref<uint64_t>(list + 0x38);
  TypeAnswers& t = t_types;
  if (t.frame != FrameNumber() || t.list != list || t.begin != begin || t.end != end) {
    t.frame = FrameNumber();
    t.list = list, t.begin = begin, t.end = end;
    t.first.clear();
  }
  const auto known = t.first.find(type_id);
  if (known != t.first.end() && (!known->second || IsOfType(known->second, type_id))) return known->second;
  ++g_type_walks;
  uint64_t at = begin, block_end = Ref<uint64_t>(list + 0x28), slot = Ref<uint64_t>(list + 0x30), found = 0;
  while (at != end) {
    const uint64_t building = Ref<uint64_t>(at);
    if (IsOfType(building, type_id)) {
      found = building;
      break;
    }
    at += 8;
    if (at == block_end) {
      slot += 8;
      at = Ref<uint64_t>(slot);
      block_end = at + 0x100;
    }
  }
  t.first[type_id] = found;
  return found;
}

void FirstOfTypeHook(Hooked& h) {
  const uint64_t ours = FirstOfType(h.X(0), Ref<uint64_t>(h.X(1)));
  ++g_type_calls;
  if (g_type_mode == 1) return h.SetX(0, ours);
  h.Original();
  if (h.X(0) != ours && ++g_type_different <= 20)
    Log("[typefind-src] DIFFERENT at frame %ld: source %#llx, the game %#llx\n", FrameNumber(),
        static_cast<unsigned long long>(ours), static_cast<unsigned long long>(h.X(0)));
  if (g_type_calls == 50 || g_type_calls == 1000 || g_type_calls % 20000 == 0)
    Log("[typefind-src] check: %ld calls, %ld walks, %ld different\n", g_type_calls, g_type_walks, g_type_different);
}

}  // namespace

void InstallIdFind() {
  if (SettingOff("ARC_SRC_TYPEFIND")) g_type_mode = 0;
  if (SettingIs("ARC_SRC_TYPEFIND", 'c')) g_type_mode = 2;
  if (g_type_mode) Hook(kFirstOfType, FirstOfTypeHook);
  if (Mode() == 0) return;
  Hook(kFind, FindHook);
}

}  // namespace mods::detail
