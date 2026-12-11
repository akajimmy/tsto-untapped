// store.cpp -- the store mods (local, 2026-11-29 .. 12-02; moved from arc_boot.cpp 2026-12-02). CODE-MAP "Store
// object", "Sort and filters", "Store title-bar buttons", "Store wheel", "Store on resize".

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "game.h"
#include "mods.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

// The first card the store_show wants the next store page to start at (wheel, resize), -1 for none; the display
// builder hook applies it (otherwise the page opens at card 0).
std::atomic<int> g_store_focus{-1};
// The category the display builder last built while the store stayed open (0 = none; cleared each frame the store
// is not showing). Tells a fresh open from a rebuild of the same page.
std::atomic<uint64_t> g_store_last_cat{0};
// The borrowed X while it is ours (a camera page is showing), else 0.
uint64_t g_sort_button = 0;

// Store sort key for one card (Nick's MuMu sort, 2026-11-29 spec; ported from make_zoom_patch.py KEYW). Returns
// group << 48 | value; the list is then sorted ascending.
//   price: cost getter 0x94c6f8(card) for card types up to 0xb: donuts at +8 (> 0 means a donut price), cash at +0xc
//   lock (buildings, type 0 at card +0x90): the definition (card +0x98) requirement list at +0x160 / +0x168, walked
//     with the game's own check (context create 0x10a6df0 with x8 = result, check 0xf69424(req, ctx) bit 0, free
//     0x10a6ebc), as its walker 0xf88150 does. The first failing requirement decides: LevelRequirement (vtable
//     0x1a27280) -> level group, value its level (+0x28); RequirementBranch (0x1a1c790) -> its condition list
//     (+0x58) all met ? True list (+0x28) : False list (+0x40), first failing item there: level -> level group,
//     anything else -> quest group; anything else -> quest group.
//   groups, cheapest first (mode 2): 0 cash, 1 donuts, 2 level, 3 quest (quest value = donut << 32 | price);
//   most expensive first (mode 1): 0 donuts, 1 cash, 2 level, 3 quest, values reversed inside each group.
uint64_t SortKey(uint64_t card, int mode) {
  const uint64_t base = Base();
  auto rd4 = [](uint64_t a) { return Get<int32_t>(a); };
  auto call = [](uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x8) {
    Regs r;
    r.x[0] = x0;
    r.x[1] = x1;
    r.x[8] = x8;
    return Call(fn, r).x0;
  };
  uint64_t price = 0;
  int donut = 0;
  const int type = card ? rd4(card + 0x90) : -1;
  if (card && type >= 0 && type <= 0xb) {
    const uint64_t cost = call(0x94c6f8, card, 0, 0);
    if (cost) {
      const int d = rd4(cost + 8), cash = rd4(cost + 0xc);
      if (d > 0) { price = static_cast<uint32_t>(d); donut = 1; }
      else if (cash >= 0) price = static_cast<uint32_t>(cash);
    }
  }
  int lock = 0;  // 0 none, 1 level, 2 quest
  uint64_t level = 0;
  if (card && type == 0) {
    const uint64_t def = Ptr(card + 0x98);
    uint64_t b = def ? Ptr(def + 0x160) : 0, e = def ? Ptr(def + 0x168) : 0;
    if (b && e > b && e - b < 0x10000) {
      alignas(16) static thread_local uint8_t ctxbuf[0x40];
      memset(ctxbuf, 0, sizeof ctxbuf);
      const uint64_t ctxp = Addr(ctxbuf);
      call(0x10a6df0, def + 0x160, 0, ctxp);
      auto met = [&](uint64_t req) { return (call(0xf69424, req, ctxp, 0) & 1) != 0; };
      for (uint64_t at = b; at < e; at += 8) {
        const uint64_t req = Ptr(at);
        if (!req || met(req)) continue;
        const uint64_t vt = Ptr(req);
        if (vt == base + 0x1a27280) {
          lock = 1;
          level = static_cast<uint32_t>(rd4(req + 0x28));
        } else if (vt == base + 0x1a1c790) {
          bool all = true;
          for (uint64_t q = Ptr(req + 0x58), qe = Ptr(req + 0x60); q && q < qe; q += 8)
            if (!met(Ptr(q))) { all = false; break; }
          const uint64_t lb = Ptr(req + (all ? 0x28 : 0x40)), le = Ptr(req + (all ? 0x30 : 0x48));
          lock = 2;
          for (uint64_t q = lb; q && q < le; q += 8) {
            const uint64_t r = Ptr(q);
            if (!r || met(r)) continue;
            if (Ptr(r) == base + 0x1a27280) {
              lock = 1;
              level = static_cast<uint32_t>(rd4(r + 0x28));
            }
            break;
          }
        } else {
          lock = 2;
        }
        break;
      }
      call(0x10a6ebc, ctxp, 0, 0);
    }
  }
  uint64_t g, v;
  if (lock == 1) { g = 2; v = level; }
  else if (lock == 2) { g = 3; v = (static_cast<uint64_t>(donut) << 32) | price; }
  else { g = mode == 1 ? (donut ? 0 : 1) : static_cast<uint64_t>(donut); v = price; }
  if (mode == 1) v = 0xffffffffffffull - v;
  return (g << 48) | (v & 0xffffffffffffull);
}

// A game script variable's value (2026-12-01), read the way the game's own setVariable action computes a value: the
// expression evaluator 0xe2e820(evaluator = global 0x1ae04f8, expression string, context 0) returns a double in d0.
// The string is the game's small string object (SetVariableAction's fields, constructor 0xfb0e34): a char pointer at
// +0, a flag byte at +8, an inline buffer from +9; the pointer here goes straight to the name. A variable that was
// never set evaluates to 0. Returns fallback when the evaluator is not there yet.
double GameVar(const char* name, double fallback) {
  const uint64_t ev = Ptr(At(0x1ae04f8));
  if (!ev) return fallback;
  struct { uint64_t ptr; uint8_t flag; char buf[15]; } s{};
  s.ptr = Addr(name);
  return Call(0xe2e820, {ev, Addr(&s), 0}).d0;
}

