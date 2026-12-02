// store_src.cpp -- the game's own store code, rewritten as readable C++ (local, 2026-12-02; BACKLOG "decompilation
// pilot", step 4). Each function here replaces the game's function at the same address and must do exactly what it
// did; mods that change behaviour stay in store.cpp. Written from Ghidra's decompile (tools\ghidra\decomp.ps1) and
// the lifted instructions, with names from CODE-MAP.md.
//
// Off unless ARC_SRC_STORE=1 while being compared with the original in hidden runs (ARC_SRC_STORE=2 runs the game's
// own functions through the same hooks and logs the same lines, for the comparison).

#include <cstdint>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// ---- game functions and globals this file uses ----------------------------------------------------------------------

constexpr uint64_t kOperatorNew = 0x19bdd80;        // operator new(size)          (import stub)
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
constexpr int kStoreMenuId = 0x5b;                  // 91, CustomStoreMenus

// CustomStoreMenus fields used here (CODE-MAP "Store on resize", "Store wheel").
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

uint64_t Call0(uint64_t fn, Regs r) { return Call(fn, r).x0; }

// Delete an owned game object through its virtual deleting destructor (vtable slot 1) and clear the field.
void DeleteOwned(uint64_t field) {
  const uint64_t obj = Ptr(field);
  if (!obj) return;
  CallAt(Ptr(Ptr(obj) + 8), Regs{obj});
  Ref<uint64_t>(field) = 0;
}

uint64_t MenuManager() {
  uint64_t mm = Ptr(At(kMenuManagerGlobal));
  if (!mm) {
    mm = Call0(kOperatorNew, Regs{0x628});
    Call(kMenuManagerCtor, Regs{mm});
    Ref<uint64_t>(At(kMenuManagerGlobal)) = mm;
  }
  return mm;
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

// ---- 0xc00400 CustomStoreMenus::OpenPage(menu, store, category) ----------------------------------------------------
// Called by show_category (0x8f1238) on every tab switch, and by the port on resize. Closes the page on screen, takes
// the category's ids, makes a new page content and provider, and shows the store menu, which runs its sizing
// (0xc0132c) and build (0xc0146c).
void OpenPage(uint64_t menu, uint64_t store, uint64_t category) {
  if (Get<uint8_t>(menu + kMenuShowing)) Call(kStoreClosePage, Regs{menu});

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
  Call(kPageContentCtor, Regs{content, store, menu, category});
  Ref<uint64_t>(menu + kMenuContent) = content;

  DeleteOwned(menu + kMenuProvider);
  const uint64_t provider = Call0(kOperatorNew, Regs{0x178});
  const uint64_t storeMenu = Call0(kMenuManagerGetMenu, Regs{MenuManager(), kStoreMenuId, 1});
  Call(kPageProviderCtor, Regs{provider, storeMenu, Ptr(menu + kMenuContent), menu + 0x2d8, 0});
  Ref<uint64_t>(menu + kMenuProvider) = provider;

  Call(kMenuManagerShowMenu, Regs{MenuManager(), kStoreMenuId, provider, 0, 0, 0});
}

int g_mode = 0;  // ARC_SRC_STORE: 1 the rewrite, 2 the game's original (both log the page state for comparison)

void OpenPageHook(Hooked& h) {
  const uint64_t menu = h.X(0), store = h.X(1), category = h.X(2);
  if (g_mode == 2) h.Original();
  else OpenPage(menu, store, category);
  // The state the call leaves, as offsets so two runs can be compared line for line.
  const uint64_t b = Ptr(menu + kMenuIdsBegin), e = Ptr(menu + kMenuIdsEnd), cap = Ptr(menu + kMenuIdsCap);
  uint64_t sum = 0;
  for (uint64_t p = b; p && p < e && p < b + 4 * 4096; p += 4) sum = sum * 31 + static_cast<uint32_t>(Get<int32_t>(p));
  Log("[store-src] frame %ld OpenPage (%s): category ids %ld, page ids %ld (cap %ld, hash %llx), store ok %d, "
      "content vt +%llx, provider vt +%llx, showing %d\n",
      FrameNumber(), g_mode == 2 ? "game" : "rewrite",
      static_cast<long>((Ptr(category + kCategoryIdsEnd) - Ptr(category + kCategoryIdsBegin)) / 4),
      static_cast<long>((e - b) / 4), static_cast<long>((cap - b) / 4), static_cast<unsigned long long>(sum),
      Ptr(menu + kMenuStore) == store ? 1 : 0,
      static_cast<unsigned long long>(Ptr(Ptr(menu + kMenuContent)) - Base()),
      static_cast<unsigned long long>(Ptr(Ptr(menu + kMenuProvider)) - Base()),
      Get<uint8_t>(menu + kMenuShowing));
}

}  // namespace

namespace detail {

void InstallStoreSource() {
  g_mode = SettingIs("ARC_SRC_STORE", '1') ? 1 : SettingIs("ARC_SRC_STORE", '2') ? 2 : 0;
  if (!g_mode) return;
  Hook(0xc00400, OpenPageHook);
  Log("[mods] store source: 0xc00400 runs %s\n", g_mode == 1 ? "the readable OpenPage" : "the game's own (logged)");
}

}  // namespace detail
}  // namespace mods
