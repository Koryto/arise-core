#pragma once
// The shapes the Artisan Commodity Vendor's InteractableComponent can be
// sent in (docs/trading.md, "No prompt: IC variants";
// design generator, "Shapes to try"). Live on
// 2026-09-28 the trader stood, could be targeted and read without an error,
// and showed no prompt: no 78 ever came. The research ranks five shapes by
// the retail evidence for them; which one the server sends is
// config/trade.json's `vendor_ic_variant`, or `!tradeic`, and what each
// sends is world/trader_interactable.h.
#include <array>
#include <optional>
#include <string_view>

namespace aoc::world {

enum class TraderIcVariant {
    Retail,          // shape 1: retail's vendor, the viewer listed, InteractInfo filled
    Carcass,         // shape 5: develop's hunting carcass IC on the trader, the control
    RetailUnlisted,  // shape 2: retail's vendor, the maps empty
    Single,          // shape 4: Open Vendor alone
    M1Icons,         // shape 3: M1's IC with the icons
    M1,              // what M1 sent, which showed no prompt
};

/// In the order to try them: the best-supported shape, then the control
/// that tells "the IC's content" from "the NPC it sits on", then the rest.
inline constexpr std::array<TraderIcVariant, 6> kTraderIcVariants{
    TraderIcVariant::Retail, TraderIcVariant::Carcass, TraderIcVariant::RetailUnlisted,
    TraderIcVariant::Single, TraderIcVariant::M1Icons, TraderIcVariant::M1};

inline std::string_view trader_ic_variant_name(TraderIcVariant variant) {
    switch (variant) {
    case TraderIcVariant::Retail: return "retail";
    case TraderIcVariant::Carcass: return "carcass";
    case TraderIcVariant::RetailUnlisted: return "retail_unlisted";
    case TraderIcVariant::Single: return "single";
    case TraderIcVariant::M1Icons: return "m1_icons";
    case TraderIcVariant::M1: return "m1";
    }
    return "retail";
}

inline std::optional<TraderIcVariant> trader_ic_variant_named(std::string_view name) {
    for (const auto variant : kTraderIcVariants)
        if (trader_ic_variant_name(variant) == name) return variant;
    return std::nullopt;
}

/// One line on what the variant sends, for `!tradeic`.
inline std::string_view trader_ic_variant_summary(TraderIcVariant variant) {
    switch (variant) {
    case TraderIcVariant::Retail:
        return "retail's commodity vendor: three inputs with their icons, an empty h9, the viewer listed "
               "(Sell Crate only while a crate is on the back), InteractInfo's appearance and population ids";
    case TraderIcVariant::Carcass:
        return "the control: develop's hunting carcass IC (the Caravan Master's ICD, OpenDialogueV2 alone, key 0) "
               "on the trader; F opens the store, or the sale with a crate on the back";
    case TraderIcVariant::RetailUnlisted:
        return "retail's vendor with both maps empty, as 13 retail opens: every input left to its own predicate";
    case TraderIcVariant::Single:
        return "Open Vendor alone, with its icon, key 1 in both maps";
    case TraderIcVariant::M1Icons:
        return "M1's IC with the three icons";
    case TraderIcVariant::M1:
        return "M1's IC as it was: three PIDs, key 1 in both maps (showed no prompt, 2026-09-28)";
    }
    return {};
}

}  // namespace aoc::world
