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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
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
// A text column with the given words, in the look (font and size, the provider's method +0x10) of a page's element:
// what 0x127ff18 does after asking the provider for the words (+0x18), without that question. 0x140 bytes from the
// menu's block, made by the text column's maker 0x13fdf80(element, font, chars, count, width, size, align, 0, -1,
// colours); align 6 centres on the position. Inside a hook only (the maker's last two arguments are on the stack).
uint64_t PlainText(uint64_t menu, uint64_t index, uint64_t page, uint64_t instance, const std::string& words,
                   float width, uint64_t align = 6, uint64_t fonts = 0) {
  const uint64_t provider = Ref<uint64_t>(menu + 0x28);
  alignas(4) int32_t size = 0;
  const Regs which{provider, index, page, instance, Addr(&size)};
  const uint64_t font = fonts ? Call(fonts, which).x0 : Method(provider, 0x10, which).x0;
  if (!font) return 0;
  const uint64_t block = Ref<uint64_t>(menu + 0x18);
  const uint64_t e = Ref<uint64_t>(block + 8);
  Ref<uint64_t>(block + 0x18) -= 0x140;
  Ref<uint64_t>(block + 8) = e + 0x140;
  std::memset(reinterpret_cast<void*>(e), 0, 0x140);
  const int32_t w = static_cast<int32_t>(std::lround(width));
  CallHookedStack(0x13fdf80,
                  Regs{e, font, Addr(words.c_str()), static_cast<uint64_t>(words.size()), static_cast<uint32_t>(w),
                       static_cast<uint32_t>(size), align, 0},
                  {0xffffffffull, 0});
  Ref<uint8_t>(e + 0xcf) = 0;
  return e;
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

// ---- the grid page's own card and detail pane ------------------------------------------------------------------------
// Not the game's: laid out here by hand for the new store (docs\mockups\store-layout-C.html in tstorecomp), from
// the same makers the card component (10, inBuild03) uses. The words are handed in (StoreGridCardIn, from the card
// functions in store_src.cpp) and drawn with PlainText in the look of that component's elements; only the pictures
// are asked of the provider. Positions are in pixels of the cell; u and v are the layout's
// unit (the width and height of main-page element 1, about 6 pixels at 2560x1440).
//
// A card of the rows: the name across the top, the picture in the middle, the price in a tab flush with the bottom
// edge (a locked card: the lock over a greyed picture and what is needed in place of the price), hairlines on the
// right and bottom, a yellow outline when selected, and one touch area over all of it.
// The pane: the name larger, the picture larger, the description, the information button, and a wide buy button
// across the bottom that is the pane's touch area.
// The width of a text column's words (its width method gives the width it was given): the text keeps at +0x118 a
// 0x28-byte record made by 0x142d210 whose +8 is the laid-out block, with the widest line's width at +0x98 and the
// height at +0x9c (0x142d45c reads it). Run tight1: The Vault 155.9, Go to 115, View 100 in a column 420 or 213 wide.
float WordsWidth(uint64_t e) {
  const uint64_t lay = e ? Ref<uint64_t>(e + 0x118) : 0;
  const uint64_t block = lay ? Ref<uint64_t>(lay + 8) : 0;
  const float w = block ? Ref<float>(block + 0x98) : 0.0f;
  return w > 0.0f && w < 4096.0f ? w : static_cast<float>(Width(e));
}
// The words' laid-out height (+0x9c of the same block), or 0 when there is none to read. (The height method gave a
// height that did not follow a set-text: names were cut to nothing or cut when they fitted, run art2.)
float WordsHeight(uint64_t e) {
  const uint64_t lay = e ? Ref<uint64_t>(e + 0x118) : 0;
  const uint64_t block = lay ? Ref<uint64_t>(lay + 8) : 0;
  const float h = block ? Ref<float>(block + 0x9c) : 0.0f;
  return h > 0.0f && h < 4096.0f ? h : 0.0f;
}

// The pixel size of a file picture's texture, when its file is loaded (false while it is not). A file picture's
// element reports 0 x 0 (runs art4, art5); the game draws it at its texture's size. MenuManager (*0x1ae0128) keeps
// the queued file pictures at +0x560 (0x28 bytes each, count +0x590: kind, group, element at +8, the file's hashed
// name at +0x10); its loader 0x12949c4 makes a key from that name (0x13d499c) and asks the texture cache
// (*0x1afa608) with 0x143d7f0, which answers 0 until the file is loaded. A texture's size is +0x28 and +0x2c
// (pixels) times +0x18 and +0x1c, as 0x1400b7c sizes an element from it.
// file (when not null) gets the queued file's hashed name (entry +0x10, 16 bytes), also while it is not loaded.
bool TextureSize(uint64_t picture, float* tw, float* th, std::string* file = nullptr) {
  const uint64_t manager = Ref<uint64_t>(At(0x1ae0128));
  if (!manager || !picture) return false;
  const int32_t n = Ref<int32_t>(manager + 0x590);
  const uint64_t list = Ref<uint64_t>(manager + 0x560);
  if (!list || n <= 0) return false;
  for (int32_t i = n - 1; i >= 0; --i) {
    const uint64_t entry = list + static_cast<uint64_t>(i) * 0x28;
    if (Ref<uint64_t>(entry + 8) != picture) continue;
    if (file) file->assign(reinterpret_cast<const char*>(entry + 0x10), 16);
    alignas(16) uint8_t key[0x20] = {};
    Call(0x13d499c, Regs{Addr(key), entry + 0x10});
    const uint64_t cache = Ref<uint64_t>(At(0x1afa608));
    const uint64_t tex = cache ? Call(0x143d7f0, Regs{cache, Addr(key)}).x0 : 0;
    if (!tex) return false;
    const float w = static_cast<float>(Ref<int32_t>(tex + 0x28)) * Ref<float>(tex + 0x18);
    const float h = static_cast<float>(Ref<int32_t>(tex + 0x2c)) * Ref<float>(tex + 0x1c);
    if (!(w > 0.0f && h > 0.0f && w < 8192.0f && h < 8192.0f)) return false;
    *tw = w, *th = h;
    return true;
  }
  return false;
}

// A file picture's size (TextureSize), kept by its file once it has been loaded: the game lets go of a picture's file
// when nothing shows it. kept (when not null): whether it came from what was kept.
bool PictureSize(uint64_t picture, float* tw, float* th, bool* kept) {
  static std::unordered_map<std::string, std::pair<float, float>> sizes;
  std::string file;
  if (kept) *kept = false;
  if (TextureSize(picture, tw, th, &file)) {
    if (!file.empty()) sizes[file] = {*tw, *th};
    return true;
  }
  const auto it = file.empty() ? sizes.end() : sizes.find(file);
  if (it == sizes.end()) return false;
  *tw = it->second.first, *th = it->second.second;
  if (kept) *kept = true;
  return true;
}
bool StorePictureSize(uint64_t picture, float* w, float* h) { return PictureSize(picture, w, h, nullptr); }

constexpr float kPriceDrop = 0.07f;  // a price's digits moved down by this share of its line (see the price tab)

void StoreGridCard(uint64_t menu, uint64_t arg, uint32_t instance, const StoreGridCardIn& in, StoreGridCardOut* out) {
  uint64_t* page10 = reinterpret_cast<uint64_t*>(Ref<uint64_t>(menu + 0x1f8 + 8 * 10));
  const uint64_t unit = Ref<uint64_t>(Ref<uint64_t>(menu + 0x1f8) + 8);
  const float u = static_cast<float>(Width(unit)), v = static_cast<float>(Height(unit));
  const float w = in.w, h = in.h;
  const uint64_t e0 = Container(menu, arg);
  page10[0] = e0;
  const auto rect = [&](uint64_t colour, float x, float y, float rw, float rh) {
    const uint64_t e = Rect(menu, colour, std::round(rw), std::round(rh));
    AddChild(e0, e);
    SetSize(e, 1.0f, 1.0f);
    SetPosition(e, std::round(x), std::round(y), 0.0f);
    return e;
  };
  const float line = std::max(1.0f, std::round(u / 4.0f));
  const uint64_t kLine = 0x3a3a3aff, kYellow = 0xffd640ff, kGreen = 0x2c9a33ff, kGreenLit = 0x45c24dff;

  // The frame of a card of the rows; the pane has one hairline down its left edge.
  if (in.pane) {
    rect(kLine, 0, 0, line, h);
  } else {
    if (in.selected) {
      const float t = std::max(2.0f, std::round(u / 2.0f));
      rect(0xffd64020, 0, 0, w, h);
      rect(kYellow, 0, 0, w, t), rect(kYellow, 0, h - t, w, t), rect(kYellow, 0, 0, t, h), rect(kYellow, w - t, 0, t, h);
    } else {
      rect(kLine, w - line, 0, line, h), rect(kLine, 0, h - line, w, line);
    }
  }

  // The name: a text centred on its position, in a strip across the top with room for two lines (2026-12-08: a
  // two-line name ran up into the title bar and the New! tag, most in the cartoon font, run comic1). The strip is
  // two lines high on every card so the pictures line up; a longer name is cut a word at a time with "...". The
  // text's set-text method (+0xb0: characters, count) lays it out again; one line's height is measured on a short
  // probe. (rows a little smaller than the game's card name, as the mockup's 12 to the pane's 17)
  // (A row card's strip starts under the New! tag in its corner, about 5.3 units high: a two-line name from 2 units
  // ran into the tag, run names2.)
  const float name_scale = in.pane ? 1.3f : 0.85f, name_top = (in.pane ? 2.0f : 6.0f) * v;
  float name_h = (in.pane ? 17.0f : 13.0f) * v;
  std::string shown = in.name;
  const uint64_t title = PlainText(menu, 9, 10, instance, shown, (w - 4.0f * u) / name_scale);
  if (title) {
    page10[9] = title;
    AddChild(e0, title);
    SetSize(title, name_scale, name_scale);
    const auto set_text = [&](const std::string& s) { Method(title, 0xb0, Regs{title, Addr(s.c_str()), s.size()}); };
    // Two lines are measured as two lines: one line's height (33.5 in run names1) is less than the line pitch, and
    // 2.4 of it cut every two-line name to one.
    static const std::string kProbe = "Ag", kProbe2 = "Ag\nAg";
    set_text(kProbe);
    const float line_h = WordsHeight(title);
    set_text(kProbe2);
    const float two_h = WordsHeight(title);
    set_text(shown);
    const float full = WordsHeight(title);
    const float most = two_h > line_h * 1.5f ? two_h + 0.25f * line_h : 0.0f;  // (0: the line break not honoured)
    if (g_parts_log) Log("[store-src] Grid name: probe line %.1f, two lines %.1f\n", line_h, two_h);
    if (most > 0.0f && full > 0.0f) {
      while (WordsHeight(title) > most && shown.size() > 4) {
        std::string cut = shown;
        if (cut.size() > 3 && cut.compare(cut.size() - 3, 3, "...") == 0) cut.resize(cut.size() - 3);
        const size_t space = cut.find_last_of(' ');
        cut.resize(space != std::string::npos && space > 0 ? space : cut.size() - 1);
        while (!cut.empty() && (cut.back() == ' ' || cut.back() == ',' || cut.back() == '-')) cut.pop_back();
        shown = cut + "...";
        set_text(shown);
      }
      name_h = std::max(name_h, two_h * name_scale + name_top + 1.0f * v);
    }
    const float th = WordsHeight(title) > 0.0f ? WordsHeight(title) : static_cast<float>(Height(title));
    if (g_parts_log)
      Log("[store-src] Grid name: \"%s\" line %.1f height %.1f shown \"%s\" strip %.0f\n", in.name.c_str(), line_h, th,
          shown.c_str(), name_h);
    // A text grown past its size moves down by the growth (run mock2, the pane); a row's shrunk name is drawn from
    // where it is put (run names2: the shrink correction lifted a two-line name 13 pixels into the card's top).
    SetPosition(title, std::round(w * 0.5f),
                std::round(name_top + std::max(0.0f, (name_h - name_top - th * name_scale) * 0.5f) +
                           th * std::max(0.0f, name_scale - 1.0f)), 0.0f);
  }
  out->title = title;

  // The picture, shrunk (rows) or grown (pane) to its box, and the lock over it.
  // The pane as the mockup (Nick 2026-12-08: "make the details panel layout more like the mockups"): the name, a
  // row for the marks (New!, Limited Time), the picture, the description, the facts as label and value rows, the
  // buy button at the foot.
  const float price_h = in.pane ? 13.0f * v : 9.0f * v;
  const float mark_row = in.pane ? 10.0f * v : 0.0f;
  const float box_y = name_h + (in.pane ? mark_row + 2.0f * v : 0.0f);
  const float box_h = in.pane ? h * 0.30f : h - name_h - price_h - 8.0f * v;
  const float box_w = w - 6.0f * u;
  // The building's picture (element 7). A character that comes with it is added by the caller (in.with_picture: the
  // game's 0xc0503c, placed from this picture's position and scale) once the picture is placed.
  const uint64_t picture = Text(menu, 7, 10, instance, 18, 0);
  page10[7] = picture;
  out->picture = picture;
  AddChild(e0, picture);
  // The picture is drawn centred on its position at its texture's size times its scale. Its size comes from the
  // texture once the file is loaded (TextureSize); until then the page is laid again (out->unsized). Fitted to its
  // box: rows grow small art up to 1.3 (it is a bitmap) and shrink large art to fit (run tex1: art 116 to 236 wide
  // and 176 to 232 high against a box 331 x 145, so at its own size it ran into the name); the pane up to 1.8.
  // A picture's size is kept by its file once loaded: the game lets go of a picture's file when no card shows it, so
  // a row that comes back on a scroll had no size again (run store-grid-size-wheel: Kwik-E-Mart loaded, scrolled away
  // and back, not loaded). With the size kept, the picture is laid at its fitted scale at once and draws at that scale
  // when its file arrives (Nick 2026-12-08: "a new road loads in bigger, then shrinks"). Kept by the file's hashed
  // name, not the card's: several cards share a name with different art (Nature's Shrub and Tree; Nick 2026-12-08:
  // "still seeing occasional re-sizing of art (noticed in nature, with shrubs and trees)").
  float tw = 0.0f, th = 0.0f;
  bool kept = false;
  const bool known = PictureSize(picture, &tw, &th, &kept);
  out->unsized = !known;
  float ps = in.pane ? 1.8f : 1.0f;
  if (known) {
    if (!in.pane) ps = 1.3f;
    ps = std::min({ps, box_w / tw, box_h / th});
  }
  if (g_parts_log)
    Log("[store-src] Grid texture: \"%s\" %s %.0fx%.0f, box %.0fx%.0f, scale %.2f\n", in.name.c_str(),
        kept ? "size kept" : known ? "loaded" : "not loaded", tw, th, box_w, box_h, ps);
  // Not shown until its size is known (Nick 2026-12-08: "i can see art load at one size, then shrink a bit": the
  // first lay drew it at 1.0, the next at its fitted size); the characters wait with it. Hidden by a scale of 0, not
  // SetShown: the menu's lay-out shows the root again after the build (LayoutMenu, 0x13fb900 on the root after
  // 0x1293560), and the pictures hidden with SetShown were drawn in the frame after a scroll (run
  // store-grid-size-wheel, picture b1: the new row's art at 1.0, then at 1.3 six frames later).
  const bool hidden = !known && in.hide_unsized;
  SetSize(picture, hidden ? 0.0f : ps, hidden ? 0.0f : ps);
  SetPosition(picture, std::round(w * 0.5f), std::round(box_y + box_h * 0.5f), 0.0f);
  if (in.with_picture && !hidden) in.with_picture(e0, picture);
  if (in.locked) {
    SetColour(picture, Ref<uint32_t>(Ref<uint64_t>(At(0x1abd878))));  // the game's grey for a locked card's picture
    const uint64_t lock = Graphic(menu, At(0x3b7888) /* "ICO_GENR_LOCK" */, 0);
    page10[10] = lock;
    AddChild(e0, lock);
    const float ls = in.pane ? 1.5f : 0.9f;
    SetSize(lock, ls, ls);
    SetPosition(lock, std::round((w - static_cast<float>(Width(lock)) * ls) * 0.5f),
                std::round(box_y + (box_h - static_cast<float>(Height(lock)) * ls) * 0.5f), 0.0f);
  }

  // Where a banner goes: rows under the picture; the pane in its row under the name.
  out->mark_scale = in.pane ? 0.8f : 0.65f;  // (0.5 was too small to read once the tag was only its words: run tight3)
  out->mark_y = in.pane ? name_h + 1.0f * v : box_y + box_h;

  // The description (the pane: left-aligned under the picture, as the mockup), or what a locked card still needs
  // (rows: centred over where the price would be).
  const float side = 3.0f * u, inner = w - 6.0f * u;
  float text_y = box_y + box_h + (in.pane ? 4.0f * v : 0.0f);
  const float ds = in.pane ? 1.0f : 0.8f;
  if (const uint64_t desc = in.text.empty() ? 0
                            : PlainText(menu, 12, 10, instance, in.text, in.pane ? inner : (w - 5.0f * u) / ds,
                                        in.pane ? 4 : 6)) {
    page10[12] = desc;
    AddChild(e0, desc);
    if (!in.pane) SetSize(desc, ds, ds);
    const float dh = static_cast<float>(Height(desc)) * ds;
    if (in.pane) {
      SetPosition(desc, std::round(side), std::round(text_y), 0.0f);
      text_y += dh + 3.0f * v;
    } else {
      const float room = price_h + 5.0f * v;
      SetPosition(desc, std::round(w * 0.5f), std::round(h - price_h - 5.0f * v + (room - dh) * 0.5f), 0.0f);
    }
  }

  // The pane's facts (the lines of the information bubble) as the mockup's table: one row each under a hairline,
  // the words on the left and the amounts on the right (a building's earnings: each amount with its currency's
  // picture where the game has one by that name), as far as there is room above the buy button.
  if (in.pane && in.facts) {
    const float stop = h - price_h - 5.0f * v;
    int shown = 0;
    for (const StoreGridFact& fact : *in.facts) {
      // The amounts, right to left from the right edge: the number, then its picture to its right.
      std::vector<std::pair<uint64_t, float>> parts;  // element and its width
      float amounts_w = 0.0f, row_h = 0.0f;
      for (const StoreGridAmount& a : fact.amounts) {
        const uint64_t t = PlainText(menu, 12, 10, instance, a.amount, inner * 0.5f, 4);
        if (!t) continue;
        const float tw2 = std::min(WordsWidth(t), inner * 0.5f);
        row_h = std::max(row_h, WordsHeight(t) > 0.0f ? WordsHeight(t) : static_cast<float>(Height(t)));
        parts.push_back({t, tw2});
        amounts_w += tw2;
        uint64_t pic = 0;
        if (!a.picture.empty()) pic = Graphic(menu, Addr(a.picture.c_str()), 0);
        if (g_parts_log)
          Log("[store-src] Grid pane amount \"%s\": picture \"%s\" %s\n", a.amount.c_str(), a.picture.c_str(),
              pic ? "made" : "none");
        if (pic) {
          parts.push_back({pic, -1.0f});  // sized below, once the row's height is known
        }
        amounts_w += 1.0f * u;
      }
      const float words_w = std::max(inner * 0.3f, inner - amounts_w - 2.0f * u);
      const uint64_t row = PlainText(menu, 12, 10, instance, fact.label, words_w, 4);
      if (!row) break;
      const float rh = std::max(row_h, static_cast<float>(Height(row)));
      if (text_y + rh + 2.0f * v > stop) break;  // (the elements stay in the block, not shown)
      rect(kLine, side, text_y, inner, line);
      AddChild(e0, row);
      SetPosition(row, std::round(side), std::round(text_y + 1.0f * v), 0.0f);
      // Place the amounts from the right edge leftward: [number][picture] [number][picture] ...
      float x = side + inner;
      for (size_t i = parts.size(); i-- > 0;) {
        const uint64_t e = parts[i].first;
        AddChild(e0, e);
        if (parts[i].second < 0.0f) {  // a picture: as high as the row's words
          const float gh = static_cast<float>(Height(e)), gw = static_cast<float>(Width(e));
          const float gs = gh > 0.0f ? (rh * 0.9f) / gh : 1.0f;
          SetSize(e, gs, gs);
          x -= gw * gs;
          SetPosition(e, std::round(x), std::round(text_y + 1.0f * v + (rh - gh * gs) * 0.5f), 0.0f);
          x -= 0.5f * u;
        } else {
          x -= parts[i].second;
          SetPosition(e, std::round(x), std::round(text_y + 1.0f * v), 0.0f);
          x -= 1.5f * u;
        }
      }
      text_y += rh + 3.0f * v;
      ++shown;
    }
    out->facts = shown;
  }

  // The price: a green tab with the number and the currency's icon. Rows: flush with the bottom edge, part of the
  // card's one touch area. Pane: a wide button that is the touch area (a lit copy shows while it is held).
  // The tab takes the price's own colour (blue View, pink donuts, a currency's colour) in place of the green.
  const auto price = [&](uint64_t parent, uint64_t colour, int number, int icon, float x, float y, float bw, float bh) {
    const uint64_t base = Rect(menu, in.price_colour ? in.price_colour : colour, std::round(bw), std::round(bh));
    AddChild(parent, base);
    SetSize(base, 1.0f, 1.0f);
    SetPosition(base, std::round(x), std::round(y), 0.0f);
    // The number (smaller than the game's price text) and the icon are centred as one group, a gap between them, so
    // the tab's margin is the same on both sides. The number's own width is its laid-out block's +0x98.
    const float ts = in.pane ? 0.85f : 0.75f;
    uint64_t coin = 0;
    float cw = 0, ch = 0;
    const float cs = in.pane ? 0.9f : 0.6f;
    if (in.coin) {
      // The currency icon: the provider's sprite for the element (no side effects), made as the game makes it.
      coin = Text(menu, static_cast<uint64_t>(icon), 10, instance, 0, 0);
      page10[icon] = coin;
      AddChild(parent, coin);
      cw = static_cast<float>(Width(coin)) * cs;
      ch = static_cast<float>(Height(coin)) * cs;
      float s = cs;
      if (cw <= 0.0f || ch <= 0.0f) {
        // Cash and donuts are sprites of the menu's atlas, which know their size; any other currency's picture is a file
        // (0x951070), which has none until it is loaded (2026-12-10, Nick: Krustyland's ticket hung out of its tab). Made
        // as high as the cash picture is, no wider than 1.6 of that; hidden until its size is known.
        static float cash_h = 0.0f;
        if (cash_h <= 0.0f)
          if (const uint64_t cash = Graphic(menu, Addr("ICO_GENR_MONEY_MD"), 0)) cash_h = static_cast<float>(Height(cash));
        const float want = std::min(bh * 0.85f, (cash_h > 0.0f ? cash_h : bh) * cs);
        float fw = 0.0f, fh = 0.0f;
        if (PictureSize(coin, &fw, &fh, nullptr)) {
          s = std::min(want / fh, 1.6f * want / fw);
          cw = fw * s, ch = fh * s;
        } else {
          out->unsized = true;
          cw = ch = want;
          if (in.hide_unsized) s = 0.0f;
        }
        if (g_parts_log)
          Log("[store-src] Grid price picture: file %.0fx%.0f, shown %.0fx%.0f in a tab %.0f high\n", fw, fh, cw, ch, bh);
      }
      SetSize(coin, s, s);
    }
    uint64_t cost = 0;
    float words_w = 0, th = 0;
    if (!in.price.empty()) {
      cost = PlainText(menu, static_cast<uint64_t>(number), 10, instance, in.price, (bw - 2.0f * u) / ts);
      if (cost) {
        page10[number] = cost;
        AddChild(parent, cost);
        SetSize(cost, ts, ts);
        th = static_cast<float>(Height(cost));
        words_w = std::min(WordsWidth(cost), (bw - 2.0f * u) / ts) * ts;
      }
    }
    const float gap = cost && coin ? 1.0f * u : 0.0f;
    const float start = x + (bw - (words_w + gap + cw)) * 0.5f;
    // (a scaled text grows from its bottom: its top is where it is placed minus height x (scale - 1), run mock2)
    // The line's box has room under the line for letters that hang below it, which a price never has, so centring
    // the box put the digits high: 2 to 3 pixels in both fonts (Nick 2026-12-08, "vertical centering of prices not
    // correct"; measured on runs store-grid-art and store-grid-comic and his own picture). They go down by that
    // share of the line.
    // (run s1 with 0.07 for both: the pane's digits centred to the pixel, the rows' still 1.5 high)
    const float drop = (in.pane ? kPriceDrop : 2.0f * kPriceDrop) * th * ts;
    if (cost) SetPosition(cost, std::round(start + words_w * 0.5f), std::round(y + (bh - th * ts) * 0.5f + th * (ts - 1.0f) + drop), 0.0f);
    if (cost && g_parts_log) Log("[store-src] Grid price: \"%s\" line %.1f, scale %.2f, down %.1f\n", in.price.c_str(), th, ts, drop);
    if (coin) SetPosition(coin, std::round(start + words_w + gap), std::round(y + (bh - ch) * 0.5f), 0.0f);
  };
  const auto touch = [&](int32_t id, float x, float y, float tw, float th, uint64_t idle, uint64_t held) {
    const uint64_t e = TouchArea(menu, arg, static_cast<uint64_t>(static_cast<int64_t>(id)), std::round(tw), std::round(th));
    Ref<uint64_t>(e + 0x138) = idle;
    Ref<uint64_t>(e + 0x140) = held;
    AddChild(e0, e);
    SetSize(e, 1.0f, 1.0f);
    SetPosition(e, std::round(x), std::round(y), 0.0f);
    return e;
  };
  const auto holder = [&] {
    const uint64_t e = Container(menu, arg);
    SetPosition(e, 0.0f, 0.0f, 0.0f);
    return e;
  };
  if (in.pane) {
    // No information button (the game's round "i") on the pane (Nick 2026-12-08: pressing it left the store
    // unresponsive, and the pane already shows what the game's information page would). out->info stays 0; its readers
    // (store_src.cpp, card +0xf8) skip it then. box_y is kept for the layout above.
    (void)box_y;
    if (!in.locked) {
      const float bw = w - 6.0f * u, bx = 3.0f * u, by = h - price_h - 3.0f * v;
      const uint64_t up = holder(), down = holder();
      price(up, kGreen, 18, 17, 0, 0, bw, price_h);
      price(down, kGreenLit, 24, 23, 0, 0, bw, price_h);
      page10[25] = touch(in.id_card, bx, by, bw, price_h, up, down);
    }
  } else {
    // The card's touch area (selects it), then the price tab's over it (buys at once), lit while held.
    if (!in.no_touch) page10[25] = touch(in.id_card, 0, 0, w, h, holder(), holder());
    if (!in.locked) {
      const float bw = std::round(w * 0.5f);
      if (in.id_buy && !in.no_touch) {
        const uint64_t up = holder(), down = holder();
        price(up, kGreen, 18, 17, 0, 0, bw, price_h);
        price(down, kGreenLit, 24, 23, 0, 0, bw, price_h);
        touch(in.id_buy, (w - bw) * 0.5f, h - price_h, bw, price_h, up, down);
      } else {
        price(e0, kGreen, 18, 17, (w - bw) * 0.5f, h - price_h, bw, price_h);
      }
    }
  }
  out->top = e0;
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

uint64_t StorePlainText(uint64_t menu, uint64_t index, uint64_t page, uint64_t instance, const std::string& words,
                        float width, uint64_t align, uint64_t fonts) {
  return PlainText(menu, index, page, instance, words, width, align, fonts);
}
int32_t StoreElementWidth(uint64_t e) { return Width(e); }
int32_t StoreElementHeight(uint64_t e) { return Height(e); }

}  // namespace detail

}  // namespace mods
