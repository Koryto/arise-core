#pragma once
// The swap at the end of a player trade (docs/player-trade.md section 14, "The settle" and "The stored step"). When both sides have confirmed, both offers
// are checked once more against what the two characters hold now; the room for what each side receives is worked out on a copy of its inventory; and only
// when every check and every plan holds is anything stored, by ONE call (ISettlementStore::store) that writes both inventories and both wallets or neither.
// A refusal of any kind, NoRoom included, answers Refused and never calls the store.
//
// Checked of every item an offer names (section 14, "Valid" and "The settle"): the instance is held in the backpack or in a worn resource bag -- not worn, not
// a quest item wherever it sits (EquipmentService::is_quest_item, decided 2026-10-20) or in the quest storage (ContainerKind::Quest, items/inventory.h), not a
// crate, and not an item whose record is not Tradeable (ItemDefinition::untradeable, set from design/untradeable-items.json; decided 2026-10-24, and checked after
// the quest item and the crate); its record, quality and creation time equal the held instance's, so a value the client made up is refused; and the quantities the
// offer names of one instance add up to at most what is held. Checked of a side: its copper is at most its purse and at most kMostCopper, the client's cap on the
// Money of one offer (docs/player-trade.md:2958-2976).
//
// What a side receives is built from the giver's held instance with a new instance id and the creation time kept (section 14, "The settle": captured, 4 of 4,
// section 9), unless it joins an equal stack the receiver holds, which keeps its own id and CreationTime (EquipmentService::plan_room); no id changes owner. It is
// placed by EquipmentService::grant_all, the side's own offered items taken out first so that the room they free counts. Each inventory is read once, from the
// repository the settlement is given, and the plan is made on that very read: what is stored is derived from its revision, so an inventory that someone else saved
// in between is the store's Stale, never a swap over an inventory nobody checked.
//
// A character with no stored inventory is refused (Reason::Inventory), never planned as a fresh one: an empty inventory takes a plain item, and the store would
// write it as a header with the starting-equipment marker false, which no restore opens (src/storage/postgres/schema.h:799-801, src/items/inventory.cpp:419-420).
// Only a character the store says lives in memory only (ISettlementStore::in_memory: a test bot, which has no inventory until its first save, and whose save sets
// the marker itself, src/items/transient_inventory_repository.cpp:29-39) is planned from the empty inventory a session starts, and holds nothing.
//
// The checks of a LOCK and of a FINALIZE (check_lock, check_finalize; docs/player-trade.md:1520-1569, :2782-2896) are the settle's, made at the moment of the request
// and for the requesting side alone: its offer is valid now, the cap on its purse (a LOCK only) and the room for what it would receive, planned by the very code
// settle() plans with. The settle checks everything once more all the same, as the safety net.
//
// Decided 2026-10-24 (section 14): a trade with both offers empty is settled like any other and moves nothing, the store called all the same with two sides that
// change nothing, and no check refuses it (:2917-2924). The cap on a purse is applied where retail applies it, at the LOCK, and an offer above kMostCopper is not valid
// (:2958-2985).
// Not decided (section 14, "Not decided", :3601-3623; the code does what the sentence says until the owner decides, and settle() has no branch for it):
//   - A purse that gains copper between its LOCK and the settle is credited in full and may end above the cap: settle() reads no purse, and past what a signed
//     bigint holds the store answers Failed.
//
// The settlement never touches a socket, a database or GameServer: the inventories come through IInventoryRepository and the write goes through
// ISettlementStore, which the server implements over CharacterPersistence::store_trade. Every call is made with the server's client_mu_ held.
#include "items/design_catalogs.h"
#include "items/inventory.h"
#include "items/inventory_session.h"
#include "items/staging_inventory_repository.h"
#include "storage/postgres/item_reason.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace aoc::player_trade {

/// One item an offer names: the instance, how much of it, and the three values the client sends along with it (the FItemInstance of a 1010, docs/player-trade.md
/// section 5, "The item"). The relay fills it from the decoded PlainItemWireState (protocol/emit/item_instance_codec.h): `instance_id` is `instance.id`,
/// `quantity` the outer `quantity` (not `instance.quantity`), `record` is `instance.variant.item_id`, `quality` and `creation_time` are the wire's own.
/// None of them is believed: each is compared with the instance the character holds.
struct OfferedItem {
    std::string instance_id;      ///< The FGuid as the inventory keeps it: 32 lowercase hex digits (ItemInstance::id).
    uint32_t quantity = 0;        ///< How many of the stack are offered; 0 is refused.
    uint64_t record = 0;          ///< FItemInstance::ItemRecordId: ItemVariant::item_id of the held instance.
    uint32_t quality = 0;         ///< ItemCreationState::quality of the held instance.
    uint64_t creation_time = 0;   ///< ItemCreationState::creation_time of the held instance; the receiver's item keeps it.
};

