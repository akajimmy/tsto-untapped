// atlas_src.cpp -- the art atlas's bookkeeping, rewritten as readable C++ (2026-12-16). An atlas page (a size group of
// pictures, up to 8 of them) keeps the pictures of this frame in a tree by name (page +0xa28) and the places that are
// free in two lists that go together, oldest first: the places (+0xa60 to +0xa68, ints) and the names of the pictures
// still lying there (+0xa78 to +0xa80, 24 bytes each).
//
// Every frame all drawn pictures are put back on the free lists and asked for again. 0x1441cc0(page) takes each picture
// asked for (page +0x0 to +0x8, 48 bytes each: its name, then how to load it at +0x18) and looks through the free names
// from the front for it: pictures drawn times places free, about 13 percent of a frame in a crowded town, and more with
// every texture the page gets. Here the names are indexed once a frame. What is chosen is the same: the first free
// place with that name, else the oldest free place, whose picture is overwritten (0x1441f84 loads the new one); a new
// texture (0x14412c4) only when no place is free.
//
// 0x143d7f0(atlas, name) finds a drawn picture's place: its page in the atlas's tree (+0x8, root +0x18, page number at
// node +0x3c), then its place in that page's tree (0x1442264). Both walks run here without a call per step.
//
// ARC_SRC_ATLAS: unset or 1 this runs; 0 the game's own; check: the choice is worked out first, then the game's
// routine runs, and the lists and the number of pictures loaded are compared ("[atlas-src]").

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kFindPicture = 0x143d7f0;
constexpr uint64_t kOrderAsked = 0x1442e98;   // (list, begin, &{tree first}, &{tree anchor}): the asked tree into the list
constexpr uint64_t kSortAsked = 0x144329c;    // (begin, end)
constexpr uint64_t kTakePlace = 0x1443c84;    // (tree, -, &{name, place}), x8 = &node
constexpr uint64_t kAddTexture = 0x14412c4;   // (page)
constexpr uint64_t kEmptyTree = 0x1442e1c;    // (tree, root)

int g_mode = 1;  // 0 the game's, 1 this, 2 check
long g_calls = 0, g_different = 0, g_finds = 0, g_finds_different = 0;

struct Name {
  uint64_t a, b;
  int32_t c;
  uint32_t pad;  // copied along, not compared
  bool operator==(const Name& o) const { return a == o.a && b == o.b && c == o.c; }
};
static_assert(sizeof(Name) == 24);
struct NameHash {
  size_t operator()(const Name& n) const {
    uint64_t v = (n.b ^ (n.a * 0x9E3779B97F4A7C15ull)) + static_cast<uint32_t>(n.c);
    v ^= v >> 31;
    return static_cast<size_t>(v * 0xD6E8FEB86659FD93ull);
  }
};
// 0x13d494c: the order the trees keep the names in.
bool Less(const Name& x, const Name& y) {
  if (x.b != y.b) return x.b < y.b;
  if (x.a != y.a) return x.a < y.a;
  return x.c < y.c;
}