// The new store's sort and filter bar (2026-12-08, Nick: mockup C's bar; "can buy is really just not locked + have
// currency"). Applied to a category's display list (+0x18 / +0x20) as it is built, in place of the MuMu sort and
// filters above, when the bar is shown (store_src.cpp StoreBarOn). The list is shortened in place, as those are.
//   filters (detail::kBar*): Hide locked drops what the card shows as locked (store_src CardLocked); Can afford keeps
//   what is not locked and costs no more than the player holds (the player 0x110e0f0(): donuts +0xc0, cash +0xc4;
//   cost getter 0x94c6f8: donuts +8, cash +0xc, as SortKey reads it); New keeps card state 2 or 3, Limited time 1 or 4
//   (both on: either); Cash keeps cards with no donut price and no other currency's, Donuts those with one; any other
//   currency (an event's, Krustyland's tickets) has a filter of its own, and Can afford asks the game's own check.
//   sorts: store order; price low to high and high to low (SortKey's cheap and expensive keys: locked cards after
//   the rest, by level then quest); newest first (new, then limited time, then the rest, each in store order); name.
//   Price sorts (Nick 2026-12-08, from his Featured page: "Go to" and mystery boxes first, then 15,000 cash, 50
//   donuts, 21,500 cash): cards without an amount ("Go to", "View", "Use") first in store order, then cash, then
//   donuts (high to low: donuts, then cash), then other currencies, and locked cards last (by level, then quest).
//   The front page (Featured) is sorted too, within its groups (Nick: "featured is supposed to have groups. if groups
//   are present it should be sorted within the group"; mockup C's sections): limited time, then new, then the rest
//   (recommended). Store order keeps the game's own order (on Featured, within the groups: store_src.cpp draws a
//   heading over each group and starts it on a new row).
uint64_t BarPriceKey(uint64_t card, int mode) {
  const uint64_t base = SortKey(card, mode);
  const uint64_t g = base >> 48, v = base & 0xffffffffffffull;
  uint64_t group, value = v;
  if (detail::StoreCardLocked(card)) group = g == 3 ? 6 : 5;  // level-locked, then quest-locked (or unknown)
  else if (!detail::StoreCardShowsAmount(card)) group = 0, value = 0;
  else if (g >= 2) group = 4;  // a requirement not met, though the card does not show it as locked
  else {
    const uint64_t cost = Call(0x94c6f8, Regs{card}).x0;
    const bool other = cost && Get<int32_t>(cost + 8) <= 0 && Get<int32_t>(cost + 0xc) <= 0 && Get<int32_t>(cost + 0x10);
    group = other ? 3 : 1 + g;  // g: cash / donuts in SortKey's order for this mode
    uint32_t id = 0;
    int32_t amount = 0;
    if (other && detail::StoreCardCurrency(card, &id, &amount)) {  // each currency together, by its amount
      const uint64_t a = std::min<uint64_t>(static_cast<uint32_t>(amount), 0xfffffffull);  // (ids run to 285,000)
      value = (static_cast<uint64_t>(id & 0xfffff) << 28) | (mode == 1 ? 0xfffffffull - a : a);
    }
  }
  return (group << 48) | value;
}

// Cash per hour and XP per hour (Nick 2026-12-08): the same "Go to" / "View" first and locked last as the price
// sorts; between them the buildings that earn, the most per hour first, then the cards that earn nothing (store order).
uint64_t BarEarningsKey(uint64_t card, bool xp) {
  if (detail::StoreCardLocked(card)) return (3ull << 48) | (BarPriceKey(card, 2) & 0xffffffffffffull);
  if (!detail::StoreCardShowsAmount(card)) return 0;
  double cash = 0, xph = 0;
  if (!detail::StoreCardEarnings(card, &cash, &xph) || (xp ? xph : cash) <= 0) return 2ull << 48;
  const uint64_t v = static_cast<uint64_t>((xp ? xph : cash) * 100.0 + 0.5);
  return (1ull << 48) | (0xffffffffffffull - std::min<uint64_t>(v, 0xffffffffffffull));
}

void BarSortAndFilter(uint64_t cat, bool front, bool trace) {
  const uint64_t b = Ptr(cat + 0x18), e = Ptr(cat + 0x20);
  const size_t n = (b && e > b && (e - b) % 8 == 0 && e - b < 8 * 4096) ? (e - b) / 8 : 0;
  {  // the currencies of the whole page, before the filters: the bar's chips
    std::vector<std::pair<uint32_t, int>> used;
    for (size_t i = 0; i < n; ++i) {
      uint32_t id = 0;
      int32_t amount = 0;
      if (!detail::StoreCardCurrency(Ptr(b + i * 8), &id, &amount)) continue;
      const auto at = std::find_if(used.begin(), used.end(), [&](const auto& u) { return u.first == id; });
      if (at != used.end()) ++at->second;
      else used.emplace_back(id, 1);
    }
    detail::StoreBarCurrencies(used);
  }
  if (n == 0) return;
  const int filters = detail::StoreBarFilters();
  const int sort = detail::StoreBarSort();
  if (filters & detail::kBarKinds) detail::StoreKindsRefresh();
  const uint64_t player = (filters & detail::kBarAfford) ? Call(0x110e0f0, Regs{}).x0 : 0;
  const int64_t donuts_held = player ? Get<int32_t>(player + 0xc0) : 0, cash_held = player ? Get<int32_t>(player + 0xc4) : 0;
  struct Item { uint64_t key; std::string name; uint64_t card; int section; };
  std::vector<Item> kept;
  kept.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const uint64_t card = Ptr(b + i * 8);
    if (!card) continue;
    const int type = Get<int32_t>(card + 0x90);
    int64_t donut_price = 0, cash_price = 0;
    if (type >= 0 && type <= 0xb)
      if (const uint64_t cost = Call(0x94c6f8, Regs{card}).x0) {
        donut_price = Get<int32_t>(cost + 8), cash_price = Get<int32_t>(cost + 0xc);
      }
    const bool donut = donut_price > 0;
    uint32_t currency = 0;
    int32_t currency_price = 0;
    const bool other = detail::StoreCardCurrency(card, &currency, &currency_price);
    const int32_t state = Get<int32_t>(card + 0x118);
    const bool is_new = state == 2 || state == 3, limited = state == 1 || state == 4;
    bool locked = false;
    if (filters & (detail::kBarHideLocked | detail::kBarAfford)) locked = detail::StoreCardLocked(card);
    if ((filters & detail::kBarHideLocked) && locked) continue;
    if (filters & detail::kBarAfford) {
      if (locked) continue;
      if (donut ? donut_price > donuts_held : cash_price > cash_held) continue;
      if (other && !detail::StoreCardAffordable(card)) continue;
    }
    if (filters & (detail::kBarNew | detail::kBarLimited)) {
      const bool want = ((filters & detail::kBarNew) && is_new) || ((filters & detail::kBarLimited) && limited);
      if (!want) continue;
    }
    if ((filters & detail::kBarCash) && (donut || other)) continue;
    if ((filters & detail::kBarCurrency) && !(other && detail::StoreBarCurrencyIs(currency))) continue;
    if ((filters & detail::kBarDonuts) && !donut) continue;
    if (filters & detail::kBarKinds) {  // in the game's own Characters / Buildings / Decorations of a chip that is on
      const int want = (filters & detail::kBarKinds) / detail::kBarCharacters;
      if (!(detail::StoreKindMask(card) & want)) continue;
    }
    Item it{i, std::string(), card, front ? (limited ? 0 : is_new ? 1 : 2) : 0};
    if (sort == detail::kSortLow) it.key = BarPriceKey(card, 2);
    else if (sort == detail::kSortHigh) it.key = BarPriceKey(card, 1);
    else if (sort == detail::kSortCashHour || sort == detail::kSortXpHour)
      it.key = BarEarningsKey(card, sort == detail::kSortXpHour);
    else if (sort == detail::kSortNewest) it.key = (static_cast<uint64_t>(is_new ? 0 : limited ? 1 : 2) << 48) | i;
    else if (sort == detail::kSortName) {
      it.name = detail::StoreCardName(card);
      for (char& c : it.name) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    kept.push_back(std::move(it));
  }
  if (sort == detail::kSortName)
    std::stable_sort(kept.begin(), kept.end(), [](const Item& x, const Item& y) {
      return x.section != y.section ? x.section < y.section : x.name < y.name;
    });
  else if (sort != detail::kSortStore || front)  // (Featured in store order: its groups, the game's order in each)
    std::stable_sort(kept.begin(), kept.end(), [](const Item& x, const Item& y) {
      return x.section != y.section ? x.section < y.section : x.key < y.key;
    });
  if (trace)
    for (size_t i = 0; i < kept.size() && i < 60; ++i)
      Log("[store] bar order %zu: section %d group %llu value %llu %s\n", i, kept[i].section,
          static_cast<unsigned long long>(kept[i].key >> 48),
          static_cast<unsigned long long>(kept[i].key & 0xffffffffffffull), detail::StoreCardName(kept[i].card).c_str());
  for (size_t i = 0; i < kept.size(); ++i) Ref<uint64_t>(b + i * 8) = kept[i].card;
  Ref<uint64_t>(cat + 0x20) = b + kept.size() * 8;
  static int last_filters = -1, last_sort = -1;
  static size_t last_n = 0, last_kept = 0;
  if (filters != last_filters || sort != last_sort || n != last_n || kept.size() != last_kept || trace) {
    Log("[store] bar%s: filters %#x, sort %d, %zu of %zu cards kept%s\n", front ? " (front page)" : "", filters, sort,
        kept.size(), n, (filters & detail::kBarAfford) ? (player ? ", player money read" : ", no player") : "");
    last_filters = filters, last_sort = sort, last_n = n, last_kept = kept.size();
  }
}