/// One side of the trade: whose inventory it is, the class and capacity that inventory is opened with, and what the side puts in.
struct Side {
    std::string character_id;
    std::string class_name;           ///< The stored inventory restores only under the class and capacity it was saved with (CharacterInventory::restore).
    uint32_t backpack_capacity = 0;
    std::vector<OfferedItem> items;   ///< One instance may be named more than once; its quantities add up.
    uint64_t copper = 0;              ///< FTradeItems Money (section 5): copper, 1 silver is 100.
    std::string account_id;           ///< Optional account id for Corrupted-drop return-block checks.
};

/// What one side is to be stored as: the same three things as CharacterPersistence::TradeSide, which the server fills from this.
struct StoreSide {
    std::string character_id;
    std::optional<aoc::items::StagedInventory> inventory;   ///< What the inventory becomes and the revision it was derived from; nothing when its items did not change.
    int64_t copper = 0;                                     ///< The change to the purse: minus what the side gave, plus what it got.
    aoc::storage::pg::Lineage from;                         ///< The new id of each item the side receives -> the id of the instance the other side gave (the item ledger's from_instance).
};

/// How the store ended (CharacterPersistence::TradeStored). Stored: both inventories and both wallets are written and adopted. Any other answer: nothing was
/// stored, and the caller sends both players' inventories and wallets again (docs/player-trade.md section 14, "The stored step").
enum class StoreAnswer : uint8_t { Stored, NoFunds, Stale, Failed };

/// The stored state a settlement reads the purses from, asks where an inventory lives, and writes the swap to.
class ISettlementStore {
public:
    virtual ~ISettlementStore() = default;
    /// The copper the character holds, as memory has it (CharacterPersistence::copper): the figure an offer's copper is checked against. 0 for a character
    /// nobody has restored. Must not throw: settle() and the checks (check_offer, check_lock, check_finalize) call it outside the try that turns an exception
    /// into a Reason (or into Failed for the store), and settle() is documented never to throw. The server's is a lookup in the wallet map memory holds and
    /// throws nothing of its own (character_persistence.h:315-322).
    virtual uint64_t copper(const std::string& character_id) const = 0;
    /// Whether the character's inventory lives in memory only, as a test bot's does (a transient session: no stored row until its first save, and that save sets the
    /// starting-equipment marker itself, src/items/transient_inventory_repository.cpp:29-39). Such a character with no inventory yet is planned from the empty one a
    /// session starts, and holds nothing; any other character with none is refused (Reason::Inventory). false for a character stored in the database and for an id
    /// nobody knows. Must not throw: settle() and the checks call it outside the try, like copper(). store_trade tells a bot's side by a character that is not
    /// persistent (src/net/character/character_persistence.cpp:79); WorldState::persistent answers true for an id nobody knows (src/net/world_state/world_state.cpp:69-73),
    /// so an implementation over it needs its own answer for that id.
    virtual bool in_memory(const std::string& character_id) const = 0;
    /// Both sides together or neither, in one transaction (store_trade). Called once per settle at most, and only when every check and every plan held. A side
    /// that fails to store is an answer here, not an exception; settle() takes an exception for Failed all the same.
    virtual StoreAnswer store(const std::vector<StoreSide>& sides) = 0;
};