// The free lists of a page, with the names indexed. Entries are marked as taken and the gaps closed at the end.
class FreeList {
 public:
  void Read(uint64_t page) {
    const auto* places = reinterpret_cast<const int32_t*>(Ref<uint64_t>(page + 0xa60));
    const auto* names = reinterpret_cast<const Name*>(Ref<uint64_t>(page + 0xa78));
    places_.assign(places, reinterpret_cast<const int32_t*>(Ref<uint64_t>(page + 0xa68)));
    names_.assign(names, reinterpret_cast<const Name*>(Ref<uint64_t>(page + 0xa80)));
    taken_.assign(places_.size(), 0);
    next_.assign(names_.size(), -1);
    first_.clear();
    first_.reserve(names_.size() * 2);
    for (int i = static_cast<int>(names_.size()) - 1; i >= 0; --i) {
      const auto [it, fresh] = first_.try_emplace(names_[i], i);
      if (!fresh) next_[i] = it->second, it->second = i;
    }
    front_ = 0;
    left_ = places_.size();
  }
  bool Fits() const { return names_.size() == places_.size(); }
  bool Empty() const { return left_ == 0; }
  // The first free place holding this picture; false when there is none.
  bool Take(const Name& name, int32_t* place) {
    const auto it = first_.find(name);
    if (it == first_.end()) return false;
    const int i = it->second;
    if (next_[i] < 0) first_.erase(it);
    else it->second = next_[i];
    *place = places_[i];
    taken_[i] = 1;
    --left_;
    return true;
  }
  int32_t TakeOldest() {
    while (taken_[front_]) ++front_;
    int32_t place = 0;
    Take(Name(names_[front_]), &place);  // the first of its name, as nothing free is older
    return place;
  }
  void Close() {
    size_t n = 0;
    for (size_t i = 0; i < places_.size(); ++i)
      if (!taken_[i]) places_[n] = places_[i], names_[n] = names_[i], ++n;
    places_.resize(n);
    names_.resize(n);
  }
  // The lists only get shorter here, so they go back where they were.
  void Write(uint64_t page) {
    Close();
    const uint64_t places = Ref<uint64_t>(page + 0xa60), names = Ref<uint64_t>(page + 0xa78);
    if (!places_.empty()) memcpy(reinterpret_cast<void*>(places), places_.data(), places_.size() * 4);
    if (!names_.empty()) memcpy(reinterpret_cast<void*>(names), names_.data(), names_.size() * sizeof(Name));
    Ref<uint64_t>(page + 0xa68) = places + places_.size() * 4;
    Ref<uint64_t>(page + 0xa80) = names + names_.size() * sizeof(Name);
  }
  bool Same(uint64_t page) {
    Close();
    const uint64_t places = Ref<uint64_t>(page + 0xa60), names = Ref<uint64_t>(page + 0xa78);
    if (Ref<uint64_t>(page + 0xa68) - places != places_.size() * 4) return false;
    if (Ref<uint64_t>(page + 0xa80) - names != names_.size() * sizeof(Name)) return false;
    if (!places_.empty() && memcmp(reinterpret_cast<const void*>(places), places_.data(), places_.size() * 4)) return false;
    for (size_t i = 0; i < names_.size(); ++i)
      if (!(Ref<Name>(names + i * sizeof(Name)) == names_[i])) return false;
    return true;
  }

 private:
  std::vector<int32_t> places_;
  std::vector<Name> names_;
  std::vector<uint8_t> taken_;
  std::vector<int> next_;  // the next free place with the same name
  std::unordered_map<Name, int, NameHash> first_;
  size_t front_ = 0, left_ = 0;
};
FreeList g_free;

void TakeInTree(uint64_t page, const Name& name, int32_t place) {
  struct {
    Name name;
    int32_t place, pad;
  } entry{name, place, 0};
  uint64_t node = 0;
  Call(kTakePlace, Regs{page + 0xa28, 0, Addr(&entry)}.X(8, Addr(&node)));
}

// The asked pictures put in their order in the page's list, as the routine starts with.
void ListAsked(uint64_t page) {
  Ref<uint8_t>(page + 0xb20) = 0;
  const uint64_t begin = Ref<uint64_t>(page);
  Ref<uint64_t>(page + 8) = begin;
  uint64_t first = Ref<uint64_t>(page + 0x28), anchor = page + 0x20;
  Call(kOrderAsked, {page, begin, Addr(&first), Addr(&anchor)});
  Call(kSortAsked, {Ref<uint64_t>(page), Ref<uint64_t>(page + 8)});
}

void Update(uint64_t page) {
  ListAsked(page);
  g_free.Read(page);
  const uint64_t end = Ref<uint64_t>(page + 8);
  for (uint64_t at = Ref<uint64_t>(page); at != end; at += 0x30) {
    Name name = Ref<Name>(at);
    int32_t place = 0;
    if (g_free.Take(name, &place)) {
      TakeInTree(page, name, place);
      continue;
    }
    if (g_free.Empty()) {
      g_free.Write(page);
      if (Ref<int32_t>(page + 0xae4) == Ref<int32_t>(page + 0xae0)) break;
      Call(kAddTexture, {page});
      g_free.Read(page);
      if (g_free.Empty()) break;
    }
    place = g_free.TakeOldest();
    TakeInTree(page, name, place);
    AtlasPictureLoad(page, Addr(&name), static_cast<uint32_t>(place), at + 0x18);
  }
  g_free.Write(page);
  Call(kEmptyTree, {page + 0x18, Ref<uint64_t>(page + 0x30)});
  Ref<uint64_t>(page + 0x20) = Ref<uint64_t>(page + 0x28) = page + 0x20;
  Ref<uint64_t>(page + 0x30) = 0;
  Ref<uint8_t>(page + 0x38) = 0;
  Ref<uint64_t>(page + 0x40) = 0;
}

