// store_layout_src.cpp -- the store screen's layout, 0xb65ca4, from source (local, 2026-12-07).
//
// The store (CustomStoreMenus, menu 91) has no layout file: the game's build calls one routine of 9,300 instructions
// that makes every element of the store screen itself, one block of code per element:
//
//   offsets of the element's name (0x127e8a4: menu, name-list index, page -> out: x, y, width, height, and a size)
//   make the element: graphic 0x127eb54, container 0x1280778, rect 0x12807e4, text 0x127eddc, button 0x1280160,
//                     touch area 0x127f5c8
//   store it in its page's table ([menu + 0x1f8 + 8 * page] + 8 * index)
//   add it to its parent (the parent's method +0xb0)
//   size it (0x13fb5b4) and place it (0x13fb7f0) relative to an anchor element: the anchor's position (+0x48, +0x50)
//   and a multiple of the anchor's size (+0x38 width, +0x40 height), rounded
//   extras: flips, colour (+0x80), hidden (0x13fb900), callbacks (+0x138 / +0x140)
//
// The routine is straight-line machine-made code with three forward branches, so its body here is made by a tool:
// tools\gen_store_layout.py (in tstorecomp) walks the instructions and writes one statement per call or memory
// write into store_layout_body.inc. This file holds the start of the routine by hand (the page tables) and the
// comparison log.
//
// ARC_SRC_STORE_LAYOUT: default on (with ARC_SRC_STORE); 0 the game's own layout.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// A method of a game object: the function at vtable + slot.
inline Result Method(uint64_t object, uint64_t slot, const Regs& regs) {
  return CallHookedAt(Ref<uint64_t>(Ref<uint64_t>(object) + slot), regs);
}

// ---- what the body calls (argument registers checked against each callee's first instructions) ----------------------