/// Why an offer or a trade is refused. The first check that fails names it; none is a wire value.
enum class Reason : uint8_t {
    SameCharacter,   ///< Both sides name one character (store_trade answers Failed for it).
    NotHeld,         ///< The instance is in neither the backpack nor a worn resource bag.
    Equipped,        ///< The instance is worn (a crate on the back included).
    QuestItem,       ///< The instance is a quest item wherever it sits (EquipmentService::is_quest_item), or is in the quest storage.
    Crate,           ///< The instance is a crate: an item the CargoHold slot takes (items::carried_on_back), or one that carries a CrateGuid.
    Untradeable,     ///< The instance's record is not Tradeable (ItemDefinition::untradeable, design/untradeable-items.json); checked after the quest item and the crate.
    Record,          ///< The offered record is not the held instance's.
    Quality,         ///< The offered quality is not the held instance's.
    CreationTime,    ///< The offered creation time is not the held instance's, or the held instance has none to keep.
    Quantity,        ///< Nothing is offered of an instance, or more than is held.
    Copper,          ///< More copper is offered than the purse holds, or than kMostCopper, the cap on one offer's Money.
    WalletCap,       ///< check_lock only: the locker's purse plus the copper the other side offers, less the copper the locker offers, is above kMostCopper.
    NoRoom,         ///< What the side receives does not fit its inventory, the room its own offered items free counted.
    Inventory,       ///< The inventory could not be read, or none is stored and it is not kept in memory only (ISettlementStore::in_memory; never planned as a
                     ///< fresh one then), or the items library refused the plan (a class or capacity that is not the stored one, a stack that changed).
    CorruptedDropReturnBlocked,  ///< An offered item was dropped by the receiver's account while Corrupted.
};
/// A short phrase for a log line.
std::string_view to_string(Reason reason);

/// The trade is refused; nothing was stored. `side` is the index of the argument that is at fault: 0 is `a`, 1 is `b`. For NoRoom it is the side that lacks the
/// room, for SameCharacter it is `b`, for every other reason the side whose offer or inventory failed.
struct Refused {
    size_t side = 0;
    Reason reason = Reason::NotHeld;
};

/// The checks and the plans held, and the store did not store: nothing changed in the database or in memory. `answer` is never Stored.
struct NotStored {
    StoreAnswer answer = StoreAnswer::Failed;
};

/// What happened to one side: its inventory before and after, as the settle stored them (the same when its items did not change; send_trade_storage_events turns
/// them into P1's 236 Removes, and received_now() says what P2's Adds are made from), the copper it gave and the copper it got (the 266 of the two phases,
/// docs/player-trade.md section 14, "The settle"), and `acquired`: the record (ItemVariant::item_id) of each distinct instance the side received, in the order the
/// other side's offer names them and with no quantity -- the list story_items_changed reads for a story quest's MaterialItemAcquisition, in the shape the
/// deconstruction relay gives it (src/features/deconstruction/net/deconstruction_service.cpp:240-251, src/net/game_server/story_quests.inl:1142-1155).
struct SideDone {
    aoc::items::InventorySnapshot before, after;
    uint64_t copper_given = 0, copper_got = 0;
    std::vector<uint64_t> acquired;
};

/// What P2's Adds of a side are made from (received_now): `after` is the inventory the side holds now, `before` is that inventory without what the trade put into
/// it, so that the diff of the two (StorageEventReplies::events) is one Add for each stack the trade grew and no event for anything else. `gone` holds the id of each
/// stack the trade grew that the side carries nowhere now, in the order SideDone::after carries them: no Add can be sent for it.
struct ReceivedNow {
    aoc::items::InventorySnapshot before, after;
    std::vector<std::string> gone;
};

/// The inventories P2's Adds of one side are made from, when P2 goes out and not when the trade was stored: the 100 ms between the two (kCompletionGap) can harvest,
/// use or equip, and an Add made from the commit's snapshots would undo that on the client. `now` is the inventory the side holds at P2.
///
/// A stack counts as grown by the trade when its id is carried in `done.after` -- in the backpack, the quest storage or a worn resource bag, the stacks
/// InventorySnapshot::for_each_carried walks -- and its quantity there is above its quantity in `done.before` (0 when `done.before` does not carry it). The growth
/// is the trade's share of the stack: a stack the trade made has all of it as its share, a stack the trade joined has what it added.
///   - `after` is `now`.
///   - `before` is `now` with each such stack, found by ItemInstance::id in any carried container of `now`, lowered by the smaller of its share and what `now`
///     holds of it, and dropped from `before` at 0. So a joined stack that grew since the commit (5 + 2 = 7 at the commit, 9 now) is an Add of 2 with the live 9 in
///     the item; a stack the trade made that grew is an Add of its share with the live quantity in the item; and a stack that shrank below its share is an Add of
///     what is left of it (7 at the commit, 1 now: an Add of 1 and an item of 1).
///   - A grown id that `now` carries nowhere (used up, or worn: the event that took it out of the bags already told the client) goes to `gone`, and no Add is made
///     for it.
/// Nothing else differs between `before` and `after`, so no change the trade did not make is sent, and with `now == done.after` the Adds are those of the diff of
/// `done.before` and `done.after`. Pure: no log, no I/O; the caller logs `gone`.
ReceivedNow received_now(const SideDone& done, const aoc::items::InventorySnapshot& now);