struct Node {
  uint64_t right, left, parent, colour;
  Name name;       // +0x20
  int32_t place;   // +0x38
  int32_t number;  // +0x3c: the page, in the atlas's own tree
};

// The node of a name in a tree whose anchor is at `anchor` and root at anchor + 0x10; 0 when it is not there.
uint64_t FindNode(uint64_t anchor, const Name& name) {
  uint64_t best = anchor;
  for (uint64_t node = Ref<uint64_t>(anchor + 0x10); node;) {
    const Node& n = Ref<Node>(node);
    if (Less(n.name, name)) {
      node = n.right;
    } else {
      best = node;
      node = n.left;
    }
  }
  return best == anchor || Less(name, Ref<Node>(best).name) ? 0 : best;
}

uint64_t FindPicture(uint64_t atlas, uint64_t name_at) {
  if (Ref<uint8_t>(atlas + 0xc0)) return 0;
  const Name& name = Ref<Name>(name_at);
  const uint64_t known = FindNode(atlas + 8, name);
  if (!known) return 0;
  const uint64_t page = Ref<uint64_t>(atlas + 8 * static_cast<int64_t>(Ref<Node>(known).number) + 0x38);
  const uint64_t node = FindNode(page + 0xa30, name);
  if (!node) return 0;
  const uint64_t place = Ref<uint64_t>(Ref<uint64_t>(page + 0xaa8) + 8 * static_cast<int64_t>(Ref<Node>(node).place));
  Ref<uint8_t>(place + 0x30) = 1;
  return place;
}

void FindPictureHook(Hooked& h) {
  if (g_mode == 1) return h.SetX(0, FindPicture(h.X(0), h.X(1)));
  const uint64_t ours = FindPicture(h.X(0), h.X(1));
  h.Original();
  ++g_finds;
  if (h.X(0) != ours && ++g_finds_different <= 20) Log("[atlas-src] a picture's place is DIFFERENT at frame %ld\n", FrameNumber());
}

}  // namespace

// 0x1441cc0(page), called by AtlasUpdateHook (camera.cpp) in place of the game's routine.
void AtlasUpdateSource(Hooked& h) {
  const uint64_t page = h.X(0);
  // Nothing asked for, or the buffers are to be given up first: the game's own.
  if (!g_mode || !Ref<uint64_t>(page + 0x40) || Ref<uint8_t>(At(0x1b009dc))) return h.Original();
  const auto names = Ref<uint64_t>(page + 0xa80) - Ref<uint64_t>(page + 0xa78);
  if (names / sizeof(Name) != (Ref<uint64_t>(page + 0xa68) - Ref<uint64_t>(page + 0xa60)) / 4) {
    static int said = 0;
    if (said++ < 5) Log("[atlas-src] a page's two free lists are not as long as each other: left to the game\n");
    return h.Original();
  }
  if (g_mode == 1) return Update(page);

  // Check: the same choices on a copy of the lists, then the game's routine.
  g_free.Read(page);
  h.Original();
  long loads = 0;
  bool grew = false;
  const uint64_t end = Ref<uint64_t>(page + 8);
  for (uint64_t at = Ref<uint64_t>(page); at != end && !grew; at += 0x30) {
    int32_t place = 0;
    if (g_free.Take(Ref<Name>(at), &place)) {
    } else if (g_free.Empty()) {
      grew = true;
    } else {
      place = g_free.TakeOldest();
      ++loads;
    }
    if (!grew) {
      const uint64_t node = FindNode(page + 0xa30, Ref<Name>(at));
      if (!node || Ref<Node>(node).place != place)
        if (++g_different <= 20) Log("[atlas-src] a place is DIFFERENT at frame %ld\n", FrameNumber());
    }
  }
  if (!grew && !g_free.Same(page) && ++g_different <= 20) Log("[atlas-src] the free lists are DIFFERENT at frame %ld\n", FrameNumber());
  if (++g_calls % 2000 == 0)
    Log("[atlas-src] check: %ld page updates, %ld different; %ld finds, %ld different\n", g_calls, g_different, g_finds,
        g_finds_different);
}

void InstallAtlasSource() {
  if (SettingOff("ARC_SRC_ATLAS")) g_mode = 0;
  if (SettingIs("ARC_SRC_ATLAS", 'c')) g_mode = 2;
  if (g_mode) Hook(kFindPicture, FindPictureHook);
}

}  // namespace mods::detail