// The offsets of a named element: out = x, y, width, height and a size pair. x3 is passed on as the game passes it.
inline void Offsets(uint64_t menu, uint64_t index, uint64_t page, uint64_t x3, float* out) {
  Call(0x127e8a4, Regs{menu, index, page, x3, Addr(out)});
}
// The six kinds of element. Each takes its bytes from the menu's block.
inline uint64_t Graphic(uint64_t menu, uint64_t sprite_name, uint64_t flag) {
  return Call(0x127eb54, Regs{menu, sprite_name, flag}).x0;
}
inline uint64_t Container(uint64_t menu, uint64_t arg) { return Call(0x1280778, Regs{menu, arg}).x0; }
inline uint64_t Rect(uint64_t menu, uint64_t colour, float width, float height) {
  return Call(0x12807e4, Regs{menu, colour}.S(0, width).S(1, height)).x0;
}
inline uint64_t Text(uint64_t menu, uint64_t index, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
  return Call(0x127eddc, Regs{menu, index, a, b, c, d}).x0;
}
inline uint64_t Button(uint64_t menu, uint64_t index, uint64_t a, uint64_t b, uint64_t c, float width, float height) {
  return Call(0x1280160, Regs{menu, index, a, b, c}.S(0, width).S(1, height)).x0;
}
inline uint64_t TouchArea(uint64_t menu, uint64_t arg, uint64_t id, float width, float height) {
  return Call(0x127f5c8, Regs{menu, arg, id}.S(0, width).S(1, height)).x0;
}
inline void SetPosition(uint64_t e, float x, float y, float z) {
  Call(0x13fb7f0, Regs{e}.S(0, x).S(1, y).S(2, z));
}
inline void SetSize(uint64_t e, float width, float height) { Call(0x13fb5b4, Regs{e}.S(0, width).S(1, height)); }
inline void SetShown(uint64_t e, uint64_t shown) { Call(0x13fb900, Regs{e, shown}); }
inline void FlipAcross(uint64_t e) { Call(0x13fb4ec, Regs{e}); }  // mirrored left to right (width negated)
inline void FlipDown(uint64_t e) { Call(0x13fb660, Regs{e}); }    // mirrored top to bottom (height negated)
inline void FlipBoth(uint64_t e) { Call(0x13fb728, Regs{e}); }
inline void MoveBy(uint64_t e, float x, float y, float z) { Call(0x13fb638, Regs{e}.S(0, x).S(1, y).S(2, z)); }
// Two questions to the menu's provider (menu + 0x28): its method +0x50, whose answer's low bit decides each of the
// layout's three optional parts (asked with 0, 2 and 3), and its method +0x48, called once when the layout is done.
inline uint64_t HasPart(uint64_t menu, uint64_t which, uint64_t x2, uint64_t x3) {
  return Call(0x127e9a8, Regs{menu, which, x2, x3}).x0;
}
inline void LayoutDone(uint64_t menu, uint64_t x1, uint64_t x2) { Call(0x127e998, Regs{menu, x1, x2}); }
// An element's own methods.
inline int32_t Width(uint64_t e) { return static_cast<int32_t>(Method(e, 0x38, Regs{e}).x0); }
inline int32_t Height(uint64_t e) { return static_cast<int32_t>(Method(e, 0x40, Regs{e}).x0); }
inline int32_t Left(uint64_t e) { return static_cast<int32_t>(Method(e, 0x48, Regs{e}).x0); }
inline int32_t Top(uint64_t e) { return static_cast<int32_t>(Method(e, 0x50, Regs{e}).x0); }
inline void AddChild(uint64_t parent, uint64_t child) { Method(parent, 0xb0, Regs{parent, child}); }
inline void SetColour(uint64_t e, uint64_t colour) { Method(e, 0x80, Regs{e, colour}); }
// Two more kinds of element, used by the component builders only (arguments from each callee's first instructions).
// 0x127feec passes on to 0x127ff18 with one width; 0x127f794 makes a 0x1b0-byte element that keeps id at +0x90.
inline uint64_t TextInWidth(uint64_t menu, uint64_t index, uint64_t page, uint64_t instance, uint64_t a, float width) {
  return Call(0x127feec, Regs{menu, index, page, instance, a}.S(0, width)).x0;
}
inline uint64_t PressArea(uint64_t menu, uint64_t arg, uint64_t id, float width, float height) {
  return Call(0x127f794, Regs{menu, arg, id}.S(0, width).S(1, height)).x0;
}

// The tables the layout fills, one per page: where the menu keeps the table, and its size in bytes (8 per element).
struct PageTable {
  uint32_t field, bytes;
};
constexpr PageTable kPages[] = {
    {0x1f8, 0x490}, {0x200, 0xb8},  {0x208, 0x10},  {0x210, 0x18},  {0x218, 0x90},  {0x220, 0x420}, {0x228, 0x10},
    {0x230, 0x410}, {0x238, 0x10},  {0x240, 0x2c0}, {0x248, 0x420}, {0x250, 0x408}, {0x258, 0x60},  {0x260, 0x38},
    {0x268, 0x40},  {0x270, 0x18},  {0x278, 0x18},  {0x280, 0x188}, {0x288, 0x190}, {0x290, 0xa8},  {0x298, 0xc0},
    {0x2a0, 0x98},  {0x2a8, 0x78},  {0x2b0, 0x30},  {0x2b8, 0x28},  {0x2c0, 0x18},  {0x2c8, 0x10},
};

// Bytes from the menu's block: [menu + 0x18] holds the cursor at +8 and what is left at +0x18.
uint64_t TakeZeroed(uint64_t menu, uint32_t bytes) {
  const uint64_t block = Ref<uint64_t>(menu + 0x18);
  const uint64_t at = Ref<uint64_t>(block + 8);
  Ref<uint64_t>(block + 0x18) -= bytes;
  Ref<uint64_t>(block + 8) = at + bytes;
  std::memset(reinterpret_cast<void*>(at), 0, bytes);
  return at;
}

uint64_t Mix(uint64_t h, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    h ^= (v >> (i * 8)) & 0xff;
    h *= 0x100000001b3ull;
  }
  return h;
}

