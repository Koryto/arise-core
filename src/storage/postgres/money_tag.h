#pragma once
// What a change of money was for: the reason, the other side and, for a game master's command, the actor. Every caller of
// economy.adjust and node.adjust_copper hands one over, and the function books it into economy.money_ledger with the amount
// (docs/item-ledger.md "Money"). The names are the ledger's: the CHECK on economy.money_ledger.reason (migration 131, widened
// by 138 and 205) lists exactly these, so a reason added here is added there in a migration (test_money_ledger_db walks every one
// against the CHECK).
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::storage::pg {

enum class MoneyReason {
    VendorBuy, VendorTax, VendorSell, CrateSale, OutpostBuy, FishingSale,
    StationFee, StationTax, Repair, Enchant, ConstructionReward, LootBox, CommissionReward, BuyOrderTurnIn,
    // A buy order's reserve leaving the node's treasury when it is scheduled, and its unspent share coming back at the sweep (migration 138).
    BuyOrderReserve, BuyOrderRefund,
    MayorCommission, PlotBuild,
    // A node's weekly maintenance of its service buildings, leaving its treasury (migration 205, features/nodes/net/node_maintenance.h).
    NodeMaintenance,
    PlayerTrade, VehicleLaunch, VehicleBuy, BoatPurchase, BoatLaunch,
    MarketplaceFee, MarketplaceBuy, MarketplaceSale, MarketplaceTax,
    MailClaim, GuildDeposit, GuildWithdraw, WarehouseUnlock, FreeholdBuy, FreeholdUpkeep,
    // The game master's commands: the actor is the character that typed it.
    GmSet, GmGive, GmNodeGold, GmNodeSet,
    // The balances the ledger started from (migration 131); the server never books it.
    OpeningBalance,
};

/// Every reason once, in the enum's order.
inline constexpr std::array<MoneyReason, 39> kMoneyReasons{
    MoneyReason::VendorBuy, MoneyReason::VendorTax, MoneyReason::VendorSell, MoneyReason::CrateSale,
    MoneyReason::OutpostBuy, MoneyReason::FishingSale, MoneyReason::StationFee, MoneyReason::StationTax,
    MoneyReason::Repair, MoneyReason::Enchant, MoneyReason::ConstructionReward, MoneyReason::LootBox,
    MoneyReason::CommissionReward, MoneyReason::BuyOrderTurnIn, MoneyReason::BuyOrderReserve, MoneyReason::BuyOrderRefund,
    MoneyReason::MayorCommission, MoneyReason::PlotBuild, MoneyReason::NodeMaintenance,
    MoneyReason::PlayerTrade, MoneyReason::VehicleLaunch, MoneyReason::VehicleBuy, MoneyReason::BoatPurchase,
    MoneyReason::BoatLaunch, MoneyReason::MarketplaceFee, MoneyReason::MarketplaceBuy, MoneyReason::MarketplaceSale,
    MoneyReason::MarketplaceTax, MoneyReason::MailClaim, MoneyReason::GuildDeposit, MoneyReason::GuildWithdraw,
    MoneyReason::WarehouseUnlock, MoneyReason::FreeholdBuy, MoneyReason::FreeholdUpkeep, MoneyReason::GmSet, MoneyReason::GmGive,
    MoneyReason::GmNodeGold, MoneyReason::GmNodeSet, MoneyReason::OpeningBalance};

/// The ledger's spelling of a reason: snake_case, `gm_` first for a game master's.
inline std::string_view money_reason_name(MoneyReason reason) {
    switch (reason) {
        case MoneyReason::VendorBuy: return "vendor_buy";
        case MoneyReason::VendorTax: return "vendor_tax";
        case MoneyReason::VendorSell: return "vendor_sell";
        case MoneyReason::CrateSale: return "crate_sale";
        case MoneyReason::OutpostBuy: return "outpost_buy";
        case MoneyReason::FishingSale: return "fishing_sale";
        case MoneyReason::StationFee: return "station_fee";
        case MoneyReason::StationTax: return "station_tax";
        case MoneyReason::Repair: return "repair";
        case MoneyReason::Enchant: return "enchant";
        case MoneyReason::ConstructionReward: return "construction_reward";
        case MoneyReason::LootBox: return "loot_box";
        case MoneyReason::CommissionReward: return "commission_reward";
        case MoneyReason::BuyOrderTurnIn: return "buy_order_turn_in";
        case MoneyReason::BuyOrderReserve: return "buy_order_reserve";
        case MoneyReason::BuyOrderRefund: return "buy_order_refund";
        case MoneyReason::MayorCommission: return "mayor_commission";
        case MoneyReason::PlotBuild: return "plot_build";
        case MoneyReason::NodeMaintenance: return "node_maintenance";
        case MoneyReason::PlayerTrade: return "player_trade";
        case MoneyReason::VehicleLaunch: return "vehicle_launch";
        case MoneyReason::VehicleBuy: return "vehicle_buy";
        case MoneyReason::BoatPurchase: return "boat_purchase";
        case MoneyReason::BoatLaunch: return "boat_launch";
        case MoneyReason::MarketplaceFee: return "marketplace_fee";
        case MoneyReason::MarketplaceBuy: return "marketplace_buy";
        case MoneyReason::MarketplaceSale: return "marketplace_sale";
        case MoneyReason::MarketplaceTax: return "marketplace_tax";
        case MoneyReason::MailClaim: return "mail_claim";
        case MoneyReason::GuildDeposit: return "guild_deposit";
        case MoneyReason::GuildWithdraw: return "guild_withdraw";
        case MoneyReason::WarehouseUnlock: return "warehouse_unlock";
        case MoneyReason::FreeholdBuy: return "freehold_buy";
        case MoneyReason::FreeholdUpkeep: return "freehold_upkeep";
        case MoneyReason::GmSet: return "gm_set";
        case MoneyReason::GmGive: return "gm_give";
        case MoneyReason::GmNodeGold: return "gm_node_gold";
        case MoneyReason::GmNodeSet: return "gm_node_set";
        case MoneyReason::OpeningBalance: return "opening_balance";
    }
    return "";
}

/// Who or what stood on the other side of the change; System when nobody did (a vendor, a fee, a command).
enum class PartyKind { System, Character, Guild };

inline std::string_view party_kind_name(PartyKind kind) {
    switch (kind) {
        case PartyKind::System: return "system";
        case PartyKind::Character: return "character";
        case PartyKind::Guild: return "guild";
    }
    return "";
}

struct MoneyTag {
    MoneyReason reason;
    PartyKind kind = PartyKind::System;
    std::string party;  ///< The other side's id; empty exactly when `kind` is System.
    std::string actor;  ///< The game master's character id; set exactly for the gm_* reasons.
};

/// The tag as the four trailing parameters of economy.adjust and node.adjust_copper: reason, party kind, party, actor (the last two NULL when empty).
inline std::array<std::optional<std::string>, 4> money_tag_parameters(const MoneyTag& tag) {
    return {std::string(money_reason_name(tag.reason)), std::string(party_kind_name(tag.kind)),
            tag.party.empty() ? std::nullopt : std::optional(tag.party),
            tag.actor.empty() ? std::nullopt : std::optional(tag.actor)};
}

}  // namespace aoc::storage::pg
