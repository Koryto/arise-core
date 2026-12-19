#pragma once
// What a change of items was for: the reason, the game master that acted and, for an instance minted by the save, the instance it was made from.
// Every inventory save names one (PostgresInventoryRepository::with_reason) and item.replace_inventory books it into item.ledger_entries beside
// the movements it derives (docs/item-ledger.md). The names are the ledger's: migration 134's CHECK on item.ledger_entries.reason lists exactly
// these (plus five spellings the previous binary booked), so a reason added here is added there in a migration (test_item_ledger_db walks every
// one against the CHECK).
#include <array>
#include <map>
#include <string>
#include <string_view>

namespace aoc::storage::pg {

enum class ItemReason {
    // Arrivals: the drop log's kinds (drop_log::Kind, minus the creature's roll, which is no arrival in a bag) as arrival_reason maps them.
    CorpseTake, PartyQuestLoot, QuestDrop, Quest, QuestAction, QuestObject, Destiny, Commission, Gather, Hunt, Fish,
    PileTake, SportFish, Craft, StationCraft, StationProcess, Process, Box, RewardChoice, ItemUse, Pickup, Giver,
    Vendor, Outpost, Deconstruct, Harbour, Caravan,
    // The game master's commands: the actor is the character that typed it.
    GmGive, GmTake,
    // Everything else a save can be for.
    VendorSell, CrateSale, BuyOrderTurnIn, CommissionTurnIn, ConstructionDelivery, Consume, Destroy, Move, BagRepair,
    LoginSort, Enchant, RelicDeposit, CrateDrop, FreeholdPlant, WarehouseDeposit, WarehouseWithdraw, GuildDeposit,
    GuildWithdraw, MuleLoad, MuleUnload, VehicleCargo, VehicleDeploy, BoatPurchase, BoatInstall, PlayerTrade, MailClaim,
    MarketplaceList, MarketplaceBuy, MarketplaceRemove, PlayerDeath,
    // A save that named no reason. Never refused (losing loot over bookkeeping is worse); a site that books it is a site to tag.
    Unspecified,
};

/// Every reason once, in the enum's order.
inline constexpr std::array<ItemReason, 60> kItemReasons{
    ItemReason::CorpseTake, ItemReason::PartyQuestLoot, ItemReason::QuestDrop, ItemReason::Quest, ItemReason::QuestAction,
    ItemReason::QuestObject, ItemReason::Destiny, ItemReason::Commission, ItemReason::Gather, ItemReason::Hunt,
    ItemReason::Fish, ItemReason::PileTake, ItemReason::SportFish, ItemReason::Craft, ItemReason::StationCraft,
    ItemReason::StationProcess, ItemReason::Process, ItemReason::Box, ItemReason::RewardChoice, ItemReason::ItemUse,
    ItemReason::Pickup, ItemReason::Giver, ItemReason::Vendor, ItemReason::Outpost, ItemReason::Deconstruct,
    ItemReason::Harbour, ItemReason::Caravan, ItemReason::GmGive, ItemReason::GmTake, ItemReason::VendorSell,
    ItemReason::CrateSale, ItemReason::BuyOrderTurnIn, ItemReason::CommissionTurnIn, ItemReason::ConstructionDelivery,
    ItemReason::Consume, ItemReason::Destroy, ItemReason::Move, ItemReason::BagRepair, ItemReason::LoginSort,
    ItemReason::Enchant, ItemReason::RelicDeposit, ItemReason::CrateDrop, ItemReason::FreeholdPlant,
    ItemReason::WarehouseDeposit, ItemReason::WarehouseWithdraw, ItemReason::GuildDeposit, ItemReason::GuildWithdraw,
    ItemReason::MuleLoad, ItemReason::MuleUnload, ItemReason::VehicleCargo, ItemReason::VehicleDeploy,
    ItemReason::BoatPurchase, ItemReason::BoatInstall, ItemReason::PlayerTrade, ItemReason::MailClaim,
    ItemReason::MarketplaceList, ItemReason::MarketplaceBuy, ItemReason::MarketplaceRemove, ItemReason::PlayerDeath,
    ItemReason::Unspecified};

/// The ledger's spelling of a reason: snake_case, `gm_` first for a game master's. The arrivals spell the drop log's kinds (drop_event.cpp kind_name).
inline std::string_view item_reason_name(ItemReason reason) {
    switch (reason) {
        case ItemReason::CorpseTake: return "corpse_take";
        case ItemReason::PartyQuestLoot: return "party_quest_loot";
        case ItemReason::QuestDrop: return "quest_drop";
        case ItemReason::Quest: return "quest";
        case ItemReason::QuestAction: return "quest_action";
        case ItemReason::QuestObject: return "quest_object";
        case ItemReason::Destiny: return "destiny";
        case ItemReason::Commission: return "commission";
        case ItemReason::Gather: return "gather";
        case ItemReason::Hunt: return "hunt";
        case ItemReason::Fish: return "fish";
        case ItemReason::PileTake: return "pile_take";
        case ItemReason::SportFish: return "sport_fish";
        case ItemReason::Craft: return "craft";
        case ItemReason::StationCraft: return "station_craft";
        case ItemReason::StationProcess: return "station_process";
        case ItemReason::Process: return "process";
        case ItemReason::Box: return "box";
        case ItemReason::RewardChoice: return "reward_choice";
        case ItemReason::ItemUse: return "item_use";
        case ItemReason::Pickup: return "pickup";
        case ItemReason::Giver: return "giver";
        case ItemReason::Vendor: return "vendor";
        case ItemReason::Outpost: return "outpost";
        case ItemReason::Deconstruct: return "deconstruct";
        case ItemReason::Harbour: return "harbour";
        case ItemReason::Caravan: return "caravan";
        case ItemReason::GmGive: return "gm_give";
        case ItemReason::GmTake: return "gm_take";
        case ItemReason::VendorSell: return "vendor_sell";
        case ItemReason::CrateSale: return "crate_sale";
        case ItemReason::BuyOrderTurnIn: return "buy_order_turn_in";
        case ItemReason::CommissionTurnIn: return "commission_turn_in";
        case ItemReason::ConstructionDelivery: return "construction_delivery";
        case ItemReason::Consume: return "consume";
        case ItemReason::Destroy: return "destroy";
        case ItemReason::Move: return "move";
        case ItemReason::BagRepair: return "bag_repair";
        case ItemReason::LoginSort: return "login_sort";
        case ItemReason::Enchant: return "enchant";
        case ItemReason::RelicDeposit: return "relic_deposit";
        case ItemReason::CrateDrop: return "crate_drop";
        case ItemReason::FreeholdPlant: return "freehold_plant";
        case ItemReason::WarehouseDeposit: return "warehouse_deposit";
        case ItemReason::WarehouseWithdraw: return "warehouse_withdraw";
        case ItemReason::GuildDeposit: return "guild_deposit";
        case ItemReason::GuildWithdraw: return "guild_withdraw";
        case ItemReason::MuleLoad: return "mule_load";
        case ItemReason::MuleUnload: return "mule_unload";
        case ItemReason::VehicleCargo: return "vehicle_cargo";
        case ItemReason::VehicleDeploy: return "vehicle_deploy";
        case ItemReason::BoatPurchase: return "boat_purchase";
        case ItemReason::BoatInstall: return "boat_install";
        case ItemReason::PlayerTrade: return "player_trade";
        case ItemReason::MailClaim: return "mail_claim";
        case ItemReason::MarketplaceList: return "marketplace_list";
        case ItemReason::MarketplaceBuy: return "marketplace_buy";
        case ItemReason::MarketplaceRemove: return "marketplace_remove";
        case ItemReason::PlayerDeath: return "player_death";
        case ItemReason::Unspecified: return "unspecified";
    }
    return "";
}

/// Where minted instances came from: new instance id -> the id it was made from. A stack split off another, a received trade item, a claimed mail.
/// The ledger books it on the row where the new id appears (item.ledger_entries.from_instance).
using Lineage = std::map<std::string, std::string>;

struct ItemTag {
    ItemReason reason = ItemReason::Unspecified;
    std::string actor;  ///< The game master's character id; set exactly for the gm_* reasons.
    Lineage from;
};

}  // namespace aoc::storage::pg