// 0x1283c78 -> 0x1281df0 (any menu's layout start, here with its last argument 0): marks the menu as laid out
// (+0xa5), takes a zeroed 0x108-byte root element from the menu's block pool (+0x18: next free +8, bytes left +0x18,
// used flag +0x20) and constructs it (0x1404380, with the layout's second argument as its owner) as the root (+0x10), empties the menu's name table (+0x48
// buckets, +0x50 bucket count, +0x58 node list, +0x60 node count), then reads the name list file (0x1281f04).
void BeginLayout(uint64_t menu, uint64_t owner, uint64_t x2, uint64_t name_list) {
  if (Ref<uint8_t>(menu + 0xa5)) return;
  Ref<uint8_t>(menu + 0xa5) = 1;
  if (const uint64_t pool = Ref<uint64_t>(menu + 0x18)) {
    const uint64_t root = Ref<uint64_t>(pool + 8);
    Ref<uint8_t>(pool + 0x20) = 1;
    Ref<uint64_t>(pool + 0x18) -= 0x108;
    Ref<uint64_t>(pool + 8) = root + 0x108;
    std::memset(reinterpret_cast<void*>(root), 0, 0x108);
    Call(0x1404380, Regs{root, owner});  // the base constructor 0x13fac1c keeps the owner at +0x78
    Ref<uint64_t>(menu + 0x10) = root;
    Ref<uint8_t>(root + 0xcf) = 0;
  }
  Ref<uint32_t>(menu + 0x8c) = 0;
  Ref<uint64_t>(menu + 0x28) = x2;
  if (Ref<uint64_t>(menu + 0x60)) {
    for (uint64_t node = Ref<uint64_t>(menu + 0x58); node;) {
      const uint64_t next = Ref<uint64_t>(node);
      Call(0x19bdd60, Regs{node});  // operator delete
      node = next;
    }
    Ref<uint64_t>(menu + 0x58) = 0;
    for (uint64_t i = 0, n = Ref<uint64_t>(menu + 0x50); i != n; ++i) Ref<uint64_t>(Ref<uint64_t>(menu + 0x48) + 8 * i) = 0;
    Ref<uint64_t>(menu + 0x60) = 0;
  }
  Call(0x1281f04, Regs{menu, name_list, 0});
}

// Test lever (ARC_TEST_STORE_PARTS, e.g. "2=1,3=0"): the store provider's answer to the part question (its method
// +0x50, 0x951d54: x1 = which) is replaced for the parts listed, for both the game's layout and the source one.
// The provider's own answer for part 2 is always 0, and for part 3 it is 1 in the player's own town, so those
// paths of the layout never run otherwise.
int g_forced_part[4] = {-1, -1, -1, -1};

void PartAnswerHook(Hooked& h) {
  const uint64_t which = h.X(1) & 0xffffffff;
  if (which < 4 && g_forced_part[which] >= 0) h.SetX(0, static_cast<uint64_t>(g_forced_part[which]));
  else h.Original();
}

// ---- the 26 components ------------------------------------------------------------------------------------------------
//
// StoreMenusNameList.txt has 27 lists of names: the main page (the layout below) and 26 components, the pieces a
// store page is put together from while it is open (a card, a category button, a header amount, the inventory rows).
// Component k is made by the menu's method 10 + k (StoreMenus, vtable 0x1a05078): builder(menu, arg, instance)
// makes the component's elements from the menu's block, fills page k's table, and returns the top element. The
// builders are machine-made like the layout, so tools\gen_store_parts.py (in tstorecomp) writes them too.
//
// ARC_SRC_STORE_PARTS: default on (with ARC_SRC_STORE); 0 the game's own builders.
#include "store_parts_body.inc"

