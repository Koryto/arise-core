#include "features/player_trade/net/trade_settlement.h"

#include "features/live_rates/data/balance_settings.h"
#include "features/player_trade/data/trade_rules.h"
#include "features/pvp/data/corruption_guard.h"
#include "items/equipment_service.h"
#include "items/tradeable.h"

#include <algorithm>
#include <exception>
#include <map>
#include <stdexcept>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::player_trade {
namespace {

using aoc::items::DesignCatalogs;
using aoc::items::EquipmentService;
using aoc::items::InventorySession;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;

// Where an instance an offer names is found in the character's inventory.
enum class Place { Nowhere, Carried, Worn, QuestStorage };

struct Held {
    Place place = Place::Nowhere;
    const ItemInstance* item = nullptr;
};

// The instance with this id: in the backpack or a worn resource bag (Carried), in the quest storage, or worn. An id is in one place only (the inventory
// refuses a second instance with one id, CharacterInventory::validate_instance).
Held find_held(const InventorySnapshot& inventory, const std::string& id) {
    const auto in = [&](const std::map<uint32_t, ItemInstance>& cells) -> const ItemInstance* {
        for (const auto& [slot, item] : cells) {
            if (item.id == id) return &item;
        }
        return nullptr;
    };
    if (const ItemInstance* item = in(inventory.backpack)) return Held{Place::Carried, item};
    for (const auto& [bag, cells] : inventory.resource_bags) {
        if (const ItemInstance* item = in(cells)) return Held{Place::Carried, item};
    }
    if (const ItemInstance* item = in(inventory.quest)) return Held{Place::QuestStorage, item};
    for (const auto& [slot, item] : inventory.equipment) {
        if (item.id == id) return Held{Place::Worn, &item};
    }
    return Held{};
}

// What an offer gives of one instance: the instance as the character holds it now, and the quantity the offer names of it (every entry that names it, added up).
struct Given {
    ItemInstance item;
    uint32_t quantity = 0;
};

// The checks of docs/player-trade.md section 14 ("Valid" and "The settle") for one side, against its inventory and its purse as they are now. The reason of the
// first check that fails; `given` gains one entry per distinct instance, in the order the offer names them. Each refusal is logged here with the values that
// differ, once, so that a forged offer can be read back from the log.
std::optional<Reason> check_side(const DesignCatalogs& catalogs, const EquipmentService& equipment, const Side& side, const InventorySnapshot& inventory,
                                 uint64_t purse, std::vector<Given>& given) {
    const auto refuse = [&](Reason reason, const std::string& what) {
        spdlog::info("[PlayerTrade] The offer of {} is refused ({}): {}", side.character_id, to_string(reason), what);
        return std::optional<Reason>(reason);
    };
    for (const OfferedItem& offered : side.items) {
        const std::string& id = offered.instance_id;
        if (offered.quantity == 0) return refuse(Reason::Quantity, fmt::format("item {} is offered 0 times", id));
        const Held held = find_held(inventory, id);
        switch (held.place) {
        case Place::Nowhere: return refuse(Reason::NotHeld, fmt::format("item {} is in neither the backpack nor a resource bag", id));
        case Place::Worn: return refuse(Reason::Equipped, fmt::format("item {} is worn", id));
        case Place::QuestStorage: return refuse(Reason::QuestItem, fmt::format("item {} is in the quest storage", id));
        case Place::Carried: break;
        }
        const ItemInstance& item = *held.item;
        // A quest item is refused wherever it sits, judged by the item and not by its container (decided 2026-10-20, docs/player-trade.md section 14, "The settle"):
        // the one that overflowed into the backpack or a worn bag, because the quest storage had no room, is refused like the ones in the quest storage.
        // EquipmentService::is_quest_item (equipment_service.h:557-563) is the predicate the grant path sends a quest item to the quest storage by (plan_room,
        // equipment_service.cpp:484); an item the CargoHold slot takes is none of it, and is refused as a crate below.
        if (equipment.is_quest_item(item.variant)) return refuse(Reason::QuestItem, fmt::format("item {} (record {:#x}) is a quest item", id, item.variant.item_id));
        if (aoc::items::is_crate(catalogs.definitions, item)) return refuse(Reason::Crate, fmt::format("item {} (record {:#x}) is a crate", id, item.variant.item_id));
        // The record is not Tradeable (decided 2026-10-24, docs/player-trade.md section 14, "The settle"). After the quest item and the crate, so that an item that
        // is one of those as well is refused for it, as it was before this check.
        if (aoc::items::is_untradeable(catalogs, item))
            return refuse(Reason::Untradeable, fmt::format("item {} (record {:#x}) is not tradeable", id, item.variant.item_id));
        // An item with no creation state has no creation time to keep, and EquipmentService::grant_all refuses it.
        if (!item.creation) return refuse(Reason::CreationTime, fmt::format("item {} has no creation state", id));
        if (offered.record != item.variant.item_id)
            return refuse(Reason::Record, fmt::format("item {}: record {:#x} offered, {:#x} held", id, offered.record, item.variant.item_id));
        if (offered.quality != item.creation->quality)
            return refuse(Reason::Quality, fmt::format("item {}: quality {} offered, {} held", id, offered.quality, item.creation->quality));
        if (offered.creation_time != item.creation->creation_time)
            return refuse(Reason::CreationTime, fmt::format("item {}: creation time {} offered, {} held", id, offered.creation_time, item.creation->creation_time));
        const auto entry = std::find_if(given.begin(), given.end(), [&](const Given& other) { return other.item.id == id; });
        // `named` is at most `item.quantity` (a sum that passed), so the subtraction cannot wrap and the sum is never formed.
        const uint32_t named = entry == given.end() ? 0 : entry->quantity;
        if (offered.quantity > item.quantity - named)
            return refuse(Reason::Quantity, fmt::format("item {}: {} offered on top of {}, {} held", id, offered.quantity, named, item.quantity));
        if (entry == given.end()) {
            given.push_back(Given{item, offered.quantity});
        } else {
            entry->quantity += offered.quantity;
        }
    }
    // At most the purse, and at most what one offer's Money may name (retail's ValidateTradeItems: HasSufficientCurrency, and the Money above MaxBaseQuantity,
    // docs/player-trade.md:1652-1656). The client's own check refuses both before it sends the 1010, so an offer above either comes from a changed client.
    if (side.copper > purse || side.copper > kMostCopper)
        return refuse(Reason::Copper, fmt::format("{} copper offered, {} held, {} at most in one offer", side.copper, purse, kMostCopper));
    return std::nullopt;
}

// What the receiver is handed, one item per instance given: everything the giver's held instance has -- record, quality, durability, CreationTime, enchantment,
// custom data, a certificate's node -- under a new instance id and with the quantity the offer names (docs/player-trade.md:3078-3080), unless it joins an equal
// stack the receiver holds (EquipmentService::plan_room, equipment_service.cpp:469-472): that stack keeps its own id and CreationTime and the id drawn here goes unused.
// No id changes owner. EquipmentService::grant_all places it, and gives a further id to every stack it has to split off.
// `lineage`, when given, takes each new id -> the id it was made from (the item ledger's from_instance): an id that joins a held stack never appears, and its entry is never booked.
std::vector<ItemInstance> received_from(const std::vector<Given>& given, const std::function<std::string()>& new_id, aoc::storage::pg::Lineage* lineage = nullptr) {
    std::vector<ItemInstance> received;
    received.reserve(given.size());
    for (const Given& entry : given) {
        ItemInstance item = entry.item;
        item.id = new_id();
        item.quantity = entry.quantity;
        if (lineage) lineage->emplace(item.id, entry.item.id);
        received.push_back(std::move(item));
    }
    return received;
}

// What the giver loses, in the same commit as it receives (EquipmentService::grant_all, `takes`).
std::vector<InventorySession::Take> takes_of(const std::vector<Given>& given) {
    std::vector<InventorySession::Take> takes;
    takes.reserve(given.size());
    for (const Given& entry : given) takes.push_back(InventorySession::Take{entry.item.id, entry.quantity});
    return takes;
}

// The room for what `side` receives (`receives`, the items the other side gives) placed on its inventory, the items it gives itself (`gives`) taken out first so that
// the room they free counts. The plan of settle(), and the plan the checks of a LOCK and of a FINALIZE make, which must agree with it: this is the one place that
// makes it. The service is over the staging repository, so nothing is written. Throws what EquipmentService::grant_all throws.
EquipmentService::GrantAllResult plan_receipt(const EquipmentService& service, const Side& side, const std::vector<Given>& gives, const std::vector<Given>& receives,
                                              const std::function<std::string()>& new_id, aoc::storage::pg::Lineage* lineage = nullptr) {
    return service.grant_all(side.character_id, side.class_name, side.backpack_capacity, received_from(receives, new_id, lineage), new_id, takes_of(gives));
}

// The inventory of a character, read for a check: `out` is what the repository holds. The reason when it cannot be used: the read threw, or none is stored and the
// store does not say the character lives in memory only.
//
// A character with no stored inventory is refused, never planned as a fresh one: an empty inventory takes a plain item, and store_trade would write it as a
// header with the starting-equipment grant marker false (item.replace_inventory, src/storage/postgres/schema.h:799-801), after which every restore of it throws
// "Items without a starting grant marker are unsupported" (CharacterInventory::restore, src/items/inventory.cpp:419-420). InventorySession restores only when
// the load returns a value (src/items/inventory_session.h:27), and a login whose restore threw is only logged
// (src/features/inventory/net/game_server_inventory.cpp:4043-4044), so a player can be in the world with no row. A test bot is the exception: its
// inventory lives in memory only and has no value until its first save, which sets the marker itself (src/items/transient_inventory_repository.cpp:29-39),
// so a side the store says is in memory (ISettlementStore::in_memory) goes on with none: it holds nothing, and the plan starts from the empty inventory
// a session starts.
std::optional<Reason> read_inventory(const aoc::items::IInventoryRepository& inventories, const ISettlementStore& store, const std::string& character_id,
                                     std::optional<InventorySnapshot>& out) {
    try {
        out = inventories.load(character_id);
    } catch (const std::exception& failure) {
        spdlog::warn("[PlayerTrade] The inventory of {} cannot be read: {}", character_id, failure.what());
        return Reason::Inventory;
    }
    if (!out && !store.in_memory(character_id)) {
        spdlog::warn("[PlayerTrade] The inventory of {} cannot be read: none is stored", character_id);
        return Reason::Inventory;
    }
    return std::nullopt;
}

// What the receiver acquires, for a story quest's MaterialItemAcquisition: the record of each distinct instance given, in the order the offer names them and with no
// quantity -- the deconstruction relay's shape, one item_id per reward (src/features/deconstruction/net/deconstruction_service.cpp:240-251), which is all that
// story_items_changed reads of it (src/net/game_server/story_quests.inl:1144-1148).
std::vector<uint64_t> acquired_of(const std::vector<Given>& given) {
    std::vector<uint64_t> acquired;
    acquired.reserve(given.size());
    for (const Given& entry : given) acquired.push_back(entry.item.variant.item_id);
    return acquired;
}

// The inventories settle() read for its checks, handed back to the planner as they were read, so that the room is planned on the very inventories the offers
// were checked against and the revision a staged inventory is derived from is the revision that was checked. It is the base of the staging repository, which
// never saves into it.
class PinnedInventories final : public aoc::items::IInventoryRepository {
public:
    void pin(const std::string& owner, std::optional<InventorySnapshot> inventory) { pinned_[owner] = std::move(inventory); }

    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        const auto found = pinned_.find(owner);
        if (found == pinned_.end()) throw std::logic_error("The inventory of " + owner + " was not read for this trade");
        return found->second;
    }
    void save(const InventorySnapshot&) override { throw std::logic_error("A trade stores through the staging repository, not through the inventories it read"); }

private:
    std::map<std::string, std::optional<InventorySnapshot>> pinned_;
};