// The store's display-list builder (0x99d1b8, made overridable by tools\direct_hooks.txt; jumped to from 0x8fd698 in
// show_category). ARC_TRACE_STORE_BUILD=1 logs each call: its first arguments and the current category's card count
// before and after (the store object is global 0x1ae47e0, its category +0x1a8, the category's display list +0x18 /
// +0x20). The place for sort / filter / hide-locked.
void StoreBuildHook(Hooked& h) {
  static const bool trace = Setting("ARC_TRACE_STORE_BUILD") != nullptr;
  const uint64_t store = Ptr(At(0x1ae47e0));
  const uint64_t cat = Ptr(store ? store + 0x1a8 : 0);
  const long before = cat ? static_cast<long>((Ptr(cat + 0x20) - Ptr(cat + 0x18)) / 8) : -1;
  const uint64_t a0 = h.X(0), a1 = h.X(1), a2 = h.X(2);
  detail::StoreDisplaySource(h);  // the list from source (store_src.cpp), or the game's own with ARC_SRC_STORE=0
  // Sort (Nick's MuMu sort), off until the player turns Sort by price on (Nick, 2026-12-09: the default "should be
  // store"). ARC_STORE_SORT, when set, wins over the player's cards: cheap (cash, donuts, level-locked,
  // quest-locked, each low to high), expensive (donuts, cash, level, quest, high to low) or off. Not the front page (kind +0x70 == 0).
  static const bool env_sort = Setting("ARC_STORE_SORT") != nullptr;
  static const int env_sort_mode = [] {
    const char* e = Setting("ARC_STORE_SORT");
    if (!e) return 2;
    if (strcmp(e, "expensive") == 0) return 1;
    if (strcmp(e, "cheap") == 0) return 2;
    return 0;
  }();
  // The store's Settings page (2026-12-01): cards added by tools\mod_scripts.py flip the game script variables
  // MOD_StoreSortPrice, MOD_StoreSortExpensive, MOD_StoreHideLocked and MOD_StoreHideDonuts with the game's own
  // setVariable action; they are read here with GameVar on every category page (not the front page). A variable that
  // is 0 (or was never set) leaves the ARC_STORE_* setting as it is.
  // The front page (kind +0x70 == 0; 2026-12-06, Nick: the filters should apply there too): the two filters apply,
  // the sort does not, so what is left keeps the game's own order.
  const bool page = a0 && Readable(a0 + 0x70, 4);
  const bool front = page && Ref<int32_t>(a0 + 0x70) == 0;
  int sort_mode = env_sort ? env_sort_mode : 0;
  bool var_hide_locked = false, var_no_donuts = false;
  if (page) {
    const bool by_price = GameVar("MOD_StoreSortPrice", 0) != 0;
    const bool expensive = GameVar("MOD_StoreSortExpensive", 0) != 0;
    var_hide_locked = GameVar("MOD_StoreHideLocked", 0) != 0;
    var_no_donuts = GameVar("MOD_StoreHideDonuts", 0) != 0;
    if (!env_sort && by_price) sort_mode = expensive ? 1 : 2;
    if (front) sort_mode = 0;
    static int last = -1;
    const int now = sort_mode | (var_hide_locked ? 4 : 0) | (var_no_donuts ? 8 : 0) | (front ? 16 : 0);
    if (now != last) {
      Log("[store] settings%s: sort %s, hide locked %s, hide donut items %s\n", front ? " (front page)" : "",
          sort_mode == 0 ? "off" : sort_mode == 1 ? "expensive" : "cheap", var_hide_locked ? "on" : "off",
          var_no_donuts ? "on" : "off");
      last = now;
    }
  }
  // An explicit target (a quest's "Do It", 2026-12-01 crash): the builder's second argument is the store's pending
  // request; when it names this category (request +0x40 == category), the builder's 0x99f3a8 finds the requested item
  // and sets the focus to its position, and the defaults are skipped (0x99eb50 .. 0x99ec10). Measured (runs rq1,
  // rq2): plain opens (front page, a tab) have request type 0 and do not name the category; the quest's Do It into
  // Buildings has type 1, names it, and the game's focus is the quest's building (card 11, Control Building). That
  // position is in the list as built; the card is remembered here so the focus follows it through sort and filters.
  const bool explicit_target =
      a0 && a1 && Readable(a1 + 8, 0x40) && Ptr(a1 + 0x40) == a0 && Ref<int32_t>(a1 + 8) != 0;
  uint64_t target_card = 0;
  if (explicit_target && Readable(a0 + 0x18, 0x88)) {
    const int f = Ref<int32_t>(a0 + 0x98);
    const uint64_t lb = Ptr(a0 + 0x18), le = Ptr(a0 + 0x20);
    if (f >= 0 && lb && le > lb && static_cast<uint64_t>(f) < (le - lb) / 8) target_card = Ptr(lb + f * 8);
  }
  // Filters (Nick's MuMu filters), off by default: ARC_STORE_HIDE_LOCKED=1 drops level- and quest-locked cards (sort
  // groups 2 and 3), ARC_STORE_NO_DONUTS=1 drops cards priced in donuts. The list is shortened in place (its end
  // pointer, +0x20, moved down; the storage is the game's and stays as it is).
  static const bool env_hide_locked = SettingIs("ARC_STORE_HIDE_LOCKED", '1');
  static const bool env_no_donuts = SettingIs("ARC_STORE_NO_DONUTS", '1');
  // =0 forces a filter off whatever the town's script variable says (tests: the test towns have them saved on).
  static const bool env_show_locked = SettingIs("ARC_STORE_HIDE_LOCKED", '0');
  static const bool env_show_donuts = SettingIs("ARC_STORE_NO_DONUTS", '0');
  const bool hide_locked = (env_hide_locked || var_hide_locked) && !env_show_locked;
  const bool no_donuts = (env_no_donuts || var_no_donuts) && !env_show_donuts;
  if (front) sort_mode = 0;
  // (not on the inventory, the cutscenes or the collections: their cards have nothing the filters keep)
  const bool bar = detail::StoreBarOn() && !(a0 && detail::StoreBarSkipsCat(a0));
  if (bar && a0 && Readable(a0 + 0x18, 0x60)) BarSortAndFilter(a0, front, trace);
  if (!bar && (sort_mode || hide_locked || no_donuts) && a0 && Readable(a0 + 0x18, 0x60)) {
    const uint64_t b = Ptr(a0 + 0x18), e = Ptr(a0 + 0x20);
    size_t n = (b && e > b && (e - b) % 8 == 0 && e - b < 8 * 4096) ? (e - b) / 8 : 0;
    const size_t built = n;
    if (n > 1) {
      std::vector<std::pair<uint64_t, uint64_t>> cards;  // key, card
      cards.reserve(n);
      for (size_t i = 0; i < n; ++i) {
        const uint64_t card = Ptr(b + i * 8);
        const uint64_t key = SortKey(card, 2);  // cheap-mode key: group 1 = donut price, 2 / 3 = locked
        const uint64_t group = key >> 48;
        if (hide_locked && group >= 2) continue;
        if (no_donuts && group == 1) continue;
        // sort off: keep the game's order (the position is the key)
        cards.push_back({sort_mode == 2 ? key : sort_mode == 1 ? SortKey(card, 1) : i, card});
      }
      std::stable_sort(cards.begin(), cards.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
      for (size_t i = 0; i < cards.size(); ++i) Ref<uint64_t>(b + i * 8) = cards[i].second;
      if (cards.size() < n) Ref<uint64_t>(a0 + 0x20) = b + cards.size() * 8;
      n = cards.size();
      if (n < built)
        Log("[store] filters%s: %zu of %zu cards kept (hide locked %s, hide donut items %s)\n",
            front ? " on the front page" : "", n, built, hide_locked ? "on" : "off", no_donuts ? "on" : "off");
      if (trace) {
        Log("[store] sorted %zu cards (%s):", n, sort_mode == 1 ? "expensive" : "cheap");
        for (size_t i = 0; i < n && i < 40; ++i)
          Log(" %llu:%llu", static_cast<unsigned long long>(cards[i].first >> 48),
              static_cast<unsigned long long>(cards[i].first & 0xffffffffull));
        Log("\n");
      }
    }
  }
  // Open scrolled to the left (Nick's MuMu mod): the builder leaves its own default first card in the category's
  // focus index (+0x98) -- Buildings opened at card 31 -- and show_category then starts the page there. Unless the
  // store's own scroll asked for a card (g_store_focus: wheel, resize), the page starts at card 0.
  // ARC_STORE_OPEN_LEFT=0 keeps the game's default.
  const bool open_left = !SettingOff("ARC_STORE_OPEN_LEFT");  // live: the F1 panel
  // Only a fresh open counts: a different category, or the store was closed since (g_store_last_cat is cleared while
  // the store is not showing). A page being rebuilt (it runs again inside the store's own build, after a wheel step
  // or resize) keeps whatever first card it has (run ol1: zeroing every call undid the wheel).
  // Order: the scroll's own card (wheel, resize) first; then an explicit target, which keeps the game's choice, moved
  // to wherever the sort put that card; then open-at-left on a fresh open; a rebuild keeps its card. The result is
  // always clamped to the list (a filter can shorten it below the game's index).
  if (a0 && Readable(a0 + 0x98, 4)) {
    const int want = g_store_focus.load();
    int32_t& focus = Ref<int32_t>(a0 + 0x98);
    const int was = focus;
    const char* why = "rebuild";
    bool target_found = false;
    if (want >= 0) {
      focus = want;
      why = "host card";
    } else if (bar && detail::StoreBarTakeReset()) {  // a chip of the sort and filter bar: the list from its start
      focus = 0;
      why = "filter bar";
    } else if (explicit_target) {
      why = "explicit target";
      if (target_card) {
        const uint64_t lb = Ptr(a0 + 0x18), le = Ptr(a0 + 0x20);
        for (uint64_t at = lb, i = 0; lb && at < le; at += 8, ++i)
          if (Ptr(at) == target_card) { focus = static_cast<int32_t>(i), target_found = true; break; }
      }
    } else if (open_left && a0 != g_store_last_cat.load()) {
      focus = 0;
      why = "fresh open";
    }
    const uint64_t lb = Ptr(a0 + 0x18), le = Ptr(a0 + 0x20);
    const long count = (lb && le >= lb) ? static_cast<long>((le - lb) / 8) : 0;
    if (focus >= count) focus = count > 0 ? static_cast<int32_t>(count - 1) : 0;
    if (focus < -1) focus = 0;
    if (target_found) detail::StoreGridSelect(a0, focus);  // the new store's pane shows the target at once
    if (trace)
      Log("[store] builder focus: category %#llx %s, was %d, now %d of %ld (request type %d, request names this "
          "category: %s)\n",
          static_cast<unsigned long long>(a0), why, was, focus, count, a1 ? Get<int32_t>(a1 + 8, -1) : -1,
          a1 && Ptr(a1 + 0x40) == a0 ? "yes" : "no");
    g_store_last_cat = a0;
  }
  if (trace) {
    const long after = cat ? static_cast<long>((Ptr(cat + 0x20) - Ptr(cat + 0x18)) / 8) : -1;
    Log("[store] display builder: x0 %#llx x1 %#llx x2 %#llx; store %#llx category %#llx: %ld -> %ld cards\n",
        static_cast<unsigned long long>(a0), static_cast<unsigned long long>(a1), static_cast<unsigned long long>(a2),
        static_cast<unsigned long long>(store), static_cast<unsigned long long>(cat), before, after);
  }
}

// Store sort-and-filter button (2026-12-02, Nick: a button at the top right of the store, beside the camera and the
// gear, that opens the store settings page). The store's screen is built by compiled code that sizes a fixed element
// block (CODE-MAP "Store screen layout"), so no element can be added. The title bar's CloseButton (main-page
// name-list index 44, id 0x76ab, the X) is hidden on the pages that show the camera (it shares the gear's spot), and
// is borrowed there. All of it happens in StoreMenuBuildHook, right after the store's build (CustomStoreMenus method
// 2, 0xc0146c) and before the layout that turns elements into the draw list: the store does not redraw from its
// elements, so a position or visibility changed after the layout never shows (runs sw1, ssb4 to ssb6).
//  - which page: the build has already shown or hidden the camera (ReplayVideoButton 41; two bytes +0xcd and +0xd1,
//    both 1 shown, both 0 hidden; run ssb7). Only camera pages get the button; other pages keep their X.
//  - picture: the build queued the X's pictures (CloseButtonBase 42, CloseButtonHighlight 43; the provider's
//    ICO_Close.rgb) in MenuManager's image queue (0x129468c: +0x560 entries of 0x28 bytes, count +0x590), which is
//    worked through after the build. Their two requests get MOD_ICO_SortFilter.rgb's name instead, made by the game's
//    own name hasher 0x13d4a1c, as 0x129468c makes it.
//  - place: one slot left of the camera (the camera-to-gear spacing), shown; its pictures sit where the camera's
//    pictures sit inside the camera button.
//  - press: StorePressHook (the store controller's press, 0x8f6374) queues MiscScripts:MOD_OpenStoreSettings
//    (tools\mod_scripts.py: focusOnMenuItem on GlobalSettings_Category) with the script manager, as the game runs a
//    script by name at 0x1265884, then leaves the store with a press of its own exit button; back in town the script
//    reopens the store on General Settings.
// Tried first and dropped: borrowing HelpButton (35): its pictures are atlas sprites, a queued file never drew, and
// remaking them as file pictures corrupted the heap (runs ssb1 to ssb3). ARC_STORE_SORT_BUTTON=0 turns it off.
void StoreMenuBuildHook(Hooked& h) {
  const uint64_t menu = h.X(0);
  detail::StoreBuildSource(h);  // the build from source (store_src.cpp), or the game's own with ARC_SRC_STORE=0
  g_sort_button = 0;
  const uint64_t cam = StoreElement(menu, 41), gear = StoreElement(menu, 38), btn = StoreElement(menu, 44),
                 campic = StoreElement(menu, 39), pic = StoreElement(menu, 42), pic_hl = StoreElement(menu, 43);
  if (!cam || !gear || !btn || !campic || !pic || !pic_hl) return;
  // The new store (Nick 2026-12-08: the gear and the camera "should persist through the whole store experience"; the
  // sort button "can be removed, it is now redundant with the new top bar"): on every page in its frame the gear
  // (AboutButton 38) and the camera (ReplayVideoButton 41) are shown as on the front page, and the X (CloseButton 44,
  // in the gear's spot) is hidden as it is there. Leaving the store is the back arrow or Esc, as from Featured.
  // ARC_STORE_HEADER_ICONS=0 leaves the game's choice.
  if (detail::StoreGridFramed()) {
    static const bool icons = !SettingOff("ARC_STORE_HEADER_ICONS");
    if (icons) {
      const bool changed = !Ref<uint8_t>(cam + 0xd1) || !Ref<uint8_t>(gear + 0xd1) || Ref<uint8_t>(btn + 0xd1);
      // The layout puts the gear almost under the camera (x 1781 and 1796, run store-header-icons); the build moves
      // the shown one of gear and X to the top-right spot. On a page that showed the X, the gear takes its spot.
      if (changed && Ref<uint8_t>(btn + 0xd1)) {
        Ref<float>(gear + 0x14) = Ref<float>(btn + 0x14);
        Ref<float>(gear + 0x24) = Ref<float>(btn + 0x24);
      }
      for (const uint64_t e : {cam, gear}) Ref<uint8_t>(e + 0xcd) = 1, Ref<uint8_t>(e + 0xd1) = 1;
      Ref<uint8_t>(btn + 0xcd) = 0, Ref<uint8_t>(btn + 0xd1) = 0;
      static int logged = 0;
      if (changed && logged++ < 6) Log("[store] header: gear and camera shown, X hidden (a category page)\n");
    }
    return;  // no sort button in the new store
  }
  static const bool on = !SettingOff("ARC_STORE_SORT_BUTTON");
  if (!on) return;
  if (!Ref<uint8_t>(cam + 0xd1) || Ref<uint8_t>(btn + 0xd1)) return;
  const uint64_t mgr = Ptr(At(detail::kMenuManager));
  if (!mgr) return;
  // The file's name as the queue holds it (16 bytes), from the game's hasher.
  static char file[] = "MOD_ICO_SortFilter.rgb";
  static uint8_t hashed[16];
  Call(0x13d4a1c, {Addr(hashed), Addr(file)});
  const int32_t n = Get<int32_t>(mgr + 0x590);
  const uint64_t arr = Ptr(mgr + 0x560);
  int swapped = 0;
  for (int i = n - 1; arr && i >= 0 && i >= n - 400; --i) {
    const uint64_t e = arr + 0x28 * static_cast<uint64_t>(i);
    if (!Readable(e, 0x28)) break;
    const uint64_t el = Ref<uint64_t>(e + 8);
    if ((el == pic || el == pic_hl) && Ref<int32_t>(e + 4) == 91 && Ref<uint8_t>(e + 0x20) == 0) {
      memcpy(reinterpret_cast<void*>(e + 0x10), hashed, 16);
      ++swapped;
    }
  }
  if (swapped == 0) {
    static int warned = 0;
    if (warned++ < 3) Log("[store] sort button: the X's pictures were not in the image queue; left as X\n");
    return;
  }
  const float cx = Ref<float>(cam + 0x14), cy = Ref<float>(cam + 0x24);
  const float step = Ref<float>(gear + 0x14) - cx;
  Ref<float>(btn + 0x14) = cx - step;
  Ref<float>(btn + 0x24) = cy;
  Ref<uint8_t>(btn + 0xcd) = 1;
  Ref<uint8_t>(btn + 0xd1) = 1;
  for (uint64_t p : {pic, pic_hl}) {
    Ref<float>(p + 0x14) = Ref<float>(campic + 0x14);
    Ref<float>(p + 0x24) = Ref<float>(campic + 0x24);
  }
  g_sort_button = btn;
  static int logged = 0;
  if (logged++ < 6)
    Log("[store] sort button at %.0f,%.0f beside the camera (%d pictures set to %s)\n", cx - step, cy, swapped, file);
}

// The store controller's press (0x8f6374, through the press dispatcher 0x127e3c0): the sort-and-filter button opens
// the store settings with the game's own script; every other press goes to the game.
void StorePressHook(Hooked& h) {
  const uint64_t button = h.X(1);
  if (!g_sort_button || button != g_sort_button) {
    h.Original();
    return;
  }
  const uint64_t sm = Ptr(At(0x1adf7e8));
  uint64_t script = 0;
  static char names[2][48] = {"MiscScripts:MOD_OpenStoreSettings", "MOD_OpenStoreSettings"};
  for (auto& nm : names)
    if ((script = Call(0x106def8, {Addr(nm)}).x0) != 0) break;
  bool ran = false;
  if (sm && script) {
    static uint64_t vars[3];
    vars[0] = vars[1] = vars[2] = 0;
    Call(0xf76960, {Addr(vars), 0});
    Call(0xf78110, {sm, script, 0, Addr(vars), 0, 1, 0, 0});
    Call(0xf77088, {Addr(vars)});
    ran = true;
  }
  // The script manager holds the script while the store is open and runs it once the game is back in town (run
  // ssb4: it ran after a Back; ssb8: nothing happened without one). So the store is left the game's own way, with a
  // press of its exit button (CollectionsExitButton, main-page index 32, id 0x7e4) handed to this same press method;
  // the script then reopens the store on General Settings.
  const uint64_t mgr = Ptr(At(detail::kMenuManager));
  const uint64_t menu = mgr ? Ptr(mgr + 0x80 + 91 * 8) : 0;
  const uint64_t exit_btn = StoreElement(menu, 32);
  if (ran && exit_btn) {
    g_sort_button = 0;
    h.SetX(1, exit_btn);
    h.Original();
  }
  Log("[store] sort button pressed: %s%s\n",
      ran ? "queued MOD_OpenStoreSettings" : (script ? "no script manager" : "script MOD_OpenStoreSettings not found"),
      ran ? (exit_btn ? ", store left by its exit button" : ", NO exit button found") : "");
}

// Grid Type in the game's Options screen (2026-12-08, Nick's mockup: the gear's Options box gets a Grid Type row with
// ON / OFF, so the store's General Settings category can go). Options is GameState_Options (vtable 0x19fd120) showing
// menu 36 (eMenu_Options, optionsmenunamelist.txt): a fixed list of 97 elements, so a new row would mean new elements;
// instead the Notifications row, which does nothing on the PC port (no notification service), becomes Grid Type:
//  - its label: the text method 0x979360 (method 36; also reached by the thunk 0x9794ac) answers element 56 with
//    UI_OptionsNotifications made words (0xe24a7c) and writes its length (0x14618b8) through x4. That answer becomes
//    "Grid Type".
//  - its ticks: 0x978a04(state, on) is the Notifications switch: it stores the setting and sets byte +0x170 of
//    NotificationButton (element 63, menu method +0x40) to !on. The show method 0x9788f4 (method 3) calls it with the
//    current setting; after it, +0x170 is set the same way from the town's Setting_EnforceGridType (1 = restricted,
//    the store card's ON).
//  - its press: the press method 0x978d3c (method 32; thunk 0x979198) takes the button id in w1; 0x8148 (its jump
//    table's entry 1) is Notifications. That press queues MiscScripts:UnlockGridType, the script the store's Gridtype
//    card runs (flip the variable, "restart the app" message, back to town), and leaves Options with the game's own
//    back press (id 0x7e1, what method 39 0x9791a0 sends), as the store's sort button leaves the store.
// ARC_OPTIONS_GRIDTYPE=0 keeps the game's Notifications row.
namespace {

constexpr uint32_t kOptionsNotifyButtonId = 0x8148;
constexpr uint32_t kOptionsBackId = 0x7e1;

bool OptionsGridOn() {
  static const bool on = !SettingOff("ARC_OPTIONS_GRIDTYPE");
  return on;
}

// The town's grid rule as the store card shows it: on unless the variable reads 0.
bool GridTypeRestricted() { return GameVar("Setting_EnforceGridType", 1) != 0; }

// Queue a game script by name with the script manager, as the game runs a script by name (0x1265884).
bool QueueGameScript(const char* qualified, const char* bare) {
  const uint64_t sm = Ptr(At(0x1adf7e8));
  static char names[2][64];
  std::snprintf(names[0], sizeof names[0], "%s", qualified);
  std::snprintf(names[1], sizeof names[1], "%s", bare);
  uint64_t script = 0;
  for (auto& nm : names)
    if ((script = Call(0x106def8, {Addr(nm)}).x0) != 0) break;
  if (!sm || !script) return false;
  static uint64_t vars[3];
  vars[0] = vars[1] = vars[2] = 0;
  Call(0xf76960, {Addr(vars), 0});
  Call(0xf78110, {sm, script, 0, Addr(vars), 0, 1, 0, 0});
  Call(0xf77088, {Addr(vars)});
  return true;
}

void OptionsTextHook(Hooked& h) {
  const uint64_t len_out = h.X(4);
  h.Original();
  if (!OptionsGridOn()) return;
  static char key[] = "UI_OptionsNotifications";
  static uint64_t notify_words = 0;
  if (!notify_words) notify_words = Call(0xe24a7c, {Addr(key), 0}).x0;
  if (!notify_words || h.X(0) != notify_words) return;
  static char words[] = "Grid Type";
  h.SetX(0, Addr(words));
  if (len_out && Readable(len_out, 4)) Ref<int32_t>(len_out) = static_cast<int32_t>(sizeof words - 1);
}

void OptionsShowHook(Hooked& h) {
  h.Original();
  if (!OptionsGridOn()) return;
  const uint64_t mgr = Ptr(At(detail::kMenuManager));
  const uint64_t menu = mgr ? Ptr(mgr + 0x80 + 36 * 8) : 0;
  const uint64_t get = menu ? Ptr(Ptr(menu) + 0x40) : 0;
  const uint64_t button = get ? CallAt(get, Regs{menu, 0, 63}).x0 : 0;
  const bool restricted = GridTypeRestricted();
  if (button && Readable(button + 0x170, 1)) Ref<uint8_t>(button + 0x170) = restricted ? 0 : 1;
  Log("[options] Notifications row shown as Grid Type: %s%s\n", restricted ? "ON" : "OFF",
      button ? "" : " (NotificationButton not found; ticks left as the game set them)");
}

void OptionsPressHook(Hooked& h) {
  if (!OptionsGridOn() || static_cast<uint32_t>(h.X(1)) != kOptionsNotifyButtonId) {
    h.Original();
    return;
  }
  const bool was = GridTypeRestricted();
  const bool queued = QueueGameScript("MiscScripts:UnlockGridType", "UnlockGridType");
  Log("[options] Grid Type pressed (was %s): %s\n", was ? "ON" : "OFF",
      queued ? "queued UnlockGridType, Options left by its back press" : "UnlockGridType NOT found; nothing changed");
  if (!queued) return;
  h.SetX(1, kOptionsBackId);
  h.Original();
}

}  // namespace

// The store's own scroll (2026-11-30; CODE-MAP "Store on resize", MuMu notes). The store menu (CustomStoreMenus) keeps
// its store object at +0x2e0; the store's current category is at store +0x1a8, its cards at category +0x18 / +0x20
// (8-byte entries) and its focus index at category +0x98. Method 40 of the menu (0xc03590) returns the first visible
// card. show_category (0x8f0d28; store, category, 0, 0) is what a tab switch calls: it re-lays out the page at the
// current screen size and starts it at the focus index.
uint64_t g_store_mgr = 0;  // the menu manager while the store is open (StoreFrame)
// StoreShow(menu, delta): first visible card + delta (clamped so four cards stay in view), then show_category. delta 0
// re-shows in place (a resize). Returns false if a game call failed.
bool StoreShow(uint64_t menu, int delta, bool* moved) {
  *moved = false;
  const uint64_t store = Ptr(menu + 0x2e0);
  const uint64_t cat = Ptr(store ? store + 0x1a8 : 0);
  if (!store || !cat) return true;
  // The front page (the game's test 0x99cc6c: byte +0xc8 set and kind +0x70 == 0). show_category starts a front page
  // at its first card unless its fourth argument is set and the focus index is not -1 (0x8f0d28, the test before its
  // call to 0x8f30d0), which is why a scroll there re-opened the store at card 0 (run sw1). So the front page gets
  // that argument. It shows three cards where the other pages show four (0x8f30d0: the last start is count - 3).
  const bool front = Readable(cat + 0x70, 0x60) && Ref<uint8_t>(cat + 0xc8) && Ref<int32_t>(cat + 0x70) == 0;
  const long in_view = front ? 3 : 4;
  const Result first = Call(0xc03590, {menu});
  if (!first.ok) return false;
  const long cur = static_cast<int32_t>(first.x0);
  const long cards = static_cast<long>((Ptr(cat + 0x20) - Ptr(cat + 0x18)) / 8);
  long want = cur + delta;
  if (want > cards - in_view) want = cards - in_view;
  // A grid page (ARC_STORE_GRID) moves a row at a time and stops at the last row that fills the page.
  const long grid_cols = front && !detail::StoreGridFeatured() ? 0 : detail::StoreGridCols();
  if (grid_cols) {
    const long per_page = grid_cols * detail::StoreGridRows();
    const long last = cards > per_page ? (cards - per_page + grid_cols - 1) / grid_cols * grid_cols : 0;
    want = cur / grid_cols * grid_cols + delta * grid_cols;
    if (want > last) want = last;
    // Featured with its group headings: each group starts a new row, so a row is not every grid_cols-th card.
    if (front) {
      const int32_t step = detail::StoreGridFeaturedStep(menu, static_cast<int32_t>(cur), delta);
      if (step >= 0) want = step;
    }
  }
  if (want < 0) want = 0;
  if (delta != 0 && want == cur) return true;  // already at that end
  Ref<int32_t>(cat + 0x98) = static_cast<int32_t>(want);
  Ref<uint8_t>(cat + 0xc9) = 1;  // selected, as the game's own category switch sets it
  detail::StoreGridKeepSelection(true);
  const auto t0 = std::chrono::steady_clock::now();
  g_store_focus = static_cast<int>(want);  // the display builder hook keeps this card (not "open at left")
  const Result s = [&] {
    ReadableOnce once;
    return Call(0x8f0d28, {store, cat, 0, front ? 1ull : 0ull});
  }();
  g_store_focus = -1;
  detail::StoreGridKeepSelection(false);
  Log("[store] show_category%s: first card %ld -> %ld of %ld: %s (%.1f ms)\n", front ? " (front page)" : "", cur, want,
      cards, s.ok ? "done" : "FAILED",
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  *moved = true;
  return s.ok;
}

}  // namespace

uint64_t StoreElement(uint64_t menu, int idx) {
  const uint64_t tab = menu ? Ptr(menu + 0x1f8) : 0;
  const uint64_t e = tab ? Ptr(tab + 8 * idx) : 0;
  return (e && Readable(e, 0x158)) ? e : 0;
}

bool StoreReshow(uint64_t store_menu, bool* reshown) { return StoreShow(store_menu, 0, reshown); }

bool StoreDragStart(int x, int y) {
  const uint64_t mgr = g_store_mgr, sm = mgr ? detail::Menu(mgr, 91) : 0;
  if (!sm || !detail::Showing(sm)) return false;
  // Only the store and the HUD's menus (75, the currencies, stays up with it); any other is a popup over the store.
  for (int id = 0; id < detail::kMenuCount; ++id) {
    if (id == 91 || id == 2 || id == 3 || id == 24 || id == 25 || id == 71 || id == 75) continue;
    if (const uint64_t m = detail::Menu(mgr, id); m && detail::Showing(m)) return false;
  }
  return detail::StoreGridPullStart(sm, x, y);
}
void StoreDragTo(int y) { detail::StoreGridPullTo(y); }
void StoreDragEnd() { detail::StoreGridPullEnd(); }

namespace detail {

double StoreGameVar(const char* name) { return GameVar(name, 0); }

void FetchStartHook(Hooked& h);  // below, beside KwikWaitFrame

void InstallStore() {
  Hook(0x99d1b8, StoreBuildHook);
  Hook(0xc0146c, StoreMenuBuildHook);
  Hook(0x8f6374, StorePressHook);
  Hook(0x979360, OptionsTextHook);   // Options: text by element (method 36)
  Hook(0x9794ac, OptionsTextHook);   //   the same through its thunk (a direct branch to 0x979360)
  Hook(0x9788f4, OptionsShowHook);   // Options: show (method 3)
  Hook(0x978d3c, OptionsPressHook);  // Options: press (method 32)
  Hook(0x979198, OptionsPressHook);  //   the same through its thunk (x0 - 0x30, a direct branch to 0x978d3c)
  Hook(0xd8fb50, FetchStartHook);    // the Kwik-E-Mart catalogue fetch: its wait cut at once (direct-call hook)
}

// Kwik-E-Mart without the wait (2026-11-30, Nick: "cut out all the logic of checking the store"). The store's
// show_category (0x8f0d28) starts a fetch of the Google Play item catalogue on the MTX purchase controller (global
// 0x1adf388) with 0xd8fb50, which shows "Retrieving items...." and waits (+0xac set) until its countdown (+0xa0,
// 0xd8ce9c) calls the failure routine 0xd8efa8 -- there is no catalogue to fetch, so it always ends there, 5 to 10 s
// later. The failure routine is called at once (reason "Timeout", the game's own string at 0x3aabb1); it sets
// failed (+0xab) and clears waiting (+0xac) and the game goes on as after the timeout. ARC_STORE_WAIT=1 keeps the
// wait.
// While the cut below runs, the error popup it causes is opened and answered in the same call.
bool g_kwik_cutting = false;
bool KwikWaitFrame() {
  static const bool keep_wait = SettingIs("ARC_STORE_WAIT", '1');
  if (keep_wait) return true;
  const uint64_t ctrl = Ptr(At(0x1adf388));
  if (!ctrl || !Readable(ctrl + 0xab, 2) || !Ref<uint8_t>(ctrl + 0xac) || Ref<uint8_t>(ctrl + 0xab)) return true;
  g_kwik_cutting = true;
  struct Clear { ~Clear() { g_kwik_cutting = false; } } clear;
  Result fc = Call(0xd8efa8, {ctrl, At(0x3aabb1)});  // "Timeout"
  Log("[store] Kwik-E-Mart catalogue wait cut: failure path 0xd8efa8 called: %s\n", fc.ok ? "done" : "FAILED");
  // The failure path opens "D'oh! A connection problem occurred." (0xd900b0); its OK callback 0xd963f8 closes that
  // popup and carries on (0xd96758 on the controller, on to the Scratch-R screen). Called here, as a press of OK
  // would, so no popup is left to dismiss.
  if (fc.ok) {
    fc = Call(0xd963f8);
    Log("[store] connection-error popup answered with its OK callback 0xd963f8: %s\n", fc.ok ? "done" : "FAILED");
  }
  return fc.ok;
}

// The fetch start 0xd8fb50 (direct calls from show_category 0x8f0d28, 0x10e5364, 0x79bbc4, 0x7f5a94, 0x8011f4): the
// wait is cut as soon as it has started, inside the press that started it. Cut only at the next frame's start, the
// "Retrieving items" popup was drawn over the town, and the slow frame after it (the inventory being built) kept it on
// screen about 2 s (Nick 2026-12-08: "a perceptible flash"; run store-inv-flash). Cut after the frame update instead,
// the connection-error popup was drawn: its OK callback leaves it through the screen queue (0x1ae0208), applied on
// the next update. ARC_STORE_CUT_AT_START=0 leaves it to the frame start.
void FetchStartHook(Hooked& h) {
  h.Original();
  static const bool at_start = !SettingOff("ARC_STORE_CUT_AT_START");
  if (at_start) KwikWaitFrame();
}

// The popups the cut above hides (Nick 2026-12-08: the warning sound on Currency, the Inventory button and the
// Scratch-R; he chose "only hidden popups"): the "Retrieving items" wait popup, opened while the controller is
// waiting (+0xac) and has not failed (+0xab), and the connection-error popup, opened inside the cut. Never with
// ARC_STORE_WAIT=1, where both are left on screen.
bool KwikPopupHidden() {
  static const bool keep_wait = SettingIs("ARC_STORE_WAIT", '1');
  if (keep_wait) return false;
  if (g_kwik_cutting) return true;
  const uint64_t ctrl = Ptr(At(0x1adf388));
  return ctrl && Readable(ctrl + 0xab, 2) && Ref<uint8_t>(ctrl + 0xac) && !Ref<uint8_t>(ctrl + 0xab);
}

// The store open (menu 91, CustomStoreMenus): wheel notches scroll its cards with the store's own routine (StoreShow),
// one card per notch; wheel towards the user moves to later cards.
bool StoreFrame(uint64_t mgr, const FrameIn& in, FrameOut* out) {
  const uint64_t sm = Menu(mgr, 91);
  const bool open = sm && Readable(sm, 0xa8) && Ref<uint8_t>(sm + 0xa5) && Ref<uint64_t>(sm) == At(0x1a08098);
  out->store_open = open;
  g_store_mgr = open ? mgr : 0;
  if (!open) {
    g_store_last_cat = 0;  // the next category built is a fresh open (open at left)
    g_sort_button = 0;     // no button is ours
    StoreGridClosed();     // the grid's list is gone with the page
  }
  bool moved = false;
  if (open) StoreGridKeepSize(sm, "frame start");  // Store UI Size: the scaled store kept centred (store_src.cpp)
  if (open && in.store_notches && !StoreGridColumnWheel(sm, in.store_x, -in.store_notches) &&
      !StoreShow(sm, -in.store_notches, &moved))
    return false;
  // A drag of a grid page's rows let go past half a row: a row on, as a notch (store_src.cpp).
  const int drag_step = open ? StoreGridDragStep() : 0;
  if (drag_step && !moved && !StoreShow(sm, drag_step, &moved)) return false;
  // A card selected on a grid page (store_src.cpp): the page is laid again where it is, the card in the detail pane.
  if (StoreGridRelayDue() && open && !moved && !StoreShow(sm, 0, &moved)) return false;
  if (open && moved) StoreGridKeepSize(sm, "after scroll");  // a page shown just now: its lay-out put the root back (store_src.cpp)
  return true;
}

}  // namespace detail
}  // namespace mods