bool g_parts_source = true;
bool g_parts_log = false;  // ARC_SRC_STORE_LOG=1: one line per component built, the same in both modes
bool g_parts_both = false; // ARC_SRC_STORE_PARTS=both (test): every component built by both and compared
// With the log on: the bytes of every countdown (component 12) built since the page's build began. A countdown's
// elements change with the clock, so a hash of the block that is to be the same in two runs leaves them out.
std::vector<std::pair<uint64_t, uint64_t>> g_clock_parts;
void NoteClockPart(const StorePart* part, uint64_t from, uint64_t block) {
  if (g_parts_log && part && block && part->method == 22) g_clock_parts.emplace_back(from, Ref<uint64_t>(block + 8));
}

void PartHook(Hooked& h) {
  const uint64_t menu = h.X(0), arg = h.X(1);
  const uint32_t instance = static_cast<uint32_t>(h.X(2));
  const StorePart* part = nullptr;
  for (const StorePart& p : kStoreParts) {
    if (At(p.address) == h.Target()) part = &p;
  }
  const uint64_t block = Ref<uint64_t>(menu + 0x18);
  const uint64_t from = block ? Ref<uint64_t>(block + 8) : 0;
  if (part && block && g_parts_both) {
    // Test: the game's builder, then the source one over the same bytes of the block, and the two results compared
    // word by word. Both run in one process over the same addresses, so only what each allocated for itself can
    // differ: a heap pointer (upper half 0x100 to 0x7fff, outside the block and the image) is compared as 1.
    // What the source one made is what stays.
    const uint64_t first = Ref<uint64_t>(menu + 0x1f8), left = Ref<uint64_t>(block + 0x18);
    const auto words = [&](std::vector<uint64_t>& out) {
      const uint64_t end = Ref<uint64_t>(block + 8);
      for (uint64_t p = from; p + 8 <= end; p += 8) {
        uint64_t v = Ref<uint64_t>(p);
        const bool known = (v >= first && v < end) || (v >= Base() && v < Base() + 0x2000000);
        if (!known && (v >> 32) >= 0x100 && (v >> 32) <= 0x7fff) v = 1;
        out.push_back(v);
      }
    };
    std::vector<uint64_t> game, src;
    h.Original();
    const uint64_t game_top = h.X(0);
    words(game);
    Ref<uint64_t>(block + 8) = from;
    Ref<uint64_t>(block + 0x18) = left;
    const uint64_t src_top = part->build(menu, arg, instance);
    words(src);
    h.SetX(0, src_top);
    NoteClockPart(part, from, block);
    size_t at = 0;
    while (at < game.size() && at < src.size() && game[at] == src[at]) ++at;
    if (game.size() == src.size() && at == game.size() && game_top == src_top) {
      Log("[store-src] both Part %d instance %u: same, %llu bytes\n", part->method - 10, instance,
          static_cast<unsigned long long>(game.size() * 8));
    } else {
      Log("[store-src] both Part %d instance %u: DIFFERENT, game %llu bytes src %llu, first at +%llx (%llx / %llx), "
          "top %llx / %llx\n",
          part->method - 10, instance, static_cast<unsigned long long>(game.size() * 8),
          static_cast<unsigned long long>(src.size() * 8), static_cast<unsigned long long>(at * 8),
          static_cast<unsigned long long>(at < game.size() ? game[at] : 0),
          static_cast<unsigned long long>(at < src.size() ? src[at] : 0),
          static_cast<unsigned long long>(game_top - first), static_cast<unsigned long long>(src_top - first));
    }
    return;
  }
  if (part && g_parts_source) h.SetX(0, part->build(menu, arg, instance));
  else h.Original();
  NoteClockPart(part, from, block);
  if (!g_parts_log || !part || !block) return;
  // What the builder took from the block, hashed with addresses made relative as in LogStoreLayout.
  const uint64_t first = Ref<uint64_t>(menu + 0x1f8), end = Ref<uint64_t>(block + 8), top = h.X(0);
  uint64_t hash = 0xcbf29ce484222325ull;
  for (uint64_t p = from; p + 8 <= end; p += 8) {
    uint64_t v = Ref<uint64_t>(p);
    if (v >= first && v < end) v = v - first + 0x10;
    else if (v >= Base() && v < Base() + 0x2000000) v -= Base();
    else if (v > 0x100000000ull && v < 0x800000000000ull) v = 1;
    hash = Mix(hash, v);
  }
  Log("[store-src] %s Part %d instance %u: %llu bytes at %llx, top %llx, hash %016llx\n",
      g_parts_source ? "src" : "game", part->method - 10, instance, static_cast<unsigned long long>(end - from),
      static_cast<unsigned long long>(from - first), static_cast<unsigned long long>(top >= first ? top - first : top),
      static_cast<unsigned long long>(hash));
}

}  // namespace

