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

// Step 2: the walk. The first non-zero answer, or 0.
uint64_t Walk(uint64_t manager, uint64_t id) {
  const uint64_t anchor = manager + 0xb8;
  const uint64_t is_your_id = At(kIsYourId);
  for (uint64_t node = Ref<uint64_t>(manager + 0xc0); node != anchor; node = Next(node)) {
    const uint64_t object = Ref<Node>(node).key;
    const uint64_t method = Ref<uint64_t>(Ref<uint64_t>(object) + 0x90);
    ++g_stats.steps;
    uint64_t answer;
    if (method == is_your_id) {
      answer = Ref<uint64_t>(object + 0x160) == id ? object : 0;
    } else {
      ++g_stats.asked;
      answer = CallAt(method, {object, id}).x0;
    }
    if (answer) return answer;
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
}

void FindHook(Hooked& h) {
  if (Mode() == 0) return h.Original();
  const uint64_t manager = h.X(0), id = h.X(1);
  ++g_stats.calls;
  uint64_t ours = 0;
  const bool cached = Cached(manager, id, &ours);
  if (cached) ++g_stats.cached;
  else ours = Walk(manager, id);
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

}  // namespace

void InstallIdFind() {
  if (Mode() == 0) return;
  Hook(kFind, FindHook);
}

}  // namespace mods::detail
