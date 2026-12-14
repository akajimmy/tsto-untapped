// store_src.cpp -- the store's flow, rewritten as readable C++ (local; pilot 2026-12-02, store flow 2026-12-07).
//
// Each function here stands in for the game's function at the same address and must do what it did; mods that change
// behaviour stay in store.cpp. Written from Ghidra's decompile (_deps\decomp\store) checked line by line against the
// instructions (tools\re.py fn ADDRESS): Ghidra had the build's two branches swapped and dropped arguments in places,
// so the instructions decide. Names from CODE-MAP section 11.
//
//   0x8efc14  Open(store)                          the store is opened
//   0x8f01b8  Reload(store)                        re-read the store file when asked (+0x329) and rebuild the categories
//   0x8f0aac  SelectCategory(store)                pick the category to show (+0x1a8)
//   0x8f0d28  ShowCategory(store, category, a, b)  a tab switch: fill the category's cards and open its page
//   0xc00400  OpenPage(menu, store, category)      the store menu's page for a category (the pilot)
//   0xc0132c  Size(menu)                           store menu method 7: the size of what the build will make
//   0xc0146c  Build(menu, arg)                     store menu method 2: build, then place the title-bar buttons
//   0x97afb0  ParseItem(item, element, apply, all) one entry of the store file into a store item (2026-12-07)
//   0x99d1b8  BuildDisplay(category, shown, n)     the cards a category shows, in order (2026-12-07; _deps\decomp\display)
//
// ARC_SRC_STORE: default on (these functions from source); 0 the game's own. ARC_SRC_STORE_LOG=1 logs the store's state
// after each of them, in either mode, so a run of each can be compared line by line (tools: diff the [store-src]
// lines). The build (0xc0146c) is hooked by store.cpp, which calls StoreBuildSource here in place of the game's.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods_internal.h"
#include "store_card.h"

namespace mods {

using namespace game;

namespace {

// ---- game functions and globals this file uses ----------------------------------------------------------------------

constexpr uint64_t kOperatorNew = 0x19bdd80;        // operator new(size)          (import stub)
constexpr uint64_t kOperatorDelete = 0x19bdd60;     // operator delete(p)          (import stub)
constexpr uint64_t kOperatorDeleteArr = 0x19bdd50;  // operator delete[](p)        (import stub)
constexpr uint64_t kMemmove = 0x19bdd70;            // memmove(dst, src, n)        (import stub)
constexpr uint64_t kAlloc = 0x12cbbb0;              // the game's allocator (size, 0, 0, 0, 0, 0)
constexpr uint64_t kMenuManagerGlobal = 0x1ae0128;  // MenuManager* (made on first use)
constexpr uint64_t kMenuManagerCtor = 0x129255c;    // MenuManager::MenuManager(this), object 0x628 bytes
constexpr uint64_t kMenuManagerGetMenu = 0x1293234; // MenuManager::GetMenu(this, id, 1)
constexpr uint64_t kMenuManagerShowMenu = 0x1292e70;// MenuManager::ShowMenu(this, id, provider, 0, 0, 0)
constexpr uint64_t kStoreClosePage = 0xc00638;      // CustomStoreMenus: close the open page
constexpr uint64_t kCardIdForEntry = 0x964084;      // one entry of a category's id list -> the id the menu keeps
constexpr uint64_t kPageContentCtor = 0x94e6d0;     // page content object (0x20 bytes)(this, store, menu, category)
constexpr uint64_t kPageProviderCtor = 0x7d5e18;    // page provider (0x178 bytes)(this, menu91, content, menu+0x2d8, 0)
constexpr uint64_t kAssign = 0x6eed04;              // game string assign(string, begin, end)
constexpr uint64_t kFormat = 0x70047c;              // game string format(string, fmt, ...)
constexpr uint64_t kSubstitute = 0xe754a8;          // substitution check(value, out, flags)
constexpr uint64_t kIdText = 0x13d38f0;             // string id -> its text (const char*)
constexpr uint64_t kIdOf = 0x13d3a00;               // game string -> its string id
constexpr uint64_t kEmptyIdSlot = 0x1abcab0;        // slot -> the global holding the empty text's id
constexpr uint64_t kSetVisible = 0x13fb900;         // menu element: set visible(element, flag)
constexpr uint64_t kSetPosition = 0x13fb7f0;        // MenuElement::SetPosition(element; s0 x, s1 y, s2 z)
constexpr int kStoreMenuId = 0x5b;                  // 91, CustomStoreMenus

// Singletons the flow touches: global, object size, constructor (each made on first use, as the game does).
struct Single {
  uint64_t global, size, ctor;
};
constexpr Single kGameState{0x1adfb98, 0x58, 0xd4d578};      // its state number: 0xd4ee08
constexpr Single kStoreHub{0x1adfe10, 0x80, 0x9ea55c};       // categories handled elsewhere: 0x9ea8c0(hub, name)
constexpr Single kRecommend{0x1adf388, 0xb0, 0xd8cb68};      // build menu recommendation
constexpr Single kGameData{0x1adf8b0, 0x150, 0x10861d4};     // +0xa0 the game's tuning values
constexpr Single kScripts{0x1adf7e8, 0xf0, 0xf774ac};        // the script manager
constexpr Single kStoreOpen{0x1ae35b8, 0x138, 0xf5a91c};     // told when the store opens (0xf5cf34)
constexpr Single kStoreFocus{0x1ae1ab8, 0x40, 0xc1505c};     // a card to focus per store (0xc15730)
constexpr Single kStoreItems{0x1ae47f8, 0x60, 0xf3f094};     // per-item state (0xf40cb0, 0xf4052c)
constexpr Single kTutorial{0x1ae4528, 0x300, 0x99399c};      // 0x994d5c(it, 0x13)

// Store object fields (CODE-MAP "Store object"; the ones read here and nowhere else are named by offset).
constexpr uint64_t kStoreName = 0x48;         // game string: the store's name (empty for the main store)
constexpr uint64_t kStoreFile = 0x30;         // game string: the store file last read
constexpr uint64_t kCurrent = 0x1a8;          // the category shown
constexpr uint64_t kWanted = 0x278;           // string id of the category asked for (go-to), empty id for none
constexpr uint64_t kFirstVisibles = 0x2c8;    // this store's table: category id -> first visible card
constexpr uint64_t kPageMenu = 0x250;         // the store menu (menu 91)
constexpr uint64_t kPageKind = 0x2d0;         // 0 closed, 1 front page, 2 a category, 3 recommendation

// Category fields.
constexpr uint64_t kCatCards = 0x0;      // vector of cards (8-byte entries): begin +0, end +8
constexpr uint64_t kCatName = 0x48;      // string id
constexpr uint64_t kCatKind = 0x70;      // 0 on the front page
constexpr uint64_t kCatFocus = 0x98;     // focus index, -1 none
constexpr uint64_t kCatFlagC8 = 0xc8;    // byte

// CustomStoreMenus (menu 91) fields (CODE-MAP "Store on resize", "Store wheel").
constexpr uint64_t kMenuShowing = 0xa5;      // byte: the page is on screen
constexpr uint64_t kMenuStore = 0x2e0;       // the store object
constexpr uint64_t kMenuContent = 0x2e8;     // page content object (owned)
constexpr uint64_t kMenuProvider = 0x2f0;    // page provider (owned)
constexpr uint64_t kMenuCategory = 0x2f8;    // the category shown
constexpr uint64_t kMenuIdsBegin = 0x300;    // the page's ids: a vector<int32> (begin, end, capacity end)
constexpr uint64_t kMenuIdsEnd = 0x308;
constexpr uint64_t kMenuIdsCap = 0x310;
constexpr uint64_t kMenuState370 = 0x370;    // int, reset on open (meaning not known)
constexpr uint64_t kMenuFlag381 = 0x381;     // byte, reset on open (meaning not known)
constexpr uint64_t kCategoryIdsBegin = 0x30; // category: vector<int32> of entries (begin, end)
constexpr uint64_t kCategoryIdsEnd = 0x38;

// ---- small helpers ----------------------------------------------------------------------------------------------------

uint64_t Call0(uint64_t fn, Regs r) { return CallHooked(fn, r).x0; }
bool CallBool(uint64_t fn, Regs r) { return (CallHooked(fn, r).x0 & 1) != 0; }

template <typename T>
void Set(uint64_t addr, T v) { Ref<T>(addr) = v; }

uint64_t Singleton(const Single& s) {
  uint64_t p = Ptr(At(s.global));
  if (!p) {
    p = Call0(kOperatorNew, Regs{s.size});
    CallHooked(s.ctor, Regs{p});
    Ref<uint64_t>(At(s.global)) = p;
  }
  return p;
}

uint64_t MenuManager() { return Singleton(Single{kMenuManagerGlobal, 0x628, kMenuManagerCtor}); }

uint64_t EmptyId() { return Ptr(Ptr(At(kEmptyIdSlot))); }

// The game's state number is one of the store-capable states (2, 3, 4, 10, 18, 20, 22; the mask 0x50041c).
bool StoreState() {
  const uint32_t s = static_cast<uint32_t>(Call0(0xd4ee08, Regs{Singleton(kGameState)}));
  return s <= 0x16 && ((1u << s) & 0x50041cu) != 0;
}

int32_t Cards(uint64_t cat) {
  return static_cast<int32_t>((Ptr(cat + kCatCards + 8) - Ptr(cat + kCatCards)) >> 3);
}

// 0x99cc6c: the store's front page (byte +0xc8 set, kind 0).
const char* CatName(uint64_t cat);
// An inventory page (Inventory, Inventory_Characters, Inventory_Consumables): its first page passes the front-page
// test too (run store-grid-inv-grid: laid out as Featured, a state switch then called address 0).
bool InventoryCat(uint64_t cat) {
  const char* n = cat ? CatName(cat) : nullptr;
  return n && std::strncmp(n, "Inventory", 9) == 0;
}
bool FrontPage(uint64_t cat) {
  return cat && Get<uint8_t>(cat + kCatFlagC8) && Get<int32_t>(cat + kCatKind) == 0 && !InventoryCat(cat);
}

// A game string (24 bytes): text at +0; inline when +0 points at +9, length the signed byte at +8; else end at +8.
uint64_t StrBegin(uint64_t s) { return Ptr(s); }
uint64_t StrEnd(uint64_t s) {
  return Ptr(s) == s + 9 ? s + 9 + static_cast<int64_t>(Get<int8_t>(s + 8)) : Ptr(s + 8);
}
bool StrEmpty(uint64_t s) { return StrBegin(s) == StrEnd(s); }

// A game string the host owns for the length of a call (the game's own are on its stack): empty and inline at first;
// whatever the game puts in it is freed as the game frees its locals.
struct TempString {
  uint64_t w[3];
  TempString() { Reset(); }
  explicit TempString(const char* text) {
    Reset();
    const size_t n = std::strlen(text);
    if (n + 1 < 16) {
      std::memcpy(reinterpret_cast<char*>(Addr(this)) + 9, text, n + 1);
      reinterpret_cast<int8_t*>(Addr(this))[8] = static_cast<int8_t>(n);
    } else {
      heap.assign(text, n);
      w[0] = Addr(heap.data());
      w[1] = w[0] + n;
      w[2] = w[1] + 1;
    }
  }
  ~TempString() {
    const uint64_t p = w[0];
    if (heap.empty() && p != Addr(this) + 9 && p && static_cast<int64_t>(w[2] - p) >= 2)
      Call(kOperatorDeleteArr, Regs{p});
  }
  void Reset() {
    w[0] = Addr(this) + 9;
    w[1] = 0;  // +8 and +9: length 0, terminator
    w[2] = 0;
  }
  uint64_t at() const { return Addr(this); }
  uint64_t text() const { return w[0]; }
  std::string heap;
};

// The store's name, or when it is empty the default the game uses (0x8fa108).
uint64_t StoreNameOrDefault(uint64_t store) {
  const uint64_t name = store + kStoreName;
  return StrEmpty(name) ? Call0(0x8fa108, Regs{store}) : name;
}

// A circular list owned at a field (the cleared page state +0x2d8): each node delete[], the head delete.
void FreeRing(uint64_t field) {
  const uint64_t head = Ptr(field);
  if (!head) return;
  for (uint64_t n = Ptr(head); n != head;) {
    const uint64_t next = Ptr(n);
    Call(kOperatorDeleteArr, Regs{n});
    n = next;
  }
  Call(kOperatorDelete, Regs{head});
}

// The game's search trees keyed by a 64-bit value at node +0x20 (children at +0 and +8, the +8 side when the node's key
// is not less than the one looked for): the node whose key equals it, or 0.
uint64_t TreeFind(uint64_t end, uint64_t root, uint64_t key) {
  uint64_t best = end;
  for (uint64_t n = root; n;) {
    const bool geq = Ptr(n + 0x20) >= key;
    if (geq) best = n;
    n = Ptr(n + (geq ? 8 : 0));
  }
  if (best == end || key < Ptr(best + 0x20)) return 0;
  return best;
}

// This store's first-visible table (store +0x2c8: root at +0x18, end at +8): the node for a category, or 0.
uint64_t FirstVisibleNode(uint64_t store, uint64_t cat) {
  const uint64_t table = Ptr(store + kFirstVisibles);
  if (!table || !cat) return 0;  // the game would fault here; never seen
  return TreeFind(table + 8, Ptr(table + 0x18), Ptr(cat + kCatName));
}

// Does the store hub handle this category itself (0x9ea8c0 with the category's name as a game string)?
bool HubHandles(uint64_t cat) {
  const uint64_t hub = Singleton(kStoreHub);
  const uint64_t text = Call0(kIdText, Regs{cat + kCatName});
  TempString name(text ? reinterpret_cast<const char*>(text) : "");
  return CallBool(0x9ea8c0, Regs{hub, name.at()});
}

// The flow's own functions call each other through their hooks, as the game's calls do, so a run from source and a run
// of the game's own log the same lines and any other hook on them still runs.
constexpr uint64_t kReload = 0x8f01b8, kSelect = 0x8f0aac, kShow = 0x8f0d28;
void CallReload(uint64_t store) { CallHooked(kReload, Regs{store}); }
void CallSelect(uint64_t store) { CallHooked(kSelect, Regs{store}); }

// 0x8f30d0(store, &{a, b}, flag): set the page's start.
void SetStart(uint64_t store, int32_t a, int32_t b, uint64_t flag) {
  int32_t pair[2] = {a, b};
  CallHooked(0x8f30d0, Regs{store, Addr(pair), flag});
}

// ---- 0x8f0aac SelectCategory(store) ----------------------------------------------------------------------------------
// Picks the category to show into +0x1a8: the one a go-to asked for (+0x190 while +0x1a3 is set), the store hub's
// (+0x230 while +0x334 is set), or the first of the store's categories (the fixed slots +0x1e8 to +0x230, then the
// list +0x238) whose name is the wanted one (+0x278; any when that is empty).
void SelectCategory(uint64_t store) {
  if (StoreState()) Set<uint64_t>(store + kWanted, EmptyId());
  const uint64_t asked = Ptr(store + 0x190);
  if (asked && Get<uint8_t>(store + 0x1a3)) {
    Set<uint64_t>(store + kCurrent, asked);
    if (Get<int32_t>(store + 0x158) == 0xe) {
      Set<int32_t>(asked + kCatFocus, Get<int32_t>(store + 0x188));
      return;
    }
    SetStart(store, Get<int32_t>(store + 0x198), 0, 0);
    return;
  }
  if (Get<uint8_t>(store + 0x334)) {
    Set<uint64_t>(store + kCurrent, Ptr(store + 0x230));
    return;
  }
  const uint64_t wanted_slot = store + kWanted;
  auto matches = [&](uint64_t cat) {
    return cat && (Ptr(wanted_slot) == 0 || Ptr(cat + kCatName) == Ptr(wanted_slot));
  };
  uint64_t chosen = 0;
  bool store_it = false;
  const uint64_t first = Ptr(store + 0x1e8);
  if (matches(first)) {
    chosen = first;
    store_it = true;
  } else if (Ptr(store + kCurrent)) {
    chosen = Ptr(store + kCurrent);  // keep the one shown
  } else {
    for (uint64_t slot = 0x1f0; slot <= 0x230 && !store_it; slot += 8)
      if (matches(Ptr(store + slot))) {
        chosen = Ptr(store + slot);
        store_it = true;
      }
    for (uint64_t p = Ptr(store + 0x238); !store_it && p != Ptr(store + 0x240); p += 8)
      if (matches(Ptr(p))) {
        chosen = Ptr(p);
        store_it = true;
      }
  }
  if (store_it) Set<uint64_t>(store + kCurrent, chosen);
  if (Get<uint8_t>(store + 0x1a3) || asked != chosen) return;
  SetStart(store, Get<int32_t>(store + 0x198), 0, 0);
}

// ---- 0x8f01b8 Reload(store) ------------------------------------------------------------------------------------------
// Only when a reload was asked for (+0x329) and no page is being opened (+0x32a). Reads the store file again when the
// store's name changed or a reload was forced (+0x338), then rebuilds the categories (0x9a2a9c) and their extras.
void Reload(uint64_t store) {
  if (!Get<uint8_t>(store + 0x329) || Get<uint8_t>(store + 0x32a)) return;
  Set<uint8_t>(store + 0x329, 0);
  Set<uint8_t>(store + 0x1a1, Get<uint8_t>(store + 0x32f));
  const uint64_t name = StoreNameOrDefault(store);
  const uint64_t file = store + kStoreFile;

  bool read_again = true;
  if (Ptr(store + 0xd8) != Ptr(store + 0xe0)) {
    const uint64_t n = StrEnd(file) - StrBegin(file);
    if (n == StrEnd(name) - StrBegin(name) &&
        std::memcmp(reinterpret_cast<const void*>(StrBegin(file)), reinterpret_cast<const void*>(StrBegin(name)),
                    n) == 0 &&
        !Get<uint8_t>(store + 0x338))
      read_again = false;
  }
  bool was_read = false;
  if (read_again) {
    Set<uint8_t>(store + 0x338, 0);
    CallHooked(0x8efa5c, Regs{store});
    Set<uint64_t>(store + kFirstVisibles, 0);
    Set<uint64_t>(store + kWanted, EmptyId());
    if (name != file) CallHooked(kAssign, Regs{file, StrBegin(name), StrEnd(name)});
    // The file to read: Store_GameConfig:StoreFile:NAME through the substitution check (flag 1), else the name.
    TempString key, path;
    static const char kFmt[] = "%s%s", kPrefix[] = "Store_GameConfig:StoreFile:";
    CallHooked(kFormat, Regs{key.at(), Addr(kFmt), Addr(kPrefix), StrBegin(file)});
    if (!CallBool(kSubstitute, Regs{key.text(), path.at(), 1}))
      CallHooked(kAssign, Regs{path.at(), StrBegin(file), StrEnd(file)});
    const bool ok = (CallHookedStack(0x95ef7c,
                                     Regs{path.text(), Get<uint8_t>(store + 0x333) == 0 ? 1ull : 0ull, store + 0xd8,
                                          store + 0xf0, store + 0x320, store + 0x280, store + 0x288, store + 0x120},
                                     {store + 0x108, store + 0x138, 0})
                         .x0 & 1) != 0;
    if (!ok) return;  // the file could not be read: nothing else changes
    CallHooked(0x946328, Regs{});
    was_read = true;
  }

  // This store's first-visible table, from the map at +0x290 keyed by the store name's id (made when missing).
  if (!Ptr(store + kFirstVisibles)) {
    const uint64_t id = Call0(kIdOf, Regs{name});
    uint64_t node = TreeFind(store + 0x298, Ptr(store + 0x2a8), id);
    if (!node) {
      // The pair to insert: the id, then an empty table (its header points at itself), as the game builds it.
      uint64_t kv[7] = {};
      kv[0] = id;
      kv[2] = Addr(&kv[2]);
      kv[3] = Addr(&kv[2]);
      uint64_t inserted = 0;
      CallHooked(0x903574, Regs{store + 0x290, 0, Addr(kv)}.X(8, Addr(&inserted)));
      CallHooked(0x902be0, Regs{Addr(&kv[1]), kv[4]});
      node = inserted;
    }
    Set<uint64_t>(store + kFirstVisibles, node + 0x28);
    uint64_t zero = 0;
    CallHooked(0x8fb26c, Regs{store, Addr(&zero)});
  }

  CallHooked(0x8ef834, Regs{store});
  const uint64_t items = Singleton(kStoreItems);
  if (!Get<uint8_t>(store + 0x333) && StrEmpty(store + kStoreName)) {
    const uint64_t bytes = Ptr(store + 0xe0) - Ptr(store + 0xd8);
    CallHooked(0xf40cb0, Regs{items});
    const uint64_t want = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(bytes >> 3)));
    const uint64_t have = static_cast<uint64_t>(static_cast<int64_t>(Ptr(items + 0x48) - Ptr(items + 0x40)) >> 2);
    if (Get<uint8_t>(store + 0x335) || have != want) {
      if (want > have) CallHooked(0x902ca8, Regs{items + 0x40, want - have});
      else Set<uint64_t>(items + 0x48, Ptr(items + 0x40) + want * 4);
      const int32_t count = static_cast<int32_t>(bytes >> 3);
      for (int32_t i = 0; i < count; i++) CallHooked(0xf4052c, Regs{items, static_cast<uint32_t>(i)});
      Set<uint8_t>(store + 0x335, 0);
    }
  }

  Set<uint64_t>(store + 0x190, 0);
  Set<uint64_t>(store + 0x198, 0);
  Set<uint8_t>(store + 0x1a3, 1);
  CallHooked(0x9a2a9c, Regs{store + 0xd8, store + 0x1e8, store + 0x238, store + 0x150, Ptr(store + kFirstVisibles),
                            Get<uint8_t>(store + 0x333)});
  if (Get<uint8_t>(store + 0x333)) CallHooked(0x8fb418, Regs{store, Ptr(store + 0x1e8)});
  CallHooked(0x8fb6b0, Regs{store});
  if (!Get<uint8_t>(store + 0x333)) {
    if (was_read || static_cast<int32_t>(Call0(0x994d5c, Regs{Singleton(kTutorial), 0x13})) == 0)
      CallHooked(0x8fb938, Regs{store});
  }
  if (Ptr(store + 0x228)) {
    const uint64_t list = Ptr(Singleton(kGameData) + 0xe0);
    for (uint64_t p = Ptr(list), end = Ptr(list + 8); p != end; p += 8) {
      const uint64_t card = Call0(kOperatorNew, Regs{0x138});
      CallHooked(0x94a640, Regs{card, Ptr(p)});
      CallHooked(0x99b9c8, Regs{Ptr(store + 0x228), card, 0xffffffffull});
    }
  }
  if (Get<uint8_t>(store + 0x334)) {
    CallHooked(0x8fbc58, Regs{store});
    Set<uint8_t>(store + 0x32b, 1);
    Set<uint64_t>(store + kCurrent, Ptr(store + 0x230));
  }
  if (Get<int32_t>(store + 0x158) == 5 && !Ptr(store + 0x190)) Set<uint64_t>(store + 0x190, Ptr(store + 0x210));
  if (StoreState()) {
    Set<uint64_t>(store + 0x2e8, Ptr(store + 0x190));
    Set<uint64_t>(store + 0x300, Ptr(store + 0x160));
    Set<int32_t>(store + 0x2f8, Get<int32_t>(store + 0x158));
    Set<uint8_t>(store + 0x337, Get<uint8_t>(store + 0x1a3));
  }
  Set<uint8_t>(store + 0x32f, Get<uint8_t>(store + 0x1a1));
}

// ---- 0x8f0d28 ShowCategory(store, category, reload_front, keep_focus) -> shown ---------------------------------------
// A tab switch. Remembers where the page was (per store: the new category's id with the old page's first visible
// card), makes the category current (re-reading the store first for the front page when asked), fills its cards
// (0x8fd698, the display builder) and opens its page. The recommendation pages go to their own screen instead.
uint64_t ShowCategory(uint64_t store, uint64_t cat, uint32_t reload_front, uint32_t keep_focus) {
  CallHooked(0x8fa848, Regs{store});
  FreeRing(store + 0x2d8);
  Set<uint64_t>(store + 0x2d8, 0);
  if (StoreState()) {
    Set<uint64_t>(store + 0x190, Ptr(store + 0x2e8));
    Set<uint64_t>(store + 0x160, Ptr(store + 0x300));
    Set<int32_t>(store + 0x158, Get<int32_t>(store + 0x2f8));
    Set<uint8_t>(store + 0x1a3, Get<uint8_t>(store + 0x337));
  }
  // The page shown so far: its first visible card, and whether it is worth remembering.
  int32_t old_first = 0;
  bool remember = true;
  if (const uint64_t cur = Ptr(store + kCurrent)) {
    if (const uint64_t node = FirstVisibleNode(store, cur)) old_first = Get<int32_t>(node + 0x28);
    remember = Cards(cur) >= 1 && Get<int32_t>(store + 0x158) != 0xe;
  }
  const bool hub = HubHandles(cat);  // asked every time, as the game does
  if (remember && !hub) {
    const uint64_t slot = Call0(0x8f24cc, Regs{store + 0x1b0, StoreNameOrDefault(store)});
    Set<uint64_t>(slot, Ptr(cat + kCatName));
    Set<int32_t>(slot + 8, old_first);
  }

  uint64_t shown = cat;  // the category the rest works on
  if (FrontPage(cat)) {
    Set<int32_t>(store + kPageKind, 1);
    if ((reload_front & 1) && !Get<uint8_t>(store + 0x333)) {
      Set<uint8_t>(store + 0x329, 1);
      Set<uint8_t>(store + 0x335, 1);
      CallReload(store);
      Set<uint64_t>(store + kWanted, EmptyId());
      CallSelect(store);
      shown = Ptr(store + kCurrent);
      if (!shown) return 0;
    } else {
      Set<uint64_t>(store + kCurrent, cat);
      if (!cat) return 0;
    }
  } else if (Get<uint8_t>(store + 0x32c)) {
    Set<uint8_t>(store + 0x32c, 0);
    Set<uint8_t>(store + 0x329, 1);
    CallReload(store);
    CallSelect(store);
    Set<int32_t>(store + kPageKind, 2);
    if (!Ptr(store + kCurrent)) return 0;  // the rest still works on the category passed in
  } else {
    Set<uint64_t>(store + kCurrent, cat);
    Set<int32_t>(store + kPageKind, 2);
    if (!cat) return 0;
  }

  Set<int32_t>(store + 0x31c, 0);
  Set<uint64_t>(store + kWanted, shown ? Ptr(shown + kCatName) : Ptr(Ptr(At(kEmptyIdSlot))));
  if (CallBool(0x99cc10, Regs{shown}) && (!FrontPage(shown) || CallBool(0x8f3560, Regs{store}))) {
    const uint64_t rec = Singleton(kRecommend);
    CallHooked(0xd8fb50, Regs{rec, 1});
    Set<int32_t>(store + kPageKind, 3);
    if (FrontPage(shown)) {
      static const char kWhat[] = "Build Menu Recommendation";
      CallHooked(0xd8cc74, Regs{Singleton(kRecommend), Addr(kWhat)});
    }
    return 1;
  }

  CallHooked(0x8fd698, Regs{store, Ptr(store + kCurrent)});
  const uint64_t current = Ptr(store + kCurrent);
  const int32_t focus = Get<int32_t>(current + kCatFocus);
  const bool front_default = FrontPage(current) && !Get<uint8_t>(store + 0x334) &&
                             !((focus != -1) && (keep_focus & 1)) && !Ptr(store + 0x160);
  if (front_default) {
    // The front page opens where it was left (the second number of the remembered pair), at card 0 otherwise.
    int32_t start = 0;
    if (current)
      if (const uint64_t node = FirstVisibleNode(store, current)) start = Get<int32_t>(node + 0x2c);
    SetStart(store, 0, start, 1);
  } else if (focus != -1) {
    int32_t second = 0;
    if (const uint64_t node = FirstVisibleNode(store, current)) second = Get<int32_t>(node + 0x2c);
    SetStart(store, Get<int32_t>(current + kCatFocus), second, 1);
  }
  Set<uint8_t>(store + 0x32a, 1);
  CallHooked(0x129467c, Regs{store + 8});
  CallHooked(0xc00400, Regs{Ptr(store + kPageMenu), store, Ptr(store + kCurrent)});
  Set<uint8_t>(store + 0x32a, 0);
  CallHooked(0x8fa924, Regs{store});
  return 1;
}

// ---- 0x8efc14 Open(store) ----------------------------------------------------------------------------------------------
// The store is opened: reset the page state, re-read the store if asked, pick the category (a go-to's, the one this
// store showed last, or the default) and show it.
void Open(uint64_t store) {
  CallHooked(0xf5cf34, Regs{Singleton(kStoreOpen)});
  Set<uint16_t>(store + 0x331, 0);
  FreeRing(store + 0x2d8);
  Set<uint64_t>(store + 0x2d8, 0);
  Set<uint64_t>(store + 0x2e0, 0);
  Set<uint64_t>(store + 0x300, 0);
  Set<int32_t>(store + 0x2f8, 0);
  Set<uint64_t>(store + 0x2e8, 0);
  Set<uint64_t>(store + 0x2f0, 0);
  Set<uint8_t>(store + 0x337, 1);
  CallHooked(0xe23254, Regs{});
  Set<uint8_t>(store + 0x1a2, 1);
  Set<uint32_t>(store + 0x318, Get<uint32_t>(Ptr(Singleton(kGameData) + 0xa0) + 0x6f4));
  Set<uint64_t>(store + kPageMenu, Call0(kMenuManagerGetMenu, Regs{MenuManager(), kStoreMenuId, 1}));
  CallHooked(0xf7aeb0, Regs{Singleton(kScripts)});
  if (const uint64_t x = Call0(0x123e8ec, Regs{})) CallHooked(0x124e64c, Regs{x + 0x1b0});
  Set<int32_t>(store + kPageKind, 0);
  Set<uint8_t>(store + 0x32b, 0);
  Set<uint8_t>(store + 0x330, 0);
  Set<uint8_t>(Ptr(store + kPageMenu) + 0x380, 0);
  CallReload(store);
  const bool may_go_back = CallBool(0x8f081c, Regs{store});

  bool select = true;
  const uint64_t cur = Ptr(store + kCurrent);
  if (may_go_back) select = cur && (Cards(cur) < 1 || HubHandles(cur));
  if (select) {
    CallSelect(store);
  } else {
    // The category this store showed last (the map at +0x1b0 by store name; the empty id when it has none).
    uint64_t it = 0;
    CallHooked(0x8fd45c, Regs{store + 0x1b0, StoreNameOrDefault(store)}.X(8, Addr(&it)));
    uint64_t id = it == store + 0x1b8 ? 0 : Ptr(it + 0x38);
    const uint64_t found = Call0(0x8fd58c, Regs{store, Addr(&id)});
    Set<uint64_t>(store + kCurrent, found);
    bool have = found != 0;
    if (!have) {
      for (uint64_t p = Ptr(store + 0x238); p != Ptr(store + 0x240); p += 8)
        if (Ptr(Ptr(p) + kCatName) == id) {
          Set<uint64_t>(store + kCurrent, Ptr(p));
          have = true;
          break;
        }
      if (!have) Set<uint64_t>(store + kCurrent, 0);
    }
    if (have) {
      Call0(0xdf9c44, Regs{});
      if (CallBool(0xe1012c, Regs{})) {
        // A card to focus for this store, if the focus table has one inside the page.
        const uint64_t focus_table = Singleton(kStoreFocus);
        int32_t index = 0;
        if (CallBool(0xc15730, Regs{focus_table, StoreNameOrDefault(store), Addr(&index)}) && index >= 0) {
          const uint64_t c = Ptr(store + kCurrent);
          if (index < Cards(c) - 4) Set<int32_t>(c + kCatFocus, index);
        }
      }
      const uint64_t c = Ptr(store + kCurrent);
      if (c && Get<int32_t>(c + kCatKind) == 8 && Get<uint8_t>(c + 0xc8)) CallHooked(0xf7af0c, Regs{Singleton(kScripts)});
    }
  }

  uint64_t shown = Ptr(store + kCurrent);
  if (!shown || Cards(shown) == 0) {
    Set<uint64_t>(store + kWanted, EmptyId());
    CallSelect(store);
    shown = Ptr(store + kCurrent);
  }
  CallHooked(kShow, Regs{store, shown, 1, 0});
  if (Get<int32_t>(store + kPageKind) != 3) {
    Set<int32_t>(store + 0x158, 0);
    Set<uint64_t>(store + 0x160, 0);
    Set<uint64_t>(store + 0x190, 0);
    Set<uint64_t>(store + 0x198, 0);
    Set<uint32_t>(store + 0x1a0, 0x01000101u);
    Set<uint64_t>(store + 0x180, 0xffffffffull);
    Set<int32_t>(store + 0x188, 0);
  }
  const uint64_t tuning = Ptr(Singleton(kGameData) + 0xa0);
  Set<uint32_t>(store + 0x314, Get<uint32_t>(tuning + 0x6ec));
  const uint32_t v = Get<uint32_t>(Ptr(Singleton(kGameData) + 0xa0) + 0x6f0);
  Set<uint8_t>(store + 0x32d, 1);
  Set<uint32_t>(store + 0x310, v);
  Set<uint32_t>(store + 0x308, v);
}

// ---- 0xc00400 CustomStoreMenus::OpenPage(menu, store, category) ----------------------------------------------------
// Called by ShowCategory on every tab switch, and by the port on resize. Closes the page on screen, takes the
// category's ids, makes a new page content and provider, and shows the store menu, which runs its sizing (0xc0132c)
// and build (0xc0146c).

void KeepSize(uint64_t menu, const char* where);  // Store UI Size (further down, with the grid panel)

void DeleteOwned(uint64_t field) {
  const uint64_t obj = Ptr(field);
  if (!obj) return;
  CallHookedAt(Ptr(Ptr(obj) + 8), Regs{obj});
  Ref<uint64_t>(field) = 0;
}

// vector<int32>::push_back on the menu's id list, growing it as the game's inlined code does (capacity doubles,
// first allocation 1 element; the game's allocator for the new block, delete[] for the old one).
void PushId(uint64_t menu, int32_t id) {
  const uint64_t end = Ptr(menu + kMenuIdsEnd);
  if (end < Ptr(menu + kMenuIdsCap)) {
    Ref<int32_t>(end) = id;
    Ref<uint64_t>(menu + kMenuIdsEnd) = end + 4;
    return;
  }
  const uint64_t old = Ptr(menu + kMenuIdsBegin);
  const uint64_t bytes = end - old;
  const uint64_t cap = bytes ? bytes / 2 : 1;  // in elements: twice the count
  const uint64_t block = Call0(kAlloc, Regs{cap * 4, 0, 0, 0, 0, 0});
  Call(kMemmove, Regs{block, old, bytes});
  Ref<int32_t>(block + bytes) = id;
  if (old) Call(kOperatorDeleteArr, Regs{old});
  Ref<uint64_t>(menu + kMenuIdsBegin) = block;
  Ref<uint64_t>(menu + kMenuIdsEnd) = block + bytes + 4;
  Ref<uint64_t>(menu + kMenuIdsCap) = block + cap * 4;
}

void OpenPage(uint64_t menu, uint64_t store, uint64_t category) {
  if (Get<uint8_t>(menu + kMenuShowing)) CallHooked(kStoreClosePage, Regs{menu});

  Ref<uint64_t>(menu + kMenuStore) = store;
  Ref<uint8_t>(menu + kMenuFlag381) = 0;
  Ref<uint64_t>(menu + kMenuCategory) = category;
  Ref<int32_t>(menu + kMenuState370) = 0;

  // The count is taken once; the list's start is read again each time, as the game does.
  const int32_t count = static_cast<int32_t>((Ptr(category + kCategoryIdsEnd) - Ptr(category + kCategoryIdsBegin)) >> 2);
  for (int32_t i = 0; i < count; i++) {
    const uint64_t entries = Ptr(Ptr(menu + kMenuCategory) + kCategoryIdsBegin);
    const int32_t entry = Get<int32_t>(entries + 4 * static_cast<uint64_t>(i));
    PushId(menu, static_cast<int32_t>(Call0(kCardIdForEntry, Regs{static_cast<uint32_t>(entry)})));
  }

  DeleteOwned(menu + kMenuContent);
  const uint64_t content = Call0(kOperatorNew, Regs{0x20});
  CallHooked(kPageContentCtor, Regs{content, store, menu, category});
  Ref<uint64_t>(menu + kMenuContent) = content;

  DeleteOwned(menu + kMenuProvider);
  const uint64_t provider = Call0(kOperatorNew, Regs{0x178});
  const uint64_t storeMenu = Call0(kMenuManagerGetMenu, Regs{MenuManager(), kStoreMenuId, 1});
  CallHooked(kPageProviderCtor, Regs{provider, storeMenu, Ptr(menu + kMenuContent), menu + 0x2d8, 0});
  Ref<uint64_t>(menu + kMenuProvider) = provider;

  CallHooked(kMenuManagerShowMenu, Regs{MenuManager(), kStoreMenuId, provider, 0, 0, 0});
  // ShowMenu lays the menu out (MenuManager_LayoutMenu 0x1293354), and after the build that puts the root back at its
  // full-size place (SetPosition at 0x1293560). The Store UI Size position is set again here, before the frame is
  // drawn; kept only from the next StoreFrame, a scroll drew one frame at the top left (Nick 2026-12-08: "scrolling
  // causes the whole store to visible redraw ... up left and then relocate it").
  KeepSize(menu, "page shown");
}

// ---- 0xc0132c Size(menu): store menu method 7 -------------------------------------------------------------------------
// After the layout's own sizing (0xb65c24), adds to the menu's running size (+8) what this page's build will make:
// from the largest of several per-element counts the layout left in the menu, the front page (three rows of +0xc0
// cards) and the other pages differently. +0x358 and +0x35c keep the two numbers.
int32_t Max(int32_t a, int32_t b) { return a > b ? a : b; }
uint32_t GridPool();  // cards a grid page pools, 0 when the grid is off (further down, with the grid page)
bool GlideCapable();  // the rows may glide (a scrolling list of their own, further down)
bool GridFeatured(uint64_t menu);  // the front page is laid out as a grid page (Featured)

// The store menu also shows the inventory (categories Inventory, Inventory_Characters, Inventory_Consumables), the
// character collections (CharacterSets) and the cutscenes (Videos), with other components. The grid page is for the
// store's own pages only: those are built the game's way. (Nick 2026-12-08: the inventory crate pressed with the new
// store open crashed his game, a call to address 0 after the grid had laid out the Inventory page; run inv1.)
bool g_grid_page_off = false;  // set at the start of each page's build (Size)
const char* CatName(uint64_t cat);
bool NotAStorePage(uint64_t cat) {
  const char* n = cat ? CatName(cat) : nullptr;
  if (!n) return false;
  // The inventory is laid out as grid pages too (2026-12-08, Nick: "take a stab at the 'inventory' side");
  // ARC_STORE_GRID_INV=0 leaves it the game's own.
  static const bool inv_grid = !SettingIs("ARC_STORE_GRID_INV", '0');
  return (!inv_grid && std::strncmp(n, "Inventory", 9) == 0) || std::strcmp(n, "CharacterSets") == 0 ||
         std::strcmp(n, "Videos") == 0;
}

void Size(uint64_t menu) {
  g_grid_page_off = NotAStorePage(Ptr(menu + kMenuCategory));
  CallHooked(0xb65c24, Regs{menu});
  auto I = [&](uint64_t off) { return Get<int32_t>(menu + off); };
  const bool featured = GridFeatured(menu);
  if (FrontPage(Ptr(menu + kMenuCategory)) && !featured) {
    const int32_t rows = static_cast<int32_t>(static_cast<uint32_t>(I(0xc0)) * 3u + 0x108u);
    int32_t n = Max(I(0xcc), 0);
    n = Max(I(0xc4), n);
    Set<int32_t>(menu + 0x35c, rows);
    n = Max(I(0x110), n);
    n = Max(I(0xf8), n);
    n = Max(I(0x100), n);
    n = static_cast<int32_t>(static_cast<uint32_t>(n) + 0x1ae0u);
    Set<int32_t>(menu + 0x358, n);
    const int32_t add = static_cast<int32_t>(static_cast<uint32_t>(n) * 9u + static_cast<uint32_t>(rows) * 15u + 0x1e50u);
    Set<uint64_t>(menu + 8, Ptr(menu + 8) + static_cast<uint64_t>(static_cast<int64_t>(add)) + 0x108);
    return;
  }
  int32_t a = Max(I(0xe4), 0);
  a = Max(I(0xe0), a);
  a = Max(I(0xe8), a);
  int32_t b = Max(I(0xd8), 0);
  b = Max(I(0xfc), b);
  b = Max(I(0x104), b);
  b = Max(I(0x108), b);
  b = Max(I(0x10c), b);
  b = Max(I(0x114), b);
  b = Max(I(0x118), b);
  int32_t n = static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b) + 0x1ae0u);
  // Featured: a card the grid's own form does not cover is the front page's card (FrontCard), so a slot holds the
  // larger of the two (the front page's count as its branch above makes it).
  if (featured) {
    int32_t f = Max(I(0xcc), 0);
    f = Max(I(0xc4), f), f = Max(I(0x110), f), f = Max(I(0xf8), f), f = Max(I(0x100), f);
    n = Max(n, static_cast<int32_t>(static_cast<uint32_t>(f) + 0x1ae0u));
  }
  Set<int32_t>(menu + 0x358, n);
  // The game's page pools 12 cards; the grid page pools one per place on the page and adds a base of its own.
  const uint32_t pool = GridPool();
  // (+0x400 for the gliding rows' scrolling list and its container, 0x1f0 + 0x108 bytes)
  const int32_t add = static_cast<int32_t>(static_cast<uint32_t>(n) * (pool ? pool : 12u) + 0xf88u +
                                           (pool ? 0x800u + pool * 32u : 0u) + (pool && GlideCapable() ? 0x400u : 0u));
  // and a category button (component 4, its bytes at +0xc0) for each of the store's categories, for the column.
  if (pool) {
    const uint64_t cats = Call0(0x8fd99c, Regs{Ptr(menu + kMenuStore)}) & 0xff;
    // (and the Featured tile: a rect, a file picture of 0x158 bytes, a touch area of 0x178 and two containers;
    // the toggle row: a rect, a text of 0x140, a touch area and two containers; wide, a name text of 0x140 and a
    // touch area with two containers a row)
    Set<uint64_t>(menu + 8, Ptr(menu + 8) + cats * static_cast<uint64_t>(Max(I(0xc0), 0) + 0x40 + 0x600) + 0x1800);  // (+0x800: Featured's group strips)
  }
  Set<uint64_t>(menu + 8, Ptr(menu + 8) + static_cast<uint64_t>(static_cast<int64_t>(add)));
}

// ---- 0xc0146c Build(menu, arg, x2 for the layout): store menu method 2 ------------------------------------------------------------------
// The layout (0xb65ca4, every element of the store screen), then the card tables are emptied and the page's parts
// built (0xc01794; the front page 0xc01b58, others 0xc02890). Last the title bar: on the front page (and kind 9) the
// X (44) is hidden and the gear (38) takes its place, the camera (41) hidden unless the store has +0x228; on other
// pages the gear and camera are hidden and the X stays. The help button (35) sits left of the gear's x on kind 5
// pages, 50 further left on a front page that offers help (0x8f3560), and is hidden otherwise.

// A card table the menu owns (+0x338, +0x340): an array of 24-byte entries (new[] with its count before it; each
// entry's first word a block of its own) and a vector; both freed, the table itself left as the game leaves it.
void FreeCardTable(uint64_t field) {
  const uint64_t t = Ptr(field);
  if (!t) return;
  if (const uint64_t arr = Ptr(t + 0x10)) {
    const uint64_t count = Ptr(arr - 8);
    for (uint64_t i = count; i > 0; --i)
      if (const uint64_t p = Ptr(arr + (i - 1) * 0x18)) Call(kOperatorDeleteArr, Regs{p});
    Call(kOperatorDeleteArr, Regs{arr - 8});
    Set<uint64_t>(t + 0x10, 0);
  }
  const uint64_t v = Ptr(t + 0x18);
  Set<uint64_t>(t + 0x20, v);
  if (v) Call(kOperatorDeleteArr, Regs{v});
  Set<uint64_t>(field, 0);
}

uint64_t Element(uint64_t menu, int index) {
  return CallHookedAt(Ptr(Ptr(menu) + 0x40), Regs{menu, 0, static_cast<uint64_t>(index)}).x0;
}
int32_t ElementX(uint64_t e) { return static_cast<int32_t>(CallHookedAt(Ptr(Ptr(e) + 0x48), Regs{e}).x0); }
int32_t ElementY(uint64_t e) { return static_cast<int32_t>(CallHookedAt(Ptr(Ptr(e) + 0x50), Regs{e}).x0); }
void Hide(uint64_t e) {
  if (!e) return;
  CallHooked(kSetVisible, Regs{e, 0});
  Set<uint8_t>(e + 0xcd, 0);
}
void Place(uint64_t e, int32_t x, int32_t y) {
  CallHooked(kSetPosition, Regs{e}.S(0, static_cast<float>(x)).S(1, static_cast<float>(y)).S(2, 0.0f));
}

// ---- what the build adds to the layout: the header amounts and a category page's cards --------------------------------
// Hand-written game code (not machine-made like the layout): it asks for components by the menu's methods and
// places them. ARC_SRC_STORE_GLUE: default on (with ARC_SRC_STORE); 0 the game's own routines.
bool g_glue_source = true;

constexpr uint64_t kOperatorNewArr = 0x19bdde0;  // operator new[](size)       (import stub)
constexpr uint64_t kMoveBy = 0x13fb638;          // menu element: move by (element; s0 x, s1 y, s2 z)
constexpr uint64_t kSpan = 0x1404264;            // element: its float +0xe0 as an int (a stretched piece's length)
constexpr uint64_t kSetSpan = 0x1404270;         // element: set +0xe0 from an int and mark it changed (+0x100)
constexpr uint64_t kMenuRoot = 0x10;             // the element everything hangs from
constexpr uint64_t kMenuBlock = 0x18;            // the menu's block of bytes: next free +8, bytes left +0x18
constexpr uint64_t kMenuAmounts = 0x318;         // vector of the header amounts' last elements (begin, end, capacity)
constexpr uint64_t kMenuCards = 0x330;           // the card state in use (the one at +0x338 or +0x340)
constexpr uint64_t kMenuCardsMain = 0x338;       // a category page's card state (0x70 bytes from the block)
constexpr uint64_t kMenuCardBytes = 0x358;       // bytes one pooled card needs (from Size)
// The card state record.
constexpr uint64_t kCsCards = 0x0;      // per pool slot: the card it shows (8 each)
constexpr uint64_t kCsList = 0x8;       // the scrolling list element (0x1281854)
constexpr uint64_t kCsEntries = 0x10;   // new[] of 24-byte entries, one per pool slot
constexpr uint64_t kCsStarts = 0x18;    // vector<int32>: the slot each card starts at
constexpr uint64_t kCsOrder = 0x30;     // per pool slot: an int, its own number to start with
constexpr uint64_t kCsBuffers = 0x38;   // per pool slot: the bytes a card's elements are built in
constexpr uint64_t kCsPerPage = 0x40;   // slots on screen (4)
constexpr uint64_t kCsCardBytes = 0x44;
constexpr uint64_t kCsCount = 0x48;     // cards in the category
constexpr uint64_t kCsLastStart = 0x4c; // the last card that can be first on screen
constexpr uint64_t kCsBar = 0x58;       // the scroll bar's handle (component 8, element 1)
constexpr uint64_t kCsBarX = 0x60;
constexpr uint64_t kCsBarRoom = 0x64;   // how far the handle can travel
constexpr uint64_t kCsFlag68 = 0x68;    // byte, 1 (passed on to the slot count of a card)

uint64_t PageElement(uint64_t menu, int page, int index) {
  return CallHookedAt(Ptr(Ptr(menu) + 0x40), Regs{menu, static_cast<uint64_t>(page), static_cast<uint64_t>(index)}).x0;
}
int32_t ElementW(uint64_t e) { return static_cast<int32_t>(CallHookedAt(Ptr(Ptr(e) + 0x38), Regs{e}).x0); }
int32_t ElementH(uint64_t e) { return static_cast<int32_t>(CallHookedAt(Ptr(Ptr(e) + 0x40), Regs{e}).x0); }
int32_t Span(uint64_t e) { return static_cast<int32_t>(Call0(kSpan, Regs{e})); }
void SetSpan(uint64_t e, int32_t v) { CallHooked(kSetSpan, Regs{e, static_cast<uint64_t>(static_cast<uint32_t>(v))}); }
void MoveAcross(uint64_t e, int32_t dx) {
  CallHooked(kMoveBy, Regs{e}.S(0, static_cast<float>(dx)).S(1, 0.0f).S(2, 0.0f));
}
void PlaceAt(uint64_t e, int32_t x, float y) {
  CallHooked(kSetPosition, Regs{e}.S(0, static_cast<float>(x)).S(1, y).S(2, 0.0f));
}
void AddToRoot(uint64_t menu, uint64_t e) {
  const uint64_t root = Ptr(menu + kMenuRoot);
  CallHookedAt(Ptr(Ptr(root) + 0xb0), Regs{root, e});
}
// Zeroed bytes from the menu's block.
uint64_t Take(uint64_t menu, uint64_t bytes) {
  const uint64_t block = Ptr(menu + kMenuBlock);
  const uint64_t at = Ptr(block + 8);
  Set<uint64_t>(block + 0x18, Ptr(block + 0x18) - bytes);
  Set<uint64_t>(block + 8, at + bytes);
  std::memset(reinterpret_cast<void*>(at), 0, bytes);
  return at;
}
// push_back on a vector the game keeps as (begin, end, capacity end), grown as its inlined code grows it: twice
// the count, 1 to start, the game's allocator for the new block and delete[] for the old one.
template <typename T>
void PushBack(uint64_t vec, T value) {
  const uint64_t end = Ptr(vec + 8);
  if (end < Ptr(vec + 0x10)) {
    Set<uint64_t>(vec + 8, end + sizeof(T));
    Set<T>(end, value);
    return;
  }
  const uint64_t old = Ptr(vec);
  const uint64_t bytes = end - old;
  const uint64_t entries = bytes ? bytes / sizeof(T) * 2 : 1;
  const uint64_t block = Call0(kAlloc, Regs{entries * sizeof(T), 0, 0, 0, 0, 0});
  Call(kMemmove, Regs{block, old, bytes});
  Set<T>(block + bytes, value);
  if (old) Call(kOperatorDeleteArr, Regs{old});
  Set<uint64_t>(vec, block);
  Set<uint64_t>(vec + 8, block + bytes + sizeof(T));
  Set<uint64_t>(vec + 0x10, block + entries * sizeof(T));
}

// 0x94dcf4: how many of the page's slots a card takes: 1, or one more than its size class (+0x20 of what 0x945964
// finds from the card's +0x100) when that is 1 to 3.
int32_t CardSlots(uint64_t card, uint32_t flag, bool has80) {
  if (const uint64_t d = Ptr(card + 0x100)) {
    const uint64_t r = Call0(0x945964, Regs{d, flag & 1, has80 ? 1u : 0u});
    const int32_t n = Get<int32_t>(r + 0x20);
    if (static_cast<uint32_t>(n - 1) < 3) return n + 1;
  }
  return 1;
}
uint64_t CardAt(uint64_t cat, int32_t index) {  // 0x99ccd0: the category's display list entry, or 0
  return Call0(0x99ccd0, Regs{cat, static_cast<uint64_t>(static_cast<uint32_t>(index))});
}
int32_t SlotsOf(uint64_t menu, uint64_t state_field, uint64_t card) {
  return CardSlots(card, Get<uint8_t>(Ptr(menu + state_field) + kCsFlag68), Ptr(card + 0x80) != 0);
}

// ---- 0xc01794 HeaderAmounts(menu, arg) ----------------------------------------------------------------------------------
// One "amount" (component 1, the menu's method +0x58) per entry of the category's +0x30 list, placed left to right
// from main-page element 48. An amount whose part 1 the provider offers (0x127e9a8 with 1, 1, n) has its piece 1
// stretched to reach the end of piece 20 and piece 2 moved along by the same amount. Then main-page element 46 is
// stretched over all of them and element 51 moved to its end.
void HeaderAmounts(uint64_t menu, uint64_t arg) {
  const uint64_t cat = Ptr(menu + kMenuCategory);
  const int32_t count = static_cast<int32_t>((Ptr(cat + kCategoryIdsEnd) - Ptr(cat + kCategoryIdsBegin)) >> 2);
  const uint64_t anchor = PageElement(menu, 0, 0x30);
  int32_t x = ElementX(anchor);
  for (int32_t i = 0; i < count; ++i) {
    const uint64_t amount =
        CallHookedAt(Ptr(Ptr(menu) + 0x58), Regs{menu, arg, static_cast<uint64_t>(static_cast<uint32_t>(i))}).x0;
    Place(amount, x, ElementY(anchor));
    uint64_t last, spacer;
    int32_t right;
    if (CallBool(0x127e9a8, Regs{menu, 1, 1, static_cast<uint64_t>(static_cast<uint32_t>(i))})) {
      const uint64_t piece = PageElement(menu, 1, 1);
      last = PageElement(menu, 1, 0x14);
      const int32_t before = Span(piece);
      const int32_t last_x = ElementX(last);
      const int32_t reach = last_x - ElementX(piece);
      SetSpan(piece, reach + ElementW(last));
      const uint64_t next = PageElement(menu, 1, 2);
      MoveAcross(next, Span(piece) - before);
      spacer = PageElement(menu, 1, 3);
      const int32_t piece_x = ElementX(piece);
      right = Span(piece) + piece_x;
    } else {
      last = PageElement(menu, 1, 0x16);
      const int32_t last_x = ElementX(last);
      right = ElementW(last) + last_x;
      spacer = anchor;
    }
    const int32_t gap = ElementW(spacer);
    PushBack<uint64_t>(menu + kMenuAmounts, last);
    x = right + gap + x;
    AddToRoot(menu, amount);
  }
  const uint64_t bar = PageElement(menu, 0, 0x2e), after = PageElement(menu, 0, 0x33);
  MoveAcross(after, -Span(bar));
  x -= ElementX(bar);
  x -= ElementW(anchor);
  SetSpan(bar, x + ElementW(anchor) * 2);
  MoveAcross(after, Span(bar));
}

// ---- 0xc02ea0 CardPool(menu, state, slots, with cards) ------------------------------------------------------------------
// The pool a page builds its cards in: per slot a buffer of the card's bytes, an order number, a 24-byte entry
// (new[], the count in front) and, with cards, the card it shows. All but the entries come from the menu's block.
void CardPool(uint64_t menu, uint64_t state, int32_t slots, bool with_cards) {
  const uint64_t n = static_cast<uint64_t>(static_cast<int64_t>(slots));
  Set<uint64_t>(state + kCsBuffers, Take(menu, n * 8));
  Set<uint64_t>(state + kCsOrder, Take(menu, n * 4));
  const uint64_t entries = Call0(kOperatorNewArr, Regs{n * 0x18 + 8});
  Set<uint64_t>(entries, n);
  if (slots) std::memset(reinterpret_cast<void*>(entries + 8), 0, n * 0x18);
  Set<uint64_t>(state + kCsEntries, entries + 8);
  Set<uint64_t>(state + kCsCards, with_cards ? Take(menu, n * 8) : 0);
  for (int32_t i = 0; i < slots; ++i) {
    Set<int32_t>(Ptr(state + kCsOrder) + 4 * i, i);
    const uint64_t buffer = Take(menu, static_cast<uint64_t>(static_cast<int64_t>(Get<int32_t>(state + kCsCardBytes))));
    Set<uint64_t>(Ptr(state + kCsBuffers) + 8 * i, buffer);
    if (with_cards) Set<uint64_t>(Ptr(state + kCsCards) + 8 * i, 0);
  }
}

// ---- 0xc03148 QueueCardPictures(menu) -----------------------------------------------------------------------------------
// For the cards the page will show first, hands each one's picture name (0x94bdf0) to the loader (the object at
// 0x1ae47f8, 0xf400d0), skipping item kinds 6 to 10 and 12. How many: the state's slots per page when the state in
// use is not the category one; otherwise as many cards from the store's saved position (0x8f245c) as fill the page
// (the menu's method +0x148).
void QueueCardPictures(uint64_t menu) {
  for (int32_t i = 0;; ++i) {
    int32_t limit;
    const uint64_t state = Ptr(menu + kMenuCards);
    if (state != Ptr(menu + kMenuCardsMain)) {
      limit = Get<int32_t>(state + kCsPerPage);
    } else {
      const uint64_t saved = Call0(0x8f245c, Regs{Ptr(menu + kMenuStore)});
      const int32_t first = saved ? Get<int32_t>(saved) : 0;
      int32_t slots = 0;
      for (int32_t k = 0;; ++k) {
        limit = k;
        if (first + k >= Get<int32_t>(Ptr(menu + kMenuCards) + kCsCount)) break;
        slots += SlotsOf(menu, kMenuCards, CardAt(Ptr(menu + kMenuCategory), first + k));
        if (slots > static_cast<int32_t>(CallHookedAt(Ptr(Ptr(menu) + 0x148), Regs{menu}).x0)) break;
      }
    }
    if (i >= limit) return;
    const uint64_t item = Call0(0x8f2f7c, Regs{Ptr(menu + kMenuStore), static_cast<uint64_t>(static_cast<uint32_t>(i))});
    if (!item) continue;
    const int32_t kind = Get<int32_t>(item + 0x90);
    if (static_cast<uint32_t>(kind - 6) < 5 || kind == 0xc) continue;
    const uint64_t name = Call0(0x94bdf0, Regs{item});
    CallHooked(0xf400d0, Regs{Singleton(Single{0x1ae47f8, 0x60, 0xf3f094}), name});
  }
}

// ---- 0xc00f88 ScrollArrows(menu) ----------------------------------------------------------------------------------------
// Main-page element 29 (back) shows when the first card on screen (the menu's method +0x140) is not card 0, element
// 24 (forward) when it is before the last start (method +0x150); neither on the front page.
void ScrollArrows(uint64_t menu) {
  const auto show = [&](int index, bool on) {
    const uint64_t e = PageElement(menu, 0, index);
    Set<uint8_t>(e + 0xcd, on ? 1 : 0);
    CallHooked(kSetVisible, Regs{e, on ? 1u : 0u});
  };
  const auto first = [&] { return static_cast<int32_t>(CallHookedAt(Ptr(Ptr(menu) + 0x140), Regs{menu}).x0); };
  show(0x1d, first() != 0 && !FrontPage(Ptr(menu + kMenuCategory)));
  const int32_t last = static_cast<int32_t>(CallHookedAt(Ptr(Ptr(menu) + 0x150), Regs{menu}).x0);
  show(0x18, first() < last && !FrontPage(Ptr(menu + kMenuCategory)));
}

// ---- the start of both card routines (inlined in each by the game) -----------------------------------------------------
// A fresh card state (0x70 zeroed bytes of the block) in one of the menu's two fields; what the old one kept on the
// heap is freed.
uint64_t NewCardState(uint64_t menu, uint64_t field, int32_t per_page, int32_t card_bytes) {
  const uint64_t state = Take(menu, 0x70);
  if (Ptr(menu + field) != state) {
    FreeCardTable(menu + field);
    Set<uint64_t>(menu + field, state);
  }
  Set<int32_t>(state + kCsPerPage, per_page);
  Set<int32_t>(state + kCsCardBytes, card_bytes);
  return state;
}
// Into the main card state: the category's card count, the slot every card starts at (a wide card takes more than
// one), and the last card that can be first on screen (from the end, the cards that fill the page).
void CardStarts(uint64_t menu, int32_t per_page, uint8_t flag68) {
  const uint64_t state = Ptr(menu + kMenuCardsMain);
  const uint64_t cat = Ptr(menu + kMenuCategory);
  const int32_t count = static_cast<int32_t>((Ptr(cat + 0x20) - Ptr(cat + 0x18)) >> 3);  // the display list
  Set<uint8_t>(state + kCsFlag68, flag68);
  Set<int32_t>(state + kCsCount, count);
  if (count <= 0) return;
  int32_t start = 0;
  for (int32_t i = 0;; ++i) {
    const uint64_t card = CardAt(Ptr(menu + kMenuCategory), i);
    PushBack<int32_t>(Ptr(menu + kMenuCardsMain) + kCsStarts, start);
    const int32_t slots = SlotsOf(menu, kMenuCardsMain, card);
    if (i == count - 1) break;
    start += slots;
  }
  int32_t filled = 0;
  for (int32_t left = count;;) {
    const int32_t index = left - 1;
    if (index == 0) {
      Set<int32_t>(Ptr(menu + kMenuCardsMain) + kCsLastStart, 0);
      return;
    }
    filled += SlotsOf(menu, kMenuCardsMain, CardAt(Ptr(menu + kMenuCategory), index));
    if (filled > per_page) return;
    Set<int32_t>(Ptr(menu + kMenuCardsMain) + kCsLastStart, index);
    if (filled == per_page || left < 2) return;
    left = index;
  }
}

// ---- 0xc02890 CategoryCards(menu, arg) ----------------------------------------------------------------------------------
// A category page's cards. Takes the card state from the block: 4 slots on screen, the slot every card starts at
// (a wide card takes more than one), and the last card that can be first on screen (from the end, the cards that
// fill 4 slots). Then the page's base (component 8, method +0x90) and the scrolling list (0x1281854) are placed at
// main-page element 19, the list's touch area made taller by the rows above and below, 12 list rows (0x1423368)
// and a pool of 12 cards made, the first pictures queued, and the empty notice (method +0xc8) added when the
// category has no cards. The scroll bar shows when there are more than 4 cards.
// ---- the grid page: rows of cards (the new store layout, first step) ---------------------------------------------------
// ARC_STORE_GRID=COLSxROWS (off unless set): a category page shows COLS x ROWS cards in rows, each the game's own card
// component scaled to its cell, in place of the one sideways row of 4. The scrolling list is still made, so what
// reads it finds it, but it is hidden and never filled: the cards are built here the way the list's fill routine
// 0xbedf88 builds one (the menu's block pointed at the pool slot's bytes, the slot released, method 53 asked) and
// hung from the menu's root. The page starts at a whole row; the wheel moves it a row at a time by re-laying the
// page (store.cpp StoreShow), and a press finds its card by pool slot = place on the page.
extern bool g_log;  // ARC_SRC_STORE_LOG=1 (further down)
int g_grid_cols = 0, g_grid_rows = 0;
uint64_t g_grid_menu = 0;  // the menu whose page was last built as a grid, 0 when it was built the game's way
bool GridOn() { return g_grid_cols > 0 && g_grid_rows > 0 && !g_grid_page_off; }
// The detail pane (only in the grid page's own frame; ARC_STORE_GRID_PANE=0 for none): the selected card built once
// more, large, right of the rows, in a pool slot of its own after the page's (slot = cards per page). A press on a
// card of the rows selects it (the page is laid again from the next frame, store.cpp StoreFrame); the pane's card
// keeps the game's presses (buy, information).
extern bool g_grid_panel;
bool g_grid_pane = true;
uint64_t g_grid_sel_cat = 0;  // the category the selection belongs to
int32_t g_grid_sel = -1;      // the selected card's number in that category's list
bool g_grid_pane_built = false;
bool g_grid_relay = false;    // the page is to be laid again (a new selection)
// Pictures whose files are not loaded yet have no size (store_layout_src.cpp TextureSize): the page is laid again
// kGridAwaitFrames frames on, at most kGridAwaitTries times for one category (a file that never loads must not keep
// re-laying it). (Tried 2026-12-07 with the element's own size, which never came: runs art4, art5.)
bool g_grid_unsized = false, g_grid_hide_unsized = false;
// The grid's cards follow the window (Nick 2026-12-14, a 1920x1080 screen: "shrinking images way too small, fonts too
// large. needs to scale with screen size"). A card's words, sprites and layout unit have a fixed size in pixels while its cell
// shrinks with the window, so at 1080 the name strip took the cell and left the picture a small box.
// Each card is laid in a cell of the size it has at 2560x1440 (area 2369 x 1094) and its element scaled to the
// real cell, so everything on it keeps the proportions it was drawn for. ARC_STORE_CARD_FIT=0 switches it off.
float g_grid_fit = 1.0f;
int g_grid_await = 0, g_grid_await_tries = 0;
uint64_t g_grid_await_cat = 0;
constexpr int kGridAwaitFrames = 6, kGridAwaitTries = 8;
struct GridStrip { float y; int32_t group; int32_t cards; };
std::vector<GridStrip> g_grid_strips;  // Featured's group headings (top, group, its cards) for this build
float g_grid_strip_h = 0, g_grid_strip_w = 0;
bool GridPaneOn() { return GridOn() && g_grid_panel && g_grid_pane; }
// The page's own card and pane (ARC_STORE_GRID_MOCK=0: the game's card, scaled): store_layout_src.cpp StoreGridCard
// lays them out; GridMockCard (further down, with the game's card routines) decides what each shows.
bool g_grid_mock = true;
uint64_t GridMockCard(uint64_t menu, int32_t index, int32_t slot, float w, float h, bool selected, bool pane);
// The rows glide (Nick 2026-12-08: scrolling "feels like it just snaps down one row at a time"; ARC_STORE_GLIDE=0 snaps
// as before, ARC_STORE_GLIDE_MS the glide's length, 150). A page with more rows than it shows is laid with one row more
// above and below, all in the page's scrolling list (BGMenuScrollable, made by the page and otherwise hidden). A notch
// still lays the page again a row on; the list's scroll then starts where the old rows were drawn and eases to rest
// with the list's own glide (0x1406cf0, run from its draw; fields +0x1cc to +0x1e0, CODE-MAP). The list's draw
// (0x1407264, ListDrawHook) is clipped to the rows' area through the game's clip default (0x1b00a08 to 0x1b00a14),
// so the extra rows are hidden under the frame. The extra rows have no touch areas and use pool slots after the pane's.
bool g_grid_glide = true;
bool g_grid_no_touch = false;      // the card being built gets no touch areas (the glide's extra rows)
void AddChildOf(uint64_t parent, uint64_t child);  // (further down, with the cards)
int g_glide_ms = 150;
bool g_glide_clip = true;          // ARC_STORE_GLIDE_CLIP=0: the extra rows show (test)
uint64_t g_glide_list = 0;         // the list the rows are in, 0 when the page's cards hang from the root
uint64_t g_glide_cat = 0;          // the category, first card and row height the rows were last laid with
int32_t g_glide_first = -1;
float g_glide_row = 0;
int32_t g_glide_t0 = 0, g_glide_dur = 0;  // the glide in progress: its start (the game's ms clock) and length
float g_glide_from = 0;            // where it started, from rest (pixels; more is lower)
float g_glide_x0 = 0, g_glide_y0 = 0, g_glide_x1 = 0, g_glide_y1 = 0;  // the clip, in the list's own frame
int g_glide_logged = 0;
// The glide's clock starts at the list's first draw, not at the lay-out: the frame that lays the page again can take
// longer than the glide (run glide6: the first draw 1368 ms after the lay-out, the rows already at the end).
bool g_glide_pending = false;
int32_t g_glide_last = 0;          // the page's last first card (its last row that fills the page)
bool g_drag_held = false;          // the rows' list was held by the pointer at the last frame
// The scrollbar's drag list and thumb (StoreGridDragStep), as last laid: the thumb's x, the track's top, the thumb's
// travel and place, the page's row and last row, and the list's scroll at rest (-far).
float g_drag_pos = 0, g_drag_written = 0;  // the rows' drag: where the pointer has taken them, and the scroll last set
// The store's scale (Store UI Size): the scrolling lists add the pointer's travel in screen pixels to their scroll,
// which is in the scaled root's units (run store-grid-drag: 300 px of travel moved the rows 250 at 90, the first move
// of each drag not counted), so the travel is divided by it for the rows to stay under the pointer.
float g_size_scale = 1.0f;
uint64_t g_sb_list = 0, g_sb_thumb = 0;
float g_sb_far = 0, g_sb_x = 0, g_sb_y0 = 0, g_sb_span = 0, g_sb_ty = 0, g_sb_dy = 0;
int32_t g_sb_row = 0, g_sb_last_row = 0;
bool g_sb_held = false;
int g_glide_mid_logged = 0;
// A mouse drag of the rows or the scrollbar (2026-12-10, Nick: a drag from the top of the rows to the bottom "moves only
// one row"). Each row scrolled lays the page again with a new list, so a list held by the game loses the pointer after
// a row. The port follows the mouse itself instead (StoreGridPullStart to StoreGridPullStep, from arc_boot's mouse
// path; the game gets no touch): g_pull_at is the row at the top of the page, with its fraction; the page is laid again
// at the nearest row as the mouse passes it, and the list's scroll shows the fraction.
enum { kPullNone, kPullRows, kPullBar };
int g_pull = kPullNone;
bool g_pull_let_go = false;
uint64_t g_pull_cat = 0;
int g_pull_y = 0;                  // the press, window pixels
float g_pull_from = 0, g_pull_at = 0;  // the top row at the press and now
int g_pull_lays = 0;
// The page as last laid, for the drag: the rows' area and the scrollbar's left edge (root units), the height of a row,
// the first row and the last one it can start at (0: nothing to scroll).
float g_rows_x0 = 0, g_rows_x1 = 0, g_rows_y0 = 0, g_rows_y1 = 0, g_rows_h = 0;
int32_t g_rows_cur = 0, g_rows_last = 0;
float g_bar_x1 = 0;                // the right end of the scrollbar's press area (it starts at g_rows_x1)
// The pictures of the rows laid out of sight. The game loads a file picture only once its pass over the menus finds it
// on screen (0x1294aa4, each update: 0x1294b54(element, shown) sets its queue entry's shown flag), so a hidden row had
// none when it came into view, and no size to lay it with. ListDrawHook marks them shown in that pass.
std::vector<uint64_t> g_hidden_pictures;
bool g_grid_keep_sel = false;      // the page is being scrolled (store.cpp StoreShow): a selection out of sight stays
bool GlideCapable() { return g_grid_glide && GridPaneOn() && g_grid_mock; }
uint32_t GridPool() {
  if (!GridOn()) return 0;
  return static_cast<uint32_t>(g_grid_cols * g_grid_rows) + (GridPaneOn() ? 1u : 0u) +
         (GlideCapable() ? 2u * static_cast<uint32_t>(g_grid_cols) : 0u);
}
int32_t GlideClock() { return static_cast<int32_t>(Call0(0x145ba68, Regs{})); }  // the game's ms clock (the list's)
// Where the glide in progress has the rows now, from rest: the list's ease-out (0x1422ed8) at this time.
float GlideOffset() {
  if (g_glide_dur <= 0) return 0.0f;
  if (g_glide_pending) return g_glide_from;
  const float t = static_cast<float>(GlideClock() - g_glide_t0) / static_cast<float>(g_glide_dur);
  if (t >= 1.0f || t < 0.0f) return t < 0.0f ? g_glide_from : 0.0f;
  return g_glide_from - g_glide_from * t * (2.0f - t);
}
// 0x1407264, the scrolling list's draw (list, x1, matrix stack, w3, w4, w5): for the grid's list, the clip default is
// set to the rows' area while it draws. Each graphic and rect copies the default into its render state when it draws
// (RenderState_ResetClipToDefault 0x14453e8) and RenderState_Apply hands it to the renderer's scissor. The rows' area
// in window pixels: the stack's top (the parent's matrix, before the draw pushes the list's own) times the list's
// transform (its +0xf4 / +0xf8 added to its translation, as the draw adds them), as the port's mouse search composes
// them. The default's four words: x 0x1b00a10, y 0x1b00a14, width 0x1b00a08, height 0x1b00a0c (SetDefaultViewport).
void ListDrawHook(Hooked& h) {
  const uint64_t list = h.X(0);
  if (!list || list != g_glide_list || !g_glide_clip) {
    h.Original();
    return;
  }
  const bool marking = h.X(1) == At(0x1294b54);  // the pass that marks the pictures on screen (g_hidden_pictures)
  const uint64_t stack = h.X(2);
  const int32_t top = Get<int32_t>(stack);
  const uint64_t m = Ptr(stack + 8) + static_cast<uint64_t>(static_cast<int64_t>(top)) * 64;
  const float pa = Get<float>(m), pb = Get<float>(m + 4), ptx = Get<float>(m + 0xc);
  const float pc = Get<float>(m + 0x10), pd = Get<float>(m + 0x14), pty = Get<float>(m + 0x1c);
  const float la = Get<float>(list + 8), lb = Get<float>(list + 0xc), ltx = Get<float>(list + 0x14) + Get<float>(list + 0xf4);
  const float lc = Get<float>(list + 0x18), ld = Get<float>(list + 0x1c), lty = Get<float>(list + 0x24) + Get<float>(list + 0xf8);
  const float a = pa * la + pb * lc, b = pa * lb + pb * ld, c = pc * la + pd * lc, d = pc * lb + pd * ld;
  const float tx = pa * ltx + pb * lty + ptx, ty = pc * ltx + pd * lty + pty;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  for (int k = 0; k < 4; ++k) {
    const float lx = (k & 1) ? g_glide_x1 : g_glide_x0, ly = (k & 2) ? g_glide_y1 : g_glide_y0;
    const float sx = a * lx + b * ly + tx, sy = c * lx + d * ly + ty;
    x0 = std::min(x0, sx), x1 = std::max(x1, sx), y0 = std::min(y0, sy), y1 = std::max(y1, sy);
  }
  const int32_t cx = std::max(0, static_cast<int32_t>(std::floor(x0))), cy = std::max(0, static_cast<int32_t>(std::floor(y0)));
  const int32_t cw = std::max(0, static_cast<int32_t>(std::ceil(x1)) - cx), ch = std::max(0, static_cast<int32_t>(std::ceil(y1)) - cy);
  int32_t& dx = Ref<int32_t>(At(0x1b00a10));
  int32_t& dy = Ref<int32_t>(At(0x1b00a14));
  int32_t& dw = Ref<int32_t>(At(0x1b00a08));
  int32_t& dh = Ref<int32_t>(At(0x1b00a0c));
  const int32_t sx = dx, sy = dy, sw = dw, sh = dh;
  if (g_log && g_glide_logged < 3) {
    ++g_glide_logged;
    Log("[store-src] Grid glide clip: %d,%d %dx%d (default %d,%d %dx%d), scroll %.1f, parent %.3f %.3f %.1f / %.3f %.3f %.1f\n",
        cx, cy, cw, ch, sx, sy, sw, sh, Get<float>(list + 0x11c), pa, pb, ptx, pc, pd, pty);
  }
  // The default's x and y count from the window's right and bottom edges: the renderer's scissor (0x1461558) passes
  // glScissor(width - x - w, y, w, h), and GL counts y from the bottom (run glide10: x given from the left clipped
  // the first column's pictures away, Kwik-E-Mart blank; with the clip off they showed).
  dx = sx + sw - (cx - sx) - cw, dy = sy + sh - (cy - sy) - ch, dw = cw, dh = ch;
  if (g_glide_pending) {
    const int32_t now = GlideClock();
    Set<int32_t>(list + 0x1cc, now);
    g_glide_t0 = now, g_glide_pending = false, g_glide_mid_logged = 0;
  }
  h.Original();
  dx = sx, dy = sy, dw = sw, dh = sh;
  if (marking)
    for (const uint64_t picture : g_hidden_pictures) Call(0x1294b54, Regs{picture, 1});
  // (tests) one line per glide when a draw shows the rows part of the way.
  const float at = Get<float>(list + 0x11c), rest = -g_glide_row;
  if (g_log && g_glide_dur > 0 && g_glide_mid_logged < 1 && std::fabs(at - rest) > 0.5f &&
      std::fabs(at - (rest + g_glide_from)) > 0.5f) {
    ++g_glide_mid_logged;
    Log("[store-src] Grid glide: drawn part way, %.1f of %.1f to go at %d ms\n", at - rest, g_glide_from,
        GlideClock() - g_glide_t0);
  }
}
int32_t GridLastStart(int32_t count) {
  const int32_t per_page = g_grid_cols * g_grid_rows;
  return count > per_page ? (count - per_page + g_grid_cols - 1) / g_grid_cols * g_grid_cols : 0;
}
uint64_t Card(uint64_t menu, int32_t index, int32_t slot, uint64_t out);
void ReleaseSlot(uint64_t menu, int32_t slot);
void CardPool(uint64_t menu, uint64_t state, int32_t slots, bool with_cards);
void QueueCardPictures(uint64_t menu);

// The frame of a grid page: the game's own frame pieces moved and stretched so the page fills most of the screen.
// Called after the layout and before anything is placed from the frame (the header amounts, the cards). The frame
// is: a title bar (main-page elements 4 and 5 its corners, 6 and 7 its two stretched pieces, 8 the title, 19 the
// divider under it, which is also where the card area starts), a bottom bar (10 and 11 corners, 14 to 17 the left
// pieces, 12 and 13 the stretched right pieces, 18 the divider over it, which is where the card area ends), the
// buttons (32 back and 29 the left arrow on the left; 24, 35, 38, 41 and 44 on the right), the currency bar (its
// pieces 46, 48 to 50, 52 to 55 and 64) above the title bar on the left and Get Help (container 122) on the right.
// ARC_STORE_GRID_PANEL=0 keeps the game's frame.
bool g_grid_panel = true;
bool g_grid_column = true;  // ARC_STORE_GRID_COLUMN=0: no category column
// The column is icons only; the toggle row at its top (press id kIdColumnWide) widens it to icons with names, and
// presses again narrow it. It stays as set for the rest of the session (ARC_STORE_GRID_WIDE=1 starts wide).
bool g_grid_wide = false;
constexpr int32_t kIdColumnWide = 0xa9c0;  // between the grid categories (to 0xa9bd) and the filter tabs (0xaa23)
const char* CatName(uint64_t cat);         // (further down, with the state log)
// The sort and filter bar (2026-12-08, Nick: mockup C's bar over the rows; "Remember, all categories"): chips that
// filter, and a sort control that opens a list of sorts, across the top of the rows right of the column. One set
// for the whole store, kept for the session and saved to settings.ini (StoreFilters, StoreSort) as it changes;
// read at start from ARC_STORE_FILTERS (a comma list: locked, afford, new, limited, cash, donuts) and
// ARC_STORE_SORT_BY (store, low, high, newest, name), else from the MuMu settings (ARC_STORE_HIDE_LOCKED=1,
// ARC_STORE_NO_DONUTS=1, ARC_STORE_SORT cheap / expensive / off; store order when unset). store.cpp applies
// them to the display list (BarSortAndFilter). ARC_STORE_BAR=0: no bar (the MuMu sort and filters as before).
constexpr int32_t kIdBarChip = 0xa9c1;     // + 0 .. 6: Hide locked, Can afford, New, Limited time, Any, Cash, Donuts
constexpr int32_t kIdBarClear = 0xa9c8;
constexpr int32_t kIdBarSort = 0xa9c9;     // opens / closes the list of sorts
constexpr int kSortCount = detail::kSortCount;
constexpr int32_t kIdBarSortItem = 0xa9ca; // + 0 .. kSortCount - 1 (0xa9d0): the sorts
constexpr int32_t kIdInvAll = 0xa9d2;      // the inventory column's All row (the inventory's own page)
uint64_t g_inv_all = 0;                    // that page (category Inventory), from when it was last shown
constexpr int32_t kIdBarKind = 0xa9d3;     // + 0 .. 2: the kind chips Characters, Buildings, Decorations
// All (Nick 2026-12-08: "a virtual All category", at the top of the column, above Featured): every item of every
// category in one page. The store has no such category, so All is shown on a host page, the fixed Decorations
// category (store +0x208): while g_all_on, that page's list is built from the union of every category's own card list
// (StoreDisplaySource) and its title reads All. Any other column press, or the store opening, ends it.
constexpr int32_t kIdAll = 0xa9d6;
bool g_all_on = false;
uint64_t g_all_host = 0;
bool AllShowing(uint64_t cat) { return g_all_on && cat && cat == g_all_host; }
// The category column when the store has more categories than fit (2026-12-10, Nick: "what would happen if there was
// one more category? or two?": they were left out). All and Featured stay; the categories under them start at
// g_col_first, moved by the wheel over the column and by the two arrows in the strip at the column's foot. A page
// opened some other way brings its own row into view.
constexpr int32_t kIdColUp = 0xa9d7, kIdColDown = 0xa9d8;
int32_t g_col_first = 0, g_col_last = 0;     // the first category row shown, and the last it can be (0: all fit)
uint64_t g_col_cat = 0;                      // the page the column last followed
float g_col_x1 = 0.0f, g_col_mid = 0.0f;     // the column's right edge and the screen's middle, at full size
bool ColumnStep(int32_t by) {
  const int32_t to = std::max(0, std::min(g_col_last, g_col_first + by));
  if (to == g_col_first) return false;
  g_col_first = to;
  return true;
}
// Currencies other than cash and donuts (2026-12-10, Krustyland's tickets): nothing about them is written here. Each
// build of a page's list counts the currencies its cards cost (store.cpp BarSortAndFilter); every one gets a chip with
// its own picture, the name and picture from the game's currency record. The one filtered on is kept by name.
constexpr int32_t kIdBarCurrency = 0xa9d9;   // + 0 .. kMaxCurrencyChips - 1
constexpr int32_t kMaxCurrencyChips = 16;
struct BarCurrency {
  uint32_t id = 0;
  std::string name, picture;  // Krustyland_Tickets, its picture's file
};
std::vector<BarCurrency> g_bar_currencies;  // this page's, the most used first
std::vector<std::string> g_bar_chips;       // the currency chips drawn, in the order of their ids
std::string g_bar_currency;                 // the currency filtered on (with detail::kBarCurrency)
bool g_bar = true;
int g_bar_filters = 0, g_bar_sort = detail::kSortStore;
bool g_bar_loaded = false, g_bar_open = false, g_bar_reset = false;
const char* const kSortWords[kSortCount] = {"Store order", "Price low to high", "Price high to low", "Newest first",
                                            "Name", "Cash per hour", "XP per hour"};
const char* const kSortKeys[kSortCount] = {"store", "low", "high", "newest", "name", "cashhour", "xphour"};
const char* const kFilterKeys[detail::kBarFilterCount] = {"locked", "afford",     "new",       "limited",    "cash",
                                                          "donuts", "characters", "buildings", "decorations"};
void BarLoad() {
  if (g_bar_loaded) return;
  g_bar_loaded = true;
  if (const char* f = Setting("ARC_STORE_FILTERS")) {
    const std::string s = std::string(",") + f + ",";
    for (int i = 0; i < detail::kBarFilterCount; ++i)
      if (s.find(std::string(",") + kFilterKeys[i] + ",") != std::string::npos) g_bar_filters |= 1 << i;
    static const std::string kKey = ",currency:";
    if (const size_t at = s.find(kKey); at != std::string::npos) {
      const size_t from = at + kKey.size();
      g_bar_currency = s.substr(from, s.find(',', from) - from);
      if (!g_bar_currency.empty())
        g_bar_filters = (g_bar_filters & ~(detail::kBarCash | detail::kBarDonuts)) | detail::kBarCurrency;
    }
  } else {  // the MuMu settings: ARC_STORE_* =1, or the town's store settings page; =0 forces off
    if ((SettingIs("ARC_STORE_HIDE_LOCKED", '1') || detail::StoreGameVar("MOD_StoreHideLocked") != 0) &&
        !SettingIs("ARC_STORE_HIDE_LOCKED", '0'))
      g_bar_filters |= detail::kBarHideLocked;
    if ((SettingIs("ARC_STORE_NO_DONUTS", '1') || detail::StoreGameVar("MOD_StoreHideDonuts") != 0) &&
        !SettingIs("ARC_STORE_NO_DONUTS", '0'))
      g_bar_filters |= detail::kBarCash;
  }
  if ((g_bar_filters & detail::kBarCash) && (g_bar_filters & detail::kBarDonuts)) g_bar_filters &= ~detail::kBarDonuts;
  if (const char* s = Setting("ARC_STORE_SORT_BY")) {
    for (int i = 0; i < kSortCount; ++i)
      if (strcmp(s, kSortKeys[i]) == 0) g_bar_sort = i;
  } else if (const char* s = Setting("ARC_STORE_SORT")) {
    g_bar_sort = strcmp(s, "expensive") == 0 ? detail::kSortHigh : strcmp(s, "cheap") == 0 ? detail::kSortLow : detail::kSortStore;
  } else if (detail::StoreGameVar("MOD_StoreSortPrice") != 0) {  // the town's Sort by price card is ON
    g_bar_sort = detail::StoreGameVar("MOD_StoreSortExpensive") != 0 ? detail::kSortHigh : detail::kSortLow;
  }
  Log("[store-src] Bar: filters %#x, sort %s\n", g_bar_filters, kSortWords[g_bar_sort]);
}
// The filters as they apply to the page being shown: a currency filter counts only where something costs that currency
// (2026-12-10). Elsewhere, and once its event is over, the page shows as with Any, and the filter is kept for later.
int BarFilters() {
  if (!(g_bar_filters & detail::kBarCurrency)) return g_bar_filters;
  for (const BarCurrency& c : g_bar_currencies)
    if (c.name == g_bar_currency) return g_bar_filters;
  return g_bar_filters & ~detail::kBarCurrency;
}
void BarSave() {
  std::string f;
  for (int i = 0; i < detail::kBarFilterCount; ++i)
    if (g_bar_filters & (1 << i)) f += (f.empty() ? "" : ","), f += kFilterKeys[i];
  if (g_bar_filters & detail::kBarCurrency) f += (f.empty() ? "currency:" : ",currency:") + g_bar_currency;
  if (f.empty()) f = "none";
  SaveSetting("StoreFilters", "ARC_STORE_FILTERS", f.c_str());
  SaveSetting("StoreSort", "ARC_STORE_SORT_BY", kSortKeys[g_bar_sort]);
}
// Featured (ARC_STORE_GRID_FEATURED=0: the game's front page): the front page's cards (its display list: limited
// time, new, recommended) laid out as a grid page, in the grid page's frame with the column and the pane.
bool g_grid_featured = true;
bool GridFeatured(uint64_t menu) {
  return GridOn() && g_grid_panel && g_grid_featured && g_glue_source && FrontPage(Ptr(menu + kMenuCategory));
}
// Featured's groups (the mockup's sections; Nick 2026-12-08: "build the group headings"): limited time (card state 1
// or 4), new (2 or 3), the rest (recommended), as store.cpp BarSortAndFilter orders them. The rows: each group starts
// a new row under its heading, so a page shows rows of this table, not every cols-th card; the wheel and the
// scrollbar step a row of it (StoreGridFeaturedStep).
int32_t FeaturedGroup(uint64_t card) {
  const int32_t state = card ? Get<int32_t>(card + card::kState) : 0;
  return state == 1 || state == 4 ? 0 : state == 2 || state == 3 ? 1 : 2;
}
struct FeaturedRow { int32_t start; int32_t group; bool head; };
std::vector<FeaturedRow> FeaturedRows(uint64_t cat, int32_t cols) {
  std::vector<FeaturedRow> rows;
  const uint64_t b = cat ? Ptr(cat + 0x18) : 0, e = cat ? Ptr(cat + 0x20) : 0;
  if (!b || e <= b || cols <= 0 || e - b > 8 * 4096) return rows;
  int32_t col = 0, last = -1;
  for (int32_t i = 0; i < static_cast<int32_t>((e - b) / 8); ++i) {
    const int32_t g = FeaturedGroup(Ptr(b + 8 * static_cast<uint64_t>(i)));
    if (g != last || col == cols) {
      rows.push_back({i, g, g != last});
      col = 0, last = g;
    }
    ++col;
  }
  return rows;
}
// The table row a page starting at card `first` shows first (the last row starting at or before it).
int32_t FeaturedRowOf(const std::vector<FeaturedRow>& rows, int32_t first) {
  int32_t r = 0;
  for (int32_t i = 0; i < static_cast<int32_t>(rows.size()); ++i)
    if (rows[static_cast<size_t>(i)].start <= first) r = i;
  return r;
}
bool GridFeaturedSections(uint64_t menu) { return GridFeatured(menu) && GridPaneOn() && g_grid_mock; }
void StoreUiSize(uint64_t menu);
void GridPanel(uint64_t menu) {
  const float sw = Get<float>(menu + 0x94), sh = Get<float>(menu + 0x98);
  const int32_t left = ElementX(PageElement(menu, 0, 4)), right = ElementX(PageElement(menu, 0, 5));
  const int32_t bottom = ElementY(PageElement(menu, 0, 11));
  const int32_t margin = static_cast<int32_t>(sw * 0.04f);
  const int32_t dl = margin - left, dr = (static_cast<int32_t>(sw) - margin) - right;
  const int32_t dt = static_cast<int32_t>(sh * 0.03f) - ElementY(PageElement(menu, 0, 48));
  // The bottom edge stops above the three round buttons at the foot of the screen (104 is the left one).
  const int32_t db = (ElementY(PageElement(menu, 0, 104)) - static_cast<int32_t>(sh * 0.015f)) - bottom;
  const int32_t grow = dr - dl;
  const auto move = [&](int index, int32_t dx, int32_t dy) {
    // Some pieces are optional parts of the layout and are not made on every page (14 and 15, or 16 and 17).
    const uint64_t e = PageElement(menu, 0, index);
    if (e) CallHooked(kMoveBy, Regs{e}.S(0, static_cast<float>(dx)).S(1, static_cast<float>(dy)).S(2, 0.0f));
  };
  const auto widen = [&](int index) {
    const uint64_t e = PageElement(menu, 0, index);
    if (!e) return;
    SetSpan(e, Span(e) + grow);
  };
  // The corner pieces on the right (5, 10) and at the bottom (10, 11) are placed from that edge of the screen, so a
  // move along that axis goes the other way (run frame1 logged 5 at x 1436 and 10, 11 at y 671 after moves of +511
  // and +309 from 1948 and 980): their moves are turned round, or three corners are missing (Nick: "corners").
  // The currency bar's pieces are moved by what they did, not by a list of which are anchored where: a piece whose
  // position went the opposite way of the move is moved back twice as far (Nick 2026-12-08: the bar's corners and
  // borders were wrong, its top-right and bottom corners missing by one corner's size in run store-grid-art).
  const auto follow = [&](int index, int32_t dx, int32_t dy) {
    const uint64_t e = PageElement(menu, 0, index);
    if (!e) return;
    const int32_t x0 = ElementX(e), y0 = ElementY(e);
    CallHooked(kMoveBy, Regs{e}.S(0, static_cast<float>(dx)).S(1, static_cast<float>(dy)).S(2, 0.0f));
    const int32_t mx = ElementX(e) - x0, my = ElementY(e) - y0;
    const int32_t fx = (dx && mx == -dx) ? -2 * dx : 0, fy = (dy && my == -dy) ? -2 * dy : 0;
    if (fx || fy) CallHooked(kMoveBy, Regs{e}.S(0, static_cast<float>(fx)).S(1, static_cast<float>(fy)).S(2, 0.0f));
    if (g_log)
      Log("[store-src] Grid currency piece %d: %d,%d -> %d,%d, %dx%d%s%s\n", index, x0, y0, ElementX(e), ElementY(e),
          ElementW(e), ElementH(e), fx ? ", across turned" : "", fy ? ", down turned" : "");
  };
  move(4, dl, dt), move(5, -dr, dt), move(8, (dl + dr) / 2, dt);
  for (int i : {6, 7, 19}) move(i, dl, dt), widen(i);
  move(10, -dr, -db), move(11, dl, -db);
  for (int i : {14, 15, 16, 17}) move(i, dl, db);
  for (int i : {12, 13, 18}) move(i, dl, db), widen(i);
  for (int i : {32, 29}) move(i, dl, dt);
  for (int i : {24, 35, 38, 41, 44}) move(i, dr, dt);
  for (int i : {46, 48, 49, 50, 52, 53, 54, 55, 64}) follow(i, dl, dt);
  move(122, dr, dt);
  // The buttons under the store (Nick 2026-12-08): the Store button (group 114, the HUD's build button) is hidden,
  // it does nothing with the store open; Inventory (group 106, button 112) goes first, its left edge on the frame's
  // left edge (piece 4), and Character Sets (group 98, button 104) after it, the game's own spacing between the two
  // (156 at 2560x1440: 104 at x 11, 112 at x 167). The groups sit at 0,0 on the root, so their buttons' x are the
  // root's.
  {
    const uint64_t cs = PageElement(menu, 0, 98), inv = PageElement(menu, 0, 106), corner = PageElement(menu, 0, 4);
    const uint64_t cs_b = PageElement(menu, 0, 104), inv_b = PageElement(menu, 0, 112);
    if (const uint64_t store_b = PageElement(menu, 0, 114)) Hide(store_b);
    if (cs && inv && corner && cs_b && inv_b) {
      const int32_t left = ElementX(corner), cs_x = ElementX(cs_b), inv_x = ElementX(inv_b);
      const int32_t step = std::abs(inv_x - cs_x);
      CallHooked(kMoveBy, Regs{inv}.S(0, static_cast<float>(left - inv_x)).S(1, 0.0f).S(2, 0.0f));
      CallHooked(kMoveBy, Regs{cs}.S(0, static_cast<float>(left + step - cs_x)).S(1, 0.0f).S(2, 0.0f));
      if (g_log)
        Log("[store-src] Grid buttons: store hidden, inventory %d -> %d, character sets %d -> %d (frame left %d)\n", inv_x,
            ElementX(inv) + ElementX(inv_b), cs_x, ElementX(cs) + ElementX(cs_b), left);
    }
  }
  if (g_log)
    Log("[store-src] Grid panel: screen %.0fx%.0f, edges moved left %d right %d top %d bottom %d\n", sw, sh, dl, dr, dt, db);
  if (g_log)
    for (int i : {4, 5, 6, 7, 19, 11, 10, 12, 13, 14, 15, 16, 17, 18, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56,
                  57, 58, 59, 60, 61, 62, 63, 64, 65, 66})
      if (const uint64_t e = PageElement(menu, 0, i))
        Log("[store-src] Grid panel: piece %d at %d,%d, %dx%d, span %d\n", i, ElementX(e), ElementY(e), ElementW(e), ElementH(e), Span(e));
  StoreUiSize(menu);
}

// Store UI Size (Nick 2026-12-08: "make that a tweakable setting (Store UI Size, scales the whole thing)"):
// ARC_STORE_UI_SIZE, percent of the full size, 50 to 100 (the F1 panel's Store UI Size; read at each lay-out, so a
// change shows the next time the store is opened or a page is laid). The menu's root element is scaled about the
// screen's centre, so the frame, the column, the cards, the pane, their words and pictures and their touch areas
// all shrink together.
// The root sits a little off the origin (-33,37 at 2560x1440, run store-grid-size), and the game puts it back
// there after the lay-out (run store-grid-size: the scale held but the store shrank towards the top left), so the
// centred position is kept each frame while the store is open (StoreGridKeepSize, from store.cpp StoreFrame).
uint64_t g_size_menu = 0;
int32_t g_size_home_x = 0, g_size_home_y = 0, g_size_x = 0, g_size_y = 0, g_size_resets = 0;
void StoreUiSize(uint64_t menu) {
  const uint64_t root = Ptr(menu + kMenuRoot);
  if (!root) return;
  const float sw = Get<float>(menu + 0x94), sh = Get<float>(menu + 0x98);
  float s = SettingFloat("ARC_STORE_UI_SIZE", 100.0f) / 100.0f;
  if (!(s >= 0.5f && s <= 1.0f)) s = 1.0f;
  const int32_t x0 = ElementX(root), y0 = ElementY(root);
  if (g_size_menu != menu || (x0 != g_size_x || y0 != g_size_y)) g_size_home_x = x0, g_size_home_y = y0;
  const float cx = sw * 0.5f, cy = sh * 0.5f;
  g_size_x = static_cast<int32_t>(std::round(cx + (static_cast<float>(g_size_home_x) - cx) * s));
  g_size_y = static_cast<int32_t>(std::round(cy + (static_cast<float>(g_size_home_y) - cy) * s));
  g_size_menu = s < 0.999f ? menu : 0;
  g_size_resets = 0;
  g_size_scale = s;
  CallHooked(0x13fb5b4, Regs{root}.S(0, s).S(1, s));
  // The position read back is the one set plus the root's home offset (run s3: set 230,174, read 197,211 with home
  // -33,37), so the one set is the wanted one minus the home offset (0,0 at full size).
  if (s >= 0.999f) g_size_x = g_size_home_x, g_size_y = g_size_home_y;
  CallHooked(kSetPosition, Regs{root}.S(0, static_cast<float>(g_size_x - g_size_home_x))
                               .S(1, static_cast<float>(g_size_y - g_size_home_y)).S(2, 0.0f));
  if (g_log)
    Log("[store-src] Store UI size %.0f%%: root was at %d,%d, now %d,%d\n", s * 100.0f, x0, y0, ElementX(root), ElementY(root));
}
void KeepSize(uint64_t menu, const char* where) {
  if (!g_size_menu || menu != g_size_menu) return;
  const uint64_t root = Ptr(menu + kMenuRoot);
  if (!root) return;
  const int32_t x = ElementX(root), y = ElementY(root);
  if (x == g_size_x && y == g_size_y) return;
  CallHooked(kSetPosition, Regs{root}.S(0, static_cast<float>(g_size_x - g_size_home_x))
                               .S(1, static_cast<float>(g_size_y - g_size_home_y)).S(2, 0.0f));
  if (g_log && ++g_size_resets <= 5)
    Log("[store-src] Store UI size: root found at %d,%d, put back to %d,%d (%d, %s)\n", x, y, g_size_x, g_size_y,
        g_size_resets, where);
}

uint64_t CardOf(uint64_t menu, int32_t index);  // (further down, with the cards)

// The sort and filter bar (see g_bar), from x0 to x1 across the strip at y, h high, made from the menu's block after
// the cards, to the mockup's CSS (docs\mockups\store-layout-C.html .bar, .chip, select, .count, .clear) at k pixels
// per mockup pixel: 12 px bold words; chips are pills (radius 13, 1 px #555 outline, padding 4 by 9; on: #ffd640 with
// #111 words); 6 px gaps; the bar padded 6 by 10 with a 1 px #3a3a3a line under it; the item count in #9a9a9a, Clear
// underlined in #7fb7ff, the sort control a #0c0c0c box (radius 4, 1 px #555 outline) with its arrow at the right end.
// With the sort list open, its rows under the control, over the cards, each its own press. The round parts are
// pictures of the port's own (pill, box below).
void GridBar(uint64_t menu, uint64_t arg, float x0, float x1, float y, float h, int32_t count, float k) {
  const uint64_t block = Ptr(menu + kMenuBlock);
  const int64_t left0 = static_cast<int64_t>(Ptr(block + 0x18));
  int rects = 0, skipped = 0;
  const auto rect = [&](uint32_t colour, float x, float ry, float w, float rh) {
    w = std::round(w), rh = std::round(rh);
    if (w <= 0.0f || rh <= 0.0f) return;
    if (static_cast<int64_t>(Ptr(block + 0x18)) < 0x8000) { ++skipped; return; }  // (room kept for the presses)
    const uint64_t r = CallHooked(0x12807e4, Regs{menu, colour}.S(0, w).S(1, rh)).x0;
    if (!r) return;
    CallHooked(kSetPosition, Regs{r}.S(0, std::round(x)).S(1, std::round(ry)).S(2, 0.0f));
    AddToRoot(menu, r);
    ++rects;
  };
  // The round parts are smooth white pictures packed by tools\mod_scripts.py (mods\art\bar_*.png, drawn by
  // tools\make_mod_art.py), coloured here (a picture's colour multiplies it) and scaled to size; the straight parts are
  // rectangles. A file picture draws centred on its position (CODE-MAP "A file picture's size from its texture").
  // Before (run bar3 to bar8, promoted c242a56) the ends were stacks of flat slices: jagged (Nick), and about 230
  // rectangles, which ran the menu's block short in his store, so the sort list's background was left out.
  detail::PortPictures();
  int pictures = 0;
  // file's picture w wide (its texture tex_w), its left edge at x and its middle at height mid.
  const auto piece = [&](const char* file, uint32_t colour, float x, float mid, float w, float tex_w) {
    if (w <= 0.0f) return;
    if (static_cast<int64_t>(Ptr(block + 0x18)) < 0x8000) { ++skipped; return; }
    const uint64_t p = CallHooked(0x127f050, Regs{menu, Ptr(menu + kMenuBlock), Ptr(menu + 0x38), Addr(file), 0, 0, 0, 0}
                                                  .S(0, 0.0f).S(1, 0.0f)).x0;
    if (!p) return;
    const float s = w / tex_w;
    CallHooked(0x13fb5b4, Regs{p}.S(0, s).S(1, s));
    CallHookedAt(Ptr(Ptr(p) + 0x80), Regs{p, colour});
    // A file picture is drawn from its top-left corner (run store-bar 2026-12-08 13:04: placed by its centre, every
    // cap and corner sat half its size down and right). Its drawn height: the caps are 32x64, the corners 32x32 and
    // the arrows 64x32.
    const float h = std::strstr(file, "_cap_") ? 2.0f * w : (std::strstr(file, "_arrow_") ? 0.5f * w : w);
    CallHooked(kSetPosition, Regs{p}.S(0, x).S(1, mid - 0.5f * h).S(2, 0.0f));
    AddToRoot(menu, p);
    ++pictures;
  };
  // A pill (the chips): h high, round ends of radius h / 2; filled, or outlined px thick (the ring pictures are 1/24
  // of their height thick: px in a 24 px mockup chip).
  const auto pill = [&](uint32_t colour, bool ring, float x, float py, float w, float ph) {
    x = std::round(x), py = std::round(py), w = std::round(w), ph = std::round(ph);
    const float r = ph * 0.5f;
    piece(ring ? "mod_bar_cap_ring_l.rgb" : "mod_bar_cap_fill_l.rgb", colour, x, py + r, r, 32.0f);
    piece(ring ? "mod_bar_cap_ring_r.rgb" : "mod_bar_cap_fill_r.rgb", colour, x + w - r, py + r, r, 32.0f);
    // The middle overlaps each end by a pixel: where r is a half pixel a seam showed between them (run store-bar
    // 13:06, Hide locked).
    if (ring) {
      const float t = std::max(1.0f, std::round(ph / 24.0f));
      rect(colour, x + r - 1.0f, py, w - 2.0f * r + 2.0f, t);
      rect(colour, x + r - 1.0f, py + ph - t, w - 2.0f * r + 2.0f, t);
    } else {
      rect(colour, x + r - 1.0f, py, w - 2.0f * r + 2.0f, ph);
    }
  };
  // A box with round corners of radius r (the sort control, its list): filled in one colour, outlined in another
  // (the ring pictures are a quarter of the radius thick: 1 px at the mockup's radius 4).
  const auto box = [&](uint32_t fill, uint32_t line_colour, float x, float py, float w, float bh, float r) {
    x = std::round(x), py = std::round(py), w = std::round(w), bh = std::round(bh), r = std::round(r);
    const float t = std::max(1.0f, std::round(r / 4.0f));
    static const char* const kFill[] = {"mod_bar_corner_fill_tl.rgb", "mod_bar_corner_fill_tr.rgb",
                                        "mod_bar_corner_fill_bl.rgb", "mod_bar_corner_fill_br.rgb"};
    static const char* const kRing[] = {"mod_bar_corner_ring_tl.rgb", "mod_bar_corner_ring_tr.rgb",
                                        "mod_bar_corner_ring_bl.rgb", "mod_bar_corner_ring_br.rgb"};
    for (int c = 0; c < 4; ++c) {
      const float cx = (c & 1) ? x + w - r : x, cy = (c & 2) ? py + bh - r : py;
      piece(kFill[c], fill, cx, cy + r * 0.5f, r, 32.0f);
      piece(kRing[c], line_colour, cx, cy + r * 0.5f, r, 32.0f);
    }
    rect(fill, x + r, py, w - 2.0f * r, bh);
    rect(fill, x, py + r, r, bh - 2.0f * r);
    rect(fill, x + w - r, py + r, r, bh - 2.0f * r);
    rect(line_colour, x + r, py, w - 2.0f * r, t);
    rect(line_colour, x + r, py + bh - t, w - 2.0f * r, t);
    rect(line_colour, x, py + r, t, bh - 2.0f * r);
    rect(line_colour, x + w - t, py + r, t, bh - 2.0f * r);
  };
  // Words at the mockup's 12 px (a line 1.2 of it): bold in the card name's look (page 10 element 9), else the
  // description's (12). A shrunk text is drawn from where it is put; its measures are before the scale.
  struct Words { uint64_t e = 0; float w = 0, h = 0, s = 1; };
  const float line = 14.4f * k;
  // One line's height per font, from "Ag" (a word's own height counts its descenders: Any and Price low to high came
  // out smaller than the rest, run bar4).
  float probe[2] = {-1.0f, -1.0f};
  const auto line_of = [&](bool bold) {
    float& p = probe[bold ? 1 : 0];
    if (p < 0.0f) {
      static const std::string kProbe = "Ag";
      const uint64_t e = detail::StorePlainText(menu, bold ? 9 : 12, 10, 0, kProbe, 800.0f, 4);
      p = e ? detail::WordsHeight(e) : 0.0f;
    }
    return p;
  };
  const auto words = [&](const std::string& s, uint32_t colour, bool bold, float size = 12.0f) -> Words {
    Words t;
    const float lh = line_of(bold);
    t.e = detail::StorePlainText(menu, bold ? 9 : 12, 10, 0, s, 800.0f, 4);
    if (!t.e) return t;
    // The game's fonts run larger and wider than the mockup's 12 px Arial for the same line: matched on the capitals'
    // height (8.6 px in the mockup), about 0.7 of the "Ag" line match (run bar3: Hide locked 216 px wide, about 120
    // wanted).
    // The regular look (page 10 element 12) came out a quarter smaller than the bold at the same factor (run bar7).
    t.s = (lh > 0.0f ? line / lh : 0.85f) * (bold ? 0.7f : 0.85f) * (size / 12.0f);
    CallHooked(0x13fb5b4, Regs{t.e}.S(0, t.s).S(1, t.s));
    CallHookedAt(Ptr(Ptr(t.e) + 0x80), Regs{t.e, colour});
    t.w = std::ceil(detail::WordsWidth(t.e) * t.s);
    t.h = (lh > 0.0f ? lh : static_cast<float>(detail::StoreElementHeight(t.e))) * t.s;
    return t;
  };
  // A word's width before it is drawn, kept (per size and font) so measuring costs no element after the first time.
  static std::unordered_map<std::string, float> widths;
  const auto measure = [&](const std::string& s, bool bold) {
    const std::string key = s + "|" + std::to_string(std::lround(line * 100.0f)) + "|" +
                            std::to_string(std::lround(line_of(bold) * 100.0f)) + (bold ? "b" : "r");
    if (const auto it = widths.find(key); it != widths.end()) return it->second;
    const float w = words(s, 0xffffffffu, bold).w;
    widths[key] = w;
    return w;
  };
  const auto place = [&](const Words& t, float x, float ty, float th) {
    if (!t.e) return;
    CallHooked(kSetPosition, Regs{t.e}.S(0, std::round(x)).S(1, std::round(ty + (th - t.h) * 0.5f)).S(2, 0.0f));
    AddToRoot(menu, t.e);
  };
  const auto touch = [&](int32_t id, float x, float ty, float w, float th) {
    const auto empty = [&] { return CallHooked(0x1280778, Regs{menu, arg}).x0; };
    const uint64_t t = CallHooked(0x127f5c8, Regs{menu, arg, static_cast<uint32_t>(id)}.S(0, std::round(w)).S(1, std::round(th))).x0;
    if (!t) return;
    Set<uint64_t>(t + 0x138, empty());
    Set<uint64_t>(t + 0x140, empty());
    CallHooked(0x13fb5b4, Regs{t}.S(0, 1.0f).S(1, 1.0f));
    CallHooked(kSetPosition, Regs{t}.S(0, std::round(x)).S(1, std::round(ty)).S(2, 0.0f));
    AddToRoot(menu, t);
  };
  const float px = std::max(1.0f, std::round(k));  // one mockup pixel
  const float ch = std::round(line + 8.0f * k + 2.0f * px), cy = std::round(y + (h - px - ch) * 0.5f);
  const float pad = std::round(9.0f * k) + px, gap = std::round(6.0f * k);
  rect(0x3a3a3affu, x0, y + h - px, x1 - x0, px);  // the line under the bar
  float x = x0 + std::round(10.0f * k);
  const auto chip = [&](const char* s, bool on, int32_t id) {
    const Words t = words(s, on ? 0x111111ffu : 0xcfcfcfffu, true);
    const float w = t.w + 2.0f * pad;
    if (on) pill(0xffd640ffu, false, x, cy, w, ch);
    else pill(0x555555ffu, true, x, cy, w, ch);
    place(t, x + pad, cy, ch);
    touch(id, x, cy, w, ch);
    if (g_log) Log("[store-src] Bar chip: %s %s at %.0f,%.0f %.0fx%.0f, id %#x\n", s, on ? "on" : "off", x, cy, w, ch, id);
    x += w + gap;
  };
  // A chip showing the game's currency picture in place of its word (Nick 2026-12-08: "use donut and cash icons
  // instead of text on filter chips"): the menu atlas's sprite by name (0x127eb54, as the pane's earnings line),
  // 0.7 of the chip's height, drawn from its top-left corner. Falls back to the word if the sprite is not made.
  const auto icon_chip = [&](const char* s, const char* sprite, bool on, int32_t id) {
    const uint64_t g = CallHooked(0x127eb54, Regs{menu, Addr(sprite), 0}).x0;
    const float gw = g ? static_cast<float>(ElementW(g)) : 0.0f, gh = g ? static_cast<float>(ElementH(g)) : 0.0f;
    if (gw <= 0.0f || gh <= 0.0f) return chip(s, on, id);
    const float gs = std::round(ch * 0.7f) / gh, iw = std::round(gw * gs);
    const float w = iw + 2.0f * pad + 2.0f * std::round(3.0f * k);  // (a little wider than the picture: the mockup's 28 px)
    if (on) pill(0xffd640ffu, false, x, cy, w, ch);
    else pill(0x555555ffu, true, x, cy, w, ch);
    CallHooked(0x13fb5b4, Regs{g}.S(0, gs).S(1, gs));
    CallHooked(kSetPosition, Regs{g}.S(0, std::round(x + (w - iw) * 0.5f)).S(1, std::round(cy + (ch - gh * gs) * 0.5f)).S(2, 0.0f));
    AddToRoot(menu, g);
    ++pictures;
    touch(id, x, cy, w, ch);
    if (g_log) Log("[store-src] Bar chip: %s (picture %s) %s at %.0f,%.0f %.0fx%.0f, id %#x\n", s, sprite, on ? "on" : "off", x, cy, w, ch, id);
    x += w + gap;
  };
  // A currency's chip: its own file picture, at the height of the cash and donut chips' pictures. The file has no size
  // until it is loaded: the picture waits (the page is laid again for it), then, if it never came, the name in words.
  const auto currency_chip = [&](const BarCurrency& c, bool on, int32_t id) {
    std::string label = c.name;
    for (char& q : label) q = q == '_' ? ' ' : q;
    const uint64_t g = c.picture.empty() ? 0
        : CallHooked(0x127f050, Regs{menu, Ptr(menu + kMenuBlock), Ptr(menu + 0x38), Addr(c.picture.c_str()), 0, 0, 0, 0}
                                    .S(0, 0.0f).S(1, 0.0f)).x0;
    float gw = 0.0f, gh = 0.0f;
    const bool sized = g && detail::StorePictureSize(g, &gw, &gh);
    if (g && !sized) g_grid_unsized = true;
    if (!g || (!sized && !g_grid_hide_unsized)) return chip(label.c_str(), on, id);
    const float ih = std::round(ch * 0.7f), room = std::round(ch * 0.9f);  // every currency's chip is the same width
    const float gs = sized ? std::min(ih / gh, room / gw) : 0.0f;
    const float w = room + 2.0f * pad;
    if (on) pill(0xffd640ffu, false, x, cy, w, ch);
    else pill(0x555555ffu, true, x, cy, w, ch);
    CallHooked(0x13fb5b4, Regs{g}.S(0, gs).S(1, gs));
    CallHooked(kSetPosition, Regs{g}.S(0, std::round(x + (w - gw * gs) * 0.5f)).S(1, std::round(cy + (ch - gh * gs) * 0.5f)).S(2, 0.0f));
    AddToRoot(menu, g);
    ++pictures;
    touch(id, x, cy, w, ch);
    if (g_log)
      Log("[store-src] Bar chip: currency %s (picture %s, %.0fx%.0f) %s at %.0f,%.0f %.0fx%.0f, id %#x\n", c.name.c_str(),
          c.picture.c_str(), gw, gh, on ? "on" : "off", x, cy, w, ch, id);
    x += w + gap;
  };
  const int f = BarFilters();
  chip("Hide locked", f & detail::kBarHideLocked, kIdBarChip + 0);
  chip("Can afford", f & detail::kBarAfford, kIdBarChip + 1);
  chip("New", f & detail::kBarNew, kIdBarChip + 2);
  chip("Limited time", f & detail::kBarLimited, kIdBarChip + 3);
  {  // the mockup's .sep: a 1 px #444 line 18 px high, 2 px clear of the gaps either side
    x += std::round(2.0f * k);
    const float sh = std::round(18.0f * k);
    rect(0x444444ffu, x, std::round(cy + (ch - sh) * 0.5f), px, sh);
    x += px + std::round(2.0f * k) + gap;
  }
  chip("Any", !(f & detail::kBarMoney), kIdBarChip + 4);
  icon_chip("Cash", "ICO_GENR_Money_XS", f & detail::kBarCash, kIdBarChip + 5);
  icon_chip("Donuts", "ICO_GENR_Donut_XS", f & detail::kBarDonuts, kIdBarChip + 6);
  // The other currencies of this page, as many as leave room for the rest of the bar (the one filtered on always); when
  // they do not all fit, the item count gives up its place first.
  const std::string items = std::to_string(count) + (count == 1 ? " item" : " items");
  bool show_items = true;
  {
    std::vector<BarCurrency> want = g_bar_currencies;
    float rest = 2.0f * std::round(2.0f * k) + px + gap;  // the separator
    for (const char* s : {"Characters", "Buildings", "Decorations"}) rest += measure(s, true) + 2.0f * pad + gap;
    rest += measure("Clear", false) + gap;
    rest += measure(kSortWords[g_bar_sort], true) + 3.0f * (std::round(6.0f * k) + px) + 2.0f * std::round(4.0f * k) +
            gap + std::round(10.0f * k);
    const float items_w = measure(std::to_string(count).append(" items"), false) + gap;
    const float each = std::round(ch * 0.9f) + 2.0f * pad + gap;
    const int n = std::min(static_cast<int>(want.size()), static_cast<int>(kMaxCurrencyChips));
    const auto fits = [&](float used) { return std::max(0, static_cast<int>(std::floor((x1 - x - used) / each))); };
    int fit = fits(rest + items_w);
    if (fit < n || x1 - x - rest - items_w < 0.0f) show_items = false, fit = fits(rest);
    if (fit < 1 && (f & detail::kBarCurrency)) fit = 1;
    fit = std::min(fit, n);
    for (size_t i = static_cast<size_t>(fit); (f & detail::kBarCurrency) && fit > 0 && i < want.size(); ++i)
      if (want[i].name == g_bar_currency) std::swap(want[static_cast<size_t>(fit) - 1], want[i]);
    g_bar_chips.clear();
    for (int i = 0; i < fit; ++i) {
      const BarCurrency& c = want[static_cast<size_t>(i)];
      g_bar_chips.push_back(c.name);
      currency_chip(c, (f & detail::kBarCurrency) && c.name == g_bar_currency, kIdBarCurrency + i);
    }
    if (g_log)
      Log("[store-src] Bar currencies: %d of %d shown%s\n", fit, static_cast<int>(want.size()),
          show_items ? "" : ", no item count (no room)");
  }
  {  // the separator again, then the kind chips (toggles; with more than one on, a card in either is kept)
    x += std::round(2.0f * k);
    const float sh = std::round(18.0f * k);
    rect(0x444444ffu, x, std::round(cy + (ch - sh) * 0.5f), px, sh);
    x += px + std::round(2.0f * k) + gap;
  }
  chip("Characters", f & detail::kBarCharacters, kIdBarKind + 0);
  chip("Buildings", f & detail::kBarBuildings, kIdBarKind + 1);
  chip("Decorations", f & detail::kBarDecorations, kIdBarKind + 2);
  if (show_items) {
    const Words t = words(items, 0x9a9a9affu, false);
    place(t, x, cy, ch);
    x += t.w + gap;
  }
  if (f) {
    const Words t = words("Clear", 0x7fb7ffffu, false);
    place(t, x, cy, ch);
    rect(0x7fb7ffffu, x, std::round(cy + (ch + t.h) * 0.5f) - px, t.w, px);  // underlined
    touch(kIdBarClear, x - gap * 0.5f, cy, t.w + gap, ch);
    if (g_log) Log("[store-src] Bar clear at %.0f,%.0f %.0fx%.0f\n", x - gap * 0.5f, cy, t.w + gap, ch);
    x += t.w + gap;
  }
  // Nothing left after the filters: the mockup's .empty (16 px, centred, 120 px down; its hint in the count's look)
  // in place of the game's "nothing available in this category" (GridCards leaves that out then).
  if (count == 0 && f) {
    const Words a = words("Nothing matches these filters.", 0xeeeeeeffu, true, 16.0f);
    const Words b = words("Clear a filter or pick another category.", 0x9a9a9affu, false);
    // centred over the rows: the bar now also spans the pane (the 0.22 of the panel's width, 1200 k)
    const float mid = (x0 + x1 - std::round(1200.0f * k * 0.22f)) * 0.5f, ty = y + h + std::round(120.0f * k);
    place(a, mid - a.w * 0.5f, ty, a.h);
    place(b, mid - b.w * 0.5f, ty + a.h + std::round(4.0f * k), b.h);
  }
  // The sort control: the select's box, its words and a small down arrow at its right.
  const float arrow = std::round(4.0f * k);  // the arrow's half width
  const Words st = words(kSortWords[g_bar_sort], 0xeeeeeeffu, true);
  const float spad = std::round(6.0f * k) + px;
  const float sh = std::round(line + 6.0f * k + 2.0f * px);
  const float sw = st.w + 2.0f * spad + 2.0f * arrow + spad, sx = std::max(x + gap, x1 - sw - std::round(10.0f * k));
  const float sy = std::round(y + (h - px - sh) * 0.5f);
  box(0x0c0c0cffu, 0x555555ffu, sx, sy, sw, sh, 4.0f * k);
  place(st, sx + spad, sy, sh);
  // the arrow: a picture 2 x 1 (down, or up while the list is open)
  piece(g_bar_open ? "mod_bar_arrow_up.rgb" : "mod_bar_arrow_down.rgb", 0xeeeeeeffu, std::round(sx + sw - spad - 2.0f * arrow),
        sy + sh * 0.5f, 2.0f * arrow, 64.0f);
  touch(kIdBarSort, sx, sy, sw, sh);
  if (g_log)
    Log("[store-src] Bar sort: %s at %.0f,%.0f %.0fx%.0f%s (bar %.0f to %.0f, chips end %.0f)\n", kSortWords[g_bar_sort], sx,
        sy, sw, sh, g_bar_open ? ", list open" : "", x0, x1, x);
  if (g_bar_open) {
    // The list of sorts under the control, right-aligned with it, the current one marked.
    Words item[kSortCount];
    float lw = sw;
    for (int i = 0; i < kSortCount; ++i) {
      // in the control's own look (Nick: the list's words were larger than the control's, the regular look)
      item[i] = words(kSortWords[i], i == g_bar_sort ? 0xffd640ffu : 0xeeeeeeffu, true);
      lw = std::max(lw, item[i].w + 2.0f * spad);
    }
    const float ih = std::round(line + 8.0f * k), edge = std::round(4.0f * k);  // (rows clear of the round corners)
    const float lx = sx + sw - lw, ly = sy + sh + 2.0f * px, lh = ih * static_cast<float>(kSortCount) + 2.0f * edge;
    box(0x0c0c0cffu, 0x555555ffu, lx, ly, lw, lh, 4.0f * k);
    for (int i = 0; i < kSortCount; ++i) {
      const float iy = ly + edge + ih * static_cast<float>(i);
      if (i == g_bar_sort) rect(0x2c2c2cffu, lx + px, iy, lw - 2.0f * px, ih);
      place(item[i], lx + spad, iy, ih);
      touch(kIdBarSortItem + i, lx, iy, lw, ih);
      if (g_log) Log("[store-src] Bar sort item: %s at %.0f,%.0f %.0fx%.0f\n", kSortWords[i], lx, iy, lw, ih);
    }
  }
  if (g_log)
    Log("[store-src] Bar: %d rects, %d pictures%s, block %lld bytes free before, %lld after\n", rects, pictures,
        skipped ? " (some left out: block short)" : "", static_cast<long long>(left0),
        static_cast<long long>(static_cast<int64_t>(Ptr(block + 0x18))));
}

void GridCards(uint64_t menu, uint64_t arg) {
  const int32_t cols = g_grid_cols, rows = g_grid_rows, per_page = cols * rows;
  const uint64_t area = PageElement(menu, 0, 0x13), frame = PageElement(menu, 0, 0x12);
  const int32_t area_y = ElementY(area);
  const int32_t top = ElementH(area) + area_y;
  NewCardState(menu, kMenuCardsMain, per_page, Get<int32_t>(menu + kMenuCardBytes));
  CardStarts(menu, per_page, 1);
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));
  const uint64_t st = Ptr(menu + kMenuCardsMain);
  const int32_t count = Get<int32_t>(st + kCsCount);
  const int32_t last = GridLastStart(count);
  Set<int32_t>(st + kCsLastStart, last);
  g_glide_list = 0;  // (set again below when this page's rows glide)
  g_glide_last = last;
  g_rows_last = 0;  // (set again with the scrollbar)
  g_hidden_pictures.clear();
  g_sb_list = 0, g_sb_held = false;  // (set again below when the page has a scrollbar)

  const uint64_t base = CallHookedAt(Ptr(Ptr(menu) + 0x90), Regs{menu, arg, 0}).x0;
  const float y = static_cast<float>(top);
  PlaceAt(base, ElementX(area), y);
  AddToRoot(menu, base);
  const uint64_t edge = PageElement(menu, 0, 0xb);
  Set<uint64_t>(st + kCsBar, PageElement(menu, 8, 1));
  Set<int32_t>(st + kCsBarX, ElementX(Ptr(st + kCsBar)));
  Set<int32_t>(st + kCsBarRoom, ElementW(frame) - ElementW(Ptr(st + kCsBar)) - ElementW(edge));
  Set<uint8_t>(Ptr(st + kCsBar) + 0xcd, 0);

  const int32_t width = Max(Span(area), ElementW(area));  // the stretched length, when the frame was widened
  const int32_t height = ElementY(frame) - top;
  // The list keeps the size of the game's page (four cards wide, one card high: a card is 56.25 by 95.5 units of
  // main-page element 1), because the banner over a card is placed from the list's height.
  const uint64_t unit = PageElement(menu, 0, 1);
  const float card_h = 95.5f * static_cast<float>(ElementH(unit));
  // A base of the page's own behind the cards: the dark panel of the game's page is part of each card.
  // With the page's own cards, which have no base each, it is the near-black of the mockup's panel. Made before the
  // list, so that rows drawn by the list (when they glide) are drawn over it.
  const uint64_t back = CallHooked(0x12807e4, Regs{menu, GridPaneOn() && g_grid_mock
                                                             ? 0x121212ecu : Ref<uint32_t>(Ref<uint64_t>(At(0x1abd688)))}
                                                  .S(0, static_cast<float>(width)).S(1, static_cast<float>(height))).x0;
  PlaceAt(back, ElementX(area), y);
  AddToRoot(menu, back);
  const uint64_t list = CallHooked(0x1281854, Regs{menu, arg, 0}.S(0, 4.0f * 56.25f * static_cast<float>(ElementW(unit)))
                                                  .S(1, g_grid_panel ? card_h : static_cast<float>(height))).x0;
  Set<uint64_t>(list + 0x90, 0);
  Set<uint64_t>(st + kCsList, list);
  PlaceAt(list, ElementX(area), y);
  AddToRoot(menu, list);
  // No rows are made in it (0x1423368): rows that are never filled faulted in the layout that follows (run grid1).
  CallHooked(kSetVisible, Regs{list, 0});
  Set<uint8_t>(list + 0x177, 1);
  const int32_t pool = static_cast<int32_t>(GridPool());  // the page's places, the pane's, the glide's two rows
  CardPool(menu, st, pool, true);
  // The menu's update (0xc00a90, every frame) walks three times the slots on screen in the table of per-slot
  // countdown records, the game's pool being three pages; so the table gets that many entries (run grid1 and
  // grid2 faulted there with one page of them), or one per pool slot if that is more.
  Set<uint64_t>(st + kCsCards, Take(menu, static_cast<uint64_t>(std::max(per_page * 3, pool)) * 8));

  // The page starts at a whole row, no later than the last row that fills it; the store's own record is set to it.
  const uint64_t store = Ptr(menu + kMenuStore);
  const uint64_t saved = Call0(0x8f245c, Regs{store});
  int32_t first = saved ? Get<int32_t>(saved) : 0;
  if (first > last) first = last;
  if (first < 0) first = 0;
  first = first / cols * cols;
  if (saved) Set<int32_t>(saved, first);
  CallHooked(0x7d6bd8, Regs{Ptr(menu + kMenuProvider)});
  QueueCardPictures(menu);

  // The category column down the left edge (only in the grid page's own frame): the game's category button, the
  // component the front page's category grid is made of (4, the menu's method +0x70, asked with the category's
  // number in the store's list), scaled and stacked. Its press id is the grid's base plus the category's number.
  int32_t column_w = 0, column_n = 0;
  float column_toggle_h = 0.0f;  // the column's toggle row: the bar is as high, level with it
  std::vector<uint64_t> late_touch;  // the column's own touch areas, added to the root last (over the rows' list)
  // On an inventory page the column is the inventory's three categories (store +0x1f8, +0x200, +0x208, the press
  // handler's fixed buttons 0xa954 to 0xa956), made as the game's own inventory page makes its tiles: component 6 with
  // instances -3, -2 and -1 (run store-grid-inventory, the game's page).
  const bool inv_page = InventoryCat(Ptr(menu + kMenuCategory));
  const int32_t cats = inv_page ? 3 : static_cast<int32_t>(Call0(0x8fd99c, Regs{store}));
  const auto column_cat = [&](int32_t i) {
    return inv_page ? Ptr(store + 0x1f8 + 8 * static_cast<uint64_t>(i)) : Ptr(Ptr(store + 0x238) + static_cast<uint64_t>(i) * 8);
  };
  if (inv_page && g_log)
    for (int32_t i = 0; i < 3; ++i) Log("[store-src] Grid column: inventory category %d %s\n", i, CatName(column_cat(i)));
  // The column's rows, as numbers in the store's list. General Settings (GlobalSettings_Category) is left out (Nick
  // 2026-12-08: "ditch 'general settings' from the left menu"; its Gridtype switch is in the game's Options, store.cpp
  // OptionsTextHook, and its sort cards are the bar's). A row's press id stays the grid's base plus the category's
  // number in the store's list, so the game's press handler still finds the right category.
  std::vector<int32_t> col_idx;
  for (int32_t i = 0; i < cats; ++i) {
    if (!inv_page && std::strcmp(CatName(column_cat(i)), "GlobalSettings_Category") == 0) {
      if (g_log) Log("[store-src] Grid column: category %d GlobalSettings_Category left out\n", i);
      continue;
    }
    col_idx.push_back(i);
  }
  const int32_t col_cats = static_cast<int32_t>(col_idx.size());
  if (g_grid_panel && g_grid_column) {
    // With Featured on, the column starts with a Featured tile (row 0) and the categories follow it.
    // In the store with Featured on: All (row 0, Nick 2026-12-08: "Top, above Featured"), then Featured (row 1).
    const bool store_lead = !inv_page && g_grid_featured && g_glue_source;
    const int32_t lead = inv_page ? 1 : store_lead ? 2 : 0;  // (the inventory's: All)
    // Characters, Buildings and Decorations are not in the store's category list (+0x238) the rows come from: on the
    // game's front page they are the three fixed buttons left of the category grid, press ids 0xa954 to 0xa956. They
    // are not column rows (Nick 2026-12-08: "make them filter chips in the bar instead"); base_n stays 0 and the rows'
    // code below is kept for ARC_STORE_BASE_ROWS=1.
    static const bool base_rows = SettingIs("ARC_STORE_BASE_ROWS", '1');
    const int32_t base_n = inv_page || !base_rows ? 0 : 3;
    const int32_t top = lead + base_n;  // the row of the first category from the list
    // Sized so every row fits the column's height (with the toggle row, half a row, over them), between 0.35 and
    // 0.55 of the button's own size.
    // (The inventory's rows are sized as the store's column is, so the two look alike.)
    const int32_t wanted = inv_page ? static_cast<int32_t>(Call0(0x8fd99c, Regs{store})) + 1 : col_cats + top;
    float cs = wanted > 0 ? static_cast<float>(height) / ((static_cast<float>(wanted) + 0.5f) * 29.75f * static_cast<float>(ElementH(unit))) : 0.55f;
    if (cs > 0.55f) cs = 0.55f;
    if (cs < 0.35f) cs = 0.35f;
    // (The button draws 28.7 units wide, its sizing rect (element 1) 173 x 179 pixels before scaling: run tight1
    // measured 68 x 70 at this scale, where 24.25 units gave 57.5 and the cards overlapped the tiles.)
    const float bw = 28.7f * static_cast<float>(ElementW(unit)) * cs, bh = 29.75f * static_cast<float>(ElementH(unit)) * cs;
    const float toggle_h = std::round(bh * 0.5f);
    column_toggle_h = toggle_h;
    int32_t fit = static_cast<int32_t>((static_cast<float>(height) - toggle_h) / bh + 0.01f) - top;
    // More than fit at the smallest size: a strip as high as the toggle row goes at the foot, with the two arrows.
    const bool column_scrolls = col_cats > fit;
    if (column_scrolls) fit = static_cast<int32_t>((static_cast<float>(height) - 2.0f * toggle_h) / bh + 0.01f) - top;
    if (fit < 1) fit = 1;
    column_n = col_cats < fit ? col_cats : fit;
    g_col_last = column_scrolls ? col_cats - column_n : 0;
    if (Ptr(menu + kMenuCategory) != g_col_cat) {  // another page: its row is brought into view
      g_col_cat = Ptr(menu + kMenuCategory);
      for (int32_t i = 0; i < col_cats; ++i)
        if (column_cat(col_idx[i]) == g_col_cat) {
          if (i < g_col_first) g_col_first = i;
          if (i >= g_col_first + column_n) g_col_first = i - column_n + 1;
        }
    }
    g_col_first = std::max(0, std::min(g_col_first, g_col_last));
    const int32_t col_first = g_col_first;
    // The current category's mark (the mockup's .cat.on): a yellow bar left of its button and a yellow outline over
    // the button, drawn after the buttons (the game's tile is opaque, so a band behind it does not show: run colmark1).
    // The buttons sit right of where the bar goes.
    const float bar = std::max(4.0f, std::round(static_cast<float>(ElementW(unit)) * 1.25f));
    const float edge = std::max(2.0f, std::round(static_cast<float>(ElementW(unit)) * 0.5f));
    // Wide: each row's name right of its icon (the mockup's .cats.wide), left-aligned in the card description's look
    // (page 10 element 12; the card name's look, element 9, was too big: names broke inside a word, run wide1).
    // A category's name is the one its page's title shows: the main page's text for element 8 (0x94ebec) is the
    // category's text id at +0x50 (beside its name id at +0x48) made words in the player's language (0xe24a7c).
    const float gap = std::round(bw * 0.3f), name_w = g_grid_wide ? std::round(bw * 4.0f) : 0.0f;
    const float icons_x = static_cast<float>(ElementX(area)) + bar + 2.0f;
    const float names_x = icons_x + bw + gap;
    const float rows_y = y + toggle_h;
    const auto label = [&](const std::string& words, float row_y, float row_h, float x, float w, bool centre) {
      // Held to its row (2026-12-10, Nick's picture: "Project Springfield Christmas Store" three lines high over the name
      // above it): a name too high for the row is made smaller in two steps, which also gives it wider lines, then cut a
      // word at a time with "...". Its height is the laid-out words' (WordsHeight).
      static const float kSizes[] = {1.0f, 0.85f, 0.72f};
      const float limit = std::max(row_h, toggle_h * 1.5f);  // (the toggle row is half as high: its one line may stand out)
      uint64_t t = 0;
      float s = 1.0f, th = 0.0f;
      const auto high = [&] {
        const float q = detail::WordsHeight(t);
        return (q > 0.0f ? q : static_cast<float>(detail::StoreElementHeight(t))) * s;
      };
      const auto over = [&] { return detail::WordsWidth(t) * s > w + 1.0f; };  // (a single word wider than the row)
      for (const float size : kSizes) {
        s = size;
        t = detail::StorePlainText(menu, 12, 10, 0, words, w / s, centre ? 6 : 4);
        if (!t) return;
        th = high();
        if (th <= limit && !over()) break;
      }
      std::string shown = words;
      while ((th > limit || over()) && shown.size() > 4) {
        std::string cut = shown;
        if (cut.compare(cut.size() - 3, 3, "...") == 0) cut.resize(cut.size() - 3);
        const size_t space = cut.find_last_of(' ');
        cut.resize(space != std::string::npos && space > 0 ? space : cut.size() - 1);
        while (!cut.empty() && (static_cast<uint8_t>(cut.back()) & 0xc0) == 0x80) cut.pop_back();  // (not inside a letter)
        shown = cut + "...";
        CallHookedAt(Ptr(Ptr(t) + 0xb0), Regs{t, Addr(shown.c_str()), shown.size()});
        th = high();
      }
      CallHooked(0x13fb5b4, Regs{t}.S(0, s).S(1, s));
      if (g_log)
        Log("[store-src] Grid column: label %s %dx%.0f in %.0f, size %.2f%s\n", words.c_str(), detail::StoreElementWidth(t), th,
            row_h, s, shown == words ? "" : ", cut");
      CallHooked(kSetPosition, Regs{t}.S(0, std::round(centre ? x + w * 0.5f : x)).S(1, std::round(row_y + (row_h - th) * 0.5f)).S(2, 0.0f));
      AddToRoot(menu, t);
    };
    const auto title_of = [&](uint64_t cat) -> std::string {
      const uint64_t key = Call0(kIdText, Regs{cat + 0x50});
      const uint64_t s = key ? Call0(0xe24a7c, Regs{key, 0}) : 0;
      const char* words = s ? reinterpret_cast<const char*>(s) : "";
      return *words ? std::string(words) : std::string(CatName(cat));
    };
    {  // The toggle row (the mockup's .more): a hairline under it; >> widens the column, << Icons only narrows it.
      const float rw = bw + (g_grid_wide ? gap + name_w : 0.0f), rh = toggle_h - 2.0f;
      const uint64_t line = CallHooked(0x12807e4, Regs{menu, 0x3a3a3affu}.S(0, std::round(rw + bar + 2.0f)).S(1, 2.0f)).x0;
      CallHooked(kSetPosition, Regs{line}.S(0, static_cast<float>(ElementX(area))).S(1, std::round(y) + rh).S(2, 0.0f));
      AddToRoot(menu, line);
      static const std::string kWiden = ">>", kNarrow = "<<   Icons only";
      if (g_grid_wide) label(kNarrow, std::round(y), rh, icons_x + gap, rw - gap, false);
      else label(kWiden, std::round(y), rh, icons_x, rw, true);
      const auto empty = [&] { return CallHooked(0x1280778, Regs{menu, arg}).x0; };
      const uint64_t touch = CallHooked(0x127f5c8, Regs{menu, arg, static_cast<uint32_t>(kIdColumnWide)}.S(0, std::round(rw)).S(1, rh)).x0;
      Set<uint64_t>(touch + 0x138, empty());
      Set<uint64_t>(touch + 0x140, empty());
      CallHooked(0x13fb5b4, Regs{touch}.S(0, 1.0f).S(1, 1.0f));
      CallHooked(kSetPosition, Regs{touch}.S(0, icons_x).S(1, std::round(y)).S(2, 0.0f));
      AddToRoot(menu, touch);
    }
    const uint64_t current = Ptr(menu + kMenuCategory);
    int32_t marked = -1;  // a row of the column
    for (int32_t i = 0; i < column_n; ++i)  // the store's category list (+0x238) is the column's order
      if (column_cat(col_idx[col_first + i]) == current) marked = i + top;
    if (store_lead && FrontPage(current)) marked = 1;
    if (store_lead && AllShowing(current)) marked = 0;
    if (g_log)
      Log("[store-src] Grid column: current category at %d\n[store-src] Grid column: %s, toggle at %.0f,%.0f, rows from %.0f "
          "by %.0f, icons %.0f wide at %.0f, names at %.0f\n", marked, g_grid_wide ? "wide" : "narrow", icons_x, y, rows_y,
          bh, bw, icons_x, names_x);
    // A row made of a file picture (bare, as the categories' icons are; the game's picture maker 0x127f050, kind 0, a
    // file picture queued with the menu manager), its touch area with the given id (none for 0) and, wide, its name.
    // fw x fh: the file's own size, used while it is not loaded yet (its element measures 0 until then; the sizes are
    // the .rgb headers in the menu packages).
    const auto file_row = [&](int32_t row, const char* file, uint32_t id, const std::string& name, float fw, float fh) {
      const float pad = std::round(bh * 0.05f);
      const float tx = icons_x + pad, ty = std::round(rows_y + bh * static_cast<float>(row)) + pad;
      const float tw = std::round(bw - 2.0f * pad), th = std::round(bh - 2.0f * pad);
      const uint64_t icon = CallHooked(0x127f050, Regs{menu, Ptr(menu + kMenuBlock), Ptr(menu + 0x38), Addr(file), 0, 0, 0, 0}
                                                      .S(0, 0.0f).S(1, 0.0f)).x0;
      if (icon) {
        float iw = static_cast<float>(ElementW(icon)), ih = static_cast<float>(ElementH(icon));
        if (g_log) Log("[store-src] Grid column: row %d icon %s %.0fx%.0f\n", row, file, iw, ih);
        if (iw <= 0 || ih <= 0) iw = fw, ih = fh;  // (not known until the file is loaded)
        const float is = std::min(tw / iw, th / ih) * 0.8f;
        CallHooked(0x13fb5b4, Regs{icon}.S(0, is).S(1, is));
        CallHooked(kSetPosition, Regs{icon}.S(0, tx + (tw - iw * is) * 0.5f).S(1, ty + (th - ih * is) * 0.5f).S(2, 0.0f));
        AddToRoot(menu, icon);
      }
      if (id) {
        const auto empty = [&] { return CallHooked(0x1280778, Regs{menu, arg}).x0; };
        // Wide, the whole row (icon, gap and name) takes the press.
        const float rw = g_grid_wide ? std::round(bw + gap + name_w - pad) : tw;
        const uint64_t touch = CallHooked(0x127f5c8, Regs{menu, arg, id}.S(0, rw).S(1, th)).x0;
        Set<uint64_t>(touch + 0x138, empty());
        Set<uint64_t>(touch + 0x140, empty());
        CallHooked(0x13fb5b4, Regs{touch}.S(0, 1.0f).S(1, 1.0f));
        CallHooked(kSetPosition, Regs{touch}.S(0, tx).S(1, ty).S(2, 0.0f));
        // Added to the root after the rows' list, which spans the column's area too: the port's mouse search takes the
        // list first and finds nothing under it (run store-grid-inv-grid: "left click on no button").
        late_touch.push_back(touch);
      }
      if (g_grid_wide) label(name, std::round(rows_y + bh * static_cast<float>(row)), bh, names_x, name_w, false);
    };
    if (inv_page) {
      // The inventory's column (Nick 2026-12-08, the mockup's section 6): All (the inventory's own page, store +0x210,
      // the crate's icon), then Characters, Buildings and Decorations with the icons inventorylists.xml gives them;
      // their presses are the game's fixed buttons 0xa954 to 0xa956, All's is the grid's own kIdInvAll.
      static const char* const kInvIcons[] = {"ICO_STOR_Characters.rgb", "ICO_STOR_Buildings.rgb", "ICO_STOR_Decorations.rgb"};
      static const float kInvSizes[][2] = {{124, 154}, {158, 118}, {108, 156}};
      static const std::string kAll = "All";
      // All is the Inventory page itself, kept from when it was shown (store +0x210 is empty when the crate opens it).
      if (std::strcmp(CatName(current), "Inventory") == 0) g_inv_all = current;
      const bool on_all = current == g_inv_all;
      if (g_log) Log("[store-src] Grid column: inventory page %s, All %s\n", CatName(current), g_inv_all ? "known" : "not known");
      file_row(0, "ICO_STOR_Inventory_SM.rgb", on_all || !g_inv_all ? 0u : static_cast<uint32_t>(kIdInvAll), kAll, 106, 112);
      if (on_all) marked = 0;
      for (int32_t i = 0; i < column_n; ++i)
        file_row(i + 1, kInvIcons[i], static_cast<uint32_t>(0xa954 + i), title_of(column_cat(i)), kInvSizes[i][0], kInvSizes[i][1]);
    } else if (lead) {
      // The Featured row: on a category page it carries the back arrow's id (2020): the game's own way back to the
      // front page. On Featured itself it takes no press. All above it takes kIdAll (none while All is showing).
      // Icons (Nick 2026-12-08, from docs\mockups\all-icon-options.png): All has the game's store icon (the file the
      // store's own bottom button uses), Featured the Characters category's family picture.
      static const std::string kAllName = "All", kFeaturedName = "Featured";
      // (sizes: the .rgb headers, width and height as 16-bit words at bytes 4 and 6)
      file_row(0, "ICO_STOR_Store_SM.rgb", AllShowing(current) ? 0u : static_cast<uint32_t>(kIdAll), kAllName, 104, 96);
      file_row(1, "ICO_STOR_Characters.rgb", FrontPage(current) ? 0u : 2020u, kFeaturedName, 124, 154);
    }
    if (base_n) {
      // Characters, Buildings, Decorations: the icons and titles mainstoremenu.xml gives the three categories, the
      // front page's fixed press ids. The row of the page that is showing is marked and takes no press.
      static const char* const kBaseNames[] = {"Characters", "Buildings", "Decorations"};
      static const char* const kBaseIcons[] = {"ICO_STOR_Characters.rgb", "ICO_STOR_Buildings.rgb", "ICO_STOR_Decorations.rgb"};
      static char kBaseTitles[][16] = {"UI_Characters", "UI_Buildings", "UI_Decorations"};
      static const float kBaseSizes[][2] = {{124, 154}, {158, 118}, {108, 156}};
      for (int32_t b = 0; b < base_n; ++b) {
        const bool here = std::strcmp(CatName(current), kBaseNames[b]) == 0;
        const uint64_t s = Call0(0xe24a7c, Regs{Addr(kBaseTitles[b]), 0});
        const std::string name = s && *reinterpret_cast<const char*>(s) ? std::string(reinterpret_cast<const char*>(s))
                                                                         : std::string(kBaseNames[b]);
        file_row(lead + b, kBaseIcons[b], here ? 0u : static_cast<uint32_t>(0xa954 + b), name, kBaseSizes[b][0],
                 kBaseSizes[b][1]);
        if (here) marked = lead + b;
        if (g_log) Log("[store-src] Grid column: row %d %s (fixed id 0x%x)%s\n", lead + b, kBaseNames[b], 0xa954 + b,
                       here ? ", showing" : "");
      }
    }
    for (int32_t i = 0; i < column_n && !inv_page; ++i) {
      const int32_t ci = col_idx[col_first + i];  // the category's number in the store's list; i is its row
      Set<uint64_t>(menu + 0x378, 0);  // no pool slot: the pictures it loads stay until the page closes
      const uint64_t button = CallHookedAt(Ptr(Ptr(menu) + 0x70), Regs{menu, Ptr(Ptr(menu + kMenuRoot) + 0x78),
                                                                         static_cast<uint32_t>(ci)}).x0;
      if (!button) continue;
      const uint64_t provider = Ptr(menu + 0x28);
      const bool offered = (CallHookedAt(Ptr(Ptr(provider) + 0x50), Regs{provider, 4, 0, static_cast<uint32_t>(ci)}).x0 & 1) != 0;
      if (!offered) Set<uint64_t>(PageElement(menu, 4, 9) + 0x90, static_cast<uint64_t>(0xa959 + ci));
      // The mockup's column is bare icons: the button's blue base pictures (3 off, 6 on, 8 held) are hidden, which
      // leaves its icon (10) and its touch area (9).
      for (int k : {3, 6, 8})
        if (const uint64_t piece = PageElement(menu, 4, k)) Set<uint8_t>(piece + 0xcd, 0), CallHooked(kSetVisible, Regs{piece, 0});
      CallHooked(0x13fb5b4, Regs{button}.S(0, cs).S(1, cs));
      CallHooked(kSetPosition, Regs{button}.S(0, icons_x).S(1, rows_y + bh * static_cast<float>(i + top)).S(2, 0.0f));
      AddToRoot(menu, button);
      if (g_log && i == 0)
        Log("[store-src] Grid column: button %dx%d, laid out as %.0fx%.0f\n", ElementW(button), ElementH(button), bw, bh);
      if (g_grid_wide) {
        const uint64_t cat = column_cat(ci);
        const std::string name = title_of(cat);
        if (g_log) Log("[store-src] Grid column: row %d %s = %s\n", i + top, CatName(cat), name.c_str());
        const float ry = std::round(rows_y + bh * static_cast<float>(i + top));
        label(name, ry, bh, names_x, name_w, false);
        // The rest of the row (the gap right of the icon and the name) is pressed as the button is (Nick 2026-12-08:
        // each name a clickable row); its id is the grid's base plus the category's number.
        const auto empty = [&] { return CallHooked(0x1280778, Regs{menu, arg}).x0; };
        const uint64_t touch =
            CallHooked(0x127f5c8, Regs{menu, arg, static_cast<uint32_t>(0xa959 + ci)}.S(0, gap + name_w).S(1, bh)).x0;
        Set<uint64_t>(touch + 0x138, empty());
        Set<uint64_t>(touch + 0x140, empty());
        CallHooked(0x13fb5b4, Regs{touch}.S(0, 1.0f).S(1, 1.0f));
        CallHooked(kSetPosition, Regs{touch}.S(0, icons_x + bw).S(1, ry).S(2, 0.0f));
        AddToRoot(menu, touch);
      }
    }
    if (marked >= 0) {
      const float mx = static_cast<float>(ElementX(area)), my = std::round(rows_y + bh * static_cast<float>(marked));
      const auto rect = [&](uint32_t colour, float x, float ry, float w, float h) {
        const uint64_t r = CallHooked(0x12807e4, Regs{menu, colour}.S(0, std::round(w)).S(1, std::round(h))).x0;
        CallHooked(kSetPosition, Regs{r}.S(0, mx + std::round(x)).S(1, ry).S(2, 0.0f));
        AddToRoot(menu, r);
      };
      // The mockup's .cat.on: a faint yellow band across the row (icon and name) and the yellow bar at its left.
      rect(0xffd64024u, 0.0f, my, bar + 2.0f + bw + (g_grid_wide ? gap + name_w : 0.0f), bh);
      rect(0xffd640ffu, 0.0f, my, bar, bh);
    }
    (void)edge;
    if (column_scrolls) {  // the strip at the foot: a line over it, the up arrow in its left half, the down in its right
      detail::PortPictures();
      const float sw = bw + bar + 2.0f + (g_grid_wide ? gap + name_w : 0.0f), sx = static_cast<float>(ElementX(area));
      const float sy = std::round(y + static_cast<float>(height) - toggle_h);
      const uint64_t over = CallHooked(0x12807e4, Regs{menu, 0x3a3a3affu}.S(0, std::round(sw)).S(1, 2.0f)).x0;
      CallHooked(kSetPosition, Regs{over}.S(0, sx).S(1, sy).S(2, 0.0f));
      AddToRoot(menu, over);
      for (int k = 0; k < 2; ++k) {
        const bool live = k ? col_first < g_col_last : col_first > 0;
        const float half = std::round(sw * 0.5f), hx = sx + half * static_cast<float>(k);
        const float aw = std::round(toggle_h * 0.7f), as = aw / 64.0f;  // (the arrows are 64 x 32)
        if (const uint64_t p = CallHooked(0x127f050, Regs{menu, Ptr(menu + kMenuBlock), Ptr(menu + 0x38),
                                                          Addr(k ? "mod_bar_arrow_down.rgb" : "mod_bar_arrow_up.rgb"), 0, 0, 0, 0}
                                                         .S(0, 0.0f).S(1, 0.0f)).x0) {
          CallHooked(0x13fb5b4, Regs{p}.S(0, as).S(1, as));
          CallHookedAt(Ptr(Ptr(p) + 0x80), Regs{p, live ? 0xeeeeeeffu : 0x555555ffu});
          CallHooked(kSetPosition, Regs{p}.S(0, std::round(hx + (half - aw) * 0.5f))
                                         .S(1, std::round(sy + (toggle_h - aw * 0.5f) * 0.5f)).S(2, 0.0f));
          AddToRoot(menu, p);
        }
        const auto empty = [&] { return CallHooked(0x1280778, Regs{menu, arg}).x0; };
        const uint64_t touch = CallHooked(0x127f5c8, Regs{menu, arg, static_cast<uint32_t>(k ? kIdColDown : kIdColUp)}
                                                         .S(0, half).S(1, toggle_h)).x0;
        Set<uint64_t>(touch + 0x138, empty());
        Set<uint64_t>(touch + 0x140, empty());
        CallHooked(0x13fb5b4, Regs{touch}.S(0, 1.0f).S(1, 1.0f));
        CallHooked(kSetPosition, Regs{touch}.S(0, hx).S(1, sy).S(2, 0.0f));
        late_touch.push_back(touch);
      }
      if (g_log)
        Log("[store-src] Grid column: scrolls, categories %d to %d of %d shown, arrows at %.0f,%.0f %.0fx%.0f\n",
            col_first + 1, col_first + column_n, col_cats, sx, sy, sw, toggle_h);
    }
    column_w = static_cast<int32_t>(bw + bar + (g_grid_wide ? gap + name_w : 0.0f)) + 10;  // (8 pixels clear of the icons)
    g_col_x1 = static_cast<float>(ElementX(area) + column_w), g_col_mid = Get<float>(menu + 0x94) * 0.5f;
    // The hairline down the column's right edge (the mockup's border-right).
    const uint64_t rule = CallHooked(0x12807e4, Regs{menu, 0x3a3a3affu}.S(0, 2.0f).S(1, static_cast<float>(height))).x0;
    CallHooked(kSetPosition, Regs{rule}.S(0, static_cast<float>(ElementX(area) + column_w - 4)).S(1, y).S(2, 0.0f));
    AddToRoot(menu, rule);
  }

  const uint64_t block = Ptr(menu + kMenuBlock);
  uint64_t was_free = Ptr(block + 8), was_left = Ptr(block + 0x18);
  const float cell_w = static_cast<float>(width - column_w) / static_cast<float>(cols);
  const float cell_h = static_cast<float>(height) / static_cast<float>(rows);
  int32_t built = 0;
  float cards_right = static_cast<float>(column_w), pane_scale = 0.0f;  // the rows' right edge, from the area's left
  const bool mock = GridPaneOn() && g_grid_mock;
  // The sort and filter bar takes a strip across the top of the rows (the pane keeps the whole height).
  // Not on an inventory page: its cards are stored things, not priced items (the mockup's inventory has no price
  // filters).
  const bool bar_on = mock && g_bar && !InventoryCat(Ptr(menu + kMenuCategory));
  if (bar_on) BarLoad();
  // Sized from the mockup at its own scale: its panel is 1200 px wide, its bar 37 high (12 px words, chips 4 px
  // padding and a 1 px outline, the bar 6 px padding and a 1 px line under it).
  const float bar_k = static_cast<float>(width) / 1200.0f;
  const float bar_h = bar_on ? std::round(37.0f * bar_k) : 0.0f;
  (void)column_toggle_h;
  const float ry = y + bar_h, rows_h = static_cast<float>(height) - bar_h;
  if (Ptr(menu + kMenuCategory) != g_glide_cat) g_bar_open = false;
  uint64_t card_bytes_used = 0;
  g_grid_unsized = false;  // set by GridMockCard for a picture whose file is not loaded yet
  // A picture not loaded yet is hidden while this page will be laid again for it (a new category starts its tries
  // again); on the last try it shows at its unfitted size rather than not at all.
  static int32_t tried_first = -1;
  if (first != tried_first) tried_first = first, g_grid_await_tries = 0;  // (other rows: other pictures)
  g_grid_hide_unsized = Ptr(menu + kMenuCategory) != g_grid_await_cat || g_grid_await_tries < kGridAwaitTries;
  if (mock) {
    // The page's own cards and pane (GridMockCard): every cell the same size, the pane a fixed share of the width.
    // A card the new form does not cover (a currency pack, an inventory row, a four-panel card) is the game's own
    // card, shrunk to its cell.
    const uint64_t cat = Ptr(menu + kMenuCategory);
    int32_t sel = g_grid_sel_cat == cat ? g_grid_sel : -1;
    // Scrolling leaves the selected card in the pane, in sight or not (Nick 2026-12-08: the wheel "must not change the
    // selected item"); a page opened any other way selects its first card when the selected one is not on it.
    const bool keep_sel = g_grid_keep_sel && sel >= 0 && sel < count;
    if (!keep_sel && (sel < first || sel >= first + per_page || sel >= count)) sel = first;
    g_grid_sel = sel, g_grid_sel_cat = cat;
    const float pane_w = std::round(static_cast<float>(width) * 0.22f);
    {
      static const bool fit_off = SettingOff("ARC_STORE_CARD_FIT");
      float fit = std::min(static_cast<float>(width) / 2369.0f, static_cast<float>(height) / 1094.0f);
      if (fit_off || std::fabs(fit - 1.0f) < 0.02f) fit = 1.0f;
      fit = std::clamp(fit, 0.35f, 3.0f);
      if (g_log && fit != g_grid_fit)
        Log("[store-src] Grid card fit: area %dx%d, cards laid at %.3f of their 1440 size\n", width, height, fit);
      g_grid_fit = fit;
    }
    // (room kept right of the rows for the scrollbar when the cards do not all fit on one page)
    const int32_t rows_needed = GridFeaturedSections(menu)
                                    ? static_cast<int32_t>(FeaturedRows(Ptr(menu + kMenuCategory), cols).size())
                                    : (count + cols - 1) / cols;
    const float bar_room = rows_needed > rows ? std::max(6.0f, std::round(static_cast<float>(ElementW(unit)) * 1.5f)) + 4.0f : 0.0f;
    const float mw = std::floor((static_cast<float>(width - column_w) - pane_w - bar_room) / static_cast<float>(cols));
    const float mh = std::floor(rows_h / static_cast<float>(rows));
    const auto one = [&](int32_t place, int32_t slot, float w, float h, bool pane) -> uint64_t {
      Set<uint64_t>(block + 0x18, static_cast<uint64_t>(static_cast<int64_t>(Get<int32_t>(st + kCsCardBytes))));
      Set<uint64_t>(block + 8, Ptr(Ptr(st + kCsBuffers) + 8 * slot));
      ReleaseSlot(menu, slot);
      const uint64_t from = Ptr(block + 8);
      uint64_t e = GridMockCard(menu, place, slot, w / g_grid_fit, h / g_grid_fit, !pane && first + place == sel, pane);
      if (e && g_grid_fit != 1.0f) CallHooked(0x13fb5b4, Regs{e}.S(0, g_grid_fit).S(1, g_grid_fit));
      if (!e) {
        alignas(8) int32_t card_w[2] = {0, 0};
        e = Card(menu, place, slot, Addr(card_w));
        if (e && card_w[0] > 0) {
          float scale = h * 0.90f / card_h;
          if (w / static_cast<float>(card_w[0]) < scale) scale = w / static_cast<float>(card_w[0]);
          CallHooked(0x13fb5b4, Regs{e}.S(0, scale).S(1, scale));
        }
      }
      if (Ptr(block + 8) - from > card_bytes_used) card_bytes_used = Ptr(block + 8) - from;
      return e;
    };
    // Featured: the cards in groups (the mockup's .sect rows), each group from a new row under a strip with its
    // name: Limited time (card state 1, or 4), New (state 2), Recommended (the rest). The front page's display
    // list already runs in that order. The rows share what the strips leave; when the groups need more rows than
    // the page has, the plain rows are kept.
    // (2026-12-08) The page shows `rows` rows of FeaturedRows, each group from a new row, its first row under a
    // heading strip; the rows share what the strips on the page leave. The strip is the mockup's .sect at its scale:
    // 7 px above, a 13 px line (15.6), 5 px below and the 1 px rule.
    const bool sections = GridFeaturedSections(menu);
    const std::vector<FeaturedRow> table = sections ? FeaturedRows(Ptr(menu + kMenuCategory), cols) : std::vector<FeaturedRow>();
    const int32_t row0 = sections ? FeaturedRowOf(table, first) : 0;
    const int32_t row_end = std::min(static_cast<int32_t>(table.size()), row0 + rows);
    int32_t strips = 0;
    for (int32_t r = row0; r < row_end; ++r) strips += table[static_cast<size_t>(r)].head ? 1 : 0;
    const float sect_k = static_cast<float>(width) / 1200.0f;
    const float strip_h = std::round(28.6f * sect_k);
    const float row_h = sections ? std::floor(std::min(mh, (rows_h - strip_h * static_cast<float>(strips)) /
                                                               static_cast<float>(rows))) : mh;
    // The cards the page shows: up to the start of the first row after it (at most per_page).
    const int32_t page_end = !sections ? count
                             : row_end < static_cast<int32_t>(table.size()) ? table[static_cast<size_t>(row_end)].start : count;
    if (sel >= page_end && !keep_sel) sel = first, g_grid_sel = sel;
    struct Strip { float y; int32_t group; int32_t cards; };
    std::vector<Strip> strip_at;
    // The glide (see g_grid_glide): plain rows, more of them than the page shows, and the list's contents to hang
    // them in. offset: where the rows drawn last are now, in this lay-out's terms (a row lower after a notch on).
    const int32_t all_rows = (count + cols - 1) / cols;
    bool glide = GlideCapable() && !sections && all_rows > rows;
    // The rows' own scrolling list: the page's list is a BGMenuPages (0x1281854 makes it; its +0x138 is its rows,
    // run glide2 faulted when a container was put there), so a BGMenuScrollable is made with the game's maker for
    // one (0x1280894(menu, arg; s0 width, s1 height): the list and its contents container from the menu's block,
    // 0x1f0 + 0x108 bytes), placed at the rows' area after the base, so it is drawn over it.
    // The list starts right of the column (2026-12-08): over it, the port's mouse search took the list first and the
    // column's own touch areas got no clicks (run store-grid-inv-grid).
    const float vis_w = mw * static_cast<float>(cols), vis_h = mh * static_cast<float>(rows);
    const uint64_t scroller = glide ? CallHooked(0x1280894, Regs{menu, arg}.S(0, vis_w).S(1, vis_h)).x0 : 0;
    const uint64_t contents = scroller ? Ptr(scroller + 0x138) : 0;
    if (!contents) glide = false;
    // Its bytes stay taken: the block is wound back to was_free after the cards, and the scrollbar's rects made then
    // were laid over the list (run glide4: the list missing from the root's tree, its draw never called).
    if (scroller) was_free = Ptr(block + 8), was_left = Ptr(block + 0x18);
    float offset = 0.0f;
    int32_t glide_dur = 0;
    if (glide) {
      const uint64_t cat = Ptr(menu + kMenuCategory);
      if (cat == g_glide_cat && g_glide_first >= 0 && std::fabs(mh - g_glide_row) < 0.5f) {
        const int32_t k = (first - g_glide_first) / cols;
        offset = std::min(mh, std::max(-mh, GlideOffset() + static_cast<float>(k) * mh));
        // A notch: a whole glide; laid again where it is (a selection, pictures loaded): the rest of the one running.
        const int32_t left = g_glide_dur > 0 ? g_glide_dur - (GlideClock() - g_glide_t0) : 0;
        glide_dur = k != 0 ? g_glide_ms : std::max(0, left);
        if (std::fabs(offset) < 0.5f) offset = 0.0f, glide_dur = 0;
        if (g_log && k != 0)
          Log("[store-src] Grid glide: %d row(s) on, from %.1f over %d ms\n", k, offset, glide_dur);
      }
      if (g_pull && g_pull_cat == cat) {  // held by the mouse: where the mouse has it
        offset = std::min(mh, std::max(-mh, (static_cast<float>(first / cols) - g_pull_at) * mh));
        glide_dur = 0;
      }
      g_glide_cat = cat, g_glide_first = first, g_glide_row = mh;
    } else {
      g_glide_first = -1, g_glide_dur = 0, g_glide_pending = false;
    }
    const float list_x = static_cast<float>(ElementX(area) + column_w);
    // A card in its place: in the list's contents (the list's frame, one row down for the row above) or on the root.
    const auto hang = [&](uint64_t e, float cx, float cy) {
      if (glide) {
        CallHooked(kSetPosition, Regs{e}.S(0, cx - list_x).S(1, cy - ry + mh).S(2, 0.0f));
        AddChildOf(contents, e);
      } else {
        CallHooked(kSetPosition, Regs{e}.S(0, cx).S(1, cy).S(2, 0.0f));
        AddToRoot(menu, e);
      }
    };
    float row_y = ry;
    int32_t col = 0, table_row = row0 - 1;
    for (int32_t slot = 0; slot < per_page && first + slot < page_end; ++slot) {
      float cx, cy;
      if (sections) {
        // a new table row at its start: under the previous row, and under a strip when it begins a group
        if (table_row + 1 < row_end && first + slot == table[static_cast<size_t>(table_row + 1)].start) {
          if (table_row >= row0) row_y += row_h;
          ++table_row, col = 0;
          const FeaturedRow& tr = table[static_cast<size_t>(table_row)];
          if (tr.head) {
            int32_t n = 0;  // the group's cards (to the next heading)
            for (size_t r = static_cast<size_t>(table_row); r < table.size() && table[r].group == tr.group; ++r)
              n = (r + 1 < table.size() ? table[r + 1].start : count) - tr.start;
            strip_at.push_back({row_y, tr.group, n});
            row_y += strip_h;
          }
        }
        cx = static_cast<float>(ElementX(area) + column_w) + mw * static_cast<float>(col++), cy = row_y;
      } else {
        cx = static_cast<float>(ElementX(area) + column_w) + mw * static_cast<float>(slot % cols);
        cy = ry + mh * static_cast<float>(slot / cols);
      }
      const uint64_t e = one(slot, slot, mw, sections ? row_h : mh, false);
      if (!e) continue;
      hang(e, cx, cy);
      ++built;
    }
    if (glide) {
      // The row above (places -cols to -1, as the game's list asks for the cards before the first) and the row below,
      // in the pool slots after the pane's, without touch areas: they are only on screen while gliding.
      g_grid_no_touch = true;
      int32_t extra = 0;
      const float x_at = list_x;
      for (int32_t i = 0; i < 2 * cols; ++i) {
        const int32_t place = i < cols ? i - cols : per_page + (i - cols);
        if (first + place < 0 || first + place >= count) continue;
        const uint64_t e = one(place, per_page + 1 + i, mw, mh, false);
        if (!e) continue;
        const float cx = x_at + mw * static_cast<float>(i % cols);
        const float cy = i < cols ? ry - mh : ry + mh * static_cast<float>(rows);
        hang(e, cx, cy);
        ++extra;
      }
      g_grid_no_touch = false;
      // The list: over the rows' area (so the port's mouse search clips hits to it), its contents the page's rows and
      // the two extra, its scroll at rest one row down (the row above out of sight), clamped by its method +0x108 to
      // between two rows down and none.
      const uint64_t list = scroller;
      PlaceAt(list, ElementX(area) + column_w, ry);
      AddToRoot(menu, list);
      Set<int32_t>(list + 0xb8, static_cast<int32_t>(std::ceil(vis_w)));
      Set<int32_t>(list + 0xbc, static_cast<int32_t>(std::ceil(vis_h)));
      Set<float>(list + 0x100, vis_w), Set<float>(list + 0x104, vis_h);
      Set<float>(list + 0x128, vis_w), Set<float>(list + 0x12c, mh * static_cast<float>(rows + 2));
      Set<float>(list + 0x118, 0.0f), Set<float>(list + 0x11c, offset - mh);
      Set<uint8_t>(list + 0x190, 0), Set<uint8_t>(list + 0x1e4, 0);
      if (glide_dur > 0) {
        const int32_t now = GlideClock();
        Set<int32_t>(list + 0x1cc, now), Set<int32_t>(list + 0x1d0, glide_dur);
        Set<float>(list + 0x1d4, 0.0f), Set<float>(list + 0x1d8, offset - mh);
        Set<float>(list + 0x1dc, 0.0f), Set<float>(list + 0x1e0, -offset);
        Set<uint8_t>(list + 0x192, 1), Set<uint8_t>(list + 0x193, 0);
        g_glide_t0 = now, g_glide_dur = glide_dur, g_glide_from = offset;
        g_glide_pending = true;
      } else {
        Set<int32_t>(list + 0x1d0, 0);
        g_glide_dur = 0, g_glide_pending = false;
      }
      Set<uint8_t>(list + 0xcd, 1);
      CallHooked(kSetVisible, Regs{list, 1});
      g_glide_list = list;
      g_glide_x0 = 0.0f, g_glide_y0 = 0.0f;
      g_glide_x1 = vis_w, g_glide_y1 = vis_h;
      g_glide_logged = 0;
      if (g_log) {
        const uint64_t kids = Ptr(contents + 0xe0);
        Log("[store-src] Grid glide: rows in the list, %d extra, row %.0f, scroll %.1f, area %.0fx%.0f\n", extra, mh,
            offset - mh, vis_w, vis_h);
        Log("[store-src] Grid glide: list vt %llx shown %d/%d cd %d, at %d,%d %dx%d, contents %d children shown %d\n",
            static_cast<unsigned long long>(Ptr(list) - Base()), Get<uint8_t>(list + 0xd1), Get<uint8_t>(list + 0xd0),
            Get<uint8_t>(list + 0xcd), ElementX(list), ElementY(list), Get<int32_t>(list + 0xb8), Get<int32_t>(list + 0xbc),
            kids ? static_cast<int>((Ptr(kids + 8) - Ptr(kids)) / 8) : -1, Get<uint8_t>(contents + 0xd1));
      }
    }
    g_grid_strips.clear();
    for (const Strip& s : strip_at) g_grid_strips.push_back({s.y, s.group, s.cards});
    g_grid_strip_h = strip_h;
    g_grid_strip_w = mw * static_cast<float>(cols);
    g_grid_pane_built = false;
    if (built > 0) {
      // Under the bar (Nick 2026-12-08: the bar runs across the rows and the pane, the pane's top moves down by it).
      const uint64_t e = one(sel - first, per_page, pane_w, rows_h, true);
      if (e) {
        CallHooked(kSetPosition, Regs{e}.S(0, static_cast<float>(ElementX(area) + width) - pane_w).S(1, ry).S(2, 0.0f));
        AddToRoot(menu, e);
        g_grid_pane_built = true;
        pane_scale = 1.0f;
      }
    }
  } else {
  for (int32_t slot = 0; slot < per_page && first + slot < count; ++slot) {
    Set<uint64_t>(block + 0x18, static_cast<uint64_t>(static_cast<int64_t>(Get<int32_t>(st + kCsCardBytes))));
    Set<uint64_t>(block + 8, Ptr(Ptr(st + kCsBuffers) + 8 * slot));
    ReleaseSlot(menu, slot);
    alignas(8) int32_t card_w[2] = {0, 0};
    // Method 53's card number counts from the first card on screen (the list asks for -2 and -1 before it), so
    // here it is the place on the page; an absolute number faulted once the page started past card 0 (run grid4).
    const uint64_t e = Card(menu, slot, slot, Addr(card_w));
    if (!e) continue;
    // The card fills its row's height, less a strip for the banner that hangs under it, unless it is then too wide
    // for its share of the row. Cards are packed from the left at their own width.
    float scale = g_grid_panel ? cell_h * 0.90f / card_h : 1.0f / static_cast<float>(rows);
    if (card_w[0] > 0 && cell_w / static_cast<float>(card_w[0]) < scale) scale = cell_w / static_cast<float>(card_w[0]);
    const float step = g_grid_panel && card_w[0] > 0 ? static_cast<float>(card_w[0]) * scale : cell_w;
    CallHooked(0x13fb5b4, Regs{e}.S(0, scale).S(1, scale));
    CallHooked(kSetPosition, Regs{e}.S(0, static_cast<float>(ElementX(area) + column_w) + step * static_cast<float>(slot % cols))
                                    .S(1, y + cell_h * static_cast<float>(slot / cols)).S(2, 0.0f));
    AddToRoot(menu, e);
    ++built;
    const float right = static_cast<float>(column_w) + step * static_cast<float>(slot % cols) +
                        static_cast<float>(card_w[0]) * scale;
    if (right > cards_right) cards_right = right;
  }
  // The detail pane: the selected card (the first on the page when none of the page's is selected) in the slot
  // after the page's, as large as the room right of the rows allows, in the middle of that room.
  g_grid_pane_built = false;
  if (GridPaneOn() && built > 0) {
    const uint64_t cat = Ptr(menu + kMenuCategory);
    int32_t sel = g_grid_sel_cat == cat ? g_grid_sel : -1;
    if (sel < first || sel >= first + per_page || sel >= count) sel = first;
    g_grid_sel = sel, g_grid_sel_cat = cat;
    const float gap = 2.0f * static_cast<float>(ElementW(unit));
    const float room = static_cast<float>(width) - cards_right - gap * 2.0f;
    Set<uint64_t>(block + 0x18, static_cast<uint64_t>(static_cast<int64_t>(Get<int32_t>(st + kCsCardBytes))));
    Set<uint64_t>(block + 8, Ptr(Ptr(st + kCsBuffers) + 8 * per_page));
    ReleaseSlot(menu, per_page);
    alignas(8) int32_t card_w[2] = {0, 0};
    const uint64_t e = room > 0 ? Card(menu, sel - first, per_page, Addr(card_w)) : 0;
    if (e && card_w[0] > 0) {
      float scale = static_cast<float>(height) * 0.88f / card_h;
      if (room / static_cast<float>(card_w[0]) < scale) scale = room / static_cast<float>(card_w[0]);
      pane_scale = scale;
      CallHooked(0x13fb5b4, Regs{e}.S(0, scale).S(1, scale));
      const float x = static_cast<float>(ElementX(area)) + cards_right + gap +
                      (room - static_cast<float>(card_w[0]) * scale) * 0.5f;
      CallHooked(kSetPosition, Regs{e}.S(0, x).S(1, y + static_cast<float>(height) * 0.02f).S(2, 0.0f));
      AddToRoot(menu, e);
      g_grid_pane_built = true;
    }
  }
  }
  if (g_log && mock)
    Log("[store-src] Grid cards: own form, largest %llu bytes of %d a slot\n",
        static_cast<unsigned long long>(card_bytes_used), Get<int32_t>(st + kCsCardBytes));
  Set<uint64_t>(block + 8, was_free);
  Set<uint64_t>(block + 0x18, was_left);

  // Featured's group strips (from the menu's block, after the cards' slots are given back): a faint band, a
  // hairline under it and the group's name in yellow at its left (the mockup's .sect).
  if (mock) {
    // The mockup's .sect at its scale (k = panel width / 1200): the band rgba(255,255,255,.04), a 1 px #3a3a3a rule
    // under it, 12 px in, the group's name 13 px bold #ffd640, and 8 px after it its count 11 px #9a9a9a; the
    // words' sizes as the bar's (GridBar words: 14.4 px line, bold 0.7 and regular 0.85 of the line match).
    static const std::string kGroups[] = {"Limited time", "New", "Recommended"};
    const float sx = static_cast<float>(ElementX(area) + column_w);
    const float sk = static_cast<float>(width) / 1200.0f, sline = 14.4f * sk, px = std::max(1.0f, std::round(sk));
    const auto text = [&](const std::string& s, bool bold, float size, uint32_t colour, float& w, float& h) -> uint64_t {
      const uint64_t t = detail::StorePlainText(menu, bold ? 9 : 12, 10, 0, s, 800.0f, 4);
      if (!t) return 0;
      const float lh = detail::WordsHeight(t);
      const float sc = (lh > 0.0f ? sline / lh : 0.85f) * (bold ? 0.7f : 0.85f) * (size / 12.0f);
      CallHooked(0x13fb5b4, Regs{t}.S(0, sc).S(1, sc));
      CallHookedAt(Ptr(Ptr(t) + 0x80), Regs{t, colour});
      w = std::ceil(detail::WordsWidth(t) * sc);
      h = (lh > 0.0f ? lh : static_cast<float>(detail::StoreElementHeight(t))) * sc;
      return t;
    };
    for (const auto& s : g_grid_strips) {
      const float top = std::round(s.y);
      const uint64_t band = CallHooked(0x12807e4, Regs{menu, 0xffffff0au}.S(0, std::round(g_grid_strip_w)).S(1, g_grid_strip_h)).x0;
      CallHooked(kSetPosition, Regs{band}.S(0, sx).S(1, top).S(2, 0.0f));
      AddToRoot(menu, band);
      const uint64_t rule = CallHooked(0x12807e4, Regs{menu, 0x3a3a3affu}.S(0, std::round(g_grid_strip_w)).S(1, px)).x0;
      CallHooked(kSetPosition, Regs{rule}.S(0, sx).S(1, top + g_grid_strip_h - px).S(2, 0.0f));
      AddToRoot(menu, rule);
      const std::string& name = kGroups[std::min(std::max(s.group, 0), 2)];
      const std::string count_words = std::to_string(s.cards) + (s.cards == 1 ? " item" : " items");
      // the words' sline between the 7 px above and the 5 px (and the rule) below
      const float text_top = top + std::round(7.0f * sk), text_h = sline * 13.0f / 12.0f;
      float tw = 0, th = 0, cw = 0, ch = 0;
      if (const uint64_t t = text(name, true, 13.0f, 0xffd640ffu, tw, th)) {
        CallHooked(kSetPosition, Regs{t}.S(0, std::round(sx + 12.0f * sk)).S(1, std::round(text_top + (text_h - th) * 0.5f)).S(2, 0.0f));
        AddToRoot(menu, t);
      }
      if (const uint64_t c = text(count_words, false, 11.0f, 0x9a9a9affu, cw, ch)) {
        // on the name's baseline: the smaller words' bottom at the name's
        CallHooked(kSetPosition, Regs{c}.S(0, std::round(sx + 12.0f * sk + tw + 8.0f * sk))
                                     .S(1, std::round(text_top + (text_h - th) * 0.5f + th - ch)).S(2, 0.0f));
        AddToRoot(menu, c);
      }
      if (g_log) Log("[store-src] Grid section: %s (%s) at %.0f, strip %.0f high, name %.0fx%.0f\n", name.c_str(),
                     count_words.c_str(), s.y, g_grid_strip_h, tw, th);
    }
    g_grid_strips.clear();
    // The scrollbar (the mockup's .grid scrollbar): a dark track down the right edge of the rows and a grey thumb
    // whose length is the share of the rows on screen and whose place is the first row's, when the cards do not
    // all fit on one page.
    // (Featured: the rows of its table, each group from a new row.)
    const bool feat_rows = GridFeaturedSections(menu);
    const std::vector<FeaturedRow> feat = feat_rows ? FeaturedRows(Ptr(menu + kMenuCategory), cols) : std::vector<FeaturedRow>();
    const int32_t all_rows = feat_rows ? static_cast<int32_t>(feat.size()) : (count + cols - 1) / cols;
    const int32_t cur_row = feat_rows ? FeaturedRowOf(feat, first) : first / cols;
    if (all_rows > rows) {
      const float bar_w = std::max(6.0f, std::round(static_cast<float>(ElementW(unit)) * 1.5f));
      const float pane_w = std::round(static_cast<float>(width) * 0.22f);
      const float bx = static_cast<float>(ElementX(area) + width) - pane_w - bar_w - 2.0f;
      const float th = std::max(bar_w * 3.0f, std::round(rows_h * static_cast<float>(rows) / static_cast<float>(all_rows)));
      const float span = rows_h - th;
      const int32_t last_row = all_rows - rows;
      const bool pulled = g_pull && g_pull_cat == Ptr(menu + kMenuCategory);
      const float top_row = pulled ? g_pull_at : static_cast<float>(cur_row);
      const float ty = ry + (last_row > 0 ? span * top_row / static_cast<float>(last_row) : 0.0f);
      g_rows_x0 = static_cast<float>(ElementX(area) + column_w), g_rows_x1 = bx - bar_w;
      g_rows_y0 = ry, g_rows_y1 = ry + rows_h, g_rows_h = std::floor(rows_h / static_cast<float>(rows));
      g_rows_cur = cur_row, g_rows_last = last_row;
      g_bar_x1 = bx + bar_w * 2.0f;
      const uint64_t track = CallHooked(0x12807e4, Regs{menu, 0x1c1c1cffu}.S(0, bar_w).S(1, rows_h)).x0;
      CallHooked(kSetPosition, Regs{track}.S(0, bx).S(1, ry).S(2, 0.0f));
      AddToRoot(menu, track);
      const uint64_t thumb = CallHooked(0x12807e4, Regs{menu, 0x6a6a6affu}.S(0, bar_w).S(1, th)).x0;
      CallHooked(kSetPosition, Regs{thumb}.S(0, bx).S(1, std::round(ty)).S(2, 0.0f));
      AddToRoot(menu, thumb);
      // Dragging the thumb (2026-12-08, Nick: "i should be able to click and drag the scroll bar"): an empty scrolling
      // list (the game's maker 0x1280894, as the rows' list) over the track, three bars wide so it is easy to hit,
      // laid far taller than it is so its clamp never stops it. While it is held its scroll is the pointer's travel
      // since the press; StoreGridDragStep moves the thumb by it and, on release, the page steps to the row the thumb
      // was left at.
      const float hit_w = bar_w * 3.0f, far = 100000.0f;
      const uint64_t sb = CallHooked(0x1280894, Regs{menu, arg}.S(0, hit_w).S(1, rows_h)).x0;
      if (sb && Ptr(sb + 0x138)) {
        PlaceAt(sb, static_cast<int32_t>(bx - bar_w), ry);
        AddToRoot(menu, sb);
        Set<int32_t>(sb + 0xb8, static_cast<int32_t>(std::ceil(hit_w)));
        Set<int32_t>(sb + 0xbc, static_cast<int32_t>(std::ceil(rows_h)));
        Set<float>(sb + 0x100, hit_w), Set<float>(sb + 0x104, rows_h);
        Set<float>(sb + 0x128, hit_w), Set<float>(sb + 0x12c, rows_h + 2.0f * far);
        Set<float>(sb + 0x118, 0.0f), Set<float>(sb + 0x11c, -far);
        Set<uint8_t>(sb + 0x190, 0), Set<uint8_t>(sb + 0x1e4, 0), Set<int32_t>(sb + 0x1d0, 0);
        Set<uint8_t>(sb + 0x192, 1);
        Set<uint8_t>(sb + 0xcd, 1);
        CallHooked(kSetVisible, Regs{sb, 1});
        g_sb_list = sb, g_sb_thumb = thumb, g_sb_far = far;
        g_sb_x = bx, g_sb_y0 = ry, g_sb_span = span, g_sb_ty = std::round(ty);
        g_sb_row = cur_row, g_sb_last_row = last_row;
      }
      if (g_log) Log("[store-src] Grid scrollbar: row %d of %d, %d on screen, drag list %s, track x %.0f y %.0f h %.0f, thumb y %.0f h %.0f\n",
                     cur_row, all_rows, rows, g_sb_list ? "made" : "not made", bx, ry, rows_h, std::round(ty), th);
    }
  }

  for (const uint64_t t : late_touch) AddToRoot(menu, t);
  // The gear on a category page (Nick 2026-12-08: the gear and the camera on every page; store.cpp StoreMenuBuildHook
  // shows the button). Its pictures (AboutButtonBase 36 and Highlight 37) are elements the page's provider fills,
  // and off the front page it leaves them empty; the button (AboutButton 38, a touch area) draws its idle and held
  // pictures from +0x138 and +0x140. Here both are the cog file the gear shows (ico_cog.rgb, 36 x 38), made as the
  // column's pictures are, in the layout's colours for 36 and 37, where 36 sits.
  // Off unless ARC_STORE_GEAR_COG=1: the gear turned out to be drawn under the camera, not missing (store.cpp moves it).
  if (mock && !FrontPage(Ptr(menu + kMenuCategory)) && SettingIs("ARC_STORE_GEAR_COG", '1')) {
    const uint64_t base = PageElement(menu, 0, 36), gear = PageElement(menu, 0, 38);
    if (base && gear) {
      static const char kCog[] = "ICO_Cog.rgb";
      const uint32_t colours[2] = {Get<uint32_t>(Ptr(At(0x1abcf88))), Get<uint32_t>(Ptr(At(0x1abeb10)))};
      int made = 0;
      for (int k = 0; k < 2; ++k) {
        const uint64_t pic = CallHooked(0x127f050, Regs{menu, Ptr(menu + kMenuBlock), Ptr(menu + 0x38), Addr(kCog), 0, 0, 0, 0}
                                                     .S(0, 0.0f).S(1, 0.0f)).x0;
        if (!pic) continue;
        CallHookedAt(Ptr(Ptr(pic) + 0x80), Regs{pic, colours[k]});
        CallHooked(kSetPosition, Regs{pic}.S(0, Get<float>(base + 0x14)).S(1, Get<float>(base + 0x24)).S(2, 0.0f));
        // in the tree under the button (its position is the button's own frame, as 36's), the held one hidden until
        // the button shows it
        CallHookedAt(Ptr(Ptr(gear) + 0xb0), Regs{gear, pic});
        if (k) CallHooked(kSetVisible, Regs{pic, 0});
        Set<uint64_t>(gear + (k ? 0x140 : 0x138), pic);
        ++made;
      }
      if (g_log) Log("[store-src] Grid gear: %d cog pictures on the gear at %.0f,%.0f\n", made, Get<float>(base + 0x14), Get<float>(base + 0x24));
    }
  }
  // The bar runs to the panel's right edge, over the pane too (Nick 2026-12-08: the count and the sort ran into the pane).
  if (bar_on)
    GridBar(menu, arg, static_cast<float>(ElementX(area) + column_w), static_cast<float>(ElementX(area) + width), y, bar_h,
            count, bar_k);
  Hide(PageElement(menu, 0, 0x1d));  // the two scroll arrows: they scroll the list, which is not shown
  Hide(PageElement(menu, 0, 0x18));
  // The game's "nothing available in this category": centred in the rows' area (Nick 2026-12-08: it was centred
  // across the whole page, over the column); with the bar's filters on, GridBar says so in its own words instead.
  if (CallBool(0x99cc8c, Regs{Ptr(menu + kMenuCategory)}) && !(bar_on && BarFilters())) {
    const uint64_t empty = CallHookedAt(Ptr(Ptr(menu) + 0xc8), Regs{menu, arg, 0}).x0;
    const float rows_x0 = static_cast<float>(ElementX(area) + column_w);
    const float rows_x1 = static_cast<float>(ElementX(area) + width) - (mock ? std::round(static_cast<float>(width) * 0.22f) : 0.0f);
    const float ew = static_cast<float>(empty ? ElementW(empty) : width), eh = static_cast<float>(empty ? ElementH(empty) : 0);
    const float ex = std::round((rows_x0 + rows_x1 - ew) * 0.5f), ey = std::round(ry + (rows_h - eh) * 0.4f);
    PlaceAt(empty, static_cast<int32_t>(ex), ey);
    AddToRoot(menu, empty);
    if (g_log) Log("[store-src] Grid empty: %.0fx%.0f at %.0f,%.0f (rows %.0f to %.0f)\n", ew, eh, ex, ey, rows_x0, rows_x1);
  }
  g_grid_menu = menu;
  {
    // Pictures still loading: lay the page again a few frames on (a new category starts its tries again).
    const uint64_t cat = Ptr(menu + kMenuCategory);
    if (cat != g_grid_await_cat) g_grid_await_cat = cat, g_grid_await_tries = 0;
    if (g_grid_unsized && g_grid_await_tries < kGridAwaitTries) {
      ++g_grid_await_tries;
      g_grid_await = kGridAwaitFrames;
    } else if (!g_grid_unsized) {
      g_grid_await_tries = 0;
    }
    if (g_log && g_grid_unsized)
      Log("[store-src] Grid pictures: some not loaded, laid again in %d frames (try %d)\n", kGridAwaitFrames,
          g_grid_await_tries);
  }
  if (g_log)
    Log("[store-src] Grid %dx%d: %d cards from %d of %d, last start %d, area %dx%d, column %d of %d categories, pane %s%d "
        "at %.2f\n", cols, rows, built, first, count, last, width, height, column_n, cats,
        g_grid_pane_built ? "card " : "none ", g_grid_pane_built ? g_grid_sel : 0, pane_scale);
}

void CategoryCards(uint64_t menu, uint64_t arg) {
  if (GridOn()) {
    GridCards(menu, arg);
    return;
  }
  g_grid_menu = 0;
  g_glide_list = 0, g_glide_first = -1, g_glide_dur = 0, g_glide_pending = false;
  const uint64_t area = PageElement(menu, 0, 0x13), frame = PageElement(menu, 0, 0x12);
  const int32_t area_y = ElementY(area);
  const int32_t top = ElementH(area) + area_y;
  NewCardState(menu, kMenuCardsMain, 4, Get<int32_t>(menu + kMenuCardBytes));
  CardStarts(menu, 4, 1);
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));

  const uint64_t base = CallHookedAt(Ptr(Ptr(menu) + 0x90), Regs{menu, arg, 0}).x0;
  const float y = static_cast<float>(top);
  PlaceAt(base, ElementX(area), y);
  AddToRoot(menu, base);
  const uint64_t edge = PageElement(menu, 0, 0xb);
  const uint64_t st = Ptr(menu + kMenuCardsMain);
  Set<uint64_t>(st + kCsBar, PageElement(menu, 8, 1));
  Set<int32_t>(st + kCsBarX, ElementX(Ptr(st + kCsBar)));
  int32_t room = ElementW(frame);
  room -= ElementW(Ptr(st + kCsBar));
  room -= ElementW(edge);
  Set<int32_t>(st + kCsBarRoom, room);

  const int32_t width = ElementW(area);
  const int32_t height = ElementY(frame) - top;
  const uint64_t list =
      CallHooked(0x1281854, Regs{menu, arg, 0}.S(0, static_cast<float>(width)).S(1, static_cast<float>(height))).x0;
  Set<uint64_t>(list + 0x90, 0);
  Set<uint64_t>(st + kCsList, list);
  PlaceAt(list, ElementX(area), y);
  AddToRoot(menu, list);
  int32_t pad = ElementH(frame);
  pad += ElementH(PageElement(menu, 0, 0xd));
  pad += ElementH(PageElement(menu, 0, 0xc));
  pad += ElementH(PageElement(menu, 0, 6)) * 2;
  Ref<float>(list + 0x11c) -= static_cast<float>(pad);
  Ref<float>(list + 0x128) += static_cast<float>(pad * 2);
  CallHooked(0x1423368, Regs{list, 12, Ptr(menu + kMenuBlock)});
  if (g_glue_source) CardPool(menu, Ptr(menu + kMenuCardsMain), 12, true);
  else CallHooked(0xc02ea0, Regs{menu, Ptr(menu + kMenuCardsMain), 12, 1});
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));
  CallHooked(0x7d6bd8, Regs{Ptr(menu + kMenuProvider)});
  QueueCardPictures(menu);
  CallHooked(0xbedf88, Regs{0, menu + 0x2d0, Ptr(menu + kMenuBlock)});
  ScrollArrows(menu);
  if (CallBool(0x99cc8c, Regs{Ptr(menu + kMenuCategory)})) {
    const uint64_t empty = CallHookedAt(Ptr(Ptr(menu) + 0xc8), Regs{menu, arg, 0}).x0;
    PlaceAt(empty, ElementX(area), y);
    AddToRoot(menu, empty);
  }
  const uint64_t s = Ptr(menu + kMenuCardsMain);
  const int32_t cards = Get<int32_t>(s + kCsCount);
  Set<uint8_t>(Ptr(s + kCsBar) + 0xcd, cards > 4 ? 1 : 0);
  Set<uint8_t>(Ptr(s + kCsList) + 0x177, cards < 5 ? 1 : 0);
}

// ---- 0xc01b58 FrontCards(menu, arg) -------------------------------------------------------------------------------------
// The front page: two card states. The main one (+0x338) is the row of featured cards, 3 on screen, pool of 9;
// the second (+0x340) is the grid of categories, 3 to a row, 5 rows on screen, pool of 15 rows, its row count from
// the store's category count (0x8fd99c). Each gets a scrolling list (0x1281854) inside one holder container placed
// at main-page element 13; the two lists sit side by side and the page slides between them: the menu's byte +0x380
// says which is showing (0 the cards, 1 the categories), the other is hidden and moved off by the list's width.
// Also made here: the page base (method +0x98), the piece that switches between the two (+0x68), the category
// grid's own base (+0x60, kept at +0x348) and the empty notice (+0xd0, kept at +0x350) when there are no cards.
constexpr uint64_t kMenuCardsGrid = 0x340;   // the front page's second card state: the category grid
constexpr uint64_t kMenuGridBase = 0x348;    // component from method +0x60
constexpr uint64_t kMenuEmpty = 0x350;       // the empty notice, when made
constexpr uint64_t kMenuRowBytes = 0x35c;    // bytes one pooled grid row needs (from Size)
constexpr uint64_t kMenuCellWidth = 0x360;   // a sixth of the grid list's width
constexpr uint64_t kMenuShowGrid = 0x380;    // byte: the front page shows the category grid
constexpr uint64_t kSetBox = 0x1405028;      // element: (element, 0, 0, width, height)
constexpr uint64_t kCategoryCount = 0x8fd99c;

void FrontCards(uint64_t menu, uint64_t arg) {
  g_grid_menu = 0;  // the front page is the game's own: its category buttons are not the grid page's column (run mock2)
  const auto component = [&](uint64_t slot) { return CallHookedAt(Ptr(Ptr(menu) + slot), Regs{menu, arg, 0}).x0; };
  const auto add_to = [](uint64_t parent, uint64_t child) {
    CallHookedAt(Ptr(Ptr(parent) + 0xb0), Regs{parent, child});
  };
  const auto slide = [](uint64_t e, float dx) { CallHooked(kMoveBy, Regs{e}.S(0, dx).S(1, 0.0f).S(2, 0.0f)); };
  const auto pool = [&](uint64_t field, int32_t slots, bool with_cards) {
    if (g_glue_source) CardPool(menu, Ptr(menu + field), slots, with_cards);
    else CallHooked(0xc02ea0, Regs{menu, Ptr(menu + field), static_cast<uint64_t>(slots), with_cards ? 1u : 0u});
  };
  const uint64_t area = PageElement(menu, 0, 0x13), below = PageElement(menu, 0, 0xc);
  const uint64_t base = component(0x98);
  {
    const int32_t x = ElementX(area), y = ElementY(area);
    PlaceAt(base, x, static_cast<float>(ElementH(area) + y));
  }
  const uint64_t row0 = PageElement(menu, 9, 0x20), row1 = PageElement(menu, 9, 0x22),
                 row2 = PageElement(menu, 9, 0x23), row3 = PageElement(menu, 9, 0x24);
  for (int i = 0; i < 3; ++i) {  // the three row offsets of the grid (+0x364, +0x368, +0x36c)
    const int32_t y = ElementY(i == 0 ? row1 : i == 1 ? row2 : row3);
    Set<int32_t>(menu + 0x364 + 4 * i, y - ElementY(row0));
  }

  const uint64_t cards = NewCardState(menu, kMenuCardsMain, 3, Get<int32_t>(menu + kMenuCardBytes));
  CardStarts(menu, 3, 0);
  Set<int32_t>(menu + 0x374,
               Get<int32_t>(cards + kCsPerPage) - Get<int32_t>(cards + kCsCount) + Get<int32_t>(cards + kCsLastStart));

  NewCardState(menu, kMenuCardsGrid, 5, Get<int32_t>(menu + kMenuRowBytes));
  int32_t rows = static_cast<int32_t>(Call0(kCategoryCount, Regs{Ptr(menu + kMenuStore)})) / 3;
  if (static_cast<int32_t>(Call0(kCategoryCount, Regs{Ptr(menu + kMenuStore)})) % 3 > 0) ++rows;
  Set<int32_t>(Ptr(menu + kMenuCardsGrid) + kCsCount, rows);
  for (int32_t i = 0; i < Get<int32_t>(Ptr(menu + kMenuCardsGrid) + kCsCount); ++i)
    PushBack<int32_t>(Ptr(menu + kMenuCardsGrid) + kCsStarts, i);
  rows = Get<int32_t>(Ptr(menu + kMenuCardsGrid) + kCsCount);
  Set<int32_t>(Ptr(menu + kMenuCardsGrid) + kCsLastStart, (rows > 5 ? rows : 5) - 5);

  const uint64_t switcher = component(0x68);
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));
  const uint64_t column = PageElement(menu, 0, 0xd);
  const uint64_t side_a = PageElement(menu, 9, 0x14), side_b = PageElement(menu, 9, 0x13);
  const int32_t area_y = ElementY(area);
  const int32_t top = ElementH(area) + area_y;
  const int32_t side_a_w = ElementW(side_a);
  const int32_t side = ElementW(side_b) + side_a_w;
  const int32_t column_w = ElementW(column);
  const int32_t width = column_w - side;
  int32_t height = ElementY(below) - top;
  height += ElementH(PageElement(menu, 3, 1));
  height += ElementH(below);

  const uint64_t holder = CallHooked(0x1280778, Regs{menu, arg}).x0;
  AddToRoot(menu, holder);
  CallHooked(kSetBox, Regs{holder, 0, 0, static_cast<uint64_t>(static_cast<uint32_t>(column_w)),
                           static_cast<uint64_t>(static_cast<uint32_t>(height))});
  const float y = static_cast<float>(top), list_w = static_cast<float>(width), list_h = static_cast<float>(height);
  PlaceAt(holder, ElementX(column), y);
  const uint64_t card_list = CallHooked(0x1281854, Regs{menu, arg, 0}.S(0, list_w).S(1, list_h)).x0;
  Set<uint64_t>(card_list + 0x90, 0);
  Set<uint64_t>(Ptr(menu + kMenuCardsMain) + kCsList, card_list);
  slide(card_list, static_cast<float>(side));
  add_to(holder, card_list);
  CallHooked(0x1423368, Regs{card_list, 9, Ptr(menu + kMenuBlock)});
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsGrid));
  PlaceAt(switcher, ElementX(column), y);
  AddToRoot(menu, switcher);
  const uint64_t grid_base = component(0x60);
  Set<uint64_t>(menu + kMenuGridBase, grid_base);
  add_to(holder, grid_base);

  const uint64_t track = PageElement(menu, 2, 1);
  const uint64_t grid = Ptr(menu + kMenuCardsGrid);
  Set<uint64_t>(grid + kCsBar, PageElement(menu, 3, 2));
  Set<int32_t>(grid + kCsBarX, ElementX(Ptr(grid + kCsBar)));
  int32_t room = ElementW(track);
  room -= ElementW(Ptr(grid + kCsBar));
  const int32_t bar_x = Get<int32_t>(grid + kCsBarX);
  Set<int32_t>(grid + kCsBarRoom, room + (ElementX(track) - bar_x) * 2);
  Set<uint64_t>(Ptr(menu + kMenuCardsMain) + kCsBar, Ptr(grid + kCsBar));
  Set<uint64_t>(Ptr(menu + kMenuCardsMain) + kCsBarX, Ptr(grid + kCsBarX));  // the x and the room, 8 bytes

  if (CallBool(0x99cc8c, Regs{Ptr(menu + kMenuCategory)})) {
    const uint64_t empty = component(0xd0);
    Set<uint64_t>(menu + kMenuEmpty, empty);
    const int32_t x = ElementX(column), ay = ElementY(area);
    PlaceAt(empty, x, static_cast<float>(ElementH(area) + ay));
    AddToRoot(menu, Ptr(menu + kMenuEmpty));
    if (Get<uint8_t>(menu + kMenuShowGrid) && Ptr(menu + kMenuEmpty)) Set<uint8_t>(Ptr(menu + kMenuEmpty) + 0xce, 1);
  }

  const uint64_t grid_list = CallHooked(0x1281854, Regs{menu, arg, 0}.S(0, list_w).S(1, list_h)).x0;
  Set<uint64_t>(grid_list + 0x90, 0);
  Set<uint64_t>(Ptr(menu + kMenuCardsGrid) + kCsList, grid_list);
  slide(grid_list, static_cast<float>(ElementW(side_a)));
  add_to(holder, grid_list);
  Set<int32_t>(menu + kMenuCellWidth, ElementW(grid_list) / 6);
  CallHooked(0x1423368, Regs{grid_list, 15, Ptr(menu + kMenuBlock)});
  AddToRoot(menu, base);
  pool(kMenuCardsMain, 9, true);
  pool(kMenuCardsGrid, 15, false);
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));
  CallHooked(0x7d6bd8, Regs{Ptr(menu + kMenuProvider)});
  CallHooked(0xbedf88, Regs{0, menu + 0x2d0, Ptr(menu + kMenuBlock)});
  ScrollArrows(menu);
  Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsGrid));
  CallHooked(0xbedf88, Regs{0, menu + 0x2d0, Ptr(menu + kMenuBlock)});
  ScrollArrows(menu);

  const uint64_t cover = PageElement(menu, 9, 0x10);
  const int32_t cover_w = ElementW(row0) + column_w;
  CallHooked(kSetBox, Regs{cover, 0, 0, static_cast<uint64_t>(static_cast<uint32_t>(cover_w)),
                           static_cast<uint64_t>(static_cast<uint32_t>(height))});
  const float back = static_cast<float>(-width);
  const auto slider = [&](int index, float distance) {  // the two buttons that slide the page: how far, how fast
    const uint64_t e = PageElement(menu, 9, index);
    Set<float>(e + 0x188, distance);
    Set<uint32_t>(e + 0x18c, 0);
    Set<uint8_t>(e + 0x1a9, 3);
    Set<float>(e + 0x198, Get<float>(Ptr(menu + kMenuStore) + 0x318));
  };
  slider(0x1f, list_w);
  slider(0xf, back);

  const auto hide = [&](int index) {
    const uint64_t e = PageElement(menu, 9, index);
    CallHooked(kSetVisible, Regs{e, 0});
    Set<uint8_t>(e + 0xcd, 0);
  };
  if (Get<uint8_t>(menu + kMenuShowGrid)) {
    hide(0x10);
    CallHooked(kSetVisible, Regs{Ptr(Ptr(menu + kMenuCardsMain) + kCsList), 0});
    CallHooked(kSetVisible, Regs{Ptr(Ptr(menu + kMenuCardsGrid) + kCsList), 1});
    if (static_cast<int32_t>(Call0(kCategoryCount, Regs{Ptr(menu + kMenuStore)})) <= 15) {
      const uint64_t g = Ptr(menu + kMenuCardsGrid);
      Set<uint8_t>(Ptr(g + kCsList) + 0x177, 1);
      Set<uint8_t>(Ptr(g + kCsBar) + 0xcd, 0);
    }
    slide(Ptr(Ptr(menu + kMenuCardsMain) + kCsList), list_w);
    Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsGrid));
  } else {
    hide(2);
    CallHooked(kSetVisible, Regs{Ptr(Ptr(menu + kMenuCardsMain) + kCsList), 1});
    CallHooked(kSetVisible, Regs{Ptr(Ptr(menu + kMenuCardsGrid) + kCsList), 0});
    const uint64_t c = Ptr(menu + kMenuCardsMain);
    const int32_t count = Get<int32_t>(c + kCsCount);
    Set<uint8_t>(Ptr(c + kCsBar) + 0xcd, count > 3 ? 1 : 0);
    Set<uint8_t>(Ptr(c + kCsList) + 0x177, count < 4 ? 1 : 0);
    slide(Ptr(Ptr(menu + kMenuCardsGrid) + kCsList), back);
    slide(Ptr(menu + kMenuGridBase), back);
    Set<uint64_t>(menu + kMenuCards, Ptr(menu + kMenuCardsMain));
  }
  ScrollArrows(menu);
}

constexpr int kHelp = 0x23, kGear = 0x26, kCamera = 0x29, kClose = 0x2c;  // main-page name-list indexes

// The build itself reads only menu and arg, but leaves x2 as its caller set it for the layout, which reads three
// (menu, arg, x2: kept in x21 and passed on to the name-list loader 0x1283c78). Passing two crashed the layout.
bool g_layout_source = true;  // ARC_SRC_STORE_LAYOUT (default on; 0 the game's own layout 0xb65ca4)
bool g_layout_log = false;    // ARC_SRC_STORE_LOG=1: what the layout made, logged before anything else is added

// One line for everything the build has put in the menu's block so far, the same whichever code built it and in
// every run: addresses inside the block relative to its first table, addresses in the game's image relative to the
// image, a heap pointer as 1, a countdown's own bytes left out. The block is read in 4-byte steps, because an
// element can start 4 bytes off a multiple of 8 (a pointer inside it is then missed by an 8-byte walk, seen in
// run store-glue 2026-12-07), and a heap pointer is one whose upper half is 0x100 to 0x7fff, so that two small
// numbers side by side are not taken for one.
uint64_t HashBuilt(uint64_t first, uint64_t end, FILE* dump) {
  uint64_t hash = 0xcbf29ce484222325ull;
  const auto mix = [&](uint64_t v, int bytes) {
    if (dump) std::fwrite(&v, bytes, 1, dump);
    for (int i = 0; i < bytes; ++i) {
      hash ^= (v >> (i * 8)) & 0xff;
      hash *= 0x100000001b3ull;
    }
  };
  for (uint64_t p = first; p + 4 <= end;) {
    if (detail::InClockPart(p)) {
      mix(0xc10cc10c, 4);
      p += 4;
      continue;
    }
    if (p + 8 <= end && !detail::InClockPart(p + 4)) {
      const uint64_t v = Ptr(p);
      bool pointer = true;
      uint64_t as = 1;
      if (v >= first && v < end) as = v - first + 0x10;
      else if (v >= Base() && v < Base() + 0x2000000) as = v - Base();
      else if ((v >> 32) < 0x100 || (v >> 32) > 0x7fff) pointer = false;
      if (pointer) {
        mix(as, 8);
        p += 8;
        continue;
      }
    }
    mix(Get<uint32_t>(p), 4);
    p += 4;
  }
  return hash;
}

void LogBuilt(uint64_t menu) {
  const uint64_t first = Ptr(menu + 0x1f8), block = Ptr(menu + kMenuBlock);
  if (!first || !block) return;
  const uint64_t end = Ptr(block + 8);
  // Test lever ARC_TEST_STORE_BUILT_DUMP=PATH: the words that are hashed, written to PATH-N.bin for build N.
  static int builds = 0;
  FILE* dump = nullptr;
  if (const char* path = Setting("ARC_TEST_STORE_BUILT_DUMP")) {
    char name[512];
    std::snprintf(name, sizeof name, "%s-%d.bin", path, ++builds);
    dump = std::fopen(name, "wb");
  }
  const uint64_t hash = HashBuilt(first, end, dump);
  if (dump) std::fclose(dump);
  const uint64_t cat = Ptr(menu + kMenuCategory);
  Log("[store-src] Built: front %d, block of %llu bytes, hash %016llx\n", FrontPage(cat) ? 1 : 0,
      static_cast<unsigned long long>(end - first), static_cast<unsigned long long>(hash));
}

void Build(uint64_t menu, uint64_t arg, uint64_t x2) {
  detail::ForgetClockParts();
  if (g_layout_source) detail::StoreLayoutSource(menu, arg, x2);  // store_layout_src.cpp
  else CallHooked(0xb65ca4, Regs{menu, arg, x2});
  if (g_layout_log) detail::LogStoreLayout("src", menu);
  Set<uint64_t>(menu + 0x330, 0);
  FreeCardTable(menu + 0x338);
  FreeCardTable(menu + 0x340);
  Set<uint64_t>(menu + 0x350, 0);
  const bool front = FrontPage(Ptr(menu + kMenuCategory)), featured = GridFeatured(menu);
  if (GridOn() && g_grid_panel && (!front || featured)) GridPanel(menu);
  if (g_glue_source) HeaderAmounts(menu, arg);
  else CallHooked(0xc01794, Regs{menu, arg});
  if (!g_glue_source) CallHooked(front ? 0xc01b58 : 0xc02890, Regs{menu, arg});
  else if (front && !featured) FrontCards(menu, arg);
  else CategoryCards(menu, arg);
  if (featured) {
    // The front page's title ("The Store", main-page element 8, a text line BGMenuTextLine) becomes Featured: the
    // line's method +0xb0 sets its words (chars, count), as a text column's does.
    static const char kFeatured[] = "Featured";
    if (const uint64_t title = PageElement(menu, 0, 8); title && Ptr(title) == At(0x1a51310))
      CallHookedAt(Ptr(Ptr(title) + 0xb0), Regs{title, Addr(kFeatured), sizeof kFeatured - 1});
  }
  if (AllShowing(Ptr(menu + kMenuCategory))) {  // All's host page (Decorations) is titled All, the same way
    static const char kAll[] = "All";
    if (const uint64_t title = PageElement(menu, 0, 8); title && Ptr(title) == At(0x1a51310))
      CallHookedAt(Ptr(Ptr(title) + 0xb0), Regs{title, Addr(kAll), sizeof kAll - 1});
  }
  if (g_layout_log) LogBuilt(menu);

  const uint64_t help = Element(menu, kHelp), gear = Element(menu, kGear), close = Element(menu, kClose),
                 camera = Element(menu, kCamera);
  const int32_t close_x = ElementX(close), gear_x = ElementX(gear);
  ElementX(help);  // read and unused, as in the game
  const uint64_t cat = Ptr(menu + kMenuCategory);
  if (FrontPage(cat) || Get<int32_t>(cat + kCatKind) == 9) {
    Hide(close);
    if (!Ptr(Ptr(menu + kMenuStore) + 0x228)) Hide(camera);
    Place(gear, close_x, ElementY(close));
  } else {
    Hide(gear);
    Hide(camera);
    Place(close, close_x, ElementY(close));
  }
  const uint64_t page = Ptr(menu + kMenuCategory);
  int32_t help_x;
  if (Get<int32_t>(page + kCatKind) == 5) {
    help_x = gear_x;
  } else if (FrontPage(page) && CallBool(0x8f3560, Regs{Ptr(menu + kMenuStore)})) {
    help_x = gear_x - 0x32;
  } else {
    Hide(help);
    return;
  }
  Place(help, help_x, ElementY(help));
}

// ---- 0x97afb0 ParseItem(item, element, apply, all): one entry of the store file --------------------------------------
// Reads the entry's attributes into the store item, finds the thing it sells by type and id (a building, a consumable,
// a character, an mtxitem or a gameObjectBundle, the type names of the file), and with apply set copies the limited-time flag onto that thing
// and registers an early-access end date. Returns false when the entry is to be dropped: shown only outside the
// tutorial, the thing not found, or its list says it is not for sale. With all set those checks are skipped.

constexpr uint64_t kXmlInt = 0xe74f74;        // (element, name, int32* out)
constexpr uint64_t kXmlTypeId = 0xe75d04;     // (element, name, id* out, 0)
constexpr uint64_t kXmlId = 0xe770d8;         // (element, name, id* out, id* fallback, 0)
constexpr uint64_t kXmlBool = 0xe7533c;       // (element, name, byte* out, fallback)
constexpr uint64_t kXmlString = 0xe74adc;     // (element, name, game string* out, fallback text)
constexpr uint64_t kXmlColour = 0xe76f2c;     // (element, name, uint32* out, fallback)
constexpr uint64_t kXmlDate = 0xe77f2c;       // (element, name, int64* out, 0)
constexpr uint64_t kXmlInt64 = 0xe76af4;      // (element, name, int64* out, fallback)
constexpr uint64_t kXmlAttribute = 0xda31e0;  // (element, name, 0) -> the attribute's text, or 0
constexpr uint64_t kXmlChild = 0xda1430;      // (element, name) -> the first child element of that name, or 0
constexpr uint64_t kLocalise = 0xe24a7c;      // (text key, 0) -> the text in the player's language
constexpr uint64_t kGuardAcquire = 0x19bde60; // __cxa_guard_acquire (import stub)
constexpr uint64_t kGuardRelease = 0x19bde70; // __cxa_guard_release (import stub)
constexpr uint64_t kFree = 0x19bdea0;         // free (import stub)

constexpr Single kRequirements{0x1adf8b8, 0x38, 0xf890b0};  // the requirements reader (0xf87c8c uses it)

// The game's own text constants (image offsets), so the attribute readers get the pointers the game passes.
namespace text {
constexpr uint64_t kId = 0x3762bc, kType = 0x3cef4e, kName = 0x37fa0e, kEmpty = 0x3ca41a;
constexpr uint64_t kLimitedTime = 0x380210, kUnlocksInText = 0x3924e8, kCustomBannerText = 0x3b7ccf;
constexpr uint64_t kButtonText = 0x3c5751, kButtonColour = 0x3c05cc, kShowDuringTutorial = 0x36860a;
constexpr uint64_t kRecommendationColours = 0x35a212, kEarlyAccessEndDate = 0x38de55;
constexpr uint64_t kLimitedTimeEndDate = 0x3cab7b, kUnlocksInDate = 0x3dd435, kCustomBannerEndDate = 0x35571e;
constexpr uint64_t kUnlocksInDateFormula = 0x3b3421, kLimitedTimeStartTime = 0x3c0d4e;
constexpr uint64_t kLimitedTimeDuration = 0x37206d, kFocus = 0x35112a, kVisibilityRequirements = 0x36d53f;
constexpr uint64_t kRebate = 0x39be4b, kAllowRandom = 0x38de68, kAllowNewItem = 0x355732;
constexpr uint64_t kAllowPurchaseFailed = 0x3d889c;
constexpr uint64_t kMostPopularMax = 0x363cac;  // "Recommendations_GameConfig:MaxListSize:MostPopular"
}  // namespace text

// Store item fields (the object the parser fills; its vtable has the component methods used for the rebate).
constexpr uint64_t kItemThing = 0x28;         // what it sells
constexpr uint64_t kItemButtonText = 0x30;    // game string
constexpr uint64_t kItemUnlocksInText = 0x48; // game string
constexpr uint64_t kItemUnlockFormula = 0x60; // game string
constexpr uint64_t kItemBannerText = 0x78;    // game string
constexpr uint64_t kItemLimitedEnd = 0x90;    // int64 date
constexpr uint64_t kItemUnlocksInDate = 0x98; // int64 date
constexpr uint64_t kItemBannerEnd = 0xa0;     // int64 date
constexpr uint64_t kItemLimitedStart = 0xa8;  // game string
constexpr uint64_t kItemLimitedDuration = 0xc0;  // int64
constexpr uint64_t kItemVisibility = 0xc8;    // requirements
constexpr uint64_t kItemRecColours = 0xe0;    // string id
constexpr uint64_t kItemButtonColour = 0xe8;  // uint32
constexpr uint64_t kItemType = 0xec;          // 0 building, 1 character, 2 consumable, 3 mtxitem, 4 gameObjectBundle
constexpr uint64_t kItemFocus = 0xf0;         // 0 no, 1 once, 2 always
constexpr uint64_t kItemLimited = 0xf4;       // byte: limitedTime
constexpr uint64_t kItemInTutorial = 0xf5;    // byte: showDuringTutorial
constexpr uint64_t kItemRebateType = 0x1ad00e0;  // the type key of the rebate component
constexpr uint64_t kTypeGuard = 0x1ae5058;       // the guard byte of that key's static

// The value a slot's global holds (the string ids the game compares types and list names with).
uint64_t SlotId(uint64_t slot) { return Ptr(Ptr(At(slot))); }

// A method of an object, by its vtable offset.
uint64_t Method(uint64_t object, uint64_t offset) { return Ref<uint64_t>(Ref<uint64_t>(object) + offset); }

// A text key held in a game string is replaced by its text in the player's language (empty strings are left).
void Localise(uint64_t str) {
  if (StrEmpty(str)) return;
  const uint64_t translated = Call0(kLocalise, Regs{StrBegin(str), 0});
  const uint64_t n = std::strlen(reinterpret_cast<const char*>(translated));
  CallHooked(kAssign, Regs{str, translated, translated + n});
}

// The static the rebate type key lives in is guarded; the game checks the guard before each use of the key.
void RebateTypeGuard() {
  const uint64_t guard = At(kTypeGuard);
  if (Get<uint8_t>(guard) & 1) return;
  if (static_cast<uint32_t>(Call0(kGuardAcquire, Regs{guard})) != 0) Call(kGuardRelease, Regs{guard});
}

bool ParseItem(uint64_t item, uint64_t el, bool apply, bool all) {
  int32_t id = 0;
  CallHooked(kXmlInt, Regs{el, At(text::kId), Addr(&id)});
  uint64_t type = 0;  // 0x13d3874 clears each of these two before it is read into
  CallHooked(kXmlTypeId, Regs{el, At(text::kType), Addr(&type), 0});
  uint64_t name = 0;  // read and not used
  CallHooked(kXmlId, Regs{el, At(text::kName), Addr(&name), Ptr(At(kEmptyIdSlot)), 0});
  CallHooked(kXmlBool, Regs{el, At(text::kLimitedTime), item + kItemLimited, 0});
  CallHooked(kXmlString, Regs{el, At(text::kUnlocksInText), item + kItemUnlocksInText, At(text::kEmpty)});
  CallHooked(kXmlString, Regs{el, At(text::kCustomBannerText), item + kItemBannerText, At(text::kEmpty)});
  CallHooked(kXmlString, Regs{el, At(text::kButtonText), item + kItemButtonText, At(text::kEmpty)});
  CallHooked(kXmlColour, Regs{el, At(text::kButtonColour), item + kItemButtonColour, 0x13711eff});
  CallHooked(kXmlBool, Regs{el, At(text::kShowDuringTutorial), item + kItemInTutorial, 0});
  CallHooked(kXmlId, Regs{el, At(text::kRecommendationColours), item + kItemRecColours, item + kItemRecColours, 0});
  int64_t early_access_end = 0;
  CallHooked(kXmlDate, Regs{el, At(text::kEarlyAccessEndDate), Addr(&early_access_end), 0});
  CallHooked(kXmlDate, Regs{el, At(text::kLimitedTimeEndDate), item + kItemLimitedEnd, 0});
  CallHooked(kXmlDate, Regs{el, At(text::kUnlocksInDate), item + kItemUnlocksInDate, 0});
  CallHooked(kXmlDate, Regs{el, At(text::kCustomBannerEndDate), item + kItemBannerEnd, 0});
  CallHooked(kXmlString, Regs{el, At(text::kUnlocksInDateFormula), item + kItemUnlockFormula, At(text::kEmpty)});
  if (Ptr(item + kItemLimitedEnd) == 0) {  // no end date: a start time and a duration instead
    CallHooked(kXmlString, Regs{el, At(text::kLimitedTimeStartTime), item + kItemLimitedStart, 0});
    CallHooked(kXmlInt64, Regs{el, At(text::kLimitedTimeDuration), item + kItemLimitedDuration,
                               Ptr(item + kItemLimitedDuration)});
  }
  if (!all) {
    // 0xdf9c44 gives the tutorial's object, 0xe107e8 whether items may show now (the tutorial is over).
    const bool open = CallBool(0xe107e8, Regs{Call0(0xdf9c44, Regs{})});
    if (!Get<uint8_t>(item + kItemInTutorial) && !open) return false;
  }
  Localise(item + kItemButtonText);
  Localise(item + kItemBannerText);
  Localise(item + kItemUnlocksInText);

  Set<int32_t>(item + kItemFocus, 0);
  if (const uint64_t focus = Call0(kXmlAttribute, Regs{el, At(text::kFocus), 0})) {
    const char* f = reinterpret_cast<const char*>(focus);
    if (std::strcmp(f, "always") == 0) Set<int32_t>(item + kItemFocus, 2);
    else if (std::strcmp(f, "once") == 0) Set<int32_t>(item + kItemFocus, 1);
  }
  if (Call0(kXmlChild, Regs{el, At(text::kVisibilityRequirements)})) {
    Singleton(kRequirements);
    CallHooked(0xf87c8c, Regs{el, item + kItemVisibility, 0, At(text::kVisibilityRequirements), 0, 1});
  }

  // The thing sold, by type: thing is what the flags below are read from, list the game data's list for that type
  // (0x10902ec(game data, list number)) that says whether an id is for sale.
  const uint64_t data = Singleton(kGameData);
  const uint64_t limited = Get<uint8_t>(item + kItemLimited);
  const uint32_t uid = static_cast<uint32_t>(id);
  uint64_t thing = 0, list = 0;
  if (type == SlotId(0x1abe840)) {  // "building"
    thing = Call0(0xf4332c, Regs{Ptr(data + 0x58), uid});
    if (thing) {
      list = Call0(0x10902ec, Regs{Singleton(kGameData), 1});
      Set<int32_t>(item + kItemType, 0);
      Set<uint64_t>(item + kItemThing, thing);
      if (apply) {
        if (const uint64_t all_of_type = Ptr(Singleton(kGameData) + 0x58)) {
          Set<uint64_t>(thing + 0x190, (Ptr(thing + 0x190) & ~(1ull << 20)) | (limited << 20));
          if (early_access_end >= 1)
            CallHooked(0x97cd80, Regs{all_of_type + 0x10, uid, el, static_cast<uint64_t>(early_access_end)});
        }
      }
    }
  } else if (type == SlotId(0x1abe868)) {  // "consumable"
    thing = Call0(0x1081fc4, Regs{Ptr(data + 0x90), uid});
    if (thing) {
      list = Call0(0x10902ec, Regs{Singleton(kGameData), 4});
      Set<int32_t>(item + kItemType, 2);
      Set<uint64_t>(item + kItemThing, thing);
      if (apply) {
        if (const uint64_t all_of_type = Ptr(Singleton(kGameData) + 0x90)) {
          Set<uint8_t>(thing + 0x1ba, static_cast<uint8_t>(limited));
          if (early_access_end >= 1)
            CallHooked(0x97d160, Regs{all_of_type + 0x18, uid, el, static_cast<uint64_t>(early_access_end)});
        }
      }
    }
  } else if (type == SlotId(0x1abe848)) {  // "character"
    thing = Call0(0x11b6138, Regs{Ptr(data + 0x88), uid});
    if (thing) {
      list = Call0(0x10902ec, Regs{Singleton(kGameData), 2});
      Set<int32_t>(item + kItemType, 1);
      Set<uint64_t>(item + kItemThing, thing);
      if (apply) {
        if (const uint64_t all_of_type = Ptr(Singleton(kGameData) + 0x88)) {
          Set<uint32_t>(thing + 0x1d8,
                        (Get<uint32_t>(thing + 0x1d8) & 0xffffff7fu) | (static_cast<uint32_t>(limited) << 7));
          if (early_access_end >= 1)
            CallHooked(0x97d340, Regs{all_of_type + 8, uid, el, static_cast<uint64_t>(early_access_end)});
        }
      }
    }
  } else if (type == SlotId(0x1abe870)) {  // "mtxitem", kept by the object at 0x1adf388
    thing = Call0(0xd958c4, Regs{Singleton(kRecommend), uid});
    if (thing) {
      list = Call0(0x10902ec, Regs{Singleton(kGameData), 8});
      Set<int32_t>(item + kItemType, 3);
      Set<uint64_t>(item + kItemThing, thing);
    }
  } else if (type == SlotId(0x1abe878)) {  // "gameObjectBundle": found by a key object, used through its +0x68 base
    struct {
      uint64_t vtable;
      uint32_t id;
    } key = {At(0x19da920), uid};
    const uint64_t found = Call0(0x1005144, Regs{Ptr(data + 0x70), Addr(&key)});
    const uint64_t part = found ? found + 0x68 : 0;  // the game does not check this either
    thing = CallHookedAt(Method(part, 0xf8), Regs{part}).x0;
    list = Call0(0x10902ec, Regs{Singleton(kGameData), 0xd});
    Set<int32_t>(item + kItemType, 4);
    Set<uint64_t>(item + kItemThing, part);
    if (apply) {
      if (const uint64_t all_of_type = Ptr(Singleton(kGameData) + 0x70)) {
        CallHookedAt(Method(part, 0x170), Regs{part, limited});
        if (early_access_end >= 1)
          CallHooked(0x97d520, Regs{all_of_type, uid, el, static_cast<uint64_t>(early_access_end)});
      }
    }
  }

  if (!all) {
    int32_t state = 2;
    if (!list || !CallBool(0xe66c00, Regs{list, uid, Addr(&state)})) return false;
  }
  if (!thing) {
    if (list) {
      int32_t out = 0, two = 2;
      CallHooked(0xe67178, Regs{list, uid, Addr(&out), Addr(&two)});
    }
    return false;
  }

  if (const uint64_t rebate = Call0(kXmlChild, Regs{el, At(text::kRebate)})) {
    // The item's rebate component: the old one is dropped, a new one made, and dropped again if the entry is bad.
    RebateTypeGuard();
    CallHookedAt(Method(item, 0x20), Regs{item, At(kItemRebateType)});
    RebateTypeGuard();
    uint64_t component = CallHookedAt(Method(item, 0x18), Regs{item, At(kItemRebateType)}).x0;
    if (!component) {
      component = Call0(kOperatorNew, Regs{0x180});
      std::memset(reinterpret_cast<void*>(component), 0, 0x180);
      Set<uint64_t>(component, At(0x19fd700));
      CallHooked(0x10c2e54, Regs{component + 8});
      CallHookedAt(Method(item, 0x10), Regs{item, component});
    }
    if (!CallBool(0x10c334c, Regs{component, rebate, thing})) {
      RebateTypeGuard();
      CallHookedAt(Method(item, 0x20), Regs{item, At(kItemRebateType)});
    }
  }

  // Three recommendation switches: the thing's own value is the default, the entry may override it, and the result
  // is written back to the thing.
  const auto Switch = [&](uint64_t field, uint64_t getter, uint64_t attribute, uint64_t setter) {
    const uint64_t own = Call0(getter, Regs{thing}) & 1;
    Set<uint8_t>(item + field, static_cast<uint8_t>(own));
    CallHooked(kXmlBool, Regs{el, At(attribute), item + field, own});
    CallHooked(setter, Regs{thing, Get<uint8_t>(item + field)});
  };
  Switch(0xf6, 0xf3e8dc, text::kAllowRandom, 0xf3e8e8);
  Switch(0xf7, 0xf3e908, text::kAllowNewItem, 0xf3e914);
  Switch(0xf8, 0xf3e934, text::kAllowPurchaseFailed, 0xf3e940);
  return true;
}

// ---- 0x99d1b8 BuildDisplay(category, shown, per_page): the cards a category shows, in order -------------------------
// Every visible card of the category goes into one of seven lists, named as the store file names them:
//   recommended        made by 0x996e98 (the game's recommendations for this category)
//   unlocked           everything not in another list
//   newItems           card state 2            newUnviewedItems   card state 3
//   earlyAccess        card states 5 and 6     limitedTime        card states 1 and 4
//   locked             cards the player cannot buy yet (0x94b464)
// The lists are then appended to the category's display list (+0x18 / +0x20) by 0x99f020, in the order the category's
// "order" text gives (names separated by |) or else: recommended first when the category says so (+0xcb), unlocked,
// newItems, newUnviewedItems, earlyAccess, limitedTime, recommended, locked. Last the cards are grouped per page and
// the card to start on (+0x98) is set when nothing has set it.
// shown is a small object of the store (store +0x150): +0x40 the category on screen, +8 its page kind.

bool g_building_all = false;  // BuildDisplay is making All's list (StoreDisplaySource)

constexpr uint64_t kListEarlyAccess = 0x1abe908, kListLimitedTime = 0x1abe910, kListNewUnviewed = 0x1abe918;
constexpr uint64_t kListNewItems = 0x1abe920, kListLocked = 0x1abe928, kListRecommended = 0x1abe930;
constexpr uint64_t kListUnlocked = 0x1abe938;

constexpr uint64_t kCatDisplay = 0x18;       // the display list: begin +0x18, end +0x20
constexpr uint64_t kCatOrder = 0x60;         // string id of the list order text, 0 for the usual order
constexpr uint64_t kCatFocusLast = 0xa0;     // int: the count the focus is taken from on a kind 5 page
constexpr uint64_t kCatFilter = 0xa4;        // 0 all cards, 1 and 2 only cards passing a test, 3 (not known)
constexpr uint64_t kCatRecommender = 0xa8;   // what 0x996e98 reads to make the recommended list
constexpr uint64_t kCatRecFirst = 0xcb;      // byte: the recommended list goes first
constexpr uint64_t kCatSorted = 0xcc;        // byte: cards are split into the lists (else all go to unlocked)
constexpr uint64_t kCatFocusFirst = 0xcd;    // byte: start on the first card
// The card's fields (store_card.h). kCardTaken is cleared here and set by 0x996e98.
constexpr uint64_t kCardGroupKey = card::kGroupKey, kCardState = card::kState, kCardTaken = card::kTaken,
                   kCardRowMark = card::kRowMark;

// A vector of 8-byte entries laid out as the game's (begin, end, capacity end) and grown the way its inlined
// push_back does (twice the size, the first block one entry, the game's allocator), so the game can fill, read and
// free it. Freed with delete[] like the game's locals.
struct GameVec {
  uint64_t begin = 0, end = 0, cap = 0;
  GameVec() = default;
  GameVec(const GameVec&) = delete;
  GameVec& operator=(const GameVec&) = delete;
  ~GameVec() {
    if (begin) Call(kOperatorDeleteArr, Regs{begin});
  }
  uint64_t at() const { return Addr(this); }
  int32_t count() const { return static_cast<int32_t>((end - begin) >> 3); }
  void Clear() { end = begin; }
  void Push(uint64_t value) {
    if (end < cap) {
      Ref<uint64_t>(end) = value;
      end += 8;
      return;
    }
    const uint64_t bytes = end - begin;
    const uint64_t entries = bytes ? bytes >> 2 : 1;
    const uint64_t block = Call0(kAlloc, Regs{entries * 8, 0, 0, 0, 0, 0});
    std::memmove(reinterpret_cast<void*>(block), reinterpret_cast<const void*>(begin), bytes);
    Ref<uint64_t>(block + bytes) = value;
    if (begin) Call(kOperatorDeleteArr, Regs{begin});
    begin = block;
    end = block + bytes + 8;
    cap = block + entries * 8;
  }
};

// The same for bytes (the game's vector<bool-as-byte> of "append this list" answers).
struct GameBytes {
  uint64_t begin = 0, end = 0, cap = 0;
  GameBytes() = default;
  GameBytes(const GameBytes&) = delete;
  GameBytes& operator=(const GameBytes&) = delete;
  ~GameBytes() {
    if (begin) Call(kOperatorDeleteArr, Regs{begin});
  }
  void Push(uint8_t value) {
    if (end < cap) {
      Ref<uint8_t>(end) = value;
      end += 1;
      return;
    }
    const uint64_t bytes = end - begin;
    const uint64_t size = bytes ? bytes * 2 : 1;
    const uint64_t block = Call0(kAlloc, Regs{size, 0, 0, 0, 0, 0});
    std::memmove(reinterpret_cast<void*>(block), reinterpret_cast<const void*>(begin), bytes);
    Ref<uint8_t>(block + bytes) = value;
    if (begin) Call(kOperatorDeleteArr, Regs{begin});
    begin = block;
    end = block + bytes + 1;
    cap = block + size;
  }
};

// The game's merge sorts over a list of cards (begin, end, a zeroed work buffer of the same size[, a "comes before"
// function]); lists of fewer than two cards are left alone.
void SortCards(GameVec& cards, uint64_t sorter, uint64_t before) {
  const int64_t bytes = static_cast<int64_t>(cards.end - cards.begin);
  if (bytes < 9) return;
  const uint64_t work = Call0(kAlloc, Regs{static_cast<uint64_t>(bytes), 0, 0, 0, 0, 0});
  if (const uint64_t whole = static_cast<uint64_t>(bytes) & ~7ull) std::memset(reinterpret_cast<void*>(work), 0, whole);
  if (before) CallHooked(sorter, Regs{cards.begin, cards.end, work, At(before)});
  else CallHooked(sorter, Regs{cards.begin, cards.end, work});
  if (work) Call(kOperatorDeleteArr, Regs{work});
}

// The largest size of the "most popular" page, from the game's tuning values (-1: no limit given).
int32_t MostPopularMax() {
  int32_t max = -1;
  TempString value;
  if (CallBool(kSubstitute, Regs{At(text::kMostPopularMax), value.at(), 1})) {
    // 0x120f8d0 turns the text into a value object behind a counted pointer (object, count).
    uint64_t counted[2] = {0, 0};
    CallHooked(0x120f8d0, Regs{value.text(), 2}.X(8, Addr(counted)));
    max = static_cast<int32_t>(CallHookedAt(Method(counted[0], 0x40), Regs{counted[0]}).x0);
    if (counted[1]) {
      int32_t& count = Ref<int32_t>(counted[1]);
      count -= 1;
      if (count <= 0) {
        if (counted[0]) CallHookedAt(Method(counted[0], 8), Regs{counted[0]});
        Call(kFree, Regs{counted[1]});
      }
    }
  }
  return max;
}

// ---- The builder's helpers from source (2026-12-07; ARC_SRC_STORE_HELPERS=0 calls the game's own instead) ----------
// A card (0x138 bytes) wraps one thing the store can show: +0x90 its type (0 to 12), +0x98 the thing itself (for
// types 3, 4 and 5 a holder whose first word is the thing, and the thing's method +0x48 says what it is: 1, 2 or 6).
// +0x100 a size record, +0x108 a requirement, +0x118 the state, +0x130 the cached "can be bought" answer (0xff: not
// asked yet), +0x131 taken by a list.
bool g_helpers_source = true;

constexpr uint64_t kCardType = card::kType, kCardThing = card::kThing, kCardSize = card::kSizes,
                   kCardNeeds = card::kNeeds, kCardBuyable = card::kBuyable;
constexpr Single kRecommendLists{0x1ae4528, 0x300, 0x99399c};

int32_t CardType(uint64_t card) { return Get<int32_t>(card + kCardType); }

// How often each helper met each card type (0 to 12, 13 = anything else): logged so a run shows which branches
// of the helpers' type switches really ran.
enum { kHelpCanBuy, kHelpVisible, kHelpFilter1, kHelpFilter2, kHelpPopularity, kHelpCount };
long g_helper_types[kHelpCount][14] = {};
void Met(int helper, uint64_t card) {
  const int32_t type = CardType(card);
  ++g_helper_types[helper][type >= 0 && type < 13 ? type : 13];
}
uint64_t CardThing(uint64_t card) { return Ptr(card + kCardThing); }

// The held thing of a type 3, 4 or 5 card when it is of the wanted sort, else 0 (the game then reads through 0).
uint64_t HeldThing(uint64_t card, int32_t sort) {
  const uint64_t thing = Ptr(CardThing(card));
  return static_cast<int32_t>(CallHookedAt(Method(thing, 0x48), Regs{thing}).x0) == sort ? thing : 0;
}
uint64_t HeldThingOrNone(uint64_t card, int32_t sort) { return Ptr(CardThing(card)) ? HeldThing(card, sort) : 0; }

// 0x94b4cc: can the player buy it? The answer is in bit 0.
uint64_t CanBuy(uint64_t card) {
  Met(kHelpCanBuy, card);
  const uint64_t thing = CardThing(card);
  switch (CardType(card)) {
    case 1: case 2: case 9: return CallHookedAt(Method(thing, 0x58), Regs{thing}).x0;
    case 3: { const uint64_t held = HeldThing(card, 1); return CallHookedAt(Method(held, 0x68), Regs{held}).x0; }
    case 4: { const uint64_t held = HeldThing(card, 2); return CallHookedAt(Method(held, 0x68), Regs{held}).x0; }
    case 5: { const uint64_t held = HeldThing(card, 6); return CallHookedAt(Method(held, 0x68), Regs{held}).x0; }
    case 8: return CallHooked(0x122461c, Regs{thing}).x0;
    case 10: return CallHooked(0x9267a8, Regs{thing}).x0;
    case 0: {
      if (!(CallHookedAt(Method(thing, 0x58), Regs{thing}).x0 & 1)) return 0;
      const uint64_t town = CallHooked(0x105d988, Regs{}).x0;
      return (CallHooked(0x113ff10, Regs{town, thing ? thing + 0x68 : 0, 1}).x0 & 1) ? 0 : 1;
    }
    default: return 1;  // types 6 and 7, and anything past 10
  }
}

// 0x94b6f0: can be bought (asked once, then remembered).
bool Buyable(uint64_t card) {
  uint8_t known = Get<uint8_t>(card + kCardBuyable);
  if (known == 0xff) {
    known = static_cast<uint8_t>(CanBuy(card) & 1);
    Set<uint8_t>(card + kCardBuyable, known);
  }
  return known == 1;
}

// 0x94b6cc: not buyable, but in early access (states 5 and 6).
bool EarlyAccessOnly(uint64_t card) {
  if (Get<uint8_t>(card + kCardBuyable)) return false;
  return static_cast<uint32_t>(Get<int32_t>(card + kCardState) - 5) < 2;
}

// 0x94b464: locked = cannot be bought and not in early access.
bool Locked(uint64_t card) {
  const uint8_t known = Get<uint8_t>(card + kCardBuyable);
  if (known == 1) return false;
  if (known == 0xff) {
    if (CanBuy(card) & 1) {
      Set<uint8_t>(card + kCardBuyable, 1);
      return false;
    }
    Set<uint8_t>(card + kCardBuyable, 0);
  }
  return static_cast<uint32_t>(Get<int32_t>(card + kCardState) - 5) > 1;
}

// 0x94cadc: is the card shown at all?
bool Visible(uint64_t card) {
  if (Get<uint8_t>(card + kCardBuyable) == 0 && static_cast<uint32_t>(Get<int32_t>(card + kCardState) - 5) < 2)
    return true;
  if (const uint64_t needs = Ptr(card + kCardNeeds)) {
    Singleton(kRequirements);
    if (!CallBool(0xf88064, Regs{needs})) return false;
  }
  Met(kHelpVisible, card);
  const uint64_t thing = CardThing(card);
  switch (CardType(card)) {
    case 0: case 1: case 2: case 9: return (CallHookedAt(Method(thing, 0x60), Regs{thing}).x0 & 1) != 0;
    case 6: return thing ? CallBool(0xd8a500, Regs{thing}) : false;
    case 8: return CallBool(0x1224668, Regs{thing});
    case 11: return (CallHookedAt(Method(thing, 0x160), Regs{thing}).x0 & 1) != 0;
    default: return true;
  }
}

// 0x94e34c: filter 2. The card's requirement group (0xf8839c of its requirement) is the one the town is on
// (0x110e0f0() +0xe8); cards without one count as group 0.
bool PassesFilter2(uint64_t card) {
  Met(kHelpFilter2, card);
  const uint64_t requirements = Singleton(kRequirements);
  const uint64_t thing = CardThing(card);
  const auto Group = [&](uint64_t requirement) {
    return static_cast<int32_t>(CallHooked(0xf8839c, Regs{requirements, requirement}).x0);
  };
  const auto GroupOfHeld = [&](uint64_t held) { return Group(CallHookedAt(Method(held, 0x50), Regs{held}).x0); };
  int32_t group = 0;
  switch (CardType(card)) {
    case 0: group = Group(thing + 0x160); break;
    case 1: group = Group(thing + 0x28); break;
    case 2: case 9: group = Group(CallHooked(0xff7434, Regs{thing}).x0); break;
    case 3: group = GroupOfHeld(HeldThingOrNone(card, 1)); break;
    case 4: group = GroupOfHeld(HeldThingOrNone(card, 2)); break;
    case 5: group = GroupOfHeld(HeldThing(card, 6)); break;
    case 11: group = Group(CallHookedAt(Method(thing, 0x148), Regs{thing}).x0); break;
    default: break;
  }
  return Get<int32_t>(CallHooked(0x110e0f0, Regs{}).x0 + 0xe8) == group;
}

// 0x94e49c: filter 1. The thing's record (per type) has a non-zero int at +8.
bool PassesFilter1(uint64_t card) {
  Met(kHelpFilter1, card);
  const uint64_t thing = CardThing(card);
  uint64_t record = 0;
  switch (CardType(card)) {
    case 0: record = CallHookedAt(Method(thing, 0x88), Regs{thing}).x0; break;
    case 1: record = CallHooked(0xf81c44, Regs{thing}).x0; break;
    case 2: record = CallHooked(0xff8fec, Regs{thing}).x0; break;
    case 3: { const uint64_t held = HeldThing(card, 1); record = CallHookedAt(Method(held, 0x88), Regs{held}).x0; break; }
    case 4: record = CallHooked(0xf81c44, Regs{HeldThingOrNone(card, 2)}).x0; break;
    case 5: record = CallHooked(0xff8fec, Regs{HeldThingOrNone(card, 6)}).x0; break;
    case 11: record = CallHookedAt(Method(thing, 0x40), Regs{thing}).x0; break;
    default: return false;
  }
  return Get<int32_t>(record + 8) != 0;
}

// 0x94df3c: how popular the card's thing is (0xf3e8c4), 0 for the types that have none.
int32_t Popularity(uint64_t card) {
  Met(kHelpPopularity, card);
  switch (CardType(card)) {
    case 0: case 1: case 2: case 9: return static_cast<int32_t>(CallHooked(0xf3e8c4, Regs{CardThing(card)}).x0);
    case 3: return static_cast<int32_t>(CallHooked(0xf3e8c4, Regs{HeldThingOrNone(card, 1)}).x0);
    case 4: return static_cast<int32_t>(CallHooked(0xf3e8c4, Regs{HeldThingOrNone(card, 2)}).x0);
    case 5: return static_cast<int32_t>(CallHooked(0xf3e8c4, Regs{HeldThingOrNone(card, 6)}).x0);
    default: return 0;
  }
}

// 0x99d184: the more popular card comes first.
bool MorePopular(uint64_t a, uint64_t b) {
  const int32_t pa = Popularity(a);
  return pa > Popularity(b);
}

// The comparison inside 0x9a3118 (the kind 5 page): type 6 cards (currency packs) come before the others, and among
// themselves the smaller amount (the double at the start of the pack) first.
bool PackBefore(uint64_t a, uint64_t b) {
  const bool a_pack = CardType(a) == 6, b_pack = CardType(b) == 6;
  if (a_pack != b_pack) return a_pack;
  if (!a_pack) return false;
  const uint64_t pa = CardThing(a), pb = CardThing(b);
  if (!pa || !pb) return false;
  return Ref<double>(pa) < Ref<double>(pb);
}

// 0x9a2cf0 and 0x9a2fcc: the game's merge sort. The first half is sorted as two quarters merged into the work
// buffer, the second half the same, then both halves are merged back. In a merge the right-hand card is taken only
// when it comes before the left-hand one, so equal cards keep their order.
template <typename Before>
void MergeCards(uint64_t a, uint64_t a_end, uint64_t b, uint64_t b_end, uint64_t out, Before before) {
  while (a != a_end && b != b_end) {
    if (before(Ptr(b), Ptr(a))) {
      Set<uint64_t>(out, Ptr(b));
      b += 8;
    } else {
      Set<uint64_t>(out, Ptr(a));
      a += 8;
    }
    out += 8;
  }
  std::memmove(reinterpret_cast<void*>(out), reinterpret_cast<const void*>(a), a_end - a);
  std::memmove(reinterpret_cast<void*>(out + (a_end - a)), reinterpret_cast<const void*>(b), b_end - b);
}

template <typename Before>
void MergeSortCards(uint64_t first, uint64_t last, uint64_t work, Before before) {
  const int64_t bytes = static_cast<int64_t>(last - first);
  if (bytes < 9) return;
  const int64_t n = bytes >> 3, half = n / 2;
  const uint64_t mid = first + 8 * static_cast<uint64_t>(half);
  if (bytes < 0x19) {
    Set<uint64_t>(work, Ptr(first));
  } else {
    const int64_t quarter = n / 4;
    const uint64_t q = first + 8 * static_cast<uint64_t>(quarter);
    MergeSortCards(first, q, work, before);
    MergeSortCards(q, mid, work + 8 * static_cast<uint64_t>(quarter), before);
    MergeCards(first, q, q, mid, work, before);
  }
  if (n - half < 2) {
    Set<uint64_t>(work + 8 * static_cast<uint64_t>(half), Ptr(mid));
  } else {
    const int64_t three = (half + n) / 2;
    const uint64_t t = first + 8 * static_cast<uint64_t>(three);
    MergeSortCards(mid, t, work + 8 * static_cast<uint64_t>(half), before);
    MergeSortCards(t, last, work + 8 * static_cast<uint64_t>(three), before);
    MergeCards(mid, t, t, last, work + 8 * static_cast<uint64_t>(half), before);
  }
  const uint64_t work_mid = work + 8 * static_cast<uint64_t>(half), work_end = work + 8 * static_cast<uint64_t>(n);
  MergeCards(work, work_mid, work_mid, work_end, first, before);
}

// The work buffer the game's callers make: the list's size, zeroed.
template <typename Before>
void SortCardsSource(GameVec& cards, Before before) {
  const int64_t bytes = static_cast<int64_t>(cards.end - cards.begin);
  if (bytes < 9) return;
  const uint64_t work = Call0(kAlloc, Regs{static_cast<uint64_t>(bytes), 0, 0, 0, 0, 0});
  if (const uint64_t whole = static_cast<uint64_t>(bytes) & ~7ull) std::memset(reinterpret_cast<void*>(work), 0, whole);
  MergeSortCards(cards.begin, cards.end, work, before);
  if (work) Call(kOperatorDeleteArr, Regs{work});
}

// 0x94dcf4: how many card places the card takes (1, or 2 to 4 from its size record's +0x20 of 1 to 3).
int32_t GroupSize(uint64_t card, bool not_front, bool own_group) {
  const uint64_t size = Ptr(card + kCardSize);
  if (!size) return 1;
  const uint64_t record = CallHooked(0x945964, Regs{size, not_front ? 1ull : 0ull, own_group ? 1ull : 0ull}).x0;
  const int32_t v = Get<int32_t>(record + 0x20);
  return static_cast<uint32_t>(v - 1) > 2 ? 1 : v + 1;
}

// 0x99ee7c: is this list appended back to front? Yes when the category's +0xcd is set and its text at +0x68 (list
// names separated by |) does not name the list.
bool AppendReversed(uint64_t cat, uint64_t list_name) {
  GameVec named;
  {
    TempString text(reinterpret_cast<const char*>(Call0(kIdText, Regs{cat + 0x68})));
    CallHooked(0x13cfca0, Regs{text.at(), '|', named.at()});
  }
  bool found = false;
  for (uint64_t p = named.begin; p != named.end && !found; p += 8) found = Ptr(p) == list_name;
  return !found && Get<uint8_t>(cat + kCatFocusFirst) != 0;
}

// One card onto the category's display list (+0x18 begin, +0x20 end, +0x28 capacity end), grown as the game grows it.
void PushDisplay(uint64_t cat, uint64_t card) {
  const uint64_t end = Ptr(cat + kCatDisplay + 8);
  if (end < Ptr(cat + kCatDisplay + 0x10)) {
    Set<uint64_t>(cat + kCatDisplay + 8, end + 8);
    Set<uint64_t>(end, card);
    return;
  }
  const uint64_t old = Ptr(cat + kCatDisplay);
  const uint64_t bytes = end - old;
  const uint64_t entries = bytes ? bytes >> 2 : 1;
  const uint64_t block = Call0(kAlloc, Regs{entries * 8, 0, 0, 0, 0, 0});
  std::memmove(reinterpret_cast<void*>(block), reinterpret_cast<const void*>(old), bytes);
  Set<uint64_t>(block + bytes, card);
  if (old) Call(kOperatorDeleteArr, Regs{old});
  Set<uint64_t>(cat + kCatDisplay, block);
  Set<uint64_t>(cat + kCatDisplay + 8, block + bytes + 8);
  Set<uint64_t>(cat + kCatDisplay + 0x10, block + entries * 8);
}

// 0x99f020: one list onto the display list, forwards or back to front, until the page limit (max, -1 none) is reached.
void AppendList(uint64_t cat, const GameVec& list, int32_t& appended, const int32_t& max, bool reversed) {
  if (!reversed) {
    for (uint64_t p = list.begin; p != list.end; p += 8) {
      if (appended == max) return;
      PushDisplay(cat, Ptr(p));
      ++appended;
    }
  } else {
    for (uint64_t p = list.end; p != list.begin; p -= 8) {
      if (appended == max) return;
      PushDisplay(cat, Ptr(p - 8));
      ++appended;
    }
  }
}

// 0x99d130: the category's card with this name id (0x94bef4 gives a card's), or 0.
uint64_t CardNamed(uint64_t cat, uint64_t name_id) {
  for (uint64_t p = Ptr(cat + kCatCards), e = Ptr(cat + kCatCards + 8); p != e; p += 8) {
    const uint64_t card = Ptr(p);
    if (CallHooked(0x94bef4, Regs{card}).x0 == name_id) return card;
  }
  return 0;
}

// 0x996e98: the recommended list. rec (category +0xa8) is a list of int pairs (how many to take or -1 for all, which
// of the game's recommendation lists) and at +0x1c the most to take in all (-1 none). Each recommendation names an
// item (+0x38); its card is taken when it passes the category's filter, can be bought or is in early access, is
// visible and is not already taken. A taken card is marked (+0x131) and reported to 0xd558ac.
void Recommend(uint64_t rec, uint64_t cat, GameVec& out) {
  int32_t total = 0;
  bool done = false;
  for (uint64_t pair = Ptr(rec), pairs_end = Ptr(rec + 8); pair != pairs_end && !done; pair += 8) {
    const int32_t limit = Get<int32_t>(pair);
    const int64_t which = Get<int32_t>(pair + 4);
    const uint64_t lists = Singleton(kRecommendLists);
    const uint64_t src = lists + static_cast<uint64_t>(which * 0x18);
    uint64_t bytes = Ptr(src + 0x10) - Ptr(src + 8);
    uint64_t copy = 0;  // the game walks a copy of the list
    if (bytes) {
      copy = Call0(kAlloc, Regs{bytes, 0, 0, 0, 0, 0});
      bytes = Ptr(src + 0x10) - Ptr(src + 8);
      std::memmove(reinterpret_cast<void*>(copy), reinterpret_cast<const void*>(Ptr(src + 8)), bytes);
    }
    int32_t taken = 0;
    for (uint64_t p = copy, e = copy + (bytes & ~7ull); p != e; p += 8) {
      const uint64_t card = CardNamed(cat, Ptr(Ptr(p) + 0x38));
      if (!card) continue;
      if (Get<int32_t>(cat + kCatFilter) == 2 && !PassesFilter2(card)) continue;
      if (Get<int32_t>(cat + kCatFilter) == 1 && !PassesFilter1(card)) continue;
      if (!Buyable(card) && !EarlyAccessOnly(card)) continue;
      if (!Visible(card)) continue;
      if (Get<uint8_t>(card + kCardTaken)) continue;
      Set<uint8_t>(card + kCardTaken, 1);
      out.Push(card);
      CallHooked(0xd558ac, Regs{CallHooked(0x94bef4, Regs{card}).x0, 0});
      ++total;
      const int32_t most = Get<int32_t>(rec + 0x1c);
      if (most >= 0 && most <= total) {
        done = true;
        break;
      }
      if (limit >= 0 && limit <= ++taken) break;
    }
    if (copy) Call(kOperatorDeleteArr, Regs{copy});
  }
}

void BuildDisplay(uint64_t cat, uint64_t shown, int32_t per_page) {
  // Declared in this order so they are freed in the game's: appends, order, names, locked ... unlocked.
  GameVec unlocked, recommended, limited_time, early_access, new_items, new_unviewed, locked;
  GameVec names;      // the order text's names, as string ids
  GameVec order;      // the lists to append, in order
  GameBytes appends;  // per list in order: 0x99ee7c's answer for its name

  const uint64_t cards_end = Ptr(cat + kCatCards + 8);  // read once: the card loop below stops here
  for (uint64_t p = Ptr(cat + kCatCards); p != cards_end; p += 8) Set<uint8_t>(Ptr(p) + kCardTaken, 0);

  if (Get<int32_t>(cat + kCatKind) == 5 && Ptr(shown + 0x40) == cat) {
    Set<int32_t>(cat + kCatFocus, -1);
    if (Get<int32_t>(shown + 8) != 5) Set<int32_t>(cat + kCatFocus, Get<int32_t>(cat + kCatFocusLast) - 1);
  }

  // Which lists the category uses: all of them, or the ones its order text names.
  bool use_early = true, use_limited = true, use_unviewed = true, use_new = true, use_locked = true;
  bool use_recommended = true;
  if (Ptr(cat + kCatOrder)) {
    {
      TempString order_text(reinterpret_cast<const char*>(Call0(kIdText, Regs{cat + kCatOrder})));
      CallHooked(0x13cfca0, Regs{order_text.at(), '|', names.at()});  // split into names
    }
    use_early = use_limited = use_unviewed = use_new = use_locked = use_recommended = false;
    for (uint64_t p = names.begin; p != names.end; p += 8) {
      const uint64_t name = Ptr(p);
      if (name == SlotId(kListEarlyAccess)) use_early = true;
      else if (name == SlotId(kListLimitedTime)) use_limited = true;
      else if (name == SlotId(kListNewUnviewed)) use_unviewed = true;
      else if (name == SlotId(kListNewItems)) use_new = true;
      else if (name == SlotId(kListLocked)) use_locked = true;
      else if (name == SlotId(kListRecommended)) use_recommended = true;
    }
  }
  if (g_building_all) use_recommended = false;  // All: every card once, no recommended list of the host's
  if (use_recommended) {
    if (g_helpers_source) Recommend(cat + kCatRecommender, cat, recommended);
    else CallHooked(0x996e98, Regs{cat + kCatRecommender, cat, recommended.at()});
  }
  const auto Filter2 = [](uint64_t card) {
    return g_helpers_source ? PassesFilter2(card) : CallBool(0x94e34c, Regs{card});
  };
  const auto Filter1 = [](uint64_t card) {
    return g_helpers_source ? PassesFilter1(card) : CallBool(0x94e49c, Regs{card});
  };

  // A filter (1 or 2) that no card passes is switched off, and so is filter 3 on an empty category.
  const auto AnyCard = [&](bool (*test)(uint64_t)) {
    for (uint64_t p = Ptr(cat + kCatCards), e = Ptr(cat + kCatCards + 8); p != e; p += 8)
      if (test(Ptr(p))) return true;
    return false;
  };
  bool filter_off = false;
  if (Get<int32_t>(cat + kCatFilter) == 2 && !AnyCard(Filter2)) filter_off = true;
  if (!filter_off && Get<int32_t>(cat + kCatFilter) == 1 && !AnyCard(Filter1)) filter_off = true;
  if (!filter_off && Get<int32_t>(cat + kCatFilter) == 3 && Ptr(cat + kCatCards + 8) == Ptr(cat + kCatCards))
    filter_off = true;
  if (filter_off) {
    Set<int32_t>(cat + kCatFilter, 0);
    Set<int32_t>(cat + kCatFocus, -1);
  }

  for (uint64_t p = Ptr(cat + kCatCards); p != cards_end; p += 8) {
    const uint64_t card = Ptr(p);
    if (Get<int32_t>(cat + kCatFilter) == 2 && !Filter2(card)) continue;
    if (Get<int32_t>(cat + kCatFilter) == 1 && !Filter1(card)) continue;
    if (!(g_helpers_source ? Visible(card) : CallBool(0x94cadc, Regs{card}))) continue;
    if (Get<uint8_t>(cat + kCatSorted) && (g_helpers_source ? Locked(card) : CallBool(0x94b464, Regs{card}))) {
      if (use_locked) locked.Push(card);
      continue;
    }
    if (Get<int32_t>(cat + kCatKind) == 7 || !Get<uint8_t>(cat + kCatSorted)) {
      unlocked.Push(card);
      continue;
    }
    if (Get<uint8_t>(card + kCardTaken)) continue;
    const int32_t state = Get<int32_t>(card + kCardState);
    if (use_early && (state == 5 || state == 6)) early_access.Push(card);
    else if (use_limited && (state == 4 || state == 1)) limited_time.Push(card);
    else if (use_unviewed && state == 3) new_unviewed.Push(card);
    else if (use_new && state == 2) new_items.Push(card);
    else unlocked.Push(card);
  }

  // The "most popular" page (kind 7) drops the recommendations and sorts by 0x99d184 (the larger 0x94df3c first);
  // a category that is not split drops them too; a kind 5 page sorts its cards with 0x9a2fcc.
  if (Get<int32_t>(cat + kCatKind) == 7) {
    recommended.Clear();
    if (g_helpers_source) {
      SortCardsSource(unlocked, MorePopular);
      SortCardsSource(locked, MorePopular);
    } else {
      SortCards(unlocked, 0x9a2cf0, 0x99d184);
      SortCards(locked, 0x9a2cf0, 0x99d184);
    }
  } else if (!Get<uint8_t>(cat + kCatSorted)) {
    recommended.Clear();
  }
  if (Get<int32_t>(cat + kCatKind) == 5) {
    if (g_helpers_source) SortCardsSource(unlocked, PackBefore);
    else SortCards(unlocked, 0x9a2fcc, 0);
  }

  Set<uint64_t>(cat + kCatDisplay + 8, Ptr(cat + kCatDisplay));  // the display list is emptied
  int32_t max_size = -1;
  if (Get<int32_t>(cat + kCatKind) == 7) max_size = MostPopularMax();
  int32_t appended = 0;

  const auto Use = [&](GameVec& list, uint64_t name_slot) {
    order.Push(list.at());
    if (g_helpers_source) appends.Push(AppendReversed(cat, SlotId(name_slot)) ? 1 : 0);
    else appends.Push(static_cast<uint8_t>(Call0(0x99ee7c, Regs{cat, Ptr(At(name_slot))}) & 1));
  };
  if (!Ptr(cat + kCatOrder)) {
    const bool recommended_first = Get<uint8_t>(cat + kCatRecFirst) != 0;
    if (recommended_first) Use(recommended, kListRecommended);
    Use(unlocked, kListUnlocked);
    Use(new_items, kListNewItems);
    Use(new_unviewed, kListNewUnviewed);
    Use(early_access, kListEarlyAccess);
    Use(limited_time, kListLimitedTime);
    if (!Get<uint8_t>(cat + kCatRecFirst)) Use(recommended, kListRecommended);
    Use(locked, kListLocked);
  } else {
    for (uint64_t p = names.begin; p != names.end; p += 8) {
      const uint64_t name = Ptr(p);
      if (name == SlotId(kListRecommended)) Use(recommended, kListRecommended);
      else if (name == SlotId(kListUnlocked)) Use(unlocked, kListUnlocked);
      else if (name == SlotId(kListNewItems)) Use(new_items, kListNewItems);
      else if (name == SlotId(kListNewUnviewed)) Use(new_unviewed, kListNewUnviewed);
      else if (name == SlotId(kListEarlyAccess)) Use(early_access, kListEarlyAccess);
      else if (name == SlotId(kListLimitedTime)) Use(limited_time, kListLimitedTime);
      else if (name == SlotId(kListLocked)) Use(locked, kListLocked);
    }
  }
  for (int32_t i = 0, n = order.count(); i < n; ++i) {
    const uint64_t list = Ptr(order.begin + 8 * static_cast<uint64_t>(i));
    const uint8_t reversed = Get<uint8_t>(appends.begin + static_cast<uint64_t>(i));
    if (g_helpers_source) AppendList(cat, *reinterpret_cast<const GameVec*>(list), appended, max_size, reversed & 1);
    else CallHooked(0x99f020, Regs{cat, list, Addr(&appended), Addr(&max_size), reversed});
  }

  // Grouping: a card whose group size (0x94dcf4) equals the page size is moved in front of the cards before it when
  // those do not fill a page; when they do fill one (two or more), their row marks are cleared.
  const uint64_t not_front = Get<uint8_t>(cat + kCatFlagC8) ? (Get<int32_t>(cat + kCatKind) != 0 ? 1 : 0) : 1;
  const int32_t shown_cards = static_cast<int32_t>((Ptr(cat + kCatDisplay + 8) - Ptr(cat + kCatDisplay)) >> 3);
  int32_t run = 0;  // cards since the last one of page size
  for (int32_t i = 0; i < shown_cards; ++i) {
    const uint64_t card = Ptr(Ptr(cat + kCatDisplay) + 8 * static_cast<uint64_t>(i));
    const int32_t group = g_helpers_source
        ? GroupSize(card, not_front != 0, Ptr(card + kCardGroupKey) != 0)
        : static_cast<int32_t>(Call0(0x94dcf4, Regs{card, not_front, Ptr(card + kCardGroupKey) != 0 ? 1ull : 0ull}));
    if (group != per_page) {
      ++run;
      continue;
    }
    if (run >= 1 && run < per_page) {
      for (int32_t k = 0; k < run; ++k) {  // the card moves back past the run, one place at a time
        const uint64_t slot = Ptr(cat + kCatDisplay) + 8 * static_cast<uint64_t>(i - k);
        Set<uint64_t>(slot, Ptr(slot - 8));
        Set<uint64_t>(Ptr(cat + kCatDisplay) + 8 * static_cast<uint64_t>(i - k) - 8, card);
      }
      continue;  // the run goes on
    }
    if (per_page > 1 && run > 1) {
      const int32_t marked =
          static_cast<uint32_t>(per_page - 2) < static_cast<uint32_t>(run - 2) ? per_page : run;
      const uint64_t display = Ptr(cat + kCatDisplay);
      for (int32_t k = 1; k < marked; ++k)
        Set<uint8_t>(Ptr(display + 8 * static_cast<uint64_t>(i - k)) + kCardRowMark, 0);
    }
    run = 0;
  }

  if (Ptr(shown + 0x40) == cat) CallHooked(0x99f3a8, Regs{cat, shown});  // the focus for the category on screen
  if (Get<int32_t>(cat + kCatFocus) != -1) return;
  // Nothing chose a card to start on.
  if (!Get<uint8_t>(cat + kCatFocusFirst)) {
    const uint32_t filter = Get<uint32_t>(cat + kCatFilter);
    if (filter == 2 || filter == 3) {
      Set<int32_t>(cat + kCatFocus, 0);
    } else if (filter <= 1) {  // the last card before the limited-time, recommended and locked ones... minus one
      const int32_t last = unlocked.count() + new_items.count() + new_unviewed.count() + early_access.count() +
                           limited_time.count() - 1;
      Set<int32_t>(cat + kCatFocus, last < 0 ? 0 : last);
    }
    if (!Get<uint8_t>(cat + kCatRecFirst) && Get<uint8_t>(cat + kCatSorted)) return;
  }
  Set<int32_t>(cat + kCatFocus, 0);
}

// ---- mode, state log, hooks ------------------------------------------------------------------------------------------

bool g_source = true;  // ARC_SRC_STORE (default on; 0 the game's own)
bool g_log = false;    // ARC_SRC_STORE_LOG=1

const char* CatName(uint64_t cat) {
  if (!cat) return "-";
  const uint64_t s = Call0(kIdText, Regs{cat + kCatName});
  return s ? reinterpret_cast<const char*>(s) : "?";
}

// The store's state after a call, as names and numbers that two runs can share (no addresses).
void LogStore(const char* what, uint64_t store, uint64_t extra) {
  if (!g_log || !store) return;
  const uint64_t cur = Ptr(store + kCurrent);
  Log("[store-src] %s %s (%llx): current %s cards %d focus %d kind %d page %d wanted %s; fields 158=%d 190=%s 198=%d "
      "1a0=%08x 1a3=%u 2c8=%d 2e8=%s 2f8=%d 31c=%d flags 329..338=%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x"
      "%02x%02x%02x%02x\n",
      g_source ? "src" : "game", what, static_cast<unsigned long long>(extra), CatName(cur), cur ? Cards(cur) : -1,
      cur ? Get<int32_t>(cur + kCatFocus) : -2, cur ? Get<int32_t>(cur + kCatKind) : -1,
      Get<int32_t>(store + kPageKind),
      Ptr(store + kWanted) == EmptyId() ? "(none)" : reinterpret_cast<const char*>(Call0(kIdText, Regs{store + kWanted})),
      Get<int32_t>(store + 0x158), CatName(Ptr(store + 0x190)), Get<int32_t>(store + 0x198),
      Get<uint32_t>(store + 0x1a0), Get<uint8_t>(store + 0x1a3), Ptr(store + kFirstVisibles) ? 1 : 0,
      CatName(Ptr(store + 0x2e8)), Get<int32_t>(store + 0x2f8), Get<int32_t>(store + 0x31c),
      Get<uint8_t>(store + 0x329), Get<uint8_t>(store + 0x32a), Get<uint8_t>(store + 0x32b),
      Get<uint8_t>(store + 0x32c), Get<uint8_t>(store + 0x32d), Get<uint8_t>(store + 0x32e),
      Get<uint8_t>(store + 0x32f), Get<uint8_t>(store + 0x330), Get<uint8_t>(store + 0x331),
      Get<uint8_t>(store + 0x332), Get<uint8_t>(store + 0x333), Get<uint8_t>(store + 0x334),
      Get<uint8_t>(store + 0x335), Get<uint8_t>(store + 0x336), Get<uint8_t>(store + 0x337),
      Get<uint8_t>(store + 0x338));
}

void LogMenu(const char* what, uint64_t menu) {
  if (!g_log || !menu) return;
  const uint64_t b = Ptr(menu + kMenuIdsBegin), e = Ptr(menu + kMenuIdsEnd);
  uint64_t sum = 0;
  for (uint64_t p = b; p && p < e && p < b + 4 * 4096; p += 4) sum = sum * 31 + static_cast<uint32_t>(Get<int32_t>(p));
  Log("[store-src] %s %s: category %s, page ids %ld (hash %llx), showing %d, 358=%d 35c=%d\n",
      g_source ? "src" : "game", what, CatName(Ptr(menu + kMenuCategory)), static_cast<long>((e - b) / 4),
      static_cast<unsigned long long>(sum), Get<uint8_t>(menu + kMenuShowing), Get<int32_t>(menu + 0x358),
      Get<int32_t>(menu + 0x35c));
}

void OpenHook(Hooked& h) {
  const uint64_t store = h.X(0);
  g_all_on = false;  // the store opens on its own page, not All
  if (g_source) Open(store);
  else h.Original();
  LogStore("Open", store, 0);
}

void ReloadHook(Hooked& h) {
  const uint64_t store = h.X(0);
  const uint64_t from = h.X(30) - Base();  // the call's return address in the library: who asked for the reload
  if (g_source) Reload(store);
  else h.Original();
  LogStore("Reload", store, from);
}

void SelectHook(Hooked& h) {
  const uint64_t store = h.X(0);
  if (g_source) SelectCategory(store);
  else h.Original();
  LogStore("Select", store, 0);
}

void ShowHook(Hooked& h) {
  const uint64_t store = h.X(0), cat = h.X(1);
  const uint32_t a = static_cast<uint32_t>(h.X(2)), b = static_cast<uint32_t>(h.X(3));
  uint64_t r;
  if (g_source) {
    r = ShowCategory(store, cat, a, b);
    h.SetX(0, r);
  } else {
    h.Original();
    r = h.X(0) & 1;
  }
  LogStore("Show", store, (static_cast<uint64_t>(a & 1) << 2) | (static_cast<uint64_t>(b & 1) << 1) | (r & 1));
}

void OpenPageHook(Hooked& h) {
  const uint64_t menu = h.X(0), store = h.X(1), category = h.X(2);
  if (g_source) OpenPage(menu, store, category);
  else h.Original();
  LogMenu("OpenPage", menu);
}

void SizeHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  const uint64_t before = Ptr(menu + 8);
  if (g_source) Size(menu);
  else h.Original();
  LogMenu("Size", menu);
  if (g_log) Log("[store-src] %s Size: +8 grew by %lld\n", g_source ? "src" : "game",
                 static_cast<long long>(Ptr(menu + 8) - before));
}

// ---- the item parser and the display builder: hooks and their log lines ----------------------------------------------

uint64_t Mix(uint64_t h, uint64_t v) {  // FNV-1a over the value's eight bytes
  for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xff)) * 0x100000001b3ull;
  return h;
}
uint64_t MixText(uint64_t h, uint64_t game_string) {
  const uint64_t b = StrBegin(game_string), e = StrEnd(game_string);
  if (!b || e < b || e - b > 4096 || !Readable(b, static_cast<size_t>(e - b))) return Mix(h, 0xbad);
  for (uint64_t p = b; p != e; ++p) h = (h ^ Ref<uint8_t>(p)) * 0x100000001b3ull;
  return Mix(h, e - b);
}

long g_items_parsed = 0;

// One parsed entry, as numbers two runs can share: what the parser left in the item.
void LogItem(uint64_t item, uint64_t el, bool apply, bool all, uint64_t result) {
  // Which optional children the entry has, so a run shows whether the Rebate and VisibilityRequirements parts ran.
  const int rebate = Call0(kXmlChild, Regs{el, At(text::kRebate)}) ? 1 : 0;
  const int visibility = Call0(kXmlChild, Regs{el, At(text::kVisibilityRequirements)}) ? 1 : 0;
  // The rebate component the parser left (0x180 bytes), pointers made comparable: 0 when the item has none.
  uint64_t rebate_data = 0;
  if (rebate) {
    RebateTypeGuard();
    if (const uint64_t component = CallHookedAt(Method(item, 0x18), Regs{item, At(kItemRebateType)}).x0) {
      rebate_data = 0xcbf29ce484222325ull;
      for (uint64_t p = component; p < component + 0x180; p += 8) {
        uint64_t v = Ptr(p);
        if (v == p + 9 && p + 0x18 <= component + 0x180) {
          // A short text kept inside its own three words: only its length and characters count. The bytes after
          // them (and the unused third word) are whatever the stack held, and differ from call to call.
          const uint8_t length = Get<uint8_t>(p + 8);
          rebate_data = Mix(rebate_data, 2);
          rebate_data = Mix(rebate_data, length);
          for (uint8_t k = 0; k < length && k < 15; ++k) rebate_data = Mix(rebate_data, Get<uint8_t>(p + 9 + k));
          p += 0x10;
          continue;
        }
        if (v >= Base() && v < Base() + 0x2000000) v -= Base();
        else if (v > 0x100000000ull && v < 0x800000000000ull) v = 1;  // a heap pointer
        rebate_data = Mix(rebate_data, v);
        if (SettingLong("ARC_TEST_STORE_REBATE_DUMP", -1) == g_items_parsed)
          Log("[store-src] %s RebateDump +%llx: %016llx\n", g_source ? "src" : "game",
              static_cast<unsigned long long>(p - component), static_cast<unsigned long long>(v));
      }
    }
  }
  uint64_t texts = 0xcbf29ce484222325ull;
  for (uint64_t s : {kItemButtonText, kItemUnlocksInText, kItemUnlockFormula, kItemBannerText, kItemLimitedStart})
    texts = MixText(texts, item + s);
  Log("[store-src] %s Item %ld (apply %d all %d) -> %d: type %d focus %d flags %02x%02x%02x%02x%02x colour %08x "
      "dates %lld %lld %lld duration %lld texts %016llx rebate %d visibility %d rebate-data %016llx\n",
      g_source ? "src" : "game", g_items_parsed, apply ? 1 : 0, all ? 1 : 0, static_cast<int>(result),
      result ? Get<int32_t>(item + kItemType) : -1, Get<int32_t>(item + kItemFocus), Get<uint8_t>(item + 0xf4),
      Get<uint8_t>(item + 0xf5), result ? Get<uint8_t>(item + 0xf6) : 0, result ? Get<uint8_t>(item + 0xf7) : 0,
      result ? Get<uint8_t>(item + 0xf8) : 0, Get<uint32_t>(item + kItemButtonColour),
      static_cast<long long>(Get<int64_t>(item + kItemLimitedEnd)),
      static_cast<long long>(Get<int64_t>(item + kItemUnlocksInDate)),
      static_cast<long long>(Get<int64_t>(item + kItemBannerEnd)),
      static_cast<long long>(Get<int64_t>(item + kItemLimitedDuration)), static_cast<unsigned long long>(texts),
      rebate, visibility, static_cast<unsigned long long>(rebate_data));
}

void ParseItemHook(Hooked& h) {
  const uint64_t item = h.X(0), el = h.X(1);
  const bool apply = (h.X(2) & 1) != 0, all = (h.X(3) & 1) != 0;
  uint64_t result;
  if (g_source) {
    result = ParseItem(item, el, apply, all) ? 1 : 0;
    h.SetX(0, result);
  } else {
    h.Original();
    result = h.X(0) & 1;
  }
  ++g_items_parsed;
  if (g_log) LogItem(item, el, apply, all, result);
}

// Why a card is "new" (state 2 or 3): the game keeps a list of things first seen in the last 7 days (singleton
// 0x1ae47f8: a tree at +0x10, root +0x20; a node has right +0, left +8, key id +0x20 and sort +0x24, the time it
// was added +0x28, two flags +0x30 and +0x31). 0xf3fb30 adds a thing with the time of that moment, and the card
// makers ask 0xf3f8dc / 0xf3faec. On the front page this logs the list's size, the things added in the last ten
// minutes (id.sort:age in seconds) and each card's thing and state, so a run with a card in another state shows
// whether the list differed. The line holds ages, so it is left out when two runs are compared.
void WalkNewList(uint64_t node, int64_t now, int depth, int& count, std::string& recent) {
  if (!node || depth > 64 || count > 100000) return;
  WalkNewList(Ptr(node + 8), now, depth + 1, count, recent);
  ++count;
  const int64_t age = now - Get<int64_t>(node + 0x28);
  if (age < 600) {
    char one[64];
    std::snprintf(one, sizeof one, " %u.%d:%lld/%x%x", Get<uint32_t>(node + 0x20), Get<int32_t>(node + 0x24),
                  static_cast<long long>(age), Get<uint8_t>(node + 0x30), Get<uint8_t>(node + 0x31));
    recent += one;
  }
  WalkNewList(Ptr(node), now, depth + 1, count, recent);
}

// A thing's place on the list: seconds since it was added and its two flags as one number (age * 100 + flags), or
// -1 when it is not there.
int64_t NewListAge(uint64_t node, uint32_t id, int32_t sort, int64_t now, int depth) {
  if (!node || depth > 64) return -1;
  if (Get<uint32_t>(node + 0x20) == id && Get<int32_t>(node + 0x24) == sort)
    return (now - Get<int64_t>(node + 0x28)) * 100 + Get<uint8_t>(node + 0x30) * 10 + Get<uint8_t>(node + 0x31);
  const int64_t left = NewListAge(Ptr(node + 8), id, sort, now, depth + 1);
  return left >= 0 ? left : NewListAge(Ptr(node), id, sort, now, depth + 1);
}

void LogNewList(uint64_t cat) {
  if (!FrontPage(cat)) return;
  const uint64_t list = Ptr(At(0x1ae47f8));
  const uint64_t clock = CallHooked(0xdf9c44, Regs{}).x0;
  const int64_t now = static_cast<int64_t>(CallHookedAt(Method(clock, 0x108), Regs{clock, 1}).x0);
  int count = 0;
  std::string recent, cards;
  if (list) WalkNewList(Ptr(list + 0x20), now, 0, count, recent);
  for (uint64_t p = Ptr(cat + kCatCards), e = Ptr(cat + kCatCards + 8); p && p < e; p += 8) {
    const uint64_t card = Ptr(p);
    const int32_t type = CardType(card);
    const uint64_t thing = CardThing(card);
    char one[96];
    if (type >= 0 && type <= 2 && thing) {
      const uint32_t id = Get<uint32_t>(thing + 0x48);
      const int32_t sort = static_cast<int32_t>(CallHookedAt(Method(thing, 0x48), Regs{thing}).x0);
      const int64_t age = list ? NewListAge(Ptr(list + 0x20), id, sort, now, 0) : -1;
      // id.sort=state, then (seconds on the list / the two flags), or (-) when not on it
      if (age >= 0)
        std::snprintf(one, sizeof one, " t%d %u.%d=%d(%llds/%02lld)", type, id, sort, Get<int32_t>(card + kCardState),
                      static_cast<long long>(age / 100), static_cast<long long>(age % 100));
      else std::snprintf(one, sizeof one, " t%d %u.%d=%d(-)", type, id, sort, Get<int32_t>(card + kCardState));
    } else std::snprintf(one, sizeof one, " t%d =%d", type, Get<int32_t>(card + kCardState));
    cards += one;
  }
  Log("[store-src] %s NewList: %d things, added in the last 600 s:%s; front page cards:%s\n",
      g_source ? "src" : "game", count, recent.empty() ? " none" : recent.c_str(), cards.c_str());
}

void LogHelperTypes() {
  if (!g_source || !g_helpers_source) return;
  static const char* const kNames[kHelpCount] = {"canbuy", "visible", "filter1", "filter2", "popularity"};
  std::string all;
  for (int h = 0; h < kHelpCount; ++h) {
    all += std::string(" ") + kNames[h] + ":";
    for (int t = 0; t < 14; ++t)
      if (g_helper_types[h][t]) all += " " + std::to_string(t) + "x" + std::to_string(g_helper_types[h][t]);
  }
  Log("[store-src] src HelperTypes (type x times, so far):%s\n", all.c_str());
}

// The display list after the builder, before store.cpp sorts or filters it: each card as its place in the category's
// own card list (-1: not one of them), so two runs compare without addresses.
void LogDisplay(uint64_t cat, int32_t per_page) {
  if (!g_log || !cat) return;
  std::unordered_map<uint64_t, int> place;
  std::string detail;
  uint64_t marks = 0xcbf29ce484222325ull;
  int n = 0;
  for (uint64_t p = Ptr(cat + kCatCards), e = Ptr(cat + kCatCards + 8); p && p < e && n < 100000; p += 8, ++n) {
    const uint64_t card = Ptr(p);
    place.emplace(card, n);
    marks = Mix(marks, (static_cast<uint64_t>(Get<uint8_t>(card + 0x130)) << 16) |
                           (static_cast<uint64_t>(Get<uint8_t>(card + kCardTaken)) << 8) |
                           Get<uint8_t>(card + kCardRowMark));
    marks = Mix(marks, static_cast<uint32_t>(Get<int32_t>(card + kCardState)));
    if (n < 16) {  // the first cards in full: bytes +0x130, +0x131, +0x132 and the state
      char one[32];
      std::snprintf(one, sizeof one, "%s%x%x%x/%d", n ? " " : "", Get<uint8_t>(card + 0x130),
                    Get<uint8_t>(card + kCardTaken), Get<uint8_t>(card + kCardRowMark),
                    Get<int32_t>(card + kCardState));
      detail += one;
    }
  }
  uint64_t order = 0xcbf29ce484222325ull;
  std::string first;
  int shown = 0;
  for (uint64_t p = Ptr(cat + kCatDisplay), e = Ptr(cat + kCatDisplay + 8); p && p < e && shown < 100000;
       p += 8, ++shown) {
    const auto it = place.find(Ptr(p));
    const int at = it == place.end() ? -1 : it->second;
    order = Mix(order, static_cast<uint64_t>(static_cast<int64_t>(at)));
    if (shown < 24) first += (shown ? " " : "") + std::to_string(at);
  }
  Log("[store-src] %s Display: category %s per page %d: %d of %d cards, order %016llx (%s), card marks %016llx (%s), "
      "focus %d filter %d kind %d split %d recommended-first %d order-text %d\n",
      g_source ? "src" : "game", CatName(cat), per_page, shown, n, static_cast<unsigned long long>(order),
      first.c_str(), static_cast<unsigned long long>(marks), detail.c_str(), Get<int32_t>(cat + kCatFocus),
      Get<int32_t>(cat + kCatFilter), Get<int32_t>(cat + kCatKind), Get<uint8_t>(cat + kCatSorted),
      Get<uint8_t>(cat + kCatRecFirst), Ptr(cat + kCatOrder) ? 1 : 0);
  LogNewList(cat);
  LogHelperTypes();
}

// TEST ONLY (ARC_TEST_STORE_DISPLAY): category fields set just before the display builder runs and put back after
// its result is logged, the same for the game's builder and the source one, so the paths real data never takes
// (a filter, an order text, the most-popular kind, recommended first) can be compared. The setting is a comma list of
// CATEGORY.FIELD=VALUE with FIELD one of filter, kind, recfirst (numbers), order (list names joined by +) or
// cards (cards=0: the category has no cards while the builder runs).
struct DisplayForce {
  std::string category, field, value;
};
std::vector<DisplayForce> g_display_force;

void ReadDisplayForce() {
  const char* v = Setting("ARC_TEST_STORE_DISPLAY");
  if (!v || !*v) return;
  std::string all(v);
  size_t at = 0;
  while (at <= all.size()) {
    size_t end = all.find(',', at);
    if (end == std::string::npos) end = all.size();
    const std::string one = all.substr(at, end - at);
    const size_t dot = one.find('.'), eq = one.find('=');
    if (dot != std::string::npos && eq != std::string::npos && dot < eq) {
      DisplayForce f{one.substr(0, dot), one.substr(dot + 1, eq - dot - 1), one.substr(eq + 1)};
      if (f.field == "order")
        for (char& c : f.value)
          if (c == '+') c = '|';
      g_display_force.push_back(f);
    }
    at = end + 1;
  }
  Log("[store-src] TEST: display fields forced: %s (%d entries)\n", v, static_cast<int>(g_display_force.size()));
}

struct DisplaySaved {
  int32_t filter, kind;
  uint8_t rec_first;
  uint64_t order;
  uint64_t cards_end;
  bool any = false;
};

DisplaySaved ForceDisplay(uint64_t cat) {
  DisplaySaved was{Get<int32_t>(cat + kCatFilter), Get<int32_t>(cat + kCatKind), Get<uint8_t>(cat + kCatRecFirst),
                   Ptr(cat + kCatOrder), Ptr(cat + kCatCards + 8)};
  if (g_display_force.empty()) return was;
  const std::string name = CatName(cat);
  for (const DisplayForce& f : g_display_force) {
    if (f.category != name) continue;
    was.any = true;
    if (f.field == "filter") Set<int32_t>(cat + kCatFilter, std::atoi(f.value.c_str()));
    else if (f.field == "kind") Set<int32_t>(cat + kCatKind, std::atoi(f.value.c_str()));
    else if (f.field == "recfirst") Set<uint8_t>(cat + kCatRecFirst, static_cast<uint8_t>(std::atoi(f.value.c_str())));
    else if (f.field == "cards") Set<uint64_t>(cat + kCatCards + 8, Ptr(cat + kCatCards));  // cards=0: no cards
    else if (f.field == "order") {
      TempString text(f.value.c_str());
      Set<uint64_t>(cat + kCatOrder, Call0(kIdOf, Regs{text.at()}));
    }
  }
  return was;
}

void UnforceDisplay(uint64_t cat, const DisplaySaved& was) {
  if (!was.any) return;
  Set<int32_t>(cat + kCatFilter, was.filter);
  Set<int32_t>(cat + kCatKind, was.kind);
  Set<uint8_t>(cat + kCatRecFirst, was.rec_first);
  Set<uint64_t>(cat + kCatOrder, was.order);
  Set<uint64_t>(cat + kCatCards + 8, was.cards_end);
}

// ---- the menu's own methods: what the scrolling list asks the menu for ------------------------------------------------
// CustomStoreMenus' methods 37 to 54 (vtable 0x1a08098). The list (0x1281854) asks the menu for the element of card
// `index` to show in pool slot `slot`; the menu builds the right component in the slot's own bytes, gives the buttons
// on it their ids (slot + a base per kind of button: the press handler 0x8f6494 reads them back) and returns the
// card's width through `out`. ARC_SRC_STORE_CARDS: default on (with ARC_SRC_STORE); 0 the game's own.
bool g_cards_source = true;

constexpr uint64_t kMenuSlotEntry = 0x378;   // while a card is built: its slot's entry (the pictures it queues go there)
constexpr uint64_t kMenuRowY = 0x364;        // three ints: where the three buttons of a grid row sit (0x364, 0x368, 0x36c)
constexpr uint64_t kCsScale = 0x50;          // float: the width of the card just built (halved or quartered for some)
constexpr uint64_t kCardSizes = card::kSizes, kCardSold = card::kSold;
constexpr Single kSaleTimes{0x1adfb90, 0x1b0, 0x105a424};
// Button id bases. The id of a button is the base plus the pool slot (a grid button: base + 3 * slot).
constexpr int32_t kIdCard = 0x13a8, kIdInfo = 0x1792, kIdInfoOffered = 0x1b7b, kIdExtra = 0x42fa, kIdSecond = 0x46e3,
                  kIdPack = 0x4acc, kIdLink = 0x86a2, kIdGrid = 0xa959, kIdPlain = 8;
// The price tab of a grid card of the rows, plus its pool slot (the new store's own; no game button sends these).
constexpr int32_t kIdRowBuy = 0xb400;

uint64_t CardOf(uint64_t menu, int32_t index) {  // 0x94e6e4: the page's card number `index`
  return Call0(0x94e6e4, Regs{Ptr(menu + kMenuContent), static_cast<uint32_t>(index)});
}
// A component for a pool slot: built by the menu's method `method` while +0x378 names the slot's entry.
uint64_t SlotComponent(uint64_t menu, uint64_t method, int32_t index, int32_t slot) {
  Set<uint64_t>(menu + kMenuSlotEntry,
                Ptr(Ptr(menu + kMenuCards) + kCsEntries) + static_cast<int64_t>(slot) * 0x18);
  const uint64_t e = CallHookedAt(Ptr(Ptr(menu) + method),
                                  Regs{menu, Ptr(Ptr(menu + kMenuRoot) + 0x78), static_cast<uint32_t>(index)}).x0;
  Set<uint64_t>(menu + kMenuSlotEntry, 0);
  return e;
}
void SetId(uint64_t e, int32_t id) { Set<uint64_t>(e + 0x90, static_cast<uint64_t>(static_cast<int64_t>(id))); }
bool Offered(uint64_t menu, uint64_t a, uint64_t b, int32_t n) {  // the provider's method +0x50
  const uint64_t p = Ptr(menu + 0x28);
  return (CallHookedAt(Ptr(Ptr(p) + 0x50), Regs{p, a, b, static_cast<uint32_t>(n)}).x0 & 1) != 0;
}
// The buy button: one of two elements of the component carries the id, by whether the provider offers part 9.
void InfoId(uint64_t menu, int page, int32_t index, int32_t slot, int offered, int usual) {
  if (Offered(menu, 9, static_cast<uint64_t>(page), index)) SetId(PageElement(menu, page, offered), slot + kIdInfoOffered);
  else SetId(PageElement(menu, page, usual), slot + kIdInfo);
}
void CardWidth(uint64_t menu, uint64_t out, int32_t width, float scale) {
  Set<int32_t>(out, width);
  Set<float>(Ptr(menu + kMenuCards) + kCsScale, scale);
}
// The card's own background colour (0x94e148 reads "colour" of menus / background in its data; -1 for none).
void BackColour(uint64_t menu, int page, int32_t index) {
  const int64_t colour = static_cast<int64_t>(Call0(0x94e148, Regs{CardOf(menu, index)}));
  if (colour < 0) return;
  const uint64_t e = PageElement(menu, page, 1);
  CallHookedAt(Ptr(Ptr(e) + 0x80), Regs{e, static_cast<uint64_t>(colour) & 0xffffffff});
}
void FreeGameString(uint64_t s) {
  const uint64_t p = Ptr(s);
  if (p != s + 9 && p && static_cast<int64_t>(Ptr(s + 0x10) - p) >= 2) Call(kOperatorDeleteArr, Regs{p});
}

// 0xc058e8: ask for the pictures of what the card sells (0x7e513c with the page provider and two numbers that go by
// the card's size class and the page).
void RequestPictures(uint64_t menu, uint64_t card, int32_t index) {
  if (!card) return;
  const uint64_t sold = Ptr(card + kCardSold);
  if (!sold) return;
  uint64_t a = 0xc, b = 0;
  bool usual = true;
  if (const uint64_t sizes = Ptr(card + kCardSizes)) {
    if (const uint64_t size = Call0(0x945964, Regs{sizes, 0, 0})) {
      const int32_t cls = Get<int32_t>(size + 0x20);
      if (cls == 2) {
        a = 7, b = 0xc, usual = false;
      } else if (cls != 0) {
        a = 0, b = 0, usual = false;
      }
    }
  }
  if (usual) b = FrontPage(Ptr(menu + kMenuCategory)) ? 5 : 10;
  if (!Get<uint8_t>(sold + 0xd0)) return;
  alignas(8) uint8_t small[0x18] = {}, big[0x80] = {};
  const uint64_t s = Addr(small), g = Addr(big);
  CallHooked(0xe1c6f0, Regs{s, sold + 0x70});
  CallHooked(0x8b90cc, Regs{g, sold + 0xd8});
  if (CallBool(0x7e6398, Regs{g})) CallHooked(0x7e6b28, Regs{g, s});
  CallHooked(0x7e513c, Regs{g, Ptr(menu + kMenuProvider), a, b, static_cast<uint32_t>(index)});
  FreeGameString(g + 0x60);
  FreeGameString(g + 0x48);
  FreeGameString(g + 0x30);
  FreeGameString(g + 0x18);
  CallHooked(0x8b8e80, Regs{g});
  CallHooked(0xfdfd3c, Regs{s});
}

// 0xc05a94: the banner over a card, or 0: limited time (component 13) for card state 4, early access (component 14)
// when 0x94b658 says so (none in state 6), else the plain banner (component 12) for states 1 to 3, a card already
// in a list (+0x131), or a card with banner text. Centred over the card's width at height y.
uint64_t Banner(uint64_t menu, int32_t index, uint64_t card, int32_t width, int32_t y, int32_t* banner_w = nullptr,
                int32_t* banner_page = nullptr) {
  const int32_t state = Get<int32_t>(card + kCardState);
  uint64_t method = 0xb0;
  int page = 0xc;
  if (state == 4) {
    method = 0xb8, page = 0xd;
  } else if (CallBool(0x94b658, Regs{card})) {
    if (state == 6) return 0;
    method = 0xc0, page = 0xe;
  } else if (static_cast<uint32_t>(state - 1) > 2 && !Get<uint8_t>(card + kCardTaken)) {
    if (CallBool(0x94b6f0, Regs{card}) || StrEmpty(card + 0x48)) {
      if (!CallBool(0x94b6f0, Regs{card})) return 0;
      if (StrEmpty(card + 0x30)) return 0;
    }
  }
  const uint64_t banner = CallHookedAt(Ptr(Ptr(menu) + method),
                                       Regs{menu, Ptr(Ptr(menu + kMenuRoot) + 0x78), static_cast<uint32_t>(index)}).x0;
  const int32_t w = ElementW(PageElement(menu, page, 4));
  if (banner_w) *banner_w = w;
  if (banner_page) *banner_page = page;
  CallHooked(kSetPosition,
             Regs{banner}.S(0, static_cast<float>(width - w) * 0.5f).S(1, static_cast<float>(y)).S(2, 0.0f));
  return banner;
}

// The grid page's tags: the game's banner kept (its countdown is updated by the menu every frame) but restyled as a
// flat tag in the mockup's colours. The banner component (page 12, LimitedTimeWithCountdown; 13 LimitedTime and
// 14 EarlyAccess are the same frame) is a dark base rect (element 4, 311 x 69), a strip under it (3) and two corner
// pictures (1, 2) that round its bottom, and a lighter inset (8, with 5 to 7 its bottom); the words are elements
// 9 and 10 (two lines: Limited Time! and the countdown, card state 1) or 11 (one centred line: New!, state 2, or
// Recommended). Seen in run tight1 (the element sizes and positions logged per banner). Everything but the base is
// hidden; the base is recoloured and shrunk around the words with a margin.
struct TagBox {
  float x = 0, y = 0, w = 0, h = 0;  // in the banner's own pixels (before its scale)
  bool corner = false;               // New!: the card's top-left corner, as the mockup's .new
};
TagBox TagStyle(uint64_t menu, uint64_t banner, int32_t page, int32_t state, int32_t index) {
  TagBox box;
  const auto element = [&](int k) { return PageElement(menu, page, k); };
  const uint64_t base = element(4);
  if (!base) return box;
  const auto hide = [&](int k) {
    if (const uint64_t e = element(k)) Set<uint8_t>(e + 0xcd, 0), CallHooked(kSetVisible, Regs{e, 0});
  };
  std::vector<int> words;
  if (page == 12) {
    for (int k : {1, 2, 3, 5, 6, 7, 8}) hide(k);
    if (state == 1) words = {9, 10};
    else words = {11};
  } else {
    for (int k : {1, 2, 3, 5}) hide(k);
    words = page == 14 ? std::vector<int>{6, 7} : std::vector<int>{6};
  }
  // Colours: Limited Time orange with white words, New! yellow with dark words, early access purple, others blue.
  uint32_t colour = 0x3d6fb0ff, ink = 0;
  if (page == 13 || (page == 12 && state == 1)) colour = 0xe25822ff;
  else if (page == 14) colour = 0x8a4fd0ff;
  else if (state == 2) colour = 0xffd640ff, ink = 0x111111ffu;
  // A banner's word element is placed by its bottom edge (run tight2: a box from the elements' y down missed the
  // first line; New! at y 45, 23 high, is centred in the 69-pixel base when it spans 22 to 45).
  int32_t x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
  for (int k : words) {
    const uint64_t t = element(k);
    if (!t) continue;
    x0 = std::min(x0, ElementX(t)), y0 = std::min(y0, ElementY(t) - ElementH(t));
    x1 = std::max(x1, ElementX(t) + ElementW(t)), y1 = std::max(y1, ElementY(t));
    if (ink) CallHookedAt(Ptr(Ptr(t) + 0x80), Regs{t, ink});
  }
  if (x1 < x0) return box;
  const float bw0 = static_cast<float>(ElementW(base)), bh0 = static_cast<float>(ElementH(base));
  const float mx = 14.0f, my = 5.0f;
  box.x = static_cast<float>(x0) - mx, box.y = static_cast<float>(y0) - my;
  box.w = static_cast<float>(x1 - x0) + 2.0f * mx, box.h = static_cast<float>(y1 - y0) + 2.0f * my;
  box.corner = page == 12 && state == 2;
  CallHookedAt(Ptr(Ptr(base) + 0x80), Regs{base, colour});
  CallHooked(0x13fb5b4, Regs{base}.S(0, box.w / bw0).S(1, box.h / bh0));
  CallHooked(kSetPosition, Regs{base}.S(0, box.x).S(1, box.y).S(2, 0.0f));
  if (g_log)
    Log("[store-src] Grid tag %d: page %d state %d colour %08x box %.0f,%.0f %.0fx%.0f\n", index, page, state, colour,
        box.x, box.y, box.w, box.h);
  return box;
}

// ---- what a card shows -----------------------------------------------------------------------------------------------
// Plain functions for the words and states of a store card, written from the routines the game's provider runs for
// its card component (page 10): StoreMenuResProvider text 0x950180 and sprite 0x951404, finish 0x9529dc / 0x952228.
// The new store's cards and pane use these; the game's own cards still go through the provider. The routines they
// read are named in store_card.h.

std::string StringOf(uint64_t s) {
  const uint64_t from = StrBegin(s), to = StrEnd(s);
  return to > from ? std::string(reinterpret_cast<const char*>(from), static_cast<size_t>(to - from)) : std::string();
}
// A line of the game's text table by key (the table's method +0x10), "" when it has none.
std::string GameText(uint64_t key) {
  const uint64_t texts = Call0(0x71cb3c, Regs{});
  const uint64_t chars = texts ? CallHookedAt(Method(texts, 0x10), Regs{texts, key, 0}).x0 : 0;
  return chars ? std::string(reinterpret_cast<const char*>(chars)) : std::string();
}

// The name (text element 9 of the card: 0x94c23c returns the characters, ended by a zero; the string it is handed
// is only its working space, left empty for a name it has as it is: run cards1).
std::string CardName(uint64_t card) {
  TempString s;
  const uint64_t chars = Call0(card::kName, Regs{card, s.at()});
  return chars ? std::string(reinterpret_cast<const char*>(chars)) : std::string();
}

// Locked as the provider's finish decides it: the card cannot be bought (0x94b464), or the town has sale times and
// the card is not for sale in this land at the current one (0x94b878).
bool CardLocked(uint64_t card) {
  if (CallBool(card::kLocked, Regs{card})) return true;
  if (!Call0(0x105d988, Regs{})) return false;
  const uint64_t now = Call0(0x113baec, Regs{Ptr(Singleton(kSaleTimes) + 0xd0)});
  return !CallBool(card::kOnSaleAt, Regs{card, now & 0xffffffff});
}

// Whether the card has a description to show (the finish hides element 12 otherwise): a description id (0x94e024),
// something it sells, a card already in a list, or a building that is held or has levels. A bundle (type 12) never.
bool CardHasDescription(uint64_t card) {
  if (Get<int32_t>(card + card::kType) == 12) return false;
  if (Call0(card::kSaysSomething, Regs{card}) || Ptr(card + card::kSold) || Get<uint8_t>(card + card::kTaken)) return true;
  const uint64_t building = Call0(card::kBuilding, Regs{card});
  if (!building) return true;
  const uint64_t holder = Call0(card::kHolder, Regs{card});
  return (holder && Ptr(Call0(0xfd4140, Regs{building}))) || Get<int32_t>(building + 0xa0) != 0;
}

// The description, or for a locked card what it still needs (text element 12: 0x94efc8, which finds the card from
// the store by its place on the page). The store provider is behind the menu's (menu +0x28 IconPositionResProvider,
// which passes on to +8).
std::string CardDescription(uint64_t menu, int32_t index) {
  const uint64_t provider = Ptr(Ptr(menu + 0x28) + 8);
  if (!provider) return std::string();
  TempString s;
  alignas(4) int32_t length = 0;
  const uint64_t chars = Call0(card::kDescription, Regs{provider, static_cast<uint32_t>(index), Addr(&length), s.at()});
  return chars && length > 0 ? std::string(reinterpret_cast<const char*>(chars), static_cast<size_t>(length)) : std::string();
}

// The price as the card shows it (text element 18 on page 10, the routine inlined in 0x950180 and also at 0x94f428):
// the words, the colour the tab takes (card::kNoColour for the usual), and whether the currency icon shows.
struct CardPriceInfo {
  std::string text;
  uint32_t colour = card::kNoColour;
  bool coin = false;
};
CardPriceInfo CardPrice(uint64_t card) {
  CardPriceInfo p;
  const auto amount = [](uint32_t n) { return std::to_string(n); };  // "%u"
  const uint64_t needs = Call0(card::kNeedsCost, Regs{card});
  if (!StrEmpty(card + card::kPriceText)) {
    p.text = StringOf(card + card::kPriceText);  // written out in full ("%s")
  } else if (CallBool(card::kLocked, Regs{card}) && needs &&
             (Get<uint32_t>(needs + 0xc) || Get<uint32_t>(needs + 8))) {
    // Locked: what it needs, money (+0xc) or donuts (+8, pink).
    p.coin = true;
    if (const uint32_t money = Get<uint32_t>(needs + 0xc)) {
      p.text = amount(money);
    } else {
      p.text = amount(Get<uint32_t>(needs + 8));
      p.colour = card::kDonutPink;
    }
  } else if (const uint64_t consumable = Call0(card::kConsumable, Regs{card});
             consumable && Get<uint8_t>(consumable + 0x1bb)) {
    p.text = GameText(At(0x3d3b3c));  // "UI_View"
    p.colour = Ref<uint32_t>(Ref<uint64_t>(At(0x1abd6b8)));
  } else if (const uint64_t holder = Call0(card::kHolder, Regs{card})) {
    if (Call0(card::kHolderCount, Regs{holder}) & 0xffffffff) {
      p.text = GameText(At(0x3cacb2));  // "GEN_Use"
    } else {
      p.text = GameText(At(0x3d3b3c));  // "UI_View"
      p.colour = card::kViewBlue;
    }
  } else if (Get<int32_t>(card + card::kType) == 12) {
    p.text = GameText(At(0x3d3b3c));  // "UI_View"
  } else if (const uint64_t cost = Call0(card::kCost, Regs{card}); cost && CallBool(card::kCostShown, Regs{cost})) {
    p.coin = true;
    if (const uint32_t money = Get<uint32_t>(cost + 0xc)) {
      p.text = amount(money);
    } else if (const uint32_t donuts = Get<uint32_t>(cost + 8)) {
      p.text = amount(donuts);
      p.colour = card::kDonutPink;
    } else if (Get<int32_t>(cost + 0x10)) {
      // Another currency: the first of the cost's list, its amount ("%d") and the currency record's colour.
      const uint64_t first = Ptr(cost);
      p.text = std::to_string(Get<int32_t>(first + 0x10));
      const uint64_t currencies = Ptr(Singleton(kGameData) + 0xb8);
      uint64_t key[2] = {At(0x19da378), Get<uint32_t>(first + 8)};
      if (const uint64_t record = CallHookedAt(Method(currencies, 0x18), Regs{currencies, Addr(key), 1}).x0)
        p.colour = Get<uint32_t>(record + 0x1a4);
    } else {
      p.coin = false;
    }
  } else {
    // Nothing to pay: "GEN_Buy" for a consumable that is bought, else "UI_Free"; no icon.
    p.text = GameText(consumable && Get<int32_t>(consumable + 0x1b0) == 1 ? At(0x3d7e44) : At(0x37b485));
  }
  // The coin follows the provider's sprite for element 17 (0x951070): none for a viewed-only consumable.
  if (p.coin)
    if (const uint64_t c = Call0(card::kConsumable, Regs{card}); c && Get<uint8_t>(c + 0x1bb)) p.coin = false;
  const uint32_t own = static_cast<uint32_t>(Call0(card::kPriceColour, Regs{card}));
  if (own != card::kNoColour) p.colour = own;
  return p;
}

// The lines the information bubble lists for what the card sells. The bubble's data object (BuildInfoResHandler,
// 0xbc6418 the count and 0xbc5fa8 the text) asks one pair of routines per sort of thing: (thing, premium) -> how
// many lines, and (thing, game string, line, ...) -> the line. A line equal to `skip` (the description shown above
// it) is left out: a mystery box's bubble line is its description (run facts1).
// A line's words without the bubble's picture places ("{%d}", "{1}") and the spaces around them.
std::string FactLabel(const std::string& line) {
  std::string out;
  for (size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '{') {
      const size_t end = line.find('}', i);
      if (end != std::string::npos) { i = end; continue; }
    }
    out += line[i];
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == ':')) out.pop_back();
  size_t lead = 0;
  while (lead < out.size() && out[lead] == ' ') ++lead;
  return out.substr(lead);
}

std::vector<detail::StoreGridFact> CardFacts(uint64_t card, const std::string& skip) {
  std::vector<detail::StoreGridFact> facts;
  std::vector<bool> placed;  // the line had picture places for the amounts (a building's earnings line)
  // The earnings line's number, as the bubble finds it (0xbc24a8): the line count 0x11cd0d4(building, 0, has stats
  // 0x11cd0c0) with has stats set stops counting at the earnings line (a description line, 0 or 1, plus the
  // building's list lines), and the bubble builds the line of that number. Line 0 for most buildings (run s3), line 1
  // for Things Unnecessary (Winter 2026), whose description comes first (Nick 2026-12-12: its amounts were drawn
  // over the description when line 0 was assumed).
  uint32_t earn_line = UINT32_MAX;
  const auto take = [&](uint64_t count, const auto& text) {
    for (uint32_t i = 0; i < static_cast<uint32_t>(count) && i < 12; ++i) {
      TempString s;
      text(s.at(), i);
      const std::string line = StringOf(s.at());
      if (g_log) Log("[store-src] Grid pane line %u: \"%s\"\n", i, line.c_str());
      if (line.empty() || line == skip) continue;
      detail::StoreGridFact f;
      f.label = FactLabel(line);
      if (f.label.empty()) continue;
      facts.push_back(std::move(f));
      // The bubble appends the amounts' places ("    {%d}  {%d} ", 0xbc256c) to a building's earnings line
      // ("Every 3m earns"; the line routine's own text has no places). Which line that is: see earn_line below.
      placed.push_back(i == earn_line);
    }
  };
  if (const uint64_t building = Call0(card::kBuilding, Regs{card})) {
    if (Ptr(building + 0x1b8))
      earn_line = static_cast<uint32_t>(Call0(0x11cd0d4, Regs{building, 0, 1}));
    if (g_log) Log("[store-src] Grid pane earnings line: %d\n", static_cast<int>(earn_line));
    take(Call0(0x11cd0d4, Regs{building, 0, 0}),
         [&](uint64_t s, uint32_t i) { CallHooked(0x11cd604, Regs{building, s, i, 1, 0}); });
    // The amounts of a line with picture places, as the bubble fills them (0xbc24a8): the building's reward list
    // 0xec24f4(building +0x1b8, 0), its count 0x103fc38; for each reward k the bubble's picture place 2k - 1 gets the
    // two words 0x82d2f0(building +0x1b8, 0, k, &first, &second) give (a currency's picture) and place 2k + 1 the
    // amount 0x82d14c(list, k) writes through x8 ("%d"; empty for none).
    const uint64_t stats = Ptr(building + 0x1b8);
    const uint64_t rewards = stats ? Call0(0xec24f4, Regs{stats, 0}) : 0;
    const uint32_t n = rewards ? static_cast<uint32_t>(Call0(0x103fc38, Regs{rewards})) : 0;
    if (g_log) Log("[store-src] Grid pane rewards: list %llx, %u\n", static_cast<unsigned long long>(rewards), n);
    for (size_t f = 0; f < facts.size(); ++f) {
      if (!placed[f]) continue;
      for (uint32_t k = 0; k < n && k < 4; ++k) {
        TempString first, second, amount;
        CallHooked(0x82d2f0, Regs{stats, 0, k, first.at(), second.at()});
        CallHooked(0x82d14c, Regs{rewards, k}.X(8, amount.at()));
        const std::string a = StringOf(amount.at()), p = StringOf(first.at()), q = StringOf(second.at());
        if (g_log) Log("[store-src] Grid pane amount: \"%s\" reward %u: \"%s\" picture \"%s\" / \"%s\"\n",
                       facts[f].label.c_str(), k, a.c_str(), p.c_str(), q.c_str());
        if (!a.empty()) facts[f].amounts.push_back({a, p, q});
      }
    }
  } else if (const uint64_t character = Call0(card::kCharacter, Regs{card})) {
    take(Call0(0x11cd380, Regs{character, 0}),
         [&](uint64_t s, uint32_t i) { CallHooked(0x11cdf6c, Regs{character, s, i, 0}); });
  } else if (const uint64_t consumable = Call0(card::kConsumable, Regs{card})) {
    take(Call0(0x11cd474, Regs{consumable, 0}),
         [&](uint64_t s, uint32_t i) { CallHooked(0x11cddfc, Regs{consumable, s, i, 0}); });
  } else if (const uint64_t script = Call0(card::kScript, Regs{card})) {
    take(Call0(0x11cd53c, Regs{script}), [&](uint64_t s, uint32_t) { CallHooked(0x11ce1dc, Regs{script, s}); });
  } else if (const uint64_t other = Call0(card::kOther, Regs{card})) {
    take(Call0(0x11cd548, Regs{other}), [&](uint64_t s, uint32_t i) { CallHooked(0x11ce274, Regs{other, s, i}); });
  }
  return facts;
}

// A card of the grid page in the page's own form (store_layout_src.cpp StoreGridCard), or 0 for a card that form
// does not cover: only what the game shows with its card component 10 (kinds 0 to 2 and 10 to 12, not the
// four-panel size class 3). What the game's provider decides when it finishes its own card (0x9529dc case 10 and
// 0x952228) is decided here the same way: locked (0x94b464, or not for sale in this land now, 0x94b878), whether
// the description shows, the name's colour (0x94e1cc), and the element the information bubble points at (card
// +0xf8; set for the pane's button only, the one place the information is asked from). The banner is the game's
// (Banner), smaller, under the picture, and the characters that come with the item (SaleMarks, 0xc0503c). Not
// carried over: the tutorial's pointer.
void AddChildOf(uint64_t parent, uint64_t child);
void SaleMarks(uint64_t menu, uint64_t size, uint64_t a, uint64_t b, int32_t index, int32_t slot);
constexpr int32_t kIdInvUse = 0x42fa;  // + slot: the inventory card's Use button (the press handler's range)
uint64_t GridStoredCard(uint64_t menu, uint64_t card, int32_t index, int32_t slot, float w, float h, bool selected,
                        bool pane) {
  RequestPictures(menu, card, index);
  const uint64_t holder = Call0(0x94b3d4, Regs{card});
  const int32_t left = holder ? static_cast<int32_t>(Call0(0xfb85bc, Regs{holder})) : 0;
  detail::StoreGridCardIn in;
  in.w = w, in.h = h, in.pane = pane, in.selected = selected;
  in.name = CardName(card);
  if (pane && CardHasDescription(card)) in.text = CardDescription(menu, index);
  // The mockup's .price.own (#3a3f4a) on a card, .buy.place (#2f7fd8) and its word Place in the pane (the game has
  // no GEN_Place text; its own button says Use, GEN_Use).
  if (pane) {
    in.price = "Place";
    in.price_colour = 0x2f7fd8ffu;
  } else {
    in.price = "x " + std::to_string(left);
    in.price_colour = 0x3a3f4affu;
  }
  std::vector<detail::StoreGridFact> facts;
  if (pane) {
    detail::StoreGridFact f;
    f.label = "In inventory";
    detail::StoreGridAmount a;
    a.amount = std::to_string(left);
    f.amounts.push_back(a);
    facts.push_back(f);
    in.facts = &facts;
  }
  if (g_log)
    Log("[store-src] Grid stored card %d: \"%s\" kind %d, %d left%s\n", index, in.name.c_str(),
        Get<int32_t>(card + kCardType), left, pane ? " (pane)" : "");
  in.fit = g_grid_fit;
  in.id_card = pane ? kIdInvUse + slot : kIdCard + slot;
  in.id_info = kIdInfo + slot;
  in.id_buy = kIdInvUse + slot;
  in.no_touch = g_grid_no_touch;
  in.hide_unsized = g_grid_hide_unsized;
  // The characters that come with a stored building (Fat Tony with Alcatraaaz's Mansion), as on the game's own
  // inventory card and on the store's cards: the game's routine for them (SaleMarks).
  in.with_picture = [&](uint64_t parent, uint64_t picture) {
    const uint64_t sizes = Ptr(card + kCardSizes);
    const uint64_t size = sizes ? Call0(0x945964, Regs{sizes, 1, Ptr(card + kCardGroupKey) != 0 ? 1u : 0u}) : 0;
    if (!size || Ptr(size) == Ptr(size + 8)) return;
    SaleMarks(menu, size, parent, picture, index, slot);
  };
  detail::StoreGridCardOut out;
  Set<uint64_t>(menu + kMenuSlotEntry, Ptr(Ptr(menu + kMenuCards) + kCsEntries) + static_cast<int64_t>(slot) * 0x18);
  detail::StoreGridCard(menu, Ptr(Ptr(menu + kMenuRoot) + 0x78), static_cast<uint32_t>(index), in, &out);
  Set<uint64_t>(menu + kMenuSlotEntry, 0);
  if (out.unsized) g_grid_unsized = true;
  if (g_grid_no_touch && out.picture) g_hidden_pictures.push_back(out.picture);
  if (pane && out.info) Set<uint64_t>(card + 0xf8, out.info);
  return out.top;
}
uint64_t GridMockCard(uint64_t menu, int32_t index, int32_t slot, float w, float h, bool selected, bool pane) {
  const uint64_t card = CardOf(menu, index);
  if (!card) return 0;
  const int32_t type = Get<int32_t>(card + kCardType);
  // An inventory card (kinds 3 to 5: a stored building, character or consumable; 0x94b3d4 gives its holder, the thing
  // at +0 and the count left by 0xfb85bc): the mockup's section 6, a grey "x N" tab in place of the price and, in the
  // pane, a blue Place button. Its presses are the inventory's own Use button (0x42fa + slot), as the game's card has.
  const bool stored = type >= 3 && type <= 5 && InventoryCat(Ptr(menu + kMenuCategory));
  if (stored) return GridStoredCard(menu, card, index, slot, w, h, selected, pane);
  if (type < 0 || (type > 2 && type < 10) || type > 12) return 0;
  if (const uint64_t sizes = Ptr(card + kCardSizes)) {
    const uint64_t size = Call0(0x945964, Regs{sizes, 1, Ptr(card + kCardGroupKey) != 0 ? 1u : 0u});
    if (size && Get<int32_t>(size + 0x20) == 3) return 0;
  }
  RequestPictures(menu, card, index);
  detail::StoreGridCardIn in;
  in.w = w, in.h = h, in.pane = pane, in.selected = selected;
  in.locked = CardLocked(card);
  in.name = CardName(card);
  // The description shows in the pane; what a locked card needs shows in both forms (the same element 12).
  if (in.locked || (pane && CardHasDescription(card))) in.text = CardDescription(menu, index);
  const CardPriceInfo price = CardPrice(card);
  in.price = price.text, in.coin = price.coin;
  // As the mockup: an amount in groups of three (14,500), and the pane's button says Buy before it (the game's
  // own word, GEN_Buy) when the card is bought with a currency.
  if (!in.price.empty() && in.price.find_first_not_of("0123456789") == std::string::npos && in.price.size() > 3) {
    std::string grouped;
    for (size_t i = 0; i < in.price.size(); ++i) {
      if (i && (in.price.size() - i) % 3 == 0) grouped += ',';
      grouped += in.price[i];
    }
    in.price = grouped;
  }
  if (pane && price.coin && !in.locked && !in.price.empty()) {
    const std::string buy = GameText(At(0x3d7e44));  // "GEN_Buy"
    if (!buy.empty()) in.price = buy + " " + in.price;
  }
  in.price_colour = price.colour == card::kNoColour ? 0 : price.colour;
  std::vector<detail::StoreGridFact> facts;
  if (pane) {
    facts = CardFacts(card, in.text);
    in.facts = &facts;
    if (g_log)
      for (const detail::StoreGridFact& f : facts) {
        std::string amounts;
        for (const detail::StoreGridAmount& a : f.amounts) amounts += " " + a.amount + " (" + a.picture + ")";
        Log("[store-src] Grid pane fact: %s%s%s\n", f.label.c_str(), amounts.empty() ? "" : " |", amounts.c_str());
      }
  }
  if (g_log)
    Log("[store-src] Grid card %d: \"%s\" price \"%s\" colour %08x coin %d locked %d\n", index, in.name.c_str(),
        in.price.c_str(), in.price_colour, in.coin ? 1 : 0, in.locked ? 1 : 0);
  in.fit = g_grid_fit;
  in.id_card = kIdCard + slot, in.id_info = kIdInfo + slot, in.id_buy = kIdRowBuy + slot;
  in.no_touch = g_grid_no_touch;
  in.hide_unsized = g_grid_hide_unsized;
  // The characters that come with the item (Moe with Moe's Tavern, Miss Springfield with Sleep Eazy Motel): the
  // game's own routine for its cards (SaleMarks, 0xc0503c), from the same size record its card uses. It reads the
  // building picture's position and scale and adds each character's picture to the picture's parent beside it, at
  // the record's offsets times that scale (so the pair keeps the vanilla card's arrangement at the grid's size),
  // greyed on a locked card. Before the lock, which goes over them.
  in.with_picture = [&](uint64_t parent, uint64_t picture) {
    const uint64_t sizes = Ptr(card + kCardSizes);
    const uint64_t size = sizes ? Call0(0x945964, Regs{sizes, 1, Ptr(card + kCardGroupKey) != 0 ? 1u : 0u}) : 0;
    if (!size || Ptr(size) == Ptr(size + 8)) return;
    SaleMarks(menu, size, parent, picture, index, slot);
    if (g_log)
      Log("[store-src] Grid characters: \"%s\" %d in the record, anchor %s\n", in.name.c_str(),
          static_cast<int>((Ptr(size + 8) - Ptr(size)) / 8), Ptr(size + 0x18) ? "yes" : "no");
  };
  detail::StoreGridCardOut out;
  Set<uint64_t>(menu + kMenuSlotEntry, Ptr(Ptr(menu + kMenuCards) + kCsEntries) + static_cast<int64_t>(slot) * 0x18);
  detail::StoreGridCard(menu, Ptr(Ptr(menu + kMenuRoot) + 0x78), static_cast<uint32_t>(index), in, &out);
  Set<uint64_t>(menu + kMenuSlotEntry, 0);
  if (out.unsized) g_grid_unsized = true;
  if (g_grid_no_touch && out.picture) g_hidden_pictures.push_back(out.picture);
  if (!out.top) return 0;
  if (pane && out.info) Set<uint64_t>(card + 0xf8, out.info);
  if (const uint64_t colour = out.title ? Call0(card::kNameColour, Regs{card}) & 0xffffffff : 0)
    CallHookedAt(Ptr(Ptr(out.title) + 0x80), Regs{out.title, colour});
  int32_t banner_w = 0;
  int32_t banner_page = 0;
  if (const uint64_t banner = Banner(menu, index, card, 0, 0, &banner_w, &banner_page)) {
    const TagBox tag = TagStyle(menu, banner, banner_page, Get<int32_t>(card + kCardState), index);
    AddChildOf(out.top, banner);
    const float s = out.mark_scale;
    CallHooked(0x13fb5b4, Regs{banner}.S(0, s).S(1, s));
    if (tag.corner && !pane)  // New!: the tag's box flush with the card's top-left corner
      CallHooked(kSetPosition, Regs{banner}.S(0, std::round(-tag.x * s)).S(1, std::round(-tag.y * s)).S(2, 0.0f));
    else  // others: centred under the picture, its box's top at the mark line
      CallHooked(kSetPosition, Regs{banner}.S(0, (w - static_cast<float>(banner_w) * s) * 0.5f)
                                           .S(1, std::round(out.mark_y - tag.y * s)).S(2, 0.0f));
  }
  return out.top;
}

// 0xc04f20: the sale marks on a card with a size record (0xc0503c does the work, shared with other menus). The flag
// is 1 for no card, a card 0x94b464 passes, or one 0x94b878 fails at the sale times' current time.
void SaleMarks(uint64_t menu, uint64_t size, uint64_t a, uint64_t b, int32_t index, int32_t slot) {
  const uint64_t card = CardOf(menu, index);
  uint64_t flag = 1;
  if (card && !CallBool(0x94b464, Regs{card})) {
    flag = 0;
    if (Call0(0x105d988, Regs{})) {
      const uint64_t now = Call0(0x113baec, Regs{Ptr(Singleton(kSaleTimes) + 0xd0)});
      if (!CallBool(0x94b878, Regs{card, now & 0xffffffff})) flag = 1;
    }
  }
  const int32_t w = ElementW(PageElement(menu, 0, 0));
  if (g_log) Log("[store-src] Sale marks: card %d flag %d width %d\n", index, static_cast<int>(flag), w);
  CallHookedStack(0xc0503c,
                  Regs{menu, size, a, b, static_cast<uint32_t>(index), static_cast<uint32_t>(slot), flag, 0}
                      .S(0, static_cast<float>(w)),
                  {Ptr(menu + kMenuCards)});
}

int32_t ListHeight(uint64_t menu) { return ElementH(CallHookedAt(Ptr(Ptr(menu) + 0x170), Regs{menu}).x0); }
void AddChildOf(uint64_t parent, uint64_t child) { CallHookedAt(Ptr(Ptr(parent) + 0xb0), Regs{parent, child}); }

// 0xc04b44: a row of the front page's category grid: an empty element from the block holding up to three category
// buttons (component 4) for categories 3 * (first on screen + index) and the next two.
uint64_t GridRow(uint64_t menu, int32_t index, int32_t slot, uint64_t out) {
  const uint64_t row = Take(menu, 0x108);
  CallHooked(0x140429c, Regs{row});
  Set<uint8_t>(row + 0xcf, 0);
  const uint64_t store = Ptr(menu + kMenuStore);
  int32_t first = 0;
  if (Call0(0x8f9240, Regs{store})) first = Get<int32_t>(Call0(0x8f9240, Regs{store}));
  const int32_t n = (first + index) * 3;
  const int32_t count = static_cast<int32_t>(Call0(kCategoryCount, Regs{store}));
  float x = 0;
  for (int32_t k = 0; k < 3; ++k) {
    if (k && n + k >= count) break;
    Set<uint64_t>(menu + kMenuSlotEntry,
                  Ptr(Ptr(menu + kMenuCards) + kCsEntries) + static_cast<int64_t>(slot) * 0x18);
    const uint64_t button = CallHookedAt(Ptr(Ptr(menu) + 0x70), Regs{menu, Ptr(Ptr(menu + kMenuRoot) + 0x78),
                                                                       static_cast<uint32_t>(n + k)}).x0;
    if (k == 0) {
      const int32_t cell = Get<int32_t>(menu + kMenuCellWidth);
      const int32_t w = ElementW(PageElement(menu, 4, 1));
      x = static_cast<float>(static_cast<int32_t>(static_cast<float>(cell - w) * 0.5f));
    }
    const float y = static_cast<float>(Get<int32_t>(menu + kMenuRowY + 4 * k));
    if (k) Set<uint64_t>(menu + kMenuSlotEntry, 0);
    CallHooked(kSetPosition, Regs{button}.S(0, x).S(1, y).S(2, 0.0f));
    if (!k) Set<uint64_t>(menu + kMenuSlotEntry, 0);
    AddChildOf(row, button);
    if (!Offered(menu, 4, 0, n + k)) SetId(PageElement(menu, 4, 9), slot * 3 + kIdGrid + k);
    if (k == 0) {
      const int32_t cell = Get<int32_t>(menu + kMenuCellWidth);
      CardWidth(menu, out, cell, static_cast<float>(cell));
    }
  }
  return row;
}

// 0xc03e80: a card of the front page.
uint64_t FrontCard(uint64_t menu, int32_t index, int32_t slot, uint64_t out) {
  const uint64_t card = CardOf(menu, index);
  const uint64_t size = Ptr(card + kCardSizes) ? Call0(0x945964, Regs{Ptr(card + kCardSizes), 0, 0}) : 0;
  RequestPictures(menu, card, index);
  uint64_t e = 0, a = 0, b = 0;
  if (Get<uint8_t>(Ptr(menu + kMenuStore) + 0x333)) {
    e = SlotComponent(menu, 0xe0, index, slot);  // component 18
    SetId(PageElement(menu, 0x12, 0x23), slot + kIdExtra);
    InfoId(menu, 0x12, index, slot, 0x2a, 0x31);
    SetId(PageElement(menu, 0x12, 0x13), slot + kIdSecond);
    b = PageElement(menu, 0x12, 7);
    a = PageElement(menu, 0x12, 6);
    const int32_t w = ElementW(PageElement(menu, 0x12, 1));
    CardWidth(menu, out, w, static_cast<float>(w));
  } else if (Get<int32_t>(card + kCardType) == 6) {
    e = SlotComponent(menu, 0xf0, index, slot);  // component 20
    SetId(PageElement(menu, 0x14, 0xe), slot + kIdPack);
    const int32_t w = ElementW(PageElement(menu, 0x14, 1));
    CardWidth(menu, out, w, static_cast<float>(w));
    b = PageElement(menu, 0x14, 0xf);
    a = PageElement(menu, 0x14, 0);
  } else if (Get<int32_t>(card + kCardType) == 9) {
    e = SlotComponent(menu, 0x110, index, slot);  // component 24
    SetId(PageElement(menu, 0x18, 4), slot + kIdLink);
    const int32_t w = ElementW(PageElement(menu, 0x18, 1));
    CardWidth(menu, out, w, static_cast<float>(w));
  } else if (!size || Get<int32_t>(size + 0x20) == 0) {
    e = SlotComponent(menu, 0x78, index, slot);  // component 5
    SetId(PageElement(menu, 5, 0x19), slot + kIdCard);
    InfoId(menu, 5, index, slot, 0x22, 0x29);
    BackColour(menu, 5, index);
    b = PageElement(menu, 5, 8);
    a = PageElement(menu, 5, 7);
    const int32_t w = ElementW(PageElement(menu, 5, 1));
    CardWidth(menu, out, w, static_cast<float>(w));
  } else if (Get<int32_t>(size + 0x20) == 2) {
    e = SlotComponent(menu, 0x88, index, slot);  // component 7
    BackColour(menu, 7, index);
    SetId(PageElement(menu, 7, 0x19), slot + kIdCard);
    InfoId(menu, 7, index, slot, 0x20, 0x27);
    b = PageElement(menu, 7, 8);
    a = PageElement(menu, 7, 7);
    const int32_t w = ElementW(PageElement(menu, 7, 1));
    CardWidth(menu, out, w, static_cast<float>(w) * 0.5f);
  }
  const int32_t list_h = ListHeight(menu);
  const int32_t head_h = ElementH(PageElement(menu, 3, 1));
  const uint64_t banner = Banner(menu, index, card, Get<int32_t>(out), list_h - head_h);
  if (banner) AddChildOf(e, banner);
  if (size) SaleMarks(menu, size, a, b, index, slot);
  return e;
}

// 0xc05c4c: a card of the kinds 0, 1, 2, 10, 11, 12 on a category page: component 11 for size class 3 (it takes
// four slots: the scale is a quarter of its width), component 10 otherwise.
uint64_t ItemCard(uint64_t menu, uint64_t card, int32_t index, int32_t slot, uint64_t out) {
  uint64_t size = 0, e = 0, a = 0, b = 0;
  bool plain = true, usual = true;
  if (const uint64_t sizes = Ptr(card + kCardSizes)) {
    size = Call0(0x945964, Regs{sizes, 1, Ptr(card + kCardGroupKey) != 0 ? 1u : 0u});
    if (size) {
      const int32_t cls = Get<int32_t>(size + 0x20);
      if (cls == 3) {
        usual = false;
        e = SlotComponent(menu, 0xa8, index, slot);  // component 11
        SetId(PageElement(menu, 0xb, 0x18), slot + kIdCard);
        InfoId(menu, 0xb, index, slot, 0x1f, 0x26);
        b = PageElement(menu, 0xb, 6);
        a = PageElement(menu, 0xb, 5);
        const int32_t w1 = ElementW(PageElement(menu, 0xb, 1));
        const int32_t w = ElementW(PageElement(menu, 0xb, 3)) + w1;
        CardWidth(menu, out, w, static_cast<float>(w) * 0.25f);
      } else if (cls != 0) {
        usual = false;
      } else {
        plain = false;
      }
    }
  }
  if (usual) {
    e = SlotComponent(menu, 0xa0, index, slot);  // component 10
    BackColour(menu, 10, index);
    SetId(PageElement(menu, 10, 0x19), slot + kIdCard);
    InfoId(menu, 10, index, slot, 0x22, 0x29);
    b = PageElement(menu, 10, 7);
    a = PageElement(menu, 10, 6);
    const int32_t w1 = ElementW(PageElement(menu, 10, 1));
    const int32_t w = ElementW(PageElement(menu, 10, 4)) + w1;
    CardWidth(menu, out, w, static_cast<float>(w));
    if (plain) return e;
  }
  SaleMarks(menu, size, a, b, index, slot);
  return e;
}

// 0xc04558: a card of a category page, by the card's kind.
uint64_t CategoryCard(uint64_t menu, int32_t index, int32_t slot, uint64_t out) {
  const uint64_t card = CardOf(menu, index);
  uint64_t e = 0;
  const auto two_wide = [&](int page, int second) {
    const int32_t w1 = ElementW(PageElement(menu, page, 1));
    const int32_t w = ElementW(PageElement(menu, page, second)) + w1;
    CardWidth(menu, out, w, static_cast<float>(w));
  };
  const auto sale = [&](int page, int el_b, int el_a) {
    const uint64_t sizes = Ptr(card + kCardSizes);
    const uint64_t size = sizes ? Call0(0x945964, Regs{sizes, 1, 0}) : 0;
    if (!size) return;
    const uint64_t b = PageElement(menu, page, el_b);
    const uint64_t a = PageElement(menu, page, el_a);
    SaleMarks(menu, size, a, b, index, slot);
  };
  switch (Get<int32_t>(card + kCardType)) {
    case 0: case 1: case 2: case 10: case 11: case 12:
      RequestPictures(menu, card, index);
      e = ItemCard(menu, card, index, slot, out);
      break;
    case 3: case 4: case 5:
      e = SlotComponent(menu, 0xd8, index, slot);  // component 17
      SetId(PageElement(menu, 0x11, 0x30), slot + kIdInfo);
      SetId(PageElement(menu, 0x11, 0x12), slot + kIdSecond);
      SetId(PageElement(menu, 0x11, 0x22), slot + kIdExtra);
      two_wide(0x11, 3);
      sale(0x11, 6, 5);
      break;
    case 6:
      e = SlotComponent(menu, 0xe8, index, slot);  // component 19
      SetId(PageElement(menu, 0x13, 0xb), slot + kIdPack);
      two_wide(0x13, 2);
      sale(0x13, 0xc, 0);
      break;
    case 7:
      e = SlotComponent(menu, 0xf8, index, slot);  // component 21
      SetId(PageElement(menu, 0x15, 0xb), slot + kIdPlain);
      two_wide(0x15, 2);
      break;
    case 8:
      e = SlotComponent(menu, 0x100, index, slot);  // component 22
      SetId(PageElement(menu, 0x16, 0xb), slot + kIdPlain);
      two_wide(0x16, 2);
      break;
    case 9:
      e = SlotComponent(menu, 0x108, index, slot);  // component 23
      SetId(PageElement(menu, 0x17, 4), slot + kIdLink);
      two_wide(0x17, 5);
      break;
    default:
      break;
  }
  const int32_t list_h = ListHeight(menu);
  const int32_t h13 = ElementH(PageElement(menu, 0, 0xd));
  const int32_t h12 = ElementH(PageElement(menu, 0, 0xc));
  const int32_t h18 = ElementH(PageElement(menu, 0, 0x12));
  const uint64_t banner = Banner(menu, index, card, Get<int32_t>(out), h13 + list_h + h12 + h18);
  if (banner) AddChildOf(e, banner);
  return e;
}

// 0xc03de4 (method 53): the element for card `index` in pool slot `slot`.
uint64_t Card(uint64_t menu, int32_t index, int32_t slot, uint64_t out) {
  if (Ptr(menu + kMenuCards) != Ptr(menu + kMenuCardsMain)) return GridRow(menu, index, slot, out);
  if (FrontPage(Ptr(menu + kMenuCategory))) return FrontCard(menu, index, slot, out);
  return CategoryCard(menu, index, slot, out);
}

// 0xc03adc (method 51) and 0xc03bec (method 52): the blank element the list puts before the first card and after
// the last one: component 25 / 26 on a category page, component 6 on the front page, nothing (width 1) for the grid.
uint64_t BlankEnd(uint64_t menu, int32_t index, uint64_t out, bool last) {
  uint64_t e = 0;
  int32_t w = 1;
  if (Ptr(menu + kMenuCards) == Ptr(menu + kMenuCardsMain)) {
    const Regs regs{menu, Ptr(Ptr(menu + kMenuRoot) + 0x78), static_cast<uint32_t>(index)};
    if (FrontPage(Ptr(menu + kMenuCategory))) {
      e = CallHookedAt(Ptr(Ptr(menu) + 0x80), regs).x0;
      w = ElementW(PageElement(menu, 6, 1));
    } else if (last) {
      e = CallHookedAt(Ptr(Ptr(menu) + 0x120), regs).x0;
      w = ElementW(PageElement(menu, 0x1a, 1));
    } else {
      e = CallHookedAt(Ptr(Ptr(menu) + 0x118), regs).x0;
      w = ElementW(PageElement(menu, 0x19, 1));
      w += ElementW(PageElement(menu, 0x19, 2));
    }
  }
  Set<int32_t>(out, w);
  return e;
}

// 0xc037d4 (method 44): a pool slot is given up: its queued pictures are released (0x12947b0) and its entry emptied.
void ReleaseSlot(uint64_t menu, int32_t slot) {
  const uint64_t manager = MenuManager();
  const uint64_t entry = Ptr(Ptr(menu + kMenuCards) + kCsEntries) + static_cast<int64_t>(slot) * 0x18;
  const uint64_t end = Ptr(entry + 8);
  for (uint64_t p = Ptr(entry); p != end; p += 8)
    if (Ptr(p)) CallHooked(0x12947b0, Regs{manager, Ptr(p)});
  Set<uint64_t>(entry + 8, Ptr(entry));
}

// 0xc06014 (method 54): a picture for an element: the loader's method +0x10 (a one-pointer object at 0x1ae2d40,
// vtable from 0x1abd698), and the element noted in the entry of the slot being built, for ReleaseSlot.
void LoadPicture(uint64_t menu, uint64_t kind, uint64_t element, uint64_t name, uint64_t group) {
  uint64_t loader = Ptr(At(0x1ae2d40));
  if (!loader) {
    loader = Call0(kOperatorNew, Regs{8});
    Ref<uint64_t>(At(0x1ae2d40)) = loader;
    Set<uint64_t>(loader, Ptr(At(0x1abd698)) + 0x10);
  }
  CallHookedAt(Ptr(Ptr(loader) + 0x10), Regs{loader, kind & 0xffffffff, element, name, group & 0xffffffff});
  if (const uint64_t entry = Ptr(menu + kMenuSlotEntry)) PushBack<uint64_t>(entry, element);
}

// ---- 0x8f6494 Press(store, id): a button of the store page was pressed ------------------------------------------------
// The id says what was pressed: a base per kind of button plus the pool slot (see the id bases above). The source
// has the presses that belong to cards and categories: a category button of the grid, a press on a card (buy it,
// or say what it still needs; a bundle opens its own screen), a card's "i" button (its information bubble), a
// currency pack, the plain cards (a character collection, a cutscene), the filter tabs and the three fixed
// category buttons. Every other id, and a press on a card of kind 10 (a script button), is left to the game's own
// handler (Press returns false). Seen in runs store-press-game / store-press-src 2026-12-07:
// id 0x1792 + slot is the "i" button, id 0x13a8 + slot the card.
// ARC_SRC_STORE_PRESS: default on (with ARC_SRC_STORE); 0 the game's own for every press.
bool g_press_source = true;

constexpr Single kPopups{0x1ae0120, 0xd8, 0xbbfaf4};    // the store's popups and dialogs (+0x98 set while one is open)
constexpr Single kInfoNote{0x1ae0750, 0x48, 0xeda0a0};  // told of every "i" press (0xedad74)
constexpr uint64_t kGoToCategory = 0x8f92f0;           // (store, category): make it current, the page reloads (+0x32b)
constexpr uint64_t kCategoryNoted = 0xd67504;          // (category name id): notes the category opened
constexpr uint64_t kStoreCategories = 0x238;           // the store's list of categories (8 each)
constexpr uint64_t kStoreFixed = 0x1f8;                // three fixed categories: ids 0xa954, 0xa955, 0xa956
constexpr Single kBundleScreens{0x1ae35b8, 0x138, 0xf5a91c};  // shows a bundle's own screen (0xf5b8fc)
constexpr Single kScreenQueue{0x1ae0208, 0x28, 0x1261fa4};    // queued screen requests (0x1262048 adds, 0x1262210 runs)
constexpr Single kInventory{0x1ae10e8, 0x38, 0xfb8874};       // the player's stored things
constexpr uint64_t kRunScript = 0xf78110;             // (scripts, script, 0, args vector, 0, 1, 0, 0)
constexpr uint64_t kCalloc = 0x19be040;                // calloc (import stub)
constexpr uint64_t kDeleteArray = 0x19bdd50;           // operator delete[] (import stub)

bool IdIn(int32_t lo, int32_t hi, int32_t id, int32_t& n) {  // 0x129581c
  if (id < lo || id > hi) return false;
  n = id - lo;
  return true;
}
void Click() { CallHooked(0x72497c); }  // the press sound

bool Press(uint64_t store, int32_t id) {
  if (Get<uint8_t>(store + 0x32b) || Get<int32_t>(store + 0x31c)) return true;  // a reload is due, or busy
  if (Ptr(store + 0x18) || (Ptr(store + 0x20) & 1)) return false;  // a handler set on the store takes the press
  uint64_t open = 1;
  if (!Ptr(store + 0x28) && !Ptr(Singleton(kPopups) + 0x98)) open = 0;
  else if (id == kIdCard || id == 1) id = Get<int32_t>(store + 0x324);
  const uint64_t menu = Ptr(store + kPageMenu);
  int32_t n = 0;

  if (id == kIdColumnWide && g_grid_menu == menu) {  // the column's toggle row: names shown or not, page laid again
    g_grid_wide = !g_grid_wide;
    g_grid_relay = true;
    if (g_log) Log("[store-src] Grid column: %s\n", g_grid_wide ? "wide" : "narrow");
    Click();
    return true;
  }

  if ((id == kIdColUp || id == kIdColDown) && g_grid_menu == menu) {  // the column's arrows: three categories on or back
    if (ColumnStep(id == kIdColUp ? -3 : 3)) g_grid_relay = true, Click();
    return true;
  }

  // All: the host page (the fixed Decorations category) opened as the column's categories are, its list made from
  // every category's cards (StoreDisplaySource). A press that opens another page ends All.
  if (id == kIdAll && g_grid_menu == menu) {
    const uint64_t host = Ptr(store + kStoreFixed + 16);
    if (!host) return true;
    Click();
    g_all_on = true, g_all_host = host;
    g_grid_sel = -1, g_glide_first = -1;
    if (const uint64_t saved = Call0(0x8f245c, Regs{store})) Set<int32_t>(saved, 0);
    Set<int32_t>(host + kCatFocus, -1);
    if (g_log) Log("[store-src] Grid column: All (host %s)\n", CatName(host));
    CallHooked(kGoToCategory, Regs{store, host});
    return true;
  }
  if (g_all_on && (id == 2020 || (id >= 0xa954 && id <= 0xa956) || (id >= kIdGrid && id <= 0xa9bd) || id == kIdInvAll)) {
    g_all_on = false;
    if (g_log) Log("[store-src] Grid column: All ended by press %#x\n", id);
  }

  // The inventory column's All row: the inventory's own page (store +0x210), opened as the column's categories are.
  if (id == kIdInvAll && g_grid_menu == menu && g_inv_all) {
    Click();
    if (g_log) Log("[store-src] Grid column: inventory All\n");
    CallHooked(kGoToCategory, Regs{store, g_inv_all});
    return true;
  }

  // The sort and filter bar (GridBar): a chip, Clear or a sort changes the set, which is saved, and the category is
  // built again from its first card (as the game's filter tabs do it, below); the sort control opens or closes its
  // list, and the page is laid again.
  if (g_grid_menu == menu && ((id >= kIdBarChip && id < kIdBarSortItem + kSortCount) ||
                              (id >= kIdBarKind && id < kIdBarKind + 3) ||
                              (id >= kIdBarCurrency && id < kIdBarCurrency + static_cast<int32_t>(g_bar_chips.size())))) {
    Click();
    int f = g_bar_filters, s = g_bar_sort;
    constexpr int kMoney = detail::kBarMoney;
    const std::string was_currency = g_bar_currency;
    const bool kind = id >= kIdBarKind && id < kIdBarKind + 3;
    if (kind) f ^= detail::kBarCharacters << (id - kIdBarKind);
    if (id == kIdBarSort) {
      g_bar_open = !g_bar_open;
      g_grid_relay = true;
      if (g_log) Log("[store-src] Bar: sort list %s\n", g_bar_open ? "open" : "closed");
      return true;
    }
    if (kind) {
    } else if (id >= kIdBarCurrency) {
      f = (f & ~kMoney) | detail::kBarCurrency;
      g_bar_currency = g_bar_chips[static_cast<size_t>(id - kIdBarCurrency)];
    } else if (id >= kIdBarSortItem) s = id - kIdBarSortItem;
    else if (id == kIdBarClear) f = 0;
    else if (id - kIdBarChip <= 3) f ^= 1 << (id - kIdBarChip);
    else if (id - kIdBarChip == 4) f &= ~kMoney;
    else if (id - kIdBarChip == 5) f = (f & ~kMoney) | detail::kBarCash;
    else f = (f & ~kMoney) | detail::kBarDonuts;
    const bool was_open = g_bar_open;
    g_bar_open = false;
    if (!(f & detail::kBarCurrency)) g_bar_currency.clear();
    if (f == g_bar_filters && s == g_bar_sort && was_currency == g_bar_currency) {
      if (was_open) g_grid_relay = true;
      return true;
    }
    g_bar_filters = f, g_bar_sort = s;
    if (g_log) Log("[store-src] Bar: filters %#x, sort %s%s%s\n", f, kSortWords[s], g_bar_currency.empty() ? "" : ", currency ",
                   g_bar_currency.c_str());
    BarSave();
    g_bar_reset = true;
    g_grid_sel = -1, g_glide_first = -1;
    const uint64_t cat = Ptr(store + kCurrent);
    if (const uint64_t saved = Call0(0x8f245c, Regs{store})) Set<int32_t>(saved, 0);
    Set<int32_t>(cat + kCatFocus, -1);
    CallHooked(kGoToCategory, Regs{store, cat});
    return true;
  }

  if (IdIn(kIdGrid, 0xa9bd, id, n)) {  // a category of the grid: three ids per row
    static const char kList[] = "categorylist";
    if (g_grid_menu != menu) {  // a button of a grid page's category column carries the category's number itself
      n = static_cast<int32_t>(Call0(0xc034b4, Regs{menu, static_cast<uint32_t>(n)}));
      const uint64_t table = Ptr(store + kFirstVisibles);
      const uint64_t node = TreeFind(table + 8, Ptr(table + 0x18), Call0(0x13d3948, Regs{Addr(kList), 0xc}));
      if (!node) return false;
      n += Get<int32_t>(node + 0x28) * 3;
    }
    const uint64_t cat = Ptr(Ptr(store + kStoreCategories) + static_cast<uint64_t>(static_cast<uint32_t>(n)) * 8);
    CallHooked(kGoToCategory, Regs{store, cat});
    CallHooked(kCategoryNoted, Regs{Ptr(cat + kCatName)});
    Click();
    return true;
  }

  const auto card_of = [&]() -> uint64_t {  // the card in pool slot n (0xc0342c: slot -> place in the list)
    // On a grid page the pool slot is the card's place on the page (GridCards); else the list says (0xc0342c).
    // The slot after the page's is the detail pane's: the selected card.
    if (g_grid_menu != menu) {
      n = static_cast<int32_t>(Call0(0xc0342c, Regs{menu, static_cast<uint32_t>(n)}));
    } else if (g_grid_pane_built && n == g_grid_cols * g_grid_rows) {
      const uint64_t saved = Call0(0x8f245c, Regs{store});
      n = g_grid_sel - (saved ? Get<int32_t>(saved) : 0);
    }
    return Call0(0x8f2f7c, Regs{store, static_cast<uint32_t>(n)});
  };

  // A press on the price tab of a card of the rows (kIdRowBuy + slot): what the card does, at once, as a press on
  // the card in the game's own store (Nick 2026-12-08: "clicking a tile should open details, clicking directly on
  // the price should buy/place/etc directly"). The rest of the card selects it (below).
  bool buy_now = false;
  if (g_grid_menu == menu && IdIn(kIdRowBuy, kIdRowBuy + 0xff, id, n) && n < g_grid_cols * g_grid_rows) {
    id = kIdCard + n, buy_now = true;
    if (g_log) Log("[store-src] Grid price press: slot %d\n", n);
  }

  // A grid page with the detail pane: a press on a card of the rows selects it, and the page is laid again with
  // that card in the pane. What the card itself does (buy, open) is pressed on the pane's copy or its price tab.
  if (g_grid_menu == menu && g_grid_pane_built && !buy_now &&
      (IdIn(kIdCard, 0x1790, id, n) || IdIn(kIdLink, 0x8a8a, id, n) || IdIn(kIdPack, 0x4eb4, id, n) ||
       IdIn(kIdPlain, 0x3f0, id, n)) &&
      n < g_grid_cols * g_grid_rows) {
    const uint64_t saved = Call0(0x8f245c, Regs{store});
    const int32_t sel = (saved ? Get<int32_t>(saved) : 0) + n;
    if (sel != g_grid_sel) g_grid_sel = sel, g_grid_relay = true;
    if (g_log) Log("[store-src] Grid select: card %d\n", sel);
    Click();
    return true;
  }

  // A press on the card itself: the routine for what it sells checks what it needs and costs, then starts the
  // purchase or shows a dialog saying what is missing (0x8f4988 a character, 0x8f4f40 a consumable, 0x8f3864 a
  // building or kind 11; each takes store, thing, popup open, early access, what is sold, the id pressed).
  if (IdIn(kIdCard, 0x1790, id, n) || IdIn(kIdLink, 0x8a8a, id, n)) {
    const uint64_t card = card_of();
    if (const uint64_t button = Call0(0x94b448, Regs{card})) {
      // Kind 10, a script button ("Go to" on an event's card; The Vault's opens its category): the click, then the
      // card's script, as the game's handler does it (0x8f6750 on; its usage report is left out). That handler finds
      // the card from the list's own slots, which a grid page does not have (2026-12-10, Nick: "does nothing").
      if (g_grid_menu != menu) return false;
      Click();
      const uint64_t scripts = Singleton(kScripts), script = Call0(0x926790, Regs{button});
      CallHooked(0xf7af0c, Regs{scripts});  // scripts wait while the store is open (state +0xe0 = 2): they go on again
      if (g_log) Log("[store-src] Script card: %s, script %s\n", CardName(card).c_str(), script ? "run" : "none");
      if (!script) return true;
      uint64_t args[3] = {0, 0, 0};
      CallHooked(0xf76960, Regs{Addr(args), 0});
      CallHooked(kRunScript, Regs{scripts, script, 0, Addr(args), 0, 1, 0, 0});
      CallHooked(0xf77088, Regs{Addr(args)});
      if (args[0]) Call(kDeleteArray, Regs{args[0]});
      return true;
    }
    const uint64_t building = Call0(0x94b1c8, Regs{card}), character = Call0(0x94b270, Regs{card}),
                   consumable = Call0(0x94b2e0, Regs{card}), other = Call0(0x94b39c, Regs{card});
    const uint64_t sold = Ptr(card + kCardSold);
    const uint64_t bundle = Call0(0x94b3b8, Regs{card});  // kind 12: its building and consumable are not bought alone
    const uint64_t early = Call0(0x94b6cc, Regs{card}) & 1;
    const uint64_t pressed = static_cast<uint32_t>(id);
    if (building && !bundle) CallHooked(0x8f3864, Regs{store, building + 0x68, open, early, sold, pressed});
    if (consumable && !bundle) CallHooked(0x8f4f40, Regs{store, consumable, open, early, sold, pressed});
    if (character) CallHooked(0x8f4988, Regs{store, character, open, early, sold, pressed});
    if (other) CallHooked(0x8f3864, Regs{store, other, open, early, sold, pressed});
    if (bundle) {  // the bundle's own screen: (bundle screens, a key {vtable, the bundle's +0x28}, 0, -1)
      Click();
      uint64_t key[2] = {At(0x19ebd38), Ptr(bundle + 0x28)};
      CallHooked(0xf5b8fc, Regs{Singleton(kBundleScreens), Addr(key), 0, 0xffffffffu});
    }
    return true;
  }

  // A currency pack (kind 6): the purchase is started with the pack's product (+0x38) and two callbacks that
  // carry the page's first-visible number (the current category's, or the category list's on the grid).
  if (IdIn(kIdPack, 0x4eb4, id, n)) {
    const uint64_t shop = Singleton(kRecommend);
    if (!CallBool(0xd90364, Regs{shop})) return true;
    const uint64_t pack = Call0(0x94b3f4, Regs{card_of()});
    const uint64_t table = Ptr(store + kFirstVisibles);
    uint64_t node = 0;
    if (Get<uint8_t>(store + 0x328)) {
      static const char kList[] = "categorylist";
      node = TreeFind(table + 8, Ptr(table + 0x18), Call0(0x13d3948, Regs{Addr(kList), 0xc}));
    } else if (const uint64_t cat = Ptr(store + kCurrent)) {
      node = TreeFind(table + 8, Ptr(table + 0x18), Ptr(cat + kCatName));
    }
    const uint32_t first = node ? Get<uint32_t>(node + 0x28) : 0;
    uint64_t done[3] = {0, 0, 0};  // three owned callbacks; the first is empty
    for (int i = 1; i < 3; ++i) {
      done[i] = Call0(kOperatorNew, Regs{0x10});
      Set<uint64_t>(done[i], At(0x19f8048));
      Set<uint32_t>(done[i] + 8, first);
    }
    CallHooked(0xd90384, Regs{shop, Ptr(pack + 0x38), Addr(&done[0]), Addr(&done[1]), Addr(&done[2])});
    for (int i = 2; i >= 0; --i)
      if (done[i]) CallHookedAt(Method(done[i], 8), Regs{done[i]});
    Click();
    return true;
  }

  // The inventory's Use button on a stored building (the holder's thing is of sort 1). In the game's order: can it
  // be used in this land at all (if not, a message, 0xe9b3e4 / 0xe9b4bc); none left: the thing's own screen;
  // does the inventory have it; may it be placed now (0x11ca1e0 fills the reason when not: a dialog); then the
  // land is told what is coming (0x114dcc8) and the placement state is started with a 0x80-byte request.
  // A stored consumable (sort 2), a sort 6 thing and a script card keep the game's own handler: none is in the
  // test town, and each uses up an item.
  if (IdIn(kIdExtra, 0x46e2, id, n)) {
    const uint64_t card = card_of();
    const uint64_t land = Ptr(Ptr(Singleton(kSaleTimes) + 0xd0) + 0x50);
    const uint64_t holder = Call0(0x94b3d4, Regs{card});
    const uint64_t thing = holder ? Ptr(holder) : 0;
    const auto sort_of = [](uint64_t t) { return static_cast<int32_t>(CallHookedAt(Method(t, 0x48), Regs{t}).x0); };
    if (!CallBool(0x94b878, Regs{card, Get<uint32_t>(land + 0x444)})) {
      CallHooked(0xf7af0c, Regs{Singleton(kScripts)});
      const bool consumable = thing && sort_of(thing) == 2;
      CallHooked(consumable ? 0xe9b3e4 : 0xe9b4bc, Regs{land, Call0(0x94b72c, Regs{card})});
      return true;
    }
    if (!holder) return Get<int32_t>(card + kCardType) != 10;  // a script card: the game's handler; else nothing
    if (thing && sort_of(thing) != 1) return false;
    const auto done = [] { CallHooked(0x7255fc); return true; };
    if (!thing) return done();
    if (!CallBool(0x105a940, Regs{})) return done();
    if (!(CallHookedAt(Method(thing, 0x68), Regs{thing}).x0 & 1)) return done();
    if (static_cast<int32_t>(Call0(0xfb85bc, Regs{holder})) == 0) {  // none left
      Click();
      const uint64_t screens = Singleton(kBundleScreens);
      uint64_t key[4] = {};
      CallHooked(0xfb8778, Regs{holder}.X(8, Addr(key)));
      CallHooked(0xf5b8fc, Regs{screens, Addr(key), thing, Get<uint32_t>(holder + 0x1c)});
      return true;
    }
    if (!CallBool(0xfb9f38, Regs{Singleton(kInventory), thing})) return done();
    {
      TempString why;
      const uint32_t level = Ptr(Call0(0xfd4140, Regs{thing})) ? Get<uint32_t>(holder + 0x1c) : 0xffffffffu;
      const bool may = CallHookedStack(0x11ca1e0, Regs{thing + 0x68, why.at(), 1, 1, 0, 1, level, 0}, {0}).x0 & 1;
      if (!may) {
        const uint64_t popups = Singleton(kPopups);
        const uint64_t name = CallHookedAt(Method(thing, 0x28), Regs{thing}).x0;
        CallHookedStack(0xbbff14, Regs{popups, 8, why.text(), name, 1, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0});
      } else {
        CallHooked(0x114dcc8, Regs{Ptr(Singleton(kSaleTimes) + 0xd0), 1, Ptr(thing + 0x1b0)});
        const auto placing = [](uint64_t states) -> uint64_t {  // the placement state in the state table, or 0
          const uint64_t guard = At(0x1ae3160);
          if (!(Get<uint8_t>(guard) & 1) && static_cast<uint32_t>(Call0(kGuardAcquire, Regs{guard})) != 0) {
            const uint64_t counter = Ptr(At(0x1abcaa8));  // the next state number
            Set<int32_t>(At(0x1ae3158), Get<int32_t>(counter));
            Set<int32_t>(counter, Get<int32_t>(counter) + 1);
            Call(kGuardRelease, Regs{guard});
          }
          const int32_t number = Get<int32_t>(At(0x1ae3158));
          uint64_t best = states + 0x48;
          for (uint64_t node = Ptr(states + 0x58); node;) {
            const bool at_least = Get<int32_t>(node + 0x20) >= number;
            if (at_least) best = node;
            node = Ptr(node + (at_least ? 8 : 0));
          }
          return best != states + 0x48 && Get<int32_t>(best + 0x20) <= number ? best : 0;
        };
        uint64_t states = Call0(0x123dbe4, Regs{});
        uint64_t node = placing(states);
        const uint64_t state = node ? Ptr(node + 0x28) : 0;
        uint8_t request[0x80] = {};
        const uint64_t r = Addr(request);
        CallHooked(0x13d3874, Regs{r});
        CallHooked(0x13d3874, Regs{r + 8});
        Set<uint64_t>(r + 0x10, Get<uint64_t>(At(0x3e5e08)));
        Set<uint32_t>(r + 0x14, level);
        Set<int32_t>(r + 0x18, -1);
        Set<uint64_t>(r + 0x20, At(0x19ebd38));
        Set<uint64_t>(r + 0x28, ~0ull);
        Set<uint64_t>(r + 0x30, At(0x19ebd80));
        Set<int32_t>(r + 0x38, -1);
        Set<uint64_t>(r + 0x48, thing + 0x68);
        Set<uint8_t>(r + 0x68, 1);
        Set<uint8_t>(r + 0x69, static_cast<int32_t>(Call0(0xfb85bc, Regs{holder})) <= Get<int32_t>(holder + 0x18));
        Set<uint8_t>(r + 0x6b, CallHookedAt(Method(thing, 0x90), Regs{thing}).x0 & 1);
        Set<uint8_t>(r + 0x6f, 1);
        Set<int32_t>(r + 0x74, 0x1e);
        CallHooked(0x8b7180, Regs{state, r});
        states = Call0(0x123dbe4, Regs{});
        node = placing(states);
        if (Get<int32_t>(states + 0x7c) < 1 && node) CallHooked(0x708d78, Regs{states, Ptr(node + 0x28), 0, 0});
      }
    }
    return done();
  }

  // The inventory's Sell button: what is to be sold is kept at store +0x2e0 and a confirmation is asked for, with
  // the amount and the name of what a building pays back.
  if (IdIn(kIdSecond, 0x4acb, id, n)) {
    const uint64_t holder = Call0(0x94b3d4, Regs{card_of()});
    if (!holder) return true;
    Set<uint64_t>(store + 0x2e0, holder);
    TempString message, unit;
    uint64_t key = At(0x3c5e75);  // "UI_SellConfirm"
    uint64_t name = 0;
    int32_t amount = 0;
    if (const uint64_t thing = Ptr(holder)) {
      const int32_t sort = static_cast<int32_t>(CallHookedAt(Method(thing, 0x48), Regs{thing}).x0);
      if (sort == 1 || sort == 2 || sort == 6) name = CallHookedAt(Method(thing, 0x28), Regs{thing}).x0;
      if (sort == 1) {
        const uint64_t price = Call0(0xfd3c6c, Regs{thing});
        uint64_t text = 0, end = 0;
        if (Get<int32_t>(price + 0x10) == 0) {  // cash: "RES_Money_singular" or "_plural"
          amount = Get<int32_t>(price + 0xc);
          text = Call0(0x71d0bc, Regs{At(0x368326), At(amount == 1 ? 0x3bc0e3 : 0x36832b), At(0x3a550c)});
        } else {  // another currency: its own singular or plural name
          const uint64_t currency = Ptr(price);
          amount = Get<int32_t>(currency + 0x10);
          struct {
            uint64_t vtable;
            uint32_t id;
          } which = {At(0x19da378), Get<uint32_t>(currency + 8)};
          const uint64_t list = Ptr(Singleton(kGameData) + 0xb8);
          if (const uint64_t found = CallHookedAt(Method(list, 0x18), Regs{list, Addr(&which), 1}).x0) {
            uint64_t text_id = Ptr(found + (amount == 1 ? 0xe0 : 0xe8));
            text = Call0(kLocalise, Regs{Call0(0x13d38f0, Regs{Addr(&text_id)}), 0});
          } else {
            text = At(0x36d240);  // "*MISSING"
            end = text + 8;
          }
        }
        if (!end) end = text + std::strlen(reinterpret_cast<const char*>(text));
        CallHooked(kAssign, Regs{unit.at(), text, end});
        if (Get<int32_t>(thing + 0x278) == 1) key = At(0x35547c);  // "UI_SellLimitedConfirm"
      }
    }
    TempString number;
    CallHooked(0x70047c, Regs{number.at(), At(0x34bca6), static_cast<uint32_t>(amount)});  // "%d"
    uint64_t parts[2] = {number.text(), unit.text()};
    CallHooked(0x1431a48, Regs{Call0(0x71cb3c, Regs{}), message.at(), key, Addr(parts), 2});
    const uint64_t popups = Singleton(kPopups);
    const uint64_t body = message.text();
    uint64_t texts = Call0(0x71cb3c, Regs{});
    const uint64_t confirm = CallHookedAt(Method(texts, 0x10), Regs{texts, At(0x3dccdd), 0}).x0;  // "GEN_Confirm"
    texts = Call0(0x71cb3c, Regs{});
    const uint64_t cancel = CallHookedAt(Method(texts, 0x10), Regs{texts, At(0x388a95), 0}).x0;  // "GEN_Cancel"
    CallHookedStack(0xbc0d00, Regs{popups, 10, body, name, confirm, cancel, 0, 0}, {0, 0});
    return true;
  }

  // The plain cards: a character collection (kind 7) opens its screen through the screen queue, a cutscene
  // (kind 8) runs its script.
  if (IdIn(kIdPlain, 0x3f0, id, n)) {
    const uint64_t card = card_of();
    const int32_t kind = Get<int32_t>(card + kCardType);
    if (kind == 7) {
      const uint64_t collection = Call0(0x94b410, Regs{card});
      const uint64_t request = Call0(kCalloc, Regs{1, 0x18});  // the queue frees it
      Set<uint64_t>(request, collection);
      Set<uint8_t>(request + 0x10, 1);
      const uint64_t queue = Singleton(kScreenQueue);
      CallHooked(0x1262048, Regs{queue, 8, request});
      CallHooked(0x1262210, Regs{queue});
      Click();
    } else if (kind == 8) {
      const uint64_t video = Call0(0x94b42c, Regs{card});
      const uint64_t scripts = Singleton(kScripts);
      const uint64_t script = Call0(0x1224614, Regs{video});
      uint64_t args[3] = {0, 0, 0};
      CallHooked(0xf76960, Regs{Addr(args), 0});
      CallHooked(kRunScript, Regs{scripts, script, 0, Addr(args), 0, 1, 0, 0});
      CallHooked(0xf77088, Regs{Addr(args)});
      if (args[0]) Call(kDeleteArray, Regs{args[0]});
    }
    return true;
  }

  // A card's "i" button: its information bubble, one routine per kind of thing sold. Each fills the popups'
  // record (+0x78: the thing in a field of its own, +0x30 the card's group, +0x4e premium) and shows it (0xbc1ef0).
  if (IdIn(kIdInfo, 0x1b7a, id, n) || IdIn(kIdInfoOffered, 0x1f63, id, n)) {
    const uint64_t card = card_of();
    const uint64_t anchor = Ptr(card + 0xf8);  // the card's +0xf8, handed on as it is
    CallHooked(0xedad74, Regs{Singleton(kInfoNote), Ptr(At(0x1abce60))});
    const int32_t kind = Get<int32_t>(card + kCardType);
    // (popups, thing, +0xf8 of the card, whether the card is in the first half of the page, premium, its group)
    const auto info = [&](uint64_t fn, uint64_t thing, bool premium, bool five) {
      const uint64_t popups = Singleton(kPopups);
      const uint64_t half = Call0(0xc03360, Regs{menu, static_cast<uint32_t>(n)}) & 1;
      const uint64_t group = Get<uint8_t>(card + kCardTaken) ? Ptr(card + kCardGroupKey) : 0;
      if (five) CallHooked(fn, Regs{popups, thing, anchor, half, group});
      else CallHooked(fn, Regs{popups, thing, anchor, half, premium ? 1u : 0u, group});
    };
    if (const uint64_t building = Call0(0x94b1c8, Regs{card})) {
      info(0xbc22d0, building, kind == 3, false);
    } else if (const uint64_t character = Call0(0x94b270, Regs{card})) {
      info(0xbc2390, character, kind == 4, false);
    } else if (const uint64_t consumable = Call0(0x94b2e0, Regs{card})) {
      info(0xbc2330, consumable, kind == 5, false);
    } else if (const uint64_t script = Call0(0x94b448, Regs{card})) {
      info(0xbc23f0, script, false, true);
    } else if (const uint64_t other = Call0(0x94b39c, Regs{card})) {
      info(0xbc244c, other, false, false);
    }
    Click();
    return true;
  }

  if (IdIn(0xaa23, 0xaa26, id, n) || IdIn(0xaa27, 0xaa2a, id, n)) {  // a filter tab of the page
    Click();
    const uint64_t cat = Ptr(store + kCurrent);
    if (static_cast<uint32_t>(n) == Get<uint32_t>(cat + kCatFilter)) return true;
    Set<uint32_t>(cat + kCatFilter, static_cast<uint32_t>(n));
    Set<int32_t>(cat + kCatFocus, -1);
    SetStart(store, -1, n, 0);
    CallHooked(kGoToCategory, Regs{store, Ptr(store + kCurrent)});
    return true;
  }

  if (id >= 0xa954 && id <= 0xa956) {  // the three fixed category buttons
    if (const uint64_t cat = Ptr(store + kStoreFixed + 8 * static_cast<uint64_t>(id - 0xa954))) {
      CallHooked(kCategoryNoted, Regs{Ptr(cat + kCatName)});
      CallHooked(kGoToCategory, Regs{store, cat});
    }
    Click();
    return true;
  }
  return false;
}

// Test lever ARC_TEST_STORE_PRESS_AS ("0x1792#2=0xaa24,0x1792#3=0xaa23"): the K-th press of the run whose id is in
// BASE .. BASE + 0x3e8 reaches the handler (the game's or the source one) as the id after "=". For ids no button of
// this store sends: the filter tabs 0xaa23 to 0xaa2a have no button in the main page layout.
// "=>" keeps the pool slot: BASE + slot is sent as the id after "=>" + slot (0x42fa#1=>0x46e3: the first Use button
// pressed is sent as the Sell button of the same card, which this town's inventory does not show).
struct PressAs {
  int32_t base, nth, to, seen;
  bool keep_slot;
};
std::vector<PressAs> g_press_as;

void ReadPressAs() {
  const char* v = Setting("ARC_TEST_STORE_PRESS_AS");
  if (!v) return;
  while (*v) {
    char* end = nullptr;
    PressAs p{};
    p.base = static_cast<int32_t>(std::strtol(v, &end, 0));
    if (*end != '#') break;
    p.nth = static_cast<int32_t>(std::strtol(end + 1, &end, 0));
    if (*end != '=') break;
    p.keep_slot = end[1] == '>';
    p.to = static_cast<int32_t>(std::strtol(end + (p.keep_slot ? 2 : 1), &end, 0));
    g_press_as.push_back(p);
    if (*end != ',') break;
    v = end + 1;
  }
  Log("[store-src] test: ARC_TEST_STORE_PRESS_AS, %d presses are sent as another id\n", static_cast<int>(g_press_as.size()));
}

// The pool slot of a press on a card of a grid page (the slot after the page's is the pane's), or -1.
int32_t GridPressSlot(int32_t id) {
  if (!g_grid_menu || !GridOn()) return -1;
  int32_t n = 0;
  const bool card = IdIn(kIdCard, 0x1790, id, n) || IdIn(kIdExtra, 0x46e2, id, n) || IdIn(kIdSecond, 0x4acb, id, n) ||
                    IdIn(kIdPack, 0x4eb4, id, n) || IdIn(kIdLink, 0x8a8a, id, n);
  const int32_t per_page = g_grid_cols * g_grid_rows;
  if (!card || n < 0 || n > per_page || (n == per_page && (!g_grid_pane_built || g_grid_sel < 0))) return -1;
  return n;
}
void PressAt(Hooked& h, uint64_t store) {
  int32_t id = static_cast<int32_t>(h.X(1));
  int32_t as = -1;
  for (PressAs& p : g_press_as)  // every entry counts the press, so no break
    if (id >= p.base && id <= p.base + 0x3e8 && ++p.seen == p.nth) as = p.keep_slot ? p.to + (id - p.base) : p.to;
  if (as >= 0) {
    Log("[store-src] test: press id %d is sent as %d\n", id, as);
    id = as;
    h.SetX(1, static_cast<uint64_t>(static_cast<uint32_t>(id)));
  }
  const bool by_source = g_press_source && Press(store, id);
  if (!by_source) {
    // The game's own handler finds the card of a slot in the list's rows (0xc0342c), which a grid page does not have:
    // it gets 0, the first card on the page (2026-12-10, run store-drag-pages: Boardwalk selected, a house placed). So
    // the page's first card is the one pressed while the handler runs.
    const int32_t slot = GridPressSlot(id);
    const uint64_t saved = slot >= 0 ? Call0(0x8f245c, Regs{store}) : 0;
    const int32_t first = saved ? Get<int32_t>(saved) : 0;
    if (saved) {
      const int32_t card = slot == g_grid_cols * g_grid_rows ? g_grid_sel : first + slot;
      Set<int32_t>(saved, card);
      if (g_log) Log("[store-src] Press id %d: the game's handler gets card %d (the page starts at %d)\n", id, card, first);
    }
    h.Original();
    if (saved) Set<int32_t>(saved, first);
  }
  if (!g_log) return;
  Log("[store-src] Press id %d (%s)\n", id, by_source ? "source" : "game");
  LogStore("Press", store, static_cast<uint64_t>(static_cast<uint32_t>(id)));
}
void PressHook(Hooked& h) { PressAt(h, h.X(0)); }
void PressViewHook(Hooked& h) { PressAt(h, h.X(0) - 8); }  // 0x8fa718: the store seen as its press listener

// Each of these methods exists twice in the game: the menu's own (x0 the menu) and a copy in the table the list
// calls through (x0 the menu + 0x2d0, or + 0x2d8 for the picture loader). The list uses the second set; both are
// hooked and run the same source.
constexpr uint64_t kListView = 0x2d0;

// What the game or the source made for one card, as a line that is the same for both.
void CardBuilt(Hooked& h, uint64_t menu) {
  const uint64_t out = h.X(3);
  const int32_t index = static_cast<int32_t>(h.X(1)), slot = static_cast<int32_t>(h.X(2));
  const uint64_t block = Ptr(menu + kMenuBlock);
  const uint64_t from = block ? Ptr(block + 8) : 0;
  if (g_cards_source) h.SetX(0, Card(menu, index, slot, out));
  else h.Original();
  // Test only (ARC_TEST_STORE_CARD_SCALE): scales a category card's top element, to see whether what hangs from an
  // element is drawn at its scale.
  static const float test_scale = [] {
    const char* v = Setting("ARC_TEST_STORE_CARD_SCALE");
    return v ? static_cast<float>(std::atof(v)) : 0.0f;
  }();
  if (test_scale > 0.0f && h.X(0) && Ptr(menu + kMenuCards) == Ptr(menu + kMenuCardsMain) &&
      !FrontPage(Ptr(menu + kMenuCategory)))
    Call(0x13fb5b4, Regs{h.X(0)}.S(0, test_scale).S(1, test_scale));
  if (!g_log || !block) return;
  const uint64_t to = Ptr(block + 8), e = h.X(0);
  const char* what = Ptr(menu + kMenuCards) != Ptr(menu + kMenuCardsMain) ? "grid row"
                     : FrontPage(Ptr(menu + kMenuCategory)) ? "front card" : "card";
  Log("[store-src] Card %s: index %d slot %d width %d scale %.2f at %lld, %llu bytes, hash %016llx\n", what, index, slot,
      Get<int32_t>(out), Get<float>(Ptr(menu + kMenuCards) + kCsScale),
      e ? static_cast<long long>(e - from) : -1LL, static_cast<unsigned long long>(to - from),
      static_cast<unsigned long long>(to >= from ? HashBuilt(from, to, nullptr) : 0));
}
void CardHook(Hooked& h) { CardBuilt(h, h.X(0)); }
void CardListHook(Hooked& h) { CardBuilt(h, h.X(0) - kListView); }  // 0xc04e88

void BlankAt(Hooked& h, uint64_t menu, bool last) {
  if (g_cards_source) h.SetX(0, BlankEnd(menu, static_cast<int32_t>(h.X(1)), h.X(3), last));
  else h.Original();
  if (g_log)
    Log("[store-src] Blank %s: width %d, element %d\n", last ? "last" : "first", Get<int32_t>(h.X(3)), h.X(0) ? 1 : 0);
}
void BlankFirstHook(Hooked& h) { BlankAt(h, h.X(0), false); }
void BlankFirstListHook(Hooked& h) { BlankAt(h, h.X(0) - kListView, false); }  // 0xc03be4
void BlankLastHook(Hooked& h) { BlankAt(h, h.X(0), true); }
void BlankLastListHook(Hooked& h) { BlankAt(h, h.X(0) - kListView, true); }  // 0xc03cac

void ReleaseSlotAt(Hooked& h, uint64_t menu) {
  if (g_log) Log("[store-src] ReleaseSlot %d\n", static_cast<int>(h.X(1)));
  if (g_cards_source) ReleaseSlot(menu, static_cast<int32_t>(h.X(1)));
  else h.Original();
}
void ReleaseSlotHook(Hooked& h) { ReleaseSlotAt(h, h.X(0)); }
void ReleaseSlotListHook(Hooked& h) { ReleaseSlotAt(h, h.X(0) - kListView); }  // 0xc0387c

void LoadPictureAt(Hooked& h, uint64_t menu) {
  if (g_cards_source) LoadPicture(menu, h.X(1), h.X(2), h.X(3), h.X(4));
  else h.Original();
}
void LoadPictureHook(Hooked& h) { LoadPictureAt(h, h.X(0)); }
void LoadPictureListHook(Hooked& h) { LoadPictureAt(h, h.X(0) - 0x2d8); }  // 0xc06138

// Methods 37 to 43 and 46 to 50: what the list and the store read from the menu. Each entry: the menu's own
// routine and the list's copy of it.
struct MenuValue {
  uint64_t own, list;
  int what;
};
constexpr MenuValue kMenuValues[] = {
    {0xc062e0, 0xc062f0, 0},   // byte +0x381
    {0xc062e8, 0xc062f8, 1},   // int +0x374
    {0xc03560, 0xc03578, 2},   // cards in the list, 0 with no card state
    {0xc03590, 0xc035ec, 3},   // the first card on screen
    {0xc03644, 0xc0365c, 4},   // slots on screen, 4 with no card state
    {0xc03740, 0xc0374c, 5},   // the last card that can be first
    {0xc03758, 0xc03798, 6},   // whether the card's row mark is set (always on the grid)
    {0xc03940, 0xc03958, 7},   // the list element
    {0xc03970, 0xc03988, 8},   // the order ints
    {0xc039a0, 0xc039b8, 9},   // the cards per slot
    {0xc039d0, 0xc039e8, 10},  // the slot buffers
    {0xc03a00, 0xc03a0c, 11},  // bytes per card
};
void MenuValueHook(Hooked& h) {
  if (!g_cards_source) {
    h.Original();
    return;
  }
  const uint64_t target = h.Target() - Base();
  uint64_t menu = h.X(0);
  int what = -1;
  for (const MenuValue& m : kMenuValues) {
    if (m.own == target) what = m.what;
    if (m.list == target) what = m.what, menu -= kListView;
  }
  const uint64_t cards = Ptr(menu + kMenuCards), store = Ptr(menu + kMenuStore);
  uint64_t v = 0;
  switch (what) {
    case 0: v = Get<uint8_t>(menu + kMenuFlag381); break;
    case 1: v = Get<uint32_t>(menu + 0x374); break;
    case 2: v = cards ? Get<uint32_t>(cards + kCsCount) : 0; break;
    case 3: {  // the category's own start on a card page, else the grid's; 0 when the store has neither
      uint64_t at = 0;
      if (cards == Ptr(menu + kMenuCardsMain) && Call0(0x8f245c, Regs{store})) at = Call0(0x8f245c, Regs{store});
      else if (Call0(0x8f9240, Regs{store})) at = Call0(0x8f9240, Regs{store});
      v = at ? Get<uint32_t>(at) : 0;
      break;
    }
    case 4: v = cards ? Get<uint32_t>(cards + kCsPerPage) : 4; break;
    case 5: v = Get<uint32_t>(cards + kCsLastStart); break;
    case 6:
      v = cards == Ptr(menu + kMenuCardsMain)
              ? (Get<uint8_t>(CardOf(menu, static_cast<int32_t>(h.X(1))) + kCardRowMark) != 0) : 1;
      break;
    case 7: v = cards ? Ptr(cards + kCsList) : 0; break;
    case 8: v = cards ? Ptr(cards + kCsOrder) : 0; break;
    case 9: v = cards ? Ptr(cards + kCsCards) : 0; break;
    case 10: v = cards ? Ptr(cards + kCsBuffers) : 0; break;
    case 11: v = Get<uint32_t>(cards + kCsCardBytes); break;
    default:
      h.Original();
      return;
  }
  h.SetX(0, v);
}

void InstallCardHooks() {
  // Test lever ARC_TEST_STORE_CARD_HOOKS=MASK: which groups of hooks are put in (1 blanks, 2 release, 4 pictures,
  // 8 the values); all without it.
  const long mask = SettingLong("ARC_TEST_STORE_CARD_HOOKS", 15);
  Hook(0xc03de4, CardHook);
  Hook(0xc04e88, CardListHook);
  if (mask & 1) {
    Hook(0xc03adc, BlankFirstHook);
    Hook(0xc03be4, BlankFirstListHook);
    Hook(0xc03bec, BlankLastHook);
    Hook(0xc03cac, BlankLastListHook);
  }
  if (mask & 2) {
    Hook(0xc037d4, ReleaseSlotHook);
    Hook(0xc0387c, ReleaseSlotListHook);
  }
  if (!g_cards_source) return;
  if (mask & 4) {
    Hook(0xc06014, LoadPictureHook);
    Hook(0xc06138, LoadPictureListHook);
  }
  if (mask & 8) {
    for (const MenuValue& m : kMenuValues) {
      Hook(m.own, MenuValueHook);
      Hook(m.list, MenuValueHook);
    }
  }
}

// ---- All and the kind chips (2026-12-08) -------------------------------------------------------------------------
// A category keeps every card it can show in its card list (+0x0 / +0x8, made when the store loads); the display list
// (+0x18) is the part shown, made by BuildDisplay each time the page is shown. Both All and the kind chips read the
// card lists, so no category has to be opened first. An item is the thing a card sells (card +0x98; for types 3 to 5
// a holder whose first word is the thing): the same item in two categories is two cards selling one thing.
uint64_t CardItem(uint64_t card) {
  if (!card) return 0;
  const int32_t type = Get<int32_t>(card + card::kType);
  uint64_t thing = Ptr(card + card::kThing);
  if (type >= 3 && type <= 5 && thing) thing = Ptr(thing);
  return thing;
}

// The categories All draws from, in this order: the three fixed ones (Characters, Buildings, Decorations), then the
// store's list as the column shows it (without General Settings).
std::vector<uint64_t> AllSources(uint64_t store) {
  std::vector<uint64_t> cats;
  for (int i = 0; i < 3; ++i)
    if (const uint64_t c = Ptr(store + kStoreFixed + 8 * static_cast<uint64_t>(i))) cats.push_back(c);
  const int32_t n = static_cast<int32_t>(Call0(0x8fd99c, Regs{store}));
  for (int32_t i = 0; i < n && i < 200; ++i) {
    const uint64_t c = Ptr(Ptr(store + kStoreCategories) + 8 * static_cast<uint64_t>(i));
    if (!c || std::strcmp(CatName(c), "GlobalSettings_Category") == 0) continue;
    if (std::find(cats.begin(), cats.end(), c) == cats.end()) cats.push_back(c);
  }
  return cats;
}

// The kind sets: the items of the fixed categories' card lists.
std::vector<uint64_t> g_kind_items[3];
void KindsRefresh() {
  const uint64_t store = Ptr(At(0x1ae47e0));
  for (int k = 0; k < 3; ++k) {
    g_kind_items[k].clear();
    const uint64_t c = store ? Ptr(store + kStoreFixed + 8 * static_cast<uint64_t>(k)) : 0;
    if (!c) continue;
    for (uint64_t p = Ptr(c + kCatCards), e = Ptr(c + kCatCards + 8); p && p < e; p += 8)
      if (const uint64_t item = CardItem(Ptr(p))) g_kind_items[k].push_back(item);
    std::sort(g_kind_items[k].begin(), g_kind_items[k].end());
  }
  static int logged = 0;
  if (g_log || logged++ < 2)
    Log("[store-src] Kind chips: %s %zu items, %s %zu, %s %zu\n",
        store && Ptr(store + kStoreFixed) ? CatName(Ptr(store + kStoreFixed)) : "-", g_kind_items[0].size(),
        store && Ptr(store + kStoreFixed + 8) ? CatName(Ptr(store + kStoreFixed + 8)) : "-", g_kind_items[1].size(),
        store && Ptr(store + kStoreFixed + 16) ? CatName(Ptr(store + kStoreFixed + 16)) : "-", g_kind_items[2].size());
}
int KindMask(uint64_t card) {
  const uint64_t item = CardItem(card);
  int mask = 0;
  for (int k = 0; k < 3; ++k)
    if (item && std::binary_search(g_kind_items[k].begin(), g_kind_items[k].end(), item)) mask |= 1 << k;
  return mask;
}

// All's card list: every source's cards, the first card of each item (a card list's own order, sources in order).
// Held in a game vector so the game's code can read it like a category's own list.
void AllCards(uint64_t store, GameVec& out) {
  std::vector<uint64_t> seen;
  size_t total = 0;
  const std::vector<uint64_t> cats = AllSources(store);
  for (const uint64_t c : cats) {
    for (uint64_t p = Ptr(c + kCatCards), e = Ptr(c + kCatCards + 8); p && p < e; p += 8) {
      const uint64_t card = Ptr(p);
      const uint64_t item = CardItem(card);
      ++total;
      if (!card || !item || std::find(seen.begin(), seen.end(), item) != seen.end()) continue;
      seen.push_back(item);
      out.Push(card);
    }
  }
  Log("[store-src] All: %d cards from %zu categories (%zu listed, %zu repeats left out)\n", out.count(), cats.size(),
      total, total - static_cast<size_t>(out.count()));
}

}  // namespace

namespace detail {

void StoreKindsRefresh() { KindsRefresh(); }
int StoreKindMask(uint64_t card) { return KindMask(card); }

// The sort and filter bar's set, for store.cpp's display builder hook (see g_bar).
bool StoreBarOn() { return g_bar && GridPaneOn() && g_grid_mock; }
bool StoreInventoryCat(uint64_t cat) { return InventoryCat(cat); }
// The pages the bar's filters and sort leave alone: the inventory, and the store menu's pages that are not the store's
// own (the cutscenes, Videos; the character collections, CharacterSets). Their cards have no price, state or kind
// for the filters to keep, so any filter on emptied them (Nick 2026-12-11: "with filters on its empty").
bool StoreBarSkipsCat(uint64_t cat) {
  if (InventoryCat(cat)) return true;
  const char* n = cat ? CatName(cat) : nullptr;
  return n && (std::strcmp(n, "Videos") == 0 || std::strcmp(n, "CharacterSets") == 0);
}
int StoreBarFilters() { BarLoad(); return BarFilters(); }
int StoreBarSort() { BarLoad(); return g_bar_sort; }
bool StoreBarTakeReset() {
  const bool r = g_bar_reset;
  g_bar_reset = false;
  return r;
}
std::string StoreCardName(uint64_t card) { return CardName(card); }
bool StoreCardLocked(uint64_t card) { return CardLocked(card); }
bool StoreCardShowsAmount(uint64_t card) { return CardPrice(card).coin; }
// The currency a card costs when it is neither cash nor donuts (the first of the cost's list, as CardPrice shows it).
bool StoreCardCurrency(uint64_t card, uint32_t* id, int32_t* amount) {
  const int32_t type = card ? Get<int32_t>(card + 0x90) : -1;
  if (type < 0 || type > 0xb) return false;
  const uint64_t cost = Call0(card::kCost, Regs{card});
  if (!cost || Get<int32_t>(cost + 8) > 0 || Get<int32_t>(cost + 0xc) > 0 || Get<int32_t>(cost + 0x10) <= 0) return false;
  const uint64_t first = Ptr(cost);
  if (!first) return false;
  *id = Get<uint32_t>(first + 8), *amount = Get<int32_t>(first + 0x10);
  return true;
}
bool StoreCardAffordable(uint64_t card) {  // the game's own check of the other currencies: 0x110f380(player, cost)
  const uint64_t player = Call0(0x110e0f0, Regs{}), cost = Call0(card::kCost, Regs{card});
  return !player || !cost || (Call0(0x110f380, Regs{player, cost}) & 1) != 0;
}
void StoreBarCurrencies(const std::vector<std::pair<uint32_t, int>>& used) {  // id, cards; for the page being built
  std::vector<std::pair<uint32_t, int>> by_use = used;
  std::stable_sort(by_use.begin(), by_use.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  g_bar_currencies.clear();
  const uint64_t currencies = by_use.empty() ? 0 : Ptr(Singleton(kGameData) + 0xb8);
  for (const auto& [id, cards] : by_use) {
    uint64_t key[2] = {At(0x19da378), id};
    const uint64_t record = currencies ? CallHookedAt(Method(currencies, 0x18), Regs{currencies, Addr(key), 1}).x0 : 0;
    if (!record) continue;
    BarCurrency c;
    c.id = id;
    if (const uint64_t s = Call0(0xf5f1bc, Regs{record})) c.name = reinterpret_cast<const char*>(s);
    if (const uint64_t s = Call0(kIdText, Regs{record + 0xf0}); s && *reinterpret_cast<const char*>(s))
      c.picture = std::string(reinterpret_cast<const char*>(s)) + "_md.rgb";  // (as 0xf5f274 makes the price's)
    if (c.name.empty()) continue;
    if (g_log) Log("[store-src] Bar currency: %s on %d cards, picture %s\n", c.name.c_str(), cards, c.picture.c_str());
    g_bar_currencies.push_back(std::move(c));
  }
}
bool StoreBarCurrencyIs(uint32_t id) {  // the currency filtered on
  for (const BarCurrency& c : g_bar_currencies)
    if (c.id == id) return c.name == g_bar_currency;
  return false;
}
// Wheel notches over the category column (screen pixels) move its categories when they do not all fit; true: taken.
bool StoreGridColumnWheel(uint64_t menu, int x, int notches) {
  if (!menu || g_grid_menu != menu || !g_col_last || !notches) return false;
  if (static_cast<float>(x) >= g_col_mid + (g_col_x1 - g_col_mid) * g_size_scale) return false;
  if (ColumnStep(notches)) g_grid_relay = true;
  if (g_log) Log("[store-src] Grid column: wheel %d, first category %d of at most %d\n", notches, g_col_first, g_col_last);
  return true;
}
// A building's earnings per hour (2026-12-08, Nick: sorts "by cash per hour and by xp per hour"): its job (building
// +0x1b8; buildings.xml Job time and Reward money / xp), the job's time in seconds from the game's own 0xec5bbc(job)
// (job +0xbc plus the evaluated adjustment, s0; what the info line's "Every 3m" is made from, 0x11cd924), and each
// reward's amount and currency picture as the pane reads them (CardFacts: 0xec24f4, 0x82d2f0, 0x82d14c).
bool StoreCardEarnings(uint64_t card, double* cash_hour, double* xp_hour) {
  *cash_hour = *xp_hour = 0;
  const uint64_t building = Call0(card::kBuilding, Regs{card});
  const uint64_t job = building ? Ptr(building + 0x1b8) : 0;
  const uint64_t rewards = job ? Call0(0xec24f4, Regs{job, 0}) : 0;
  if (!rewards) return false;
  const double seconds = Call(0xec5bbc, Regs{job}).s0;
  if (!(seconds > 0)) return false;
  const uint32_t n = static_cast<uint32_t>(Call0(0x103fc38, Regs{rewards}));
  for (uint32_t k = 0; k < n && k < 4; ++k) {
    TempString first, second, amount;
    CallHooked(0x82d2f0, Regs{job, 0, k, first.at(), second.at()});
    CallHooked(0x82d14c, Regs{rewards, k}.X(8, amount.at()));
    const std::string a = StringOf(amount.at()), p = StringOf(first.at());
    const double per_hour = std::atof(a.c_str()) * 3600.0 / seconds;
    if (p.find("MONEY") != std::string::npos) *cash_hour += per_hour;
    else if (p.find("_XP") != std::string::npos) *xp_hour += per_hour;
  }
  if (g_log)
    Log("[store-src] Earnings: %s every %.0f s, %.1f cash and %.1f XP an hour\n", CardName(card).c_str(), seconds,
        *cash_hour, *xp_hour);
  return *cash_hour > 0 || *xp_hour > 0;
}

// A "Go to" target (Nick 2026-12-07: "it should select that building so the details pane shows it right away"): the
// page opens with its first row at the target (the focus), and GridCards keeps a selection that is on the page.
void StoreGridSelect(uint64_t cat, int32_t index) {
  if (!cat || index < 0) return;
  g_grid_sel_cat = cat;
  g_grid_sel = index;  // (no re-lay asked: the page is laid right after this list is built)
  if (g_log) Log("[store-src] Grid select: card %d (go to)\n", index);
}

// For store.cpp's hook on 0x99d1b8: the display list from source, or the game's own when ARC_SRC_STORE=0.
bool StoreDisplaySource(Hooked& h) {
  const uint64_t cat = h.X(0), shown = h.X(1);
  const int32_t per_page = static_cast<int32_t>(h.X(2));
  const DisplaySaved was = ForceDisplay(cat);
  if (g_source && AllShowing(cat)) {
    // All: the host's card list is swapped for every category's cards while its list is built, then put back (the
    // display list keeps pointers to the cards, which stay owned by their own categories).
    GameVec all;
    AllCards(Ptr(At(0x1ae47e0)), all);
    const uint64_t b = Ptr(cat + kCatCards), e = Ptr(cat + kCatCards + 8), c = Ptr(cat + kCatCards + 16);
    Set<uint64_t>(cat + kCatCards, all.begin);
    Set<uint64_t>(cat + kCatCards + 8, all.end);
    Set<uint64_t>(cat + kCatCards + 16, all.cap);
    g_building_all = true;
    BuildDisplay(cat, shown, per_page);
    g_building_all = false;
    Set<uint64_t>(cat + kCatCards, b);
    Set<uint64_t>(cat + kCatCards + 8, e);
    Set<uint64_t>(cat + kCatCards + 16, c);
  } else if (g_source) {
    BuildDisplay(cat, shown, per_page);
  } else {
    h.Original();
  }
  LogDisplay(cat, per_page);
  UnforceDisplay(cat, was);
  return true;
}

// For store.cpp's hook on 0xc0146c: the build from source (true), or false when the caller must run the game's.
bool StoreBuildSource(Hooked& h) {
  const uint64_t menu = h.X(0);
  if (g_source) Build(menu, h.X(1), h.X(2));
  else h.Original();
  LogMenu("Build", menu);
  return true;
}

// ARC_TRACE_STORE_PICTURES=1: logs every picture file a menu asks for. MenuManager's queue 0x129468c(manager, kind,
// element, file name, group) is where each file picture's name arrives; the group is the menu id (91 the store).
// Used to learn which file the store shows for each card (the new store's pictures must be the same ones).
void PictureQueueHook(Hooked& h) {
  const uint64_t name = h.X(3);
  Log("[store-pic] kind %d group %d file %s\n", static_cast<int>(h.X(1)), static_cast<int>(h.X(4)),
      name ? reinterpret_cast<const char*>(name) : "(null)");
  h.Original();
}
// With it, the store provider's picture method 0x951404(provider, element index, page, instance, ...): which element
// of which page asked for which file (the queue line follows it).
void PictureNameHook(Hooked& h) {
  const uint64_t index = h.X(1), page = h.X(2), instance = h.X(3);
  h.Original();
  const uint64_t r = h.X(0);
  const char* s = r ? reinterpret_cast<const char*>(r) : nullptr;
  Log("[store-pic] provider page %d element %d instance %d -> %s\n", static_cast<int>(page), static_cast<int>(index),
      static_cast<int>(instance), s && *s ? s : "(none)");
}

int StoreGridCols() { return GridOn() ? g_grid_cols : 0; }
int StoreGridRows() { return GridOn() ? g_grid_rows : 0; }
bool StoreGridFeatured() { return GridOn() && g_grid_panel && g_grid_featured && g_glue_source; }
bool StoreGridFramed() { return GridOn() && g_grid_panel; }
// Featured's rows (FeaturedRows): the first card of the row `delta` rows on from the one the page starts at, held so
// the last page is full of rows; -1 when the page is not Featured with its groups.
int32_t StoreGridFeaturedStep(uint64_t menu, int32_t cur, int32_t delta) {
  if (!menu || !GridFeaturedSections(menu)) return -1;
  const std::vector<FeaturedRow> rows = FeaturedRows(Ptr(menu + kMenuCategory), g_grid_cols);
  if (rows.empty()) return -1;
  const int32_t last = std::max(0, static_cast<int32_t>(rows.size()) - g_grid_rows);
  const int32_t r = std::min(last, std::max(0, FeaturedRowOf(rows, cur) + delta));
  return rows[static_cast<size_t>(r)].start;
}
void StoreGridKeepSize(uint64_t menu, const char* where) { KeepSize(menu, where); }
void StoreGridClosed() {
  g_glide_list = 0, g_glide_first = -1, g_glide_dur = 0, g_glide_pending = false;
  g_sb_list = 0, g_sb_held = false, g_drag_held = false;
  g_pull = kPullNone, g_rows_last = 0;
  g_hidden_pictures.clear();
  g_inv_all = 0;
}  // the store is not open
bool StoreGridRelayDue() {  // a new selection on a grid page, or pictures to measure: asked once a frame
  if (g_grid_await > 0 && --g_grid_await == 0) g_grid_relay = true;
  const bool due = g_grid_relay;
  g_grid_relay = false;
  return due;
}
// A drag of the grid's rows (2026-12-08, Nick: the drag went past the top). The rows' list (BGMenuScrollable) moves its
// scroll +0x11c by the pointer while held (+0x114 set by its touch begin 0x1406840, cleared by its end 0x1406b84) and
// its clamp 0x1406a64 holds it within one row either side of rest (-row), as the list is laid three rows taller than its
// rows' area would need. At the first row there is no row above and at the last row none below, so the scroll is held
// at rest towards that end. On release: past half a row, the page steps a row (the new page starts where the drag left
// the rows and glides the rest of the way, as a wheel notch would); less, the rows glide back to rest with the list's
// own glide (+0x1cc start, +0x1d0 length, +0x1d4/+0x1d8 from, +0x1dc/+0x1e0 change, +0x192 x held), which replaces the
// fling its end started.
int SbDragStep() {
  const uint64_t sb = g_sb_list;
  if (!sb || !g_sb_thumb || g_sb_last_row <= 0 || g_sb_span <= 0.0f || !Readable(sb + 0x100, 0xe8)) {
    g_sb_held = false;
    return 0;
  }
  const auto row_at = [](float dy) {
    const float t = std::min(g_sb_span, std::max(0.0f, g_sb_ty - g_sb_y0 + dy));
    return static_cast<int32_t>(std::lround(t / g_sb_span * static_cast<float>(g_sb_last_row)));
  };
  if (Get<uint8_t>(sb + 0x114)) {
    // The pointer's travel since the press (the list adds the pointer's moves to its scroll); the thumb follows it.
    g_sb_dy = (Get<float>(sb + 0x11c) + g_sb_far) / std::max(0.5f, g_size_scale);
    const float ty = g_sb_y0 + std::min(g_sb_span, std::max(0.0f, g_sb_ty - g_sb_y0 + g_sb_dy));
    CallHooked(kSetPosition, Regs{g_sb_thumb}.S(0, g_sb_x).S(1, std::round(ty)).S(2, 0.0f));
    if (!g_sb_held && g_log) Log("[store-src] Grid scrollbar: held at row %d\n", g_sb_row);
    g_sb_held = true;
    return 0;
  }
  if (!g_sb_held) return 0;
  g_sb_held = false;
  // Stop the fling its end started, and put it back at rest for the next press.
  Set<int32_t>(sb + 0x1d0, 0), Set<float>(sb + 0x11c, -g_sb_far);
  const int32_t row = row_at(g_sb_dy);
  if (g_log) Log("[store-src] Grid scrollbar: let go %.1f down, row %d -> %d\n", g_sb_dy, g_sb_row, row);
  g_sb_dy = 0;
  return row - g_sb_row;
}
// Rows let go d pixels from rest (less: moved up), the page then stepping `step` rows: they glide the rest of the way.
void SettleRows(uint64_t list, float d, int step) {
  const int32_t now = GlideClock();
  if (step != 0) {
    // The lay that follows puts the rows at GlideOffset() + step rows from its rest, the place they were dropped.
    g_glide_from = d, g_glide_dur = std::max(1, g_glide_ms), g_glide_pending = true, g_glide_t0 = now;
  } else if (std::fabs(d) >= 0.5f) {
    Set<int32_t>(list + 0x1cc, now), Set<int32_t>(list + 0x1d0, std::max(1, g_glide_ms));
    Set<float>(list + 0x1d4, 0.0f), Set<float>(list + 0x1d8, d - g_glide_row);
    Set<float>(list + 0x1dc, 0.0f), Set<float>(list + 0x1e0, -d);
    Set<uint8_t>(list + 0x192, 1), Set<uint8_t>(list + 0x193, 0);
    g_glide_from = d, g_glide_dur = std::max(1, g_glide_ms), g_glide_pending = false, g_glide_t0 = now;
  }
}
uint64_t RowsList() {  // the rows' own list, 0 on a page without one (Featured's groups: it moves by whole rows)
  return g_glide_list && g_glide_first >= 0 && g_glide_row > 0.0f && Readable(g_glide_list + 0x100, 0xe8) ? g_glide_list : 0;
}
// A press at (x, y), window pixels, that has become a drag: true when it is on the rows or the scrollbar of a page
// that scrolls, and the mouse has them from here. The root is drawn at its set position (StoreUiSize) and scale.
bool StoreGridPullStart(uint64_t menu, int x, int y) {
  if (!menu || g_grid_menu != menu || g_rows_last <= 0 || g_rows_h <= 0.0f) return false;
  const bool scaled = g_size_menu == menu;
  const float s = scaled ? g_size_scale : 1.0f;
  const float rx = (static_cast<float>(x) - static_cast<float>(scaled ? g_size_x - g_size_home_x : 0)) / s;
  const float ry = (static_cast<float>(y) - static_cast<float>(scaled ? g_size_y - g_size_home_y : 0)) / s;
  if (rx < g_rows_x0 || rx >= g_bar_x1 || ry < g_rows_y0 || ry >= g_rows_y1) return false;
  g_pull = rx < g_rows_x1 ? kPullRows : kPullBar;
  g_pull_let_go = false, g_pull_cat = Ptr(menu + kMenuCategory), g_pull_y = y, g_pull_lays = 0;
  // From where the rows are drawn now, part of the way when a glide is running.
  g_pull_from = static_cast<float>(g_rows_cur) - (RowsList() ? GlideOffset() / g_glide_row : 0.0f);
  g_pull_at = g_pull_from;
  g_glide_dur = 0, g_glide_pending = false;
  if (g_log) Log("[store-src] Grid pull: %s held at row %.2f of %d\n", g_pull == kPullRows ? "rows" : "scrollbar", g_pull_from, g_rows_last);
  return true;
}
void StoreGridPullTo(int y) {
  if (!g_pull || g_pull_let_go) return;
  const float travel = static_cast<float>(y - g_pull_y) / std::max(0.5f, g_size_scale);
  const float rows = g_pull == kPullRows ? -travel / g_rows_h
                     : g_sb_span > 0.0f ? travel / g_sb_span * static_cast<float>(g_rows_last) : 0.0f;
  g_pull_at = std::min(static_cast<float>(g_rows_last), std::max(0.0f, g_pull_from + rows));
  if (const uint64_t list = RowsList()) {
    const float d = std::min(1.0f, std::max(-1.0f, static_cast<float>(g_rows_cur) - g_pull_at)) * g_glide_row;
    Set<int32_t>(list + 0x1d0, 0), Set<float>(list + 0x11c, d - g_glide_row);
  }
}
void StoreGridPullEnd() { g_pull_let_go = true; }
// Once a frame while the mouse has the rows: the rows to step so the page is laid at the row nearest the mouse's.
int PullStep() {
  if (g_rows_last <= 0 || g_grid_menu == 0 || Ptr(g_grid_menu + kMenuCategory) != g_pull_cat) {  // another page
    g_pull = kPullNone;
    return 0;
  }
  const float ahead = g_pull_at - static_cast<float>(g_rows_cur);
  if (!g_pull_let_go) {
    // A little past half way, so a hand resting there does not lay the page back and forth.
    const int step = std::fabs(ahead) > 0.6f ? static_cast<int>(std::lround(g_pull_at)) - g_rows_cur : 0;
    if (step) ++g_pull_lays;
    if (!step && g_sb_thumb && g_sb_list)
      CallHooked(kSetPosition, Regs{g_sb_thumb}.S(0, g_sb_x)
                                   .S(1, std::round(g_sb_y0 + g_sb_span * g_pull_at / static_cast<float>(g_rows_last))).S(2, 0.0f));
    return step;
  }
  // Let go: the nearest row, or the next one in the rows' direction once a third of it has been passed.
  const float moved = g_pull_at - g_pull_from;
  float to = std::round(g_pull_at);
  if (g_pull == kPullRows && moved > 0.0f) to = std::floor(g_pull_at + 2.0f / 3.0f);
  if (g_pull == kPullRows && moved < 0.0f) to = std::ceil(g_pull_at - 2.0f / 3.0f);
  const int32_t row = std::min(g_rows_last, std::max(0, static_cast<int32_t>(to)));
  const int step = row - g_rows_cur;
  if (g_log) Log("[store-src] Grid pull: %s let go at row %.2f (from %.2f), to row %d, %d lay-outs on the way\n",
                 g_pull == kPullRows ? "rows" : "scrollbar", g_pull_at, g_pull_from, row, g_pull_lays);
  g_pull = kPullNone;
  if (const uint64_t list = RowsList())
    SettleRows(list, std::min(1.0f, std::max(-1.0f, -ahead)) * g_glide_row, step);
  if (!step && g_sb_thumb && g_sb_list)
    CallHooked(kSetPosition, Regs{g_sb_thumb}.S(0, g_sb_x)
                                 .S(1, std::round(g_sb_y0 + g_sb_span * static_cast<float>(row) / static_cast<float>(g_rows_last))).S(2, 0.0f));
  return step;
}
void StoreGridKeepSelection(bool on) { g_grid_keep_sel = on; }
// The rest is for a finger (a touch screen), which the game's lists follow themselves.
int StoreGridDragStep() {
  if (g_pull) return PullStep();
  if (const int s = SbDragStep()) return s;
  if (g_sb_held) return 0;
  const uint64_t list = g_glide_list;
  if (!list || g_glide_first < 0 || g_glide_row <= 0.0f || !Readable(list + 0x100, 0xe8)) {
    g_drag_held = false;
    return 0;
  }
  const bool held = Get<uint8_t>(list + 0x114) != 0;
  const float rest = -g_glide_row;
  float at = Get<float>(list + 0x11c);
  if (held) {
    if (!g_drag_held) {
      g_drag_pos = at, g_drag_written = at;
      if (g_log) Log("[store-src] Grid drag: held at %.1f (first %d, last %d)\n", at, g_glide_first, g_glide_last);
    } else {
      g_drag_pos += (at - g_drag_written) / std::max(0.5f, g_size_scale);
    }
    const bool top = g_glide_first <= 0, bottom = g_glide_first >= g_glide_last;
    const float hi = top ? rest : rest + g_glide_row, lo = bottom ? rest : rest - g_glide_row;
    g_drag_pos = std::min(hi, std::max(lo, g_drag_pos));
    Set<float>(list + 0x11c, g_drag_pos);
    g_drag_written = g_drag_pos;
    g_drag_held = true;
    return 0;
  }
  if (!g_drag_held) return 0;
  g_drag_held = false;
  at = g_drag_written;  // where the drag left them (the list's end may have started a fling since)
  const float d = at - rest;  // from rest; less is the rows moved up (later cards in view)
  // A third of a row is enough to step: the list does not count the first move of a drag.
  int step = 0;
  if (d < -g_glide_row / 3.0f && g_glide_first < g_glide_last) step = 1;
  else if (d > g_glide_row / 3.0f && g_glide_first > 0) step = -1;
  SettleRows(list, d, step);
  if (g_log) Log("[store-src] Grid drag: released at %.1f from rest, step %d\n", d, step);
  return step;
}

void InstallStoreSource() {
  if (Setting("ARC_TRACE_STORE_PICTURES")) Hook(0x129468c, PictureQueueHook), Hook(0x951404, PictureNameHook);
  g_source = !SettingOff("ARC_SRC_STORE") && !SettingIs("ARC_SRC_STORE", 'g');
  g_log = SettingIs("ARC_SRC_STORE_LOG", '1');
  g_layout_source = !SettingOff("ARC_SRC_STORE_LAYOUT");
  g_helpers_source = !SettingOff("ARC_SRC_STORE_HELPERS");
  g_glue_source = !SettingOff("ARC_SRC_STORE_GLUE");
  g_layout_log = g_log;
  detail::InstallStoreLayoutTest();
  detail::InstallStoreParts(g_source, g_log);
  ReadDisplayForce();
  Log("[store-src] store flow: %s%s\n", g_source ? "from source" : "the game's own",
      g_log ? ", state logged after each call" : "");
  if (!g_source && !g_log) return;
  Hook(0x8efc14, OpenHook);
  Hook(0x8f01b8, ReloadHook);
  Hook(0x8f0aac, SelectHook);
  Hook(0x8f0d28, ShowHook);
  Hook(0xc00400, OpenPageHook);
  Hook(0xc0132c, SizeHook);
  Hook(0x97afb0, ParseItemHook);
  g_cards_source = g_source && !SettingOff("ARC_SRC_STORE_CARDS");
  InstallCardHooks();
  if (const char* grid = Setting("ARC_STORE_GRID")) {  // COLSxROWS; needs the glue, cards and presses from source
    int c = 0, r = 0;
    if (std::sscanf(grid, "%dx%d", &c, &r) == 2 && c >= 3 && c <= 12 && r >= 2 && r <= 4 && g_source && g_glue_source &&
        g_cards_source && !SettingOff("ARC_SRC_STORE_PRESS")) {
      g_grid_cols = c, g_grid_rows = r;
      g_grid_panel = !SettingOff("ARC_STORE_GRID_PANEL");
      g_grid_column = !SettingOff("ARC_STORE_GRID_COLUMN");
      g_grid_featured = !SettingOff("ARC_STORE_GRID_FEATURED");
      g_grid_wide = SettingIs("ARC_STORE_GRID_WIDE", '1');
      g_grid_pane = !SettingOff("ARC_STORE_GRID_PANE");
      g_grid_mock = !SettingOff("ARC_STORE_GRID_MOCK");
      g_grid_glide = !SettingOff("ARC_STORE_GLIDE");
      g_bar = !SettingOff("ARC_STORE_BAR");
      g_glide_ms = static_cast<int>(SettingLong("ARC_STORE_GLIDE_MS", 150));
      if (g_glide_ms < 0) g_glide_ms = 0;
      if (g_glide_ms > 1000) g_glide_ms = 1000;
      g_glide_clip = !SettingOff("ARC_STORE_GLIDE_CLIP");
      if (g_grid_glide) Hook(0x1407264, ListDrawHook);
      Log("[store-src] grid page: %d cards a row, %d rows, glide %d ms\n", c, r, g_grid_glide ? g_glide_ms : 0);
    }
  }
  g_press_source = g_source && !SettingOff("ARC_SRC_STORE_PRESS");
  ReadPressAs();
  Hook(0x8f6494, PressHook);
  Hook(0x8fa718, PressViewHook);
}

}  // namespace detail
}  // namespace mods
