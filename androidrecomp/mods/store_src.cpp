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
//
// ARC_SRC_STORE: default on (these functions from source); 0 the game's own. ARC_SRC_STORE_LOG=1 logs the store's state
// after each of them, in either mode, so a run of each can be compared line by line (tools: diff the [store-src]
// lines). The build (0xc0146c) is hooked by store.cpp, which calls StoreBuildSource here in place of the game's.

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

#include "game.h"
#include "mods_internal.h"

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
bool FrontPage(uint64_t cat) { return cat && Get<uint8_t>(cat + kCatFlagC8) && Get<int32_t>(cat + kCatKind) == 0; }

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
}

// ---- 0xc0132c Size(menu): store menu method 7 -------------------------------------------------------------------------
// After the layout's own sizing (0xb65c24), adds to the menu's running size (+8) what this page's build will make:
// from the largest of several per-element counts the layout left in the menu, the front page (three rows of +0xc0
// cards) and the other pages differently. +0x358 and +0x35c keep the two numbers.
int32_t Max(int32_t a, int32_t b) { return a > b ? a : b; }

void Size(uint64_t menu) {
  CallHooked(0xb65c24, Regs{menu});
  auto I = [&](uint64_t off) { return Get<int32_t>(menu + off); };
  if (FrontPage(Ptr(menu + kMenuCategory))) {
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
  const int32_t n = static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b) + 0x1ae0u);
  Set<int32_t>(menu + 0x358, n);
  const int32_t add = static_cast<int32_t>(static_cast<uint32_t>(n) * 12u + 0xf88u);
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
  CallHooked(kSetVisible, Regs{e, 0});
  Set<uint8_t>(e + 0xcd, 0);
}
void Place(uint64_t e, int32_t x, int32_t y) {
  CallHooked(kSetPosition, Regs{e}.S(0, static_cast<float>(x)).S(1, static_cast<float>(y)).S(2, 0.0f));
}

constexpr int kHelp = 0x23, kGear = 0x26, kCamera = 0x29, kClose = 0x2c;  // main-page name-list indexes

// The build itself reads only menu and arg, but leaves x2 as its caller set it for the layout, which reads three
// (menu, arg, x2: kept in x21 and passed on to the name-list loader 0x1283c78). Passing two crashed the layout.
void Build(uint64_t menu, uint64_t arg, uint64_t x2) {
  CallHooked(0xb65ca4, Regs{menu, arg, x2});
  Set<uint64_t>(menu + 0x330, 0);
  FreeCardTable(menu + 0x338);
  FreeCardTable(menu + 0x340);
  Set<uint64_t>(menu + 0x350, 0);
  CallHooked(0xc01794, Regs{menu, arg});
  if (FrontPage(Ptr(menu + kMenuCategory))) CallHooked(0xc01b58, Regs{menu, arg});
  else CallHooked(0xc02890, Regs{menu, arg});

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

}  // namespace

namespace detail {

// For store.cpp's hook on 0xc0146c: the build from source (true), or false when the caller must run the game's.
bool StoreBuildSource(Hooked& h) {
  const uint64_t menu = h.X(0);
  if (g_source) Build(menu, h.X(1), h.X(2));
  else h.Original();
  LogMenu("Build", menu);
  return true;
}

void InstallStoreSource() {
  g_source = !SettingOff("ARC_SRC_STORE") && !SettingIs("ARC_SRC_STORE", 'g');
  g_log = SettingIs("ARC_SRC_STORE_LOG", '1');
  Log("[store-src] store flow: %s%s\n", g_source ? "from source" : "the game's own",
      g_log ? ", state logged after each call" : "");
  if (!g_source && !g_log) return;
  Hook(0x8efc14, OpenHook);
  Hook(0x8f01b8, ReloadHook);
  Hook(0x8f0aac, SelectHook);
  Hook(0x8f0d28, ShowHook);
  Hook(0xc00400, OpenPageHook);
  Hook(0xc0132c, SizeHook);
}

}  // namespace detail
}  // namespace mods