// What the character carries of each instance, by id: the stacks InventorySnapshot::for_each_carried walks (backpack, quest storage, worn resource bags).
std::map<std::string, uint32_t> carried_quantities(const InventorySnapshot& inventory) {
    std::map<std::string, uint32_t> held;
    inventory.for_each_carried([&](const ItemInstance& item) { held[item.id] += item.quantity; });
    return held;
}

}  // namespace

std::string_view to_string(Reason reason) {
    switch (reason) {
    case Reason::SameCharacter: return "both sides are one character";
    case Reason::NotHeld: return "the item is not in the backpack or a resource bag";
    case Reason::Equipped: return "the item is worn";
    case Reason::QuestItem: return "the item is a quest item or in the quest storage";
    case Reason::Crate: return "the item is a crate";
    case Reason::Untradeable: return "the item is not tradeable";
    case Reason::Record: return "the record is not the held item's";
    case Reason::Quality: return "the quality is not the held item's";
    case Reason::CreationTime: return "the creation time is not the held item's";
    case Reason::Quantity: return "more is offered than is held";
    case Reason::Copper: return "more copper is offered than the purse holds or than one offer may name";
    case Reason::WalletCap: return "the copper of the other side would take the purse past the cap";
    case Reason::NoRoom: return "what the side receives does not fit";
    case Reason::Inventory: return "the inventory could not be read or planned";
    case Reason::CorruptedDropReturnBlocked: return "an offered item was dropped by the receiver's account while Corrupted";
    }
    return "unknown reason";
}