/// The swap is stored. `sides` are in the order of settle()'s arguments.
struct Done {
    std::array<SideDone, 2> sides;
};

/// Refused and NotStored both end the trade in a 139 FAILURE to both players with both flags back to 0; after NotStored the caller also sends both players'
/// inventories and wallets again (section 14, "The stored step").
using Outcome = std::variant<Refused, NotStored, Done>;

class TradeSettlement {
public:
    /// `inventories` is where the characters' inventories are read from (GameServer::inventory_repository(), which answers a test bot from memory); it is never
    /// written, the sides are stored through `store` only. `new_id` makes a new instance id each time it is called: 32 lowercase hex digits, unique among all
    /// instances (what the inventory validates).
    TradeSettlement(const aoc::items::DesignCatalogs& catalogs, aoc::items::IInventoryRepository& inventories, ISettlementStore& store,
                    std::function<std::string()> new_id)
        : catalogs_(catalogs), inventories_(inventories), store_(store), new_id_(std::move(new_id)) {}

    /// The checks of settle() for one side, made against the character now, with nothing changed or stored: what section 14 calls a valid 1010. The reason of
    /// the first check that fails, or nothing when the offer holds. `class_name` and `backpack_capacity` of `side` are not read. A character with no stored
    /// inventory is Reason::Inventory, as in settle(), unless the store says it is kept in memory only: it then holds nothing, so any item named is NotHeld.
    std::optional<Reason> check_offer(const Side& side) const;

    /// The checks of a LOCK of `own`, the locker, whose partner offers `partner` (docs/player-trade.md:1520-1544, :2789-2803). Nothing is changed or stored. The reason
    /// of the first check that fails, in retail's order, or nothing when the LOCK may go on: (1) the offer of `own` is valid now, as check_offer says, which includes
    /// "no more copper than the purse holds" (Reason::Copper); (2) the purse of `own`, plus the copper `partner` offers, less the copper `own` offers, is at most
    /// kMostCopper -- equality passes, and only the receipt of the locker is looked at (Reason::WalletCap; :1639-1656); (3) what `own` would receive of the items of
    /// `partner` fits its inventory, its own offered items taken out first, as settle() plans it (Reason::NoRoom). The offer of `partner` is read only for (3), against
    /// the inventory of `partner` as it is now: an offer that is not valid now cannot be planned, so its reason is returned (the trade could not be settled either).
    /// `own`'s class_name and backpack_capacity are the ones its inventory is opened with, as in settle().
    std::optional<Reason> check_lock(const Side& own, const Side& partner) const;

    /// The checks of a FINALIZE of `own`, whose partner offers `partner` (docs/player-trade.md:1547-1569, :2869-2896): check_lock's (1) and (3), and no cap -- retail's
    /// FINALIZE does not look at it (:1565-1566).
    std::optional<Reason> check_finalize(const Side& own, const Side& partner) const;

    /// Settles the trade of `a` and `b`. In order: the two sides are different characters; both inventories are read (one that cannot be read, or that is not
    /// stored and is not kept in memory only, is Reason::Inventory, however little the trade asks of it; one that is kept in memory only and has none yet starts
    /// empty); the offer of `a` and then of `b` is checked; the room for what `a` receives and then for what `b` receives is planned; the store is called. The first
    /// that fails is the Refused (the store is not called). Never throws for a trade the inventories cannot carry: an exception of the items library is
    /// Reason::Inventory.
    Outcome settle(const Side& a, const Side& b) const;

private:
    /// check_lock and check_finalize: `at_lock` adds the cap between the offer and the room.
    std::optional<Reason> check_receipt(const Side& own, const Side& partner, bool at_lock) const;

    const aoc::items::DesignCatalogs& catalogs_;
    aoc::items::IInventoryRepository& inventories_;
    ISettlementStore& store_;
    std::function<std::string()> new_id_;
};

}  // namespace aoc::player_trade
