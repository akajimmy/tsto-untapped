// store_card.h -- a store card (the object the store keeps per thing it sells): its fields and the game's routines
// that read it, in one place (local, 2026-12-07).
//
// The store's pages ask these for everything a card shows. The plain functions built on them (CardName, CardPrice,
// CardDescription, CardLocked, CardFacts, in store_src.cpp) are what the new store's cards and pane use; the game's
// own cards get the same answers through its provider (StoreMenuResProvider, text 0x950180, sprite 0x951404).
// Findings: CODE-MAP.md, "Store card content".

#pragma once

#include <cstdint>

namespace mods::card {

// ---- fields ---------------------------------------------------------------------------------------------------------
constexpr uint64_t kPriceText = 0x18;   // game string: a price written out in full (used as is when not empty)
constexpr uint64_t kBannerText = 0x30;  // game string: banner text once buyable
constexpr uint64_t kSaleText = 0x48;    // game string: banner text before
constexpr uint64_t kGroupKey = 0x80;    // set when it has a group of its own
constexpr uint64_t kType = 0x90;        // what it sells: 0 to 2 building / character / consumable, 10 script, 12 bundle...
constexpr uint64_t kThing = 0x98;       // what it sells, by type
constexpr uint64_t kInfoAt = 0xf8;      // the element the information bubble points at
constexpr uint64_t kSizes = 0x100;      // its size records (0x945964 picks one)
constexpr uint64_t kNeeds = 0x108;      // its requirement
constexpr uint64_t kSold = 0x110;       // what it sells (picture loading reads it)
constexpr uint64_t kState = 0x118;      // 1 4 limited time, 2 new, 3 new unviewed, 5 6 early access
constexpr uint64_t kBuyable = 0x130;    // byte: 0xff not asked yet, 1 buyable, 0 not
constexpr uint64_t kTaken = 0x131;      // byte: already in a list
constexpr uint64_t kRowMark = 0x132;    // byte: cleared on the cards before a full-page card

// ---- what it sells (each (card) -> the thing, or 0 when the card sells something else) -------------------------------
constexpr uint64_t kBuilding = 0x94b1c8;
constexpr uint64_t kCharacter = 0x94b270;
constexpr uint64_t kConsumable = 0x94b2e0;   // +0x1b0 1: bought (GEN_Buy) rather than free; +0x1bb: only viewed
constexpr uint64_t kOther = 0x94b39c;
constexpr uint64_t kBundle = 0x94b3b8;       // type 12
constexpr uint64_t kHolder = 0x94b3d4;       // a holder in the inventory (shown "View" / "Use")
constexpr uint64_t kPack = 0x94b3f4;
constexpr uint64_t kCollection = 0x94b410;
constexpr uint64_t kVideo = 0x94b42c;
constexpr uint64_t kScript = 0x94b448;       // type 10; +0xec its price colour

// ---- its state -------------------------------------------------------------------------------------------------------
constexpr uint64_t kLocked = 0x94b464;       // bit 0: cannot be bought and not in early access
constexpr uint64_t kOnSaleAt = 0x94b878;     // (card, time) bit 0: for sale in this land at that time
constexpr uint64_t kEarlyAccess = 0x94b658;
constexpr uint64_t kCanBuy = 0x94b6f0;       // asked once, remembered at kBuyable
constexpr uint64_t kSellsAtTime = 0x94b72c;  // the sale times it is on
constexpr uint64_t kSaysSomething = 0x94e024;  // a description id, or 0

// ---- what it costs ---------------------------------------------------------------------------------------------------
// A cost record: +8 donuts, +0xc money, +0x10 count of other currencies, +0 the first of those ({+8 id, +0x10 amount}).
constexpr uint64_t kCost = 0x94c6f8;         // what it costs, or 0
constexpr uint64_t kCostShown = 0xfdfc90;    // (cost) bit 0: the cost is shown as an amount
constexpr uint64_t kNeedsCost = 0x94c774;    // what a locked card needs (a cost record), or 0
constexpr uint64_t kHolderCount = 0xfb85bc;  // (holder) how many it holds: 0 "View", else "Use"

// ---- what it shows ---------------------------------------------------------------------------------------------------
constexpr uint64_t kName = 0x94c23c;         // (card, out game string) -> chars
constexpr uint64_t kDescription = 0x94efc8;  // (store provider, place, int* length, out game string) -> chars
constexpr uint64_t kNameColour = 0x94e1cc;   // RGBA, 0 for none
constexpr uint64_t kPriceColour = 0x94e1ec;  // RGBA, kNoColour for none
constexpr uint64_t kBackColour = 0x94e148;   // RGBA, -1 for none
constexpr uint64_t kPopularity = 0x94df3c;
constexpr uint64_t kPictureName = 0x94bdf0;  // the name of its picture, for the loader

constexpr uint32_t kNoColour = 0x13711eff;   // the colour routines' "none"
constexpr uint32_t kDonutPink = 0xd03484ff;  // the price colour of a donut amount
constexpr uint32_t kViewBlue = 0xa61f0cff;   // the price colour of a holder not yet used ("View")

}  // namespace mods::card