ReceivedNow received_now(const SideDone& done, const InventorySnapshot& now) {
    ReceivedNow received;
    received.before = now;
    received.after = now;
    // The stacks the trade grew are the ones the commit's snapshots turn into Adds: carried in done.after, above their quantity in done.before. The growth is the
    // trade's share of the stack.
    const std::map<std::string, uint32_t> at_commit = carried_quantities(done.before);
    done.after.for_each_carried([&](const ItemInstance& item) {
        const auto was = at_commit.find(item.id);
        const uint32_t had = was == at_commit.end() ? 0 : was->second;
        if (item.quantity <= had) return;
        if (!received.before.take_carried(item.id, item.quantity - had)) received.gone.push_back(item.id);
    });
    return received;
}

std::optional<Reason> TradeSettlement::check_offer(const Side& side) const {
    // As in settle(): a character with no stored inventory is refused, not checked as a fresh one -- unless the store says it is kept in memory only, which holds
    // nothing yet.
    std::optional<InventorySnapshot> inventory;
    if (const std::optional<Reason> reason = read_inventory(inventories_, store_, side.character_id, inventory)) return reason;
    const InventorySnapshot nothing{};
    std::vector<Given> given;
    const EquipmentService service(catalogs_, inventories_);
    return check_side(catalogs_, service, side, inventory ? *inventory : nothing, store_.copper(side.character_id), given);
}

