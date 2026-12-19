#pragma once
// What a marketplace listing costs its seller and a purchase its buyer (docs/marketplace.md "Money"): the client's own formulas,
// done the way the client does them, so the window and the charge never disagree.
//
// The listing fee (the list modal's "Listing Fee", computed by the controller at protocol-ref; SEEN code,
// scratchpad research client/fee_fn.asm protocol-ref-protocol-ref), in copper:
//   fee = max(5 x (rarity + 1) x item_level, min(1 000 000, CeilToInt(price_per_unit x quantity x 0.05)))
// with UE's CeilToInt done the client's way: the product as an unsigned 64-bit integer, converted to a double, times 0.1, from
// -0.5, rounded half-even (cvtsd2si), shifted right arithmetically and negated; the min and max compare unsigned. It reproduces
// all 8 retail fees captured (Winstead 10, 10, 500, 10; Joeva 10, 5, 15, 50). `rarity` is the item's rarity from its quality
// (ItemDefinitionCatalog::rarity, the loot toasts' own), `item_level` the item record's Level (+0x94; INFERRED from that fit).
// Charged at listing, never refunded (SEEN 3 of 3 removals, "Listing fees will not be refunded."), paid to no coffers.
//
// The buyer's tax (the buy panel's total, protocol-ref; SEEN code), per currency tier of the cart's subtotal, in float32:
//   tax = RoundToInt(float(subtotal) x TaxPercent + FlatRateAmount),  RoundToInt(x) = floor(x + 0.5f)
// on the MarketplaceTax row the 200 delivered, found by the client's walk (window_tax_row). With the Taxes slider's lowest
// position, TaxPercent 0x3dcccccc, it gives 9 of 9 captured charges (1->1, 2->2, 100->110, 10000->11000, 1000->1100, 500->550,
// 150->165, 41->45, 65->71); with 0x3dcccccd 65 would be 72. No citizen modifier: the client's formula has none.
#include "features/nodes/wire/node_tax_codec.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::marketplace {

/// The tag whose row the window shows and the purchase charges (design/node-tax-tags.json order 49).
inline constexpr std::string_view kMarketplaceTaxTag = "NodeTax.GoodsTax.MarketplaceTax";
/// A listing lives 3 days: ExpirationDate - IssueDate = 259200 in 157 of 157 captured listings.
inline constexpr double kListingSeconds = 259200.0;
/// The client disables listing below level 10 (`cmp ebx,0xa` at protocol-ref, the CannotList_LevelRequirement tooltip).
inline constexpr uint32_t kListingLevel = 10;

/// The callout a buyer is told when the listing's seller has been put on probation since it listed (docs/accounts.md "Probation"); a choice, decided 2026-10-28: it names neither
/// the seller nor the reason, so nobody can ask who is on probation.
inline constexpr std::string_view kSellerOnProbationCalloutText{"This listing cannot be bought right now."};
/// Listings a character keeps at one node, LISTED and EXPIRED together (INFERRED: WBP_SellItemsPanel's "0/20" placeholder; the most
/// seen in one storefront is 18).
inline constexpr size_t kListingCap = 20;
/// A storefront description's longest, in the FString's own units (|Num| - 1: bytes if ANSI, UTF-16 units if wide), the way kSearchMaxChars
/// counts. The edit modal's handler cuts the box to 0x32 = 50 (SEEN: `FUN_14699adb0(param_2, 0x32, ...)`,
/// UMarketplaceEditDescriptionModal::HandleEditableDescriptionChanged, protocol notes). That the 50 counts 2-byte
/// units is INFERRED from the string being built as an array of 2-byte units just before (`FUN_14131e740(2,2,...)`, `* 2`, :69-70); what
/// FUN_14699adb0 does inside is not in our sources. Descriptions stored before this limit may be longer; they are shown and never cut.
inline constexpr size_t kDescriptionMaxChars = 50;
/// The longest search text taken, in UTF-16 units (FString's Num-1): the 832 body refuses Len > 50 with `cmp eax,0x32` at
/// protocol-ref (protocol notes; the client EXE's copy of the body, docs/marketplace.md "Server bodies and
/// their guards", G1).
inline constexpr size_t kSearchMaxChars = 50;
/// A search text this long or longer matches anywhere in an item's name; a shorter one only where a word of the name begins (issue #1845:
/// "tin" found every "Crafting Bag", "Painting" and "Rooting Ball"). The server's rule, not retail's: how retail matches the text is
/// NOT IN SOURCES. "drop" still finds Snowdrop; "axe" no longer finds Pickaxe.
inline constexpr size_t kSearchAnywhereFrom = 4;
/// Whether the item name `name` answers the search `text`, both already lower case (kSearchAnywhereFrom).
bool search_matches(std::string_view name, std::string_view text);
/// A 798 less than this after the last one served is held, not served (G4): `subsd xmm0,[rbx+0x2480]; comisd xmm0,[protocol-ref]`
/// (protocol-ref = 1/3, a double) at protocol-ref-protocol-ref, protocol notes The tick that serves it is protocol-ref-protocol-ref
/// (protocol notes). Who writes PC+0x2480 is NOT IN SOURCES; we stamp it when we serve.
inline constexpr double kStorefrontIntervalSeconds = 1.0 / 3.0;
/// A 832 less than this after the last one served is held (G5): `comisd xmm6,[protocol-ref]` (= 1.0) at protocol-ref-protocol-ref,
/// protocol notes; the tick is protocol-ref-protocol-ref. PC+0x2488 is stamped by us, as G4's.
inline constexpr double kSearchIntervalSeconds = 1.0;
/// Retail shows a held 798 a callout too (text "... < 1 / MARKETPLACE_ITEM_REQUESTS_PER_SECOND" at protocol-ref,
/// protocol notes). We do NOT send it: the held read is served a moment later, so the player loses nothing and the
/// raw text only looked like a bug while scrolling shops (issue #695, our choice).
/// The callout retail shows a held 832 (text at protocol-ref, protocol notes).
inline constexpr std::string_view kSearchThrottledCalloutText{
    "Exceeded number of marketplace item requests within allowed interval. < 1 / MARKETPLACE_HEADER_SEARCH_REQUESTS_PER_SECOND"};
/// A listing's price x quantity above this is refused (a server guard: 10^8 gold).
inline constexpr uint64_t kMaxListingCopper = 1'000'000'000'000ULL;
/// The listing fee's cap.
inline constexpr uint64_t kFeeCap = 1'000'000ULL;

/// The listing fee in copper (see above).
uint64_t listing_fee(uint8_t rarity, uint32_t item_level, uint64_t price_per_unit, int32_t quantity);

/// The tax on a purchase of `subtotal` copper at the window's row (see above); 0 for a negative result.
uint64_t buyer_tax(uint64_t subtotal, float tax_percent, int32_t flat_rate);

/// The row the client's window shows for `tag` (protocol-ref, docs/node-taxes.md "Which row it reads"): the tag's row, and while that
/// row is not both bIsUnlocked and bUseOverride, its parent's (the dotted prefix); the root ends the walk with its own row. A tag
/// with no row of its own is passed by the same way (INFERRED: this server always sends every row). nullopt when no row of the
/// walk exists. Not NodeTaxTable::effective, which stops at bUseOverride alone (docs/open-defects.md: the vendors' trap).
std::optional<aoc::protocol::emit::NodeTaxEntry> window_tax_row(const std::vector<aoc::protocol::emit::NodeTaxEntry>& rows,
                                                                std::string_view tag = kMarketplaceTaxTag);

}  // namespace aoc::marketplace