namespace detail {

bool InClockPart(uint64_t address) {
  for (const auto& r : g_clock_parts) {
    if (address >= r.first && address < r.second) return true;
  }
  return false;
}
void ForgetClockParts() { g_clock_parts.clear(); }

void InstallStoreParts(bool source, bool log) {
  g_parts_source = source && !SettingOff("ARC_SRC_STORE_PARTS");
  g_parts_log = log;
  g_parts_both = SettingIs("ARC_SRC_STORE_PARTS", 'b');
  if (!g_parts_source && !g_parts_log && !g_parts_both) return;
  for (const StorePart& p : kStoreParts) Hook(p.address, PartHook);
  Log("[store-src] store components: %s\n",
      g_parts_both ? "TEST: built by both and compared" : g_parts_source ? "from source" : "the game's own");
}

void InstallStoreLayoutTest() {
  const char* v = Setting("ARC_TEST_STORE_PARTS");
  if (!v || !*v) return;
  for (const char* p = v; *p; ++p) {
    if (p[0] >= '0' && p[0] <= '3' && p[1] == '=' && (p[2] == '0' || p[2] == '1')) g_forced_part[p[0] - '0'] = p[2] - '0';
  }
  Hook(0x951d54, PartAnswerHook);
  Log("[store-src] TEST: layout part answers forced: %s\n", v);
}

void StoreLayoutSource(uint64_t menu, uint64_t arg, uint64_t x2) {
  if (Ref<uint8_t>(menu + 0xa5)) return;  // already built
  Ref<uint8_t>(menu + 0xa4) = 0x1b;       // 27 pages

  // The header (calloc of two bytes per page, 0x127eb34), filled from three constant blocks.
  const uint64_t head = Call(0x127eb34, Regs{menu}).x0;
  Ref<uint64_t>(menu + 0x20) = head;
  std::memcpy(reinterpret_cast<void*>(head), reinterpret_cast<const void*>(At(0x3e4230)), 16);
  std::memcpy(reinterpret_cast<void*>(head + 0x10), reinterpret_cast<const void*>(At(0x3e44d0)), 16);
  Ref<uint32_t>(head + 0x30) = 0x30005;
  std::memcpy(reinterpret_cast<void*>(head + 0x20), reinterpret_cast<const void*>(At(0x3e4ef0)), 16);
  Ref<uint16_t>(head + 0x34) = 2;

  // The name list: the offsets of every named element, per page.
  if (SettingOff("ARC_SRC_STORE_LAYOUT_BEGIN")) Call(0x1283c78, Regs{menu, arg, x2, At(0x3558de)});
  else BeginLayout(menu, arg, x2, At(0x3558de));  // "StoreMenusNameList.txt"

  uint64_t* page[27];  // page[p][i] = element i of page p
  for (int p = 0; p < 27; ++p) {
    const uint64_t table = TakeZeroed(menu, kPages[p].bytes);
    Ref<uint64_t>(menu + kPages[p].field) = table;
    page[p] = reinterpret_cast<uint64_t*>(table);
  }

  // The menu's size in whole pixels: its size (+0x94, +0x98) times two constants, rounded.
  for (int i = 0; i < 2; ++i) {
    const float v = std::round(Ref<float>(menu + 0x94 + 4 * i) * Ref<float>(At(0x3e5950) + 4 * i));
    Ref<uint32_t>(menu + 0x9c + 4 * i) = v > 0.0f ? static_cast<uint32_t>(v) : 0;
  }

  // What the body reads of the menu, none of it changed while the body runs: the element everything hangs from,
  // and the menu's size. (The game reads them from the menu each time.)
  const uint64_t root = Ref<uint64_t>(menu + 0x10);
  const float menu_width = Ref<float>(menu + 0x94), menu_height = Ref<float>(menu + 0x98);
  float out[6] = {};
#include "store_layout_body.inc"
}

// One line for the whole block the layout filled, and one per element, the same in both modes: addresses inside
// the block are written relative to the first table, addresses in the game's image relative to the image, any
// other pointer as 1.
void LogStoreLayout(const char* mode, uint64_t menu) {
  const uint64_t first = Ref<uint64_t>(menu + 0x1f8);
  const uint64_t block = Ref<uint64_t>(menu + 0x18);
  if (!first || !block) return;
  const uint64_t end = Ref<uint64_t>(block + 8);
  const auto word = [&](uint64_t v) -> uint64_t {
    if (v >= first && v < end) return v - first + 0x10;
    if (v >= Base() && v < Base() + 0x2000000) return v - Base();
    if (v > 0x100000000ull && v < 0x800000000000ull) return 1;  // a heap pointer, live or stale
    return v;
  };
  uint64_t all = 0xcbf29ce484222325ull, part = 0xcbf29ce484222325ull;
  for (uint64_t p = first; p + 8 <= end; p += 8) {
    all = Mix(all, word(Ref<uint64_t>(p)));
    part = Mix(part, word(Ref<uint64_t>(p)));
    if (((p + 8 - first) & 0xfff) == 0 || p + 16 > end) {
      Log("[store-src] %s LayoutPart %llx: %016llx\n", mode, static_cast<unsigned long long>((p - first) & ~0xfffull),
          static_cast<unsigned long long>(part));
      part = 0xcbf29ce484222325ull;
    }
  }
  Log("[store-src] %s Layout: block of %llu bytes, hash %016llx, parts %d %d %d\n", mode,
      static_cast<unsigned long long>(end - first), static_cast<unsigned long long>(all),
      static_cast<int>(HasPart(menu, 0, 0, 0) & 1), static_cast<int>(HasPart(menu, 2, 0, 0) & 1),
      static_cast<int>(HasPart(menu, 3, 0, 0) & 1));
  int page_number = 0;
  for (const PageTable& page : kPages) {
    const uint64_t table = Ref<uint64_t>(menu + page.field);
    for (uint32_t i = 0; table && i < page.bytes / 8; ++i) {
      const uint64_t e = Ref<uint64_t>(table + 8 * i);
      if (e < first || e + 0x108 > end) continue;
      uint64_t h = 0xcbf29ce484222325ull;
      for (uint64_t p = e; p < e + 0x108; p += 8) h = Mix(h, word(Ref<uint64_t>(p)));
      Log("[store-src] %s Element %d.%u: at %llx type %llx pos %g %g %g size %g %g hash %016llx\n", mode, page_number,
          i, static_cast<unsigned long long>(e - first), static_cast<unsigned long long>(Ref<uint64_t>(e) - Base()),
          Ref<float>(e + 0x14), Ref<float>(e + 0x24), Ref<float>(e + 0x34), Ref<float>(e + 0xc4), Ref<float>(e + 0xc8),
          static_cast<unsigned long long>(h));
      if (page_number == 0 && i < 2 && SettingIs("ARC_TEST_STORE_LAYOUT_DUMP", '1')) {
        for (uint64_t p = e; p < e + 0x108; p += 8)
          Log("[store-src] %s Dump %u +%llx: %016llx\n", mode, i, static_cast<unsigned long long>(p - e),
              static_cast<unsigned long long>(word(Ref<uint64_t>(p))));
      }
    }
    ++page_number;
  }
}

}  // namespace detail

}  // namespace mods