std::optional<Reason> TradeSettlement::check_lock(const Side& own, const Side& partner) const { return check_receipt(own, partner, true); }

std::optional<Reason> TradeSettlement::check_finalize(const Side& own, const Side& partner) const { return check_receipt(own, partner, false); }

std::optional<Reason> TradeSettlement::check_receipt(const Side& own, const Side& partner, bool at_lock) const {
    const char* const request = at_lock ? "LOCK" : "FINALIZE";
    const auto refuse = [&](Reason reason, const std::string& what) {
        spdlog::info("[PlayerTrade] The {} of {} is refused ({}): {}", request, own.character_id, to_string(reason), what);
        return std::optional<Reason>(reason);
    };
    if (own.character_id == partner.character_id) return refuse(Reason::SameCharacter, "both sides are one character");

    // The offer of the requesting side first (retail's ValidateTradeItems): the cap needs only its purse and the room needs the other side's inventory, so the
    // other side is read last. Nothing is staged by the plan below, the staging repository records and writes nothing.
    std::optional<InventorySnapshot> own_held;
    if (const std::optional<Reason> reason = read_inventory(inventories_, store_, own.character_id, own_held)) return reason;
    PinnedInventories pinned;
    pinned.pin(own.character_id, own_held);
    aoc::items::StagingInventoryRepository staging(pinned);
    const EquipmentService service(catalogs_, staging);
    const InventorySnapshot nothing{};
    const uint64_t purse = store_.copper(own.character_id);
    std::vector<Given> own_gives;
    if (const std::optional<Reason> reason = check_side(catalogs_, service, own, own_held ? *own_held : nothing, purse, own_gives)) return reason;

    // The cap, a LOCK only (retail's FINALIZE does not look at it, docs/player-trade.md:1565-1566): the purse, plus the copper the partner offers, less the copper
    // the locker offers, may be kMostCopper at most, equality passing (:1639-1656). Only the locker's receipt is looked at. check_side held own.copper <= purse, so
    // the subtraction cannot wrap, and the sum is never formed because it could.
    if (at_lock) {
        const uint64_t kept = purse - own.copper;
        if (kept > kMostCopper || partner.copper > kMostCopper - kept)
            return refuse(Reason::WalletCap, fmt::format("{} copper held, {} offered by the other side, {} offered, more than {}", purse, partner.copper, own.copper,
                                                         kMostCopper));
    }

    // The room for what the requesting side would receive, planned as settle() plans it. That needs the instances the partner offers as they are held now, so the
    // partner's offer is checked on the way; one that is not valid now cannot be planned, and the trade could not be settled either: its reason is the answer (the
    // log line of check_side names whose offer it was).
    std::optional<InventorySnapshot> partner_held;
    if (const std::optional<Reason> reason = read_inventory(inventories_, store_, partner.character_id, partner_held)) return reason;
    pinned.pin(partner.character_id, partner_held);
    std::vector<Given> partner_gives;
    if (const std::optional<Reason> reason =
            check_side(catalogs_, service, partner, partner_held ? *partner_held : nothing, store_.copper(partner.character_id), partner_gives))
        return reason;
    if (aoc::balance::corruption_drop_return_block_enabled()) {
        for (const Given& g : partner_gives)
            if (aoc::pvp::corrupted_drop_return_blocked(g.item.custom_data, own.account_id, true))
                return refuse(Reason::CorruptedDropReturnBlocked, fmt::format("item {} was dropped by {}'s account while Corrupted", g.item.id, own.character_id));
        for (const Given& g : own_gives)
            if (aoc::pvp::corrupted_drop_return_blocked(g.item.custom_data, partner.account_id, true))
                return refuse(Reason::CorruptedDropReturnBlocked, fmt::format("item {} was dropped by {}'s account while Corrupted", g.item.id, partner.character_id));
    }
    EquipmentService::GrantAllResult planned;
    try {
        planned = plan_receipt(service, own, own_gives, partner_gives, new_id_);
    } catch (const std::exception& failure) {
        spdlog::warn("[PlayerTrade] The inventory of {} cannot take the trade: {}", own.character_id, failure.what());
        return Reason::Inventory;
    }
    if (planned.status == EquipmentService::GrantAllResult::Status::NoRoom) return refuse(Reason::NoRoom, "what the side would receive does not fit");
    return std::nullopt;
}

