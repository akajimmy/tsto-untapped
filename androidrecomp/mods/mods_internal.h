// mods_internal.h -- what the mod files share among themselves (local, 2026-12-02). Not for the host.

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <string>
#include <cstdint>
#include <vector>

#include "game.h"
#include "mods.h"

namespace mods::detail {

// A statistics counter in a hook called millions of times: a plain load and store, not a lock-prefixed add (2026-12-06:
// the atomic adds were 2 percent of load 1). Two threads counting at once may lose an increment.
inline void Bump(std::atomic<long>& n) { n.store(n.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

// ---- the game's menus (CODE-MAP "UI menus") -------------------------------------------------------------------------
// MenuManager is the global at 0x1ae0128; its menus sit at +0x80 + id * 8; a menu's "showing" flag is +0xa5.
constexpr uint64_t kMenuManager = 0x1ae0128;
constexpr int kMenuCount = 0x9b;  // ids 0 .. 0x9a
// The menu slot for an id (0 when empty or the manager's table is unreadable).
uint64_t Menu(uint64_t mgr, int id);
bool Showing(uint64_t menu);

// ---- the town camera (CODE-MAP "Zoom") ------------------------------------------------------------------------------
// The camera object: [0x1adfb90] + 0xb8. Zoom at +0x84.
uint64_t TownCamera();
// Set the zoom the way the game's pinch does: the field, then the zoom routine 0x71bc4c(s0 = zoom).
bool SetZoom(uint64_t cam, float zoom);
float ZoomMin();  // ARC_ZOOM_MIN, default 0.3
float ZoomMax();  // ARC_ZOOM_MAX, default 1.5

// ---- per mod: install and frame steps (called by mods.cpp in this order) --------------------------------------------
void InstallWeather();
// drops_src.cpp: the reward drop 0x12ad758 from readable source (the default; ARC_SRC_DROPS=0 the game's own,
// check compares a dry run with the game's).
void InstallDrops();
// landing_src.cpp: what a collected reward piece does, 0xfe7c64, from readable source (ARC_SRC_LANDING).
void InstallLanding();
// item_src.cpp: how an indicator item is made, 0x12a03fc / 0x12a1f04 / 0x12a0610 / 0x129f900, from readable
// source (ARC_SRC_ITEMS). It owns the hooks on the two create routines; another file that wants to see every
// creation registers a watcher (how: 0 on an owner, 1 at a point; where: the owner or the point; then the
// description) before InstallItems runs, and makes items through the two functions here.
using ItemWatcher = void (*)(int how, uint64_t where, uint64_t description);
void WatchItemCreation(ItemWatcher watcher);
uint64_t ItemCreateOnOwner(uint64_t manager, uint64_t owner, uint64_t description);
uint64_t ItemCreateAtPoint(uint64_t manager, uint64_t point, uint64_t description);
void InstallItems();
// update_src.cpp: the indicator manager's per-frame update 0x12a9f08, with its self-collect pass 0x12a9ce8 and the
// floating text step 0x12aa578, from readable source (ARC_SRC_UPDATE).
void InstallUpdate();
// reward_src.cpp: the reward getters 0x103f500 / 0x103f66c / 0x103f7d8 / 0x103f944 and resolve 0x1040424 from
// readable source (ARC_SRC_REWARD).
void InstallReward();
// bonus_src.cpp: the town money and XP bonus 0x129051c, its rating part 0xef3088 and the reward form 0x1290818 from
// readable source (ARC_SRC_BONUS).
void InstallBonus();
// pool_src.cpp: the two shared requirement pools 0xec92b0 (jobs) and 0xf905c4 (quests), with a lookup table in place
// of the walk over the whole pool. ARC_SRC_POOL (0 the game's own, check both compared).
void InstallPool();
void PoolReport();
// idfind_src.cpp: the lookup by id 0x1036c78 (cache tree, else a walk over the set of objects) as host code.
// ARC_SRC_IDFIND (0 the game's own, check both compared).
void InstallIdFind();
void InstallAtlasSource();
void AtlasUpdateSource(game::Hooked& h);
void AtlasPictureLoad(uint64_t page, uint64_t name, uint32_t place, uint64_t how);
bool AtlasMoreRoom(uint64_t page, int missing);  // a texture more for a page that is full; false: no room left
void AtlasLeftOut(uint64_t page, int left_out, int over, float nearest);  // for the log
// textpool_src.cpp: text pools without re-reading their files for every new key: each text source's zip stream is
// inflated once and its reads served from that copy (ARC_TEXT_CACHE). TextPoolFrame logs totals after a load.
void InstallTextPool();
void TextPoolFrame();
// xml_src.cpp (2026-12-06, load step 4): TinyXML-2's attribute lookup 0xda31e0 in host code (ARC_SRC_XML: 0 off,
// check compares with the game's). XmlFrame logs totals after a load.
void InstallXml();
void XmlFrame();
// intern_src.cpp (2026-12-06, load step 5): the string-to-id table 0x13cbf90 answered from a host map
// (ARC_SRC_INTERN: 0 off, check compares). InternFrame logs totals after a load.
void InstallIntern();
void InternFrame();
// The id of a text the host map already knows (false: ask the game). The global table is at *0x1ae0258.
bool InternKnown(uint64_t table, const char* text, size_t length, uint64_t* id);
// dsa_src.cpp (2026-12-06, load step 7): BN_mod_exp2_mont 0x158ce18 of the signature check before the title, native
// (ARC_SRC_DSA: 0 off, check compares).
void InstallDsa();
// Whose reward the next resolve is for (a building or character, 0 = not known), so a reward with a formula can be
// logged with its owner's name; quiet = a dry run, not logged. Used once, by the next resolve.
void RewardOwnerNote(uint64_t owner, bool quiet);
void InstallStore();
// store_src.cpp (2026-12-07): the store's flow from readable source (open, reload, select, show category, page open,
// size, build). ARC_SRC_STORE: default on, 0 the game's own; ARC_SRC_STORE_LOG=1 logs the state after each.
void InstallStoreSource();
// The grid page (ARC_STORE_GRID=COLSxROWS, the new store layout): cards a row and rows, 0 when it is off.
int StoreGridCols();
int StoreGridRows();
bool StoreGridFeatured();  // the front page is laid out as a grid page (Featured)
bool StoreGridFramed();    // the page being built is a grid page in the new store's own frame
bool KwikPopupHidden();    // store.cpp: a popup opened now is one the Kwik-E-Mart wait cut hides (no warning sound)
bool StoreGridRelayDue();  // store_src.cpp: a grid page asked to be laid again (a card was selected)
// store_src.cpp, once a frame: a drag of the rows held at the list's ends; on release, rows to step (+1 later cards,
// -1 earlier, 0 none; the rows glide back to rest when the drag was short).
int StoreGridDragStep();
// store_src.cpp: the mouse dragging the rows or the scrollbar (mods.h StoreDragStart); window pixels.
bool StoreGridPullStart(uint64_t menu, int x, int y);
void StoreGridPullTo(int y);
void StoreGridPullEnd();
void StoreGridKeepSelection(bool on);  // around a lay-out that scrolls: the selected card stays, in sight or not
void StoreGridKeepSize(uint64_t menu, const char* where);
void StoreGridClosed();  // store_src.cpp: the store is not open (the gliding rows' list is gone)  // store_src.cpp: Store UI Size, the scaled store's root kept centred
// The store build 0xc0146c for store.cpp's hook: from source, or the game's own when ARC_SRC_STORE=0.
bool StoreBuildSource(game::Hooked& h);
// The display-list builder 0x99d1b8 for store.cpp's hook: from source, or the game's own when ARC_SRC_STORE=0.
bool StoreDisplaySource(game::Hooked& h);
// store_layout_src.cpp: the store screen's layout 0xb65ca4 from source (ARC_SRC_STORE_LAYOUT=0 the game's own),
// and a log of what a layout made (the block's hash and one line per element), the same for both.
void StoreLayoutSource(uint64_t menu, uint64_t arg, uint64_t x2);
void LogStoreLayout(const char* mode, uint64_t menu);
// The grid page's own card and detail pane (the new store layout), made by hand from the game's element makers.
// The words come in here, from the card functions in store_src.cpp (CardName, CardPrice, CardDescription,
// CardFacts); the text elements only borrow the look (font) of the card component's element numbers (page 10:
// 9 the name, 12 the description, 18 the price). The pictures are the provider's (7 the picture, 17 the currency
// icon), made by the game's maker as for its own card so they load the same way.
// A line of the pane's facts table: the bubble line's words, and its amounts (a building's earnings: the amount and
// the two words of its currency's picture as the bubble is given them).
struct StoreGridAmount {
  std::string amount, picture, picture2;
};
struct StoreGridFact {
  std::string label;
  std::vector<StoreGridAmount> amounts;
};
struct StoreGridCardIn {
  float w = 0, h = 0;      // the cell, in pixels
  // The window against the size the card was drawn for (1.0 at 2560x1440): the caller has divided the cell by it
  // and scales the card's element by it. Not used by the layout itself (the unit is 6 pixels at every size).
  float fit = 1.0f;
  bool pane = false;       // the detail pane's form, not a card of the rows
  bool selected = false;   // rows: the outline of the selected card
  bool locked = false;     // lock icon, greyed picture, what is needed in place of the price
  std::string name;        // across the top
  std::string text;        // pane: the description; locked (both forms): what is still needed; "" for none
  std::string price;       // the price tab's words ("" for none)
  uint32_t price_colour = 0;  // the tab's colour when not the usual green (blue View, pink donuts), 0 for green
  bool coin = false;       // the currency icon shows beside the price
  const std::vector<StoreGridFact>* facts = nullptr;  // pane: the lines of the information bubble, one row each
  int32_t id_card = 0;     // the press id of the card (rows: the whole card; pane: the buy button)
  int32_t id_info = 0;     // pane: the press id of the information button
  int32_t id_buy = 0;      // rows: the press id of the price tab (buys at once; the rest of the card selects)
  bool hide_unsized = false;  // a picture whose file is not loaded is not shown (the page is laid again when it is)
  bool no_touch = false;      // rows: no touch areas (a row only on screen while the rows glide); the price drawn bare
  // Called once the picture is fitted and placed, before the lock goes over it: adds what goes with the picture
  // (the characters that come with a building) to the picture's parent, so the lock is drawn over them too.
  std::function<void(uint64_t parent, uint64_t picture)> with_picture;
};
struct StoreGridCardOut {
  uint64_t picture = 0;  // the item's picture element
  uint64_t top = 0, title = 0, info = 0;  // the card's element, its name text, the information button's base
  float mark_y = 0;                        // where a banner (New!, Limited Time) goes: its top, from the card's
  float mark_scale = 0;
  int facts = 0;                           // pane: how many facts rows were shown
  bool unsized = false;                    // its picture's file is not loaded yet (no size: lay the page again)
};
void StoreGridCard(uint64_t menu, uint64_t arg, uint32_t instance, const StoreGridCardIn& in, StoreGridCardOut* out);
// A text column with the given words in the look of a page's element (store_layout_src.cpp PlainText); its width
// and height by the element's methods +0x38 / +0x40. Align (read by 0x142d210): bits 1 and 0 across, 2 centred,
// else bit 0; bits 2, 3 and 4 down. 6 is centred on x with y its top, 4 starts at x. fonts: another provider's font
// method to ask instead of the menu's own (one that does not read its provider for that page).
uint64_t StorePlainText(uint64_t menu, uint64_t index, uint64_t page, uint64_t instance, const std::string& words,
                        float width, uint64_t align = 6, uint64_t fonts = 0);
int32_t StoreElementWidth(uint64_t e);
int32_t StoreElementHeight(uint64_t e);
// The text's words' own width (store_layout_src.cpp; the width method gives the width the column was given).
float WordsWidth(uint64_t e);
float WordsHeight(uint64_t e);  // the laid-out words' height, before any scale (0 when not readable)
// The new store's sort and filter bar (store_src.cpp draws it and takes its presses; store.cpp's display builder
// hook applies it). Filters are bits, kept as one set for the whole store and saved in settings.ini (StoreFilters,
// StoreSort) by the F1 panel's writer.
constexpr int kBarHideLocked = 1, kBarAfford = 2, kBarNew = 4, kBarLimited = 8, kBarCash = 16, kBarDonuts = 32;
// The kind chips (Nick 2026-12-08: Characters / Buildings / Decorations as chips, not column rows): a card is kept when
// it is in the game's own category of any chip that is on (store +0x1f8, +0x200, +0x208).
constexpr int kBarCharacters = 64, kBarBuildings = 128, kBarDecorations = 256;
constexpr int kBarKinds = kBarCharacters | kBarBuildings | kBarDecorations;
constexpr int kBarFilterCount = 9;  // bits 0 .. 8, saved by name
constexpr int kBarCurrency = 512;   // one other currency, whichever the store has (kept and saved by its own name)
constexpr int kBarMoney = kBarCash | kBarDonuts | kBarCurrency;  // at most one of these is on
bool StoreCardCurrency(uint64_t card, uint32_t* id, int32_t* amount);  // false: cash, donuts or no price
bool StoreCardAffordable(uint64_t card);                               // the player holds enough of that currency
void StoreBarCurrencies(const std::vector<std::pair<uint32_t, int>>& used);  // a page's currencies (id, cards)
bool StoreBarCurrencyIs(uint32_t id);                                  // the currency filtered on
bool StoreGridColumnWheel(uint64_t menu, int x, int notches);  // the wheel over the category column (true: taken)
bool StorePictureSize(uint64_t picture, float* w, float* h);   // a file picture's size, false until it is loaded
// Which of the three fixed categories hold the card's item (bit 0 Characters, 1 Buildings, 2 Decorations), from their
// card lists as read by the last StoreKindsRefresh (made once per list built).
void StoreKindsRefresh();
int StoreKindMask(uint64_t card);
constexpr int kSortStore = 0, kSortLow = 1, kSortHigh = 2, kSortNewest = 3, kSortName = 4, kSortCashHour = 5,
              kSortXpHour = 6, kSortCount = 7;
bool StoreBarOn();         // the bar is shown (the grid page with its own cards)
bool StoreInventoryCat(uint64_t cat);  // an inventory page's category (Inventory, Inventory_Characters, ...)
bool StoreBarSkipsCat(uint64_t cat);   // the inventory, the cutscenes (Videos) or the collections (CharacterSets)
double StoreGameVar(const char* name);  // store.cpp: a game script variable (0 when never set or not readable yet)
int StoreBarFilters();
int StoreBarSort();
bool StoreBarTakeReset();  // a chip was pressed since the last build: the list starts at its first card (once)
std::string StoreCardName(uint64_t card);
bool StoreCardLocked(uint64_t card);
// The card's price tab shows an amount (cash, donuts, another currency); false for "Go to", "View", "Use", "Free".
bool StoreCardShowsAmount(uint64_t card);
// Featured with its group headings: the first card of the row delta rows on from card cur's (-1: not that page).
int32_t StoreGridFeaturedStep(uint64_t menu, int32_t cur, int32_t delta);
// A building's cash and XP per hour from its job (false: it earns nothing, or is not a building).
bool StoreCardEarnings(uint64_t card, double* cash_hour, double* xp_hour);
// A quest's or job's "Go to" opened a category at a card (store.cpp's display builder hook, explicit target): the
// grid page selects that card, so the detail pane shows it (store_src.cpp). index = place in the display list.
void StoreGridSelect(uint64_t cat, int32_t index);
// Test lever ARC_TEST_STORE_PARTS ("2=1,3=0"): forces the provider's answers that switch the layout's optional parts.
void InstallStoreLayoutTest();
// The store's 26 component builders from source (ARC_SRC_STORE_PARTS=0 the game's own); log = one line per build.
void InstallStoreParts(bool source, bool log);
// With the log on: is this address inside a countdown component built since ForgetClockParts (its bytes change
// with the clock, so the block's hash leaves them out).
bool InClockPart(uint64_t address);
void ForgetClockParts();
void InstallCamera();
void InstallIndicators();
// indicators_src.cpp: the game's indicator step 0x12a10f4 from readable source (the default; ARC_SRC_INDICATORS=0 the game's own, check both).
// True when it ran the step; false when the caller must run the game's own.
bool IndicatorStepSource(game::Hooked& h);
// indicators.cpp: an element about to fly to a HUD counter starts its flight at this scale instead of 1.
void FlyStartScale(uint64_t element, float scale);
// culling_src.cpp: the game's culling routines 0x71b8f0, 0x10544e4, 0x11dac8c from readable source (the default;
// ARC_SRC_CULL=0 the game's own, check both). Each is true when it did the work, false when the caller must run
// the game's own.
bool CullDiagonalSource();
bool CullOnScreenSource(game::Hooked& h, bool always_yes);
bool CullBuildingSource(game::Hooked& h);
void CullSourceReport();
// weather_src.cpp: the weather grid routines 0x10cd2e0, 0x10cd3ac from readable source (the default;
// ARC_SRC_WEATHER=0 the game's own, check both). The two Source calls are true when they did the work.
uint64_t WeatherGridValue(uint64_t tile);  // the game's grid for a tile, before the port's zoom widening
bool WeatherGridSource(game::Hooked& h);
bool WeatherUpdateSource(game::Hooked& h, uint64_t (*grid_for)(uint64_t tile));
void InstallTown();
// joblist.cpp: the new character job list (ARC_JOB_LIST=1) and opening a job list beside the idle citizens button
// (ARC_JOB_LIST_CORNER=1, or =button for only when that button opened it), both off unless set.
void InstallJobList();
void JobListFrame(uint64_t mgr, const FrameIn& in);
void InstallHud();  // hud.cpp: the HUD's sizes
bool OpenCensus();  // hud.cpp: the census button's press
float HudMenuSize(int id);                      // a HUD menu's size setting, 1 for any other menu
void HudMenuLaidOut(int id, uint64_t menu);     // right after the game laid it out
void InstallTitle();  // title.cpp: straight into town, no tap to continue (ARC_SKIP_TITLE=0 turns it off)
void PortPictures();  // pictures.cpp: makes sure the game knows the port's own pictures (ARC_PORT_PICTURES)
void InstallDownload();  // download.cpp: the dialog for content downloads of 100 MB or more (ARC_LARGE_DOWNLOAD)
void InstallTap();    // tap.cpp: a click on a building's own ground goes to it (ARC_TAP_FOOTPRINT=0 turns it off)
void InstallDrawSort();  // drawsort_src.cpp: placing the objects in the draw order (ARC_SRC_SORT)

bool TownShowing(uint64_t mgr);                                         // town.cpp
bool FriendMapShowing(uint64_t mgr);                                    // town.cpp: the friends map alone on screen
void ListAreas(uint64_t mgr, std::vector<std::array<int, 4>>* areas);   // town.cpp
bool KwikWaitFrame();                                                   // store.cpp
bool StoreFrame(uint64_t mgr, const FrameIn& in, FrameOut* out);        // store.cpp
bool CameraFrame(uint64_t mgr, const FrameIn& in, FrameOut* out);       // camera.cpp

}  // namespace mods::detail