Outcome TradeSettlement::settle(const Side& a, const Side& b) const {
    const std::array<const Side*, 2> sides{&a, &b};
    const auto refused = [&](size_t side, Reason reason) -> Outcome {
        spdlog::warn("[PlayerTrade] The trade of {} and {} is refused at {}: {}", a.character_id, b.character_id, sides[side]->character_id, to_string(reason));
        return Refused{side, reason};
    };
    if (a.character_id == b.character_id) return refused(1, Reason::SameCharacter);

    // Each inventory is read once; the checks and the plan below both see this read.
    PinnedInventories pinned;
    std::array<std::optional<InventorySnapshot>, 2> held;
    for (size_t i = 0; i < sides.size(); ++i) {
        // An inventory that cannot be read, or that is not stored and is not kept in memory only, is refused (read_inventory says why).
        if (const std::optional<Reason> reason = read_inventory(inventories_, store_, sides[i]->character_id, held[i])) return refused(i, *reason);
        pinned.pin(sides[i]->character_id, held[i]);
    }

    // The staging repository records what each inventory is to become and writes nothing, so a NoRoom of b after a planned fine leaves nothing to undo -- the store
    // has not been called. It and the service over it are made before the checks, which ask the service what a quest item is (it reads no inventory); the room is
    // planned on them below.
    aoc::items::StagingInventoryRepository staging(pinned);
    const EquipmentService service(catalogs_, staging);

    // The offer of a, then of b. Nothing is staged yet, so a refusal of either leaves everything as it was. A side that has no inventory yet (a bot, above) holds
    // nothing, so any item it names is NotHeld.
    const InventorySnapshot nothing{};
    std::array<std::vector<Given>, 2> given;
    for (size_t i = 0; i < sides.size(); ++i) {
        const std::optional<Reason> reason =
            check_side(catalogs_, service, *sides[i], held[i] ? *held[i] : nothing, store_.copper(sides[i]->character_id), given[i]);
        if (reason) return refused(i, *reason);
    }
    if (aoc::balance::corruption_drop_return_block_enabled()) {
        for (size_t i = 0; i < sides.size(); ++i) {
            for (const Given& g : given[1 - i])
                if (aoc::pvp::corrupted_drop_return_blocked(g.item.custom_data, sides[i]->account_id, true))
                    return refused(i, Reason::CorruptedDropReturnBlocked);
        }
    }

    // The room: each side gets the other's items, its own offered items taken out first.
    std::array<EquipmentService::GrantAllResult, 2> planned;
    std::array<aoc::storage::pg::Lineage, 2> lineage;   // what each side's received ids were made from, for the ledger
    for (size_t i = 0; i < sides.size(); ++i) {
        const Side& side = *sides[i];
        try {
            planned[i] = plan_receipt(service, side, given[i], given[1 - i], new_id_, &lineage[i]);
        } catch (const std::exception& failure) {
            spdlog::warn("[PlayerTrade] The inventory of {} cannot take the trade: {}", side.character_id, failure.what());
            return refused(i, Reason::Inventory);
        }
        if (planned[i].status == EquipmentService::GrantAllResult::Status::NoRoom) return refused(i, Reason::NoRoom);
    }

    // The one store call. A side's inventory is what its plan staged (nothing when grant_all had nothing to save), and its copper is what it got minus what it
    // gave: both are at most kMostCopper (checked above), so neither cast wraps and the difference fits an int64.
    std::vector<StoreSide> to_store;
    for (size_t i = 0; i < sides.size(); ++i) {
        StoreSide store_side;
        store_side.character_id = sides[i]->character_id;
        if (const aoc::items::StagedInventory* staged = staging.find(store_side.character_id)) store_side.inventory = *staged;
        store_side.copper = static_cast<int64_t>(sides[1 - i]->copper) - static_cast<int64_t>(sides[i]->copper);
        store_side.from = std::move(lineage[i]);
        to_store.push_back(std::move(store_side));
    }
    StoreAnswer answer = StoreAnswer::Failed;
    try {
        answer = store_.store(to_store);
    } catch (const std::exception& failure) {
        spdlog::error("[PlayerTrade] The store of the trade of {} and {} threw ({}); it is taken as Failed", a.character_id, b.character_id, failure.what());
    }
    if (answer != StoreAnswer::Stored) {
        spdlog::warn("[PlayerTrade] The trade of {} and {} was not stored", a.character_id, b.character_id);
        return NotStored{answer};
    }

    Done done;
    for (size_t i = 0; i < sides.size(); ++i) {
        done.sides[i] = SideDone{std::move(planned[i].before), std::move(planned[i].inventory), sides[i]->copper, sides[1 - i]->copper,
                                 acquired_of(given[1 - i])};
    }
    spdlog::info("[PlayerTrade] The trade of {} and {} is stored: {} gave {} item(s) and {} copper, {} gave {} item(s) and {} copper", a.character_id, b.character_id,
                 a.character_id, given[0].size(), a.copper, b.character_id, given[1].size(), b.copper);
    return done;
}

}  // namespace aoc::player_trade
