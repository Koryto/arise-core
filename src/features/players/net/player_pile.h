#pragma once
// A killed player's ash pile on the wire and in the bags (docs/player-death-ashes.md): the decisions the server's pile code takes
// for a world::LootPileKind::Player pile, as plain functions that a test can drive without a connection. GameServer's loot_piles.inl
// is the relay; the codec is protocol/emit/loot_pile_codec.h's PlayerLootPileCodec.
//
// What a Player pile does that an ordinary ALootPile does not:
//   - it is drawn as the real class, Default__PlayerLootPile_C, so its opens carry that class's export section, which a connection
//     needs piece by piece (the CDO once, the component classes once) -- `open`;
//   - a pile with nothing in it is drawn as the corpse-only shape, which has no loot sub-object and cannot be interacted with -- `open`, `reopen`;
//   - its 224 payload is unrestricted (no permission), the shape of the pkt 72 fixture -- `storage`, `allocation`;
//   - its items keep their GUID, durability and creation state into the taker's bags, and a part split off a stack is a new
//     instance, so that one GUID is never in the pile and in a bag at once -- `carried_item`, `place`; a stackable item with no state of
//     its own (a material, a scroll) first tops up the stacks the taker holds instead -- `joins_stacks`, `receive`;
//   - who is told when an item leaves it -- `remove_recipients` -- and when the last one does: `emptied_recipients`, after `dormant_recipients` are woken;
//   - whether a take whose answer was lost is the one that landed, from the pile's rows read again -- `take_landed`, for a pile of either kind.
//   - what such a take does to the pile in memory, a memory-only pile's included -- `lost_take`; and whether a new pile's save left a row -- `save_new_pile` (audit ECON-02).
#include "items/equipment_service.h"
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_codec.h"
#include "protocol/emit/loot_pile_codec.h"
#include "world/loot_pile.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class PlayerPile {
public:
    /// The InputEffectStatus the pkt 72 reopen carries in the interactable (captured_playerlootpile_reopen_pkt72.meta.txt;
    /// asserted in test_player_loot_pile_codec.cpp:116).
    static constexpr uint32_t kInteractedStatus = 0xc8000004u;

    /// Whether anyone in range may open the pile and take from it: a killed player's pile is anyone's (the project owner's rule of
    /// 2026-10-31, docs/player-death-ashes.md R2); an ordinary harvest pile is its harvester's alone. The gate of 78 and 797.
    static bool open_to_anyone(const aoc::world::LootPile& pile) { return pile.kind() == aoc::world::LootPileKind::Player; }

    /// A pile with items is kept in the database; one with nothing in it at its birth is open-only, in memory, with no row.
    static bool stored(const aoc::world::LootPile& pile) { return !pile.empty(); }

    /// The LootPileType (h26) a Player pile is drawn with, the one rule of the open and of the reopen. The client's PlayerLootPile blueprint draws its
    /// ember glow (the emissive LavaMaterial) for Corpse and Both and the plain material for Loot and Empty (docs/player-death-ashes.md, "The glow"), so the type is
    /// what keeps ashes that still hold loot glowing:
    ///   - Both, the death open's (captured_playerlootpile_fresh_open_pkt308.meta.txt), while the pile's owner has not respawned since the death that made it;
    ///   - Loot, the reopen of pkt 72 (captured_playerlootpile_reopen_pkt72.meta.txt, the owner's own pile after the owner respawned), once the owner has;
    /// A pile with nothing in it has no type of its own here: `open`/`reopen` draw it as the corpse-only shape, which carries no h26, and a take that empties a pile
    /// sends the Empty itself (PlayerLootPileCodec::emptied_update).
    /// What another player is sent after the owner respawned is not decided by the captures (docs/player-death-ashes.md, "The glow").
    static aoc::protocol::emit::PlayerLootPileType type_for(bool owner_respawned);

    /// What the codec draws for `pile`. `placed` is the pile's place and identity on the wire, which a LootPile does not itself carry (actor, x_cm, y_cm, z_cm, yaw_deg,
    /// loot_pile_guid, top_rarity): the rest is filled from the pile. `definitions` tells whether a worn-gear item is in the pile (bHasEquipment).
    /// `owner_respawned` is whether the pile's owner stands again after the death that made the pile; the type follows (`type_for`).
    static aoc::protocol::emit::PlayerLootPileFields fields(const aoc::world::LootPile& pile, aoc::protocol::emit::PlayerLootPileFields placed,
                                                            const aoc::items::ItemDefinitionCatalog& definitions, bool owner_respawned);

    /// The export section an open needs, and what the connection is then known to have: the CDO the first time, the three
    /// component classes the first time (pkt 308 carries the classes alone, pkt 329 the CDO alone). `with_loot_sub_objects`
    /// false is the corpse-only shape, which needs no component class. `classes_sent` is the flag an ordinary pile's open sets
    /// as well (the classes are the same). An open that would be left with nothing to export carries the CDO again, as every
    /// ordinary pile's open carries its own: the section is never empty.
    static std::vector<aoc::protocol::emit::ExportEntry> exports(bool with_loot_sub_objects, bool& cdo_sent, bool& classes_sent);

    struct Opening {
        aoc::protocol::emit::BunchWriter payload;
        size_t exports_end_bit = 0;  // 0: no export section (a reopen)
    };

    /// The fresh open: the real class's open (the type `fields` gave `pile`) for a pile with items, the corpse-only open for one without.
    static Opening open(const aoc::protocol::emit::PlayerLootPileFields& pile, bool has_items, bool& cdo_sent, bool& classes_sent);

    /// The dormancy reopen when a looter interacts: the reopen of pkt 72 (the looter's pawn as InteractingPlayer, the type `fields` gave `pile`: Loot once the
    /// owner has respawned, as pkt 72 has it, Both before) for a pile with items, the corpse-only open (with the CDO) for one without.
    static Opening reopen(const aoc::protocol::emit::PlayerLootPileFields& pile, bool has_items,
                          const aoc::protocol::emit::FIntrepidNetworkGUID& looter_pawn);

    /// One item as the wire shows it, `item.quantity` of it (a take's Remove is told of the item as `LootPile::take` returned it, so the quantity is what moves): the
    /// whole instance (durability, creation time, crate, custom data, enchantment) for an item the pile kept whole, the plain fields of a rolled one (stamped
    /// `creation_time`) otherwise. A pile of either kind.
    static aoc::protocol::emit::PlainItemWireState wire_item(const aoc::world::LootPileItem& item, uint64_t creation_time);

    /// The 224 payload's storage, a pile of either kind: every slot as `wire_item` shows it, retrieve-only. A Player pile's is the whole of it, unrestricted as pkt 72's: no
    /// permission, with `allocation` beside it: Default and Common 0 and NeedGreed above (captured_playerlootpile_payload_224_pkt72.meta.txt [1948,2134)). An ordinary pile's
    /// caller sets the owner as its loot permission.
    static aoc::protocol::emit::PlainStorageWireState storage(const aoc::world::LootPile& pile, uint64_t creation_time);
    static aoc::protocol::emit::FLootAllocationMethods allocation();

    /// The item as the taker's bags receive it: `taken` is what LootPile::take returned (a part copies the stack's instance id),
    /// `slot_quantity` what the slot held before. A whole take is the stored instance as it was; a part is a new instance with
    /// `new_id()`, the remainder keeping the pile's id. Throws when the pile kept no instance (it holds a freshly rolled item).
    static aoc::items::ItemInstance carried_item(const aoc::world::LootPileItem& taken, uint32_t slot_quantity,
                                                 const std::function<std::string()>& new_id);

    /// `item` into the first empty cell that takes it, through place_item (so its GUID and state stay, and an id already in a bag
    /// is refused): the quest storage for a quest item, the first accepting worn resource bag cell where the footprint fits for a
    /// resource, the backpack otherwise. It joins no stack (`receive` is the take's road, which lets a stackable item join one). Throws EquipmentService::NoRoom when no cell is free, storing nothing.
    static aoc::items::EquipmentService::SlotGrant place(const aoc::items::EquipmentService& service, const std::string& owner,
                                                         const std::string& class_name, const aoc::items::InventorySnapshot& before,
                                                         const aoc::items::ItemInstance& item,
                                                         const std::function<std::string()>& new_id);

    /// Whether a take of `item` joins the stacks the taker holds rather than takes a cell of its own: it stacks (MaxStackSize above 1) and nothing tells it from an equal stack -- no
    /// MaxDurability stat, no enchantment, no CrateGuid, no custom data -- and it kept its creation state. A material, a scroll, a Glint certificate. Gear, a crate, a fish with its length
    /// and the like are placed whole (`place`).
    static bool joins_stacks(const aoc::items::ItemDefinitionCatalog& definitions, const aoc::items::ItemInstance& item);

    /// What the taker's bags receive for a take. An item that `joins_stacks` first tops up the equal stacks held with room, as a mob's loot does (EquipmentService::loot_items: the same
    /// item and quality tier, a stack's limit), then fills new cells at the stack limit, the first of them keeping `item`'s GUID; the Add the client is sent for a top-up carries the
    /// stack as it is afterwards (StorageEventReplies::diff). Anything else goes through `place`, whole. Throws EquipmentService::NoRoom when the whole of it does not fit, storing nothing.
    static aoc::items::EquipmentService::SlotGrant receive(const aoc::items::EquipmentService& service, const aoc::items::ItemDefinitionCatalog& definitions,
                                                           const std::string& owner, const std::string& class_name,
                                                           const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& item,
                                                           const std::function<std::string()>& new_id);

    /// Whether a take whose outcome was not known (the connection died around the COMMIT) is the one that landed, judged after the pile's rows were read again into `pile`
    /// (loot_piles.inl `reread_loot_pile_rows`): `row_read` is nullopt when no row could be read (the pile has none stored, the read failed), true when `pile` now is the row
    /// as stored, false when the pile has no row any more. It landed when its slot is gone from the row or holds exactly what is left of `slot_quantity` once `requested` went
    /// (a slot that shrank by the request), or when the row is gone and the take was to empty the pile (`would_empty`: the row went with it). A pile of either kind.
    static bool take_landed(const aoc::world::LootPile& pile, std::optional<bool> row_read, uint32_t slot, uint32_t slot_quantity, uint32_t requested,
                            bool would_empty);

    /// What a take whose outcome was not known does to a memory-only pile (audit ECON-02; `stored` false: its save failed, or an ashes pile of nothing). A stored
    /// pile is judged by its rows (`take_landed`), and they refuse a retry (LootPileRowsDiffer); a memory-only pile has neither. `Landed`: the take is through --
    /// the pile takes the item and the take is told as any whose answer arrived. `NotLanded`: memory keeps the item. `Forfeit`: the pile gives the item up
    /// without anyone being told it was taken. Landed when the grant is known to be through (`Seen`: its commit returned, or the taker's bags read again
    /// behind the take's commit gate show it, `bags_show_grant`). NotLanded when no COMMIT can have been sent (`commit_possible` false: the failure came before
    /// the take's transaction reached its companion), or when that gated read ran and does not show it (`NotSeen`: the gate was free, so the transaction had
    /// ended, and it ended without the grant). Forfeit when the bags could not be read so (`Unread`: the gate still held, the read failed) -- the item is lost
    /// if the take did not land, a rare double fault, and never paid twice (Gregory, 2026-12-08: forfeit, not freeze).
    enum class LostTake { Landed, NotLanded, Forfeit };
    enum class GrantRead { Seen, NotSeen, Unread };
    static LostTake lost_take(bool commit_possible, GrantRead grant);

    /// How much of `variant` the bags carry: the backpack, the quest storage and the worn resource bags (InventorySnapshot::for_each_carried).
    static uint64_t carried_of_variant(const aoc::items::InventorySnapshot& bags, const aoc::items::ItemVariant& variant);
    /// Whether the bags show a take's grant: they carry its planned id (a cell of its own), or at least `requested` more of its variant than the
    /// `held_before` they carried before it (a top-up onto a held stack, PlayerPile::receive, keeps the stack's id).
    static bool bags_show_grant(const aoc::items::InventorySnapshot& bags, const std::string& planned_id, const aoc::items::ItemVariant& variant,
                                uint64_t held_before, uint32_t requested);

    /// The save of a new pile's row and what it left behind (audit ECON-02): a save whose answer was lost may have committed the row, and a row memory does not
    /// know about is never shrunk by a take and comes back whole at a restart (restore_loot_piles). The steps are the storage's, so a test can stand in for it.
    struct PileSave {
        std::function<void()> save;                                    // inserts the row; throws on failure
        std::function<bool(const std::exception&)> nothing_committed;  // CharacterPersistence::nothing_committed
        std::function<bool()> row_found;                               // reads the row back; throws when it cannot
    };
    enum class PileSaved {
        Stored,             // the row is there: the save returned, or its answer was lost and the row is found
        MemoryOnly,         // no row: the save committed nothing, or the row is not found
        MemoryOnlyRowLeft,  // a row may be there that memory does not know of: it could not be read back, and the caller deletes it
    };
    struct PileSaveOutcome {
        PileSaved saved = PileSaved::Stored;
        std::string failure;  // what failed, for the log; empty when the save returned
    };
    /// A save that returned is Stored. One that failed and committed nothing is MemoryOnly. One whose outcome is not known reads the row back: found is Stored, not
    /// found is MemoryOnly, a read that fails is MemoryOnlyRowLeft: the pile stays up in memory and the caller deletes the row best-effort off the spawn
    /// (Gregory, 2026-12-08; GameServer::tick_loot_piles, so a database that is away does not stall each spawn twice more). Throws nothing.
    static PileSaveOutcome save_new_pile(const PileSave& steps);

    /// One connection's view of the pile.
    struct Window {
        std::string key;
        bool opened = false;      // the pile's open went out
        bool dormant = false;     // its channel is closed
        bool interacting = false; // its loot window is up
    };
    /// Who is sent the 236 Remove of a take besides the taker: every other connection whose loot window is up on a live channel.
    static std::vector<std::string> remove_recipients(const std::vector<Window>& windows, const std::string& taker_key);
    /// Who is sent the emptied update (pkt 188) when a take empties the pile: every connection whose view is open on a live
    /// channel, the taker's included. A dormant view has no channel to send it on.
    static std::vector<std::string> emptied_recipients(const std::vector<Window>& windows);
    /// Who is woken before the emptied update is sent: every connection whose view is dormant. Its channel is closed, so the update has nowhere to go, and the
    /// interact that would reopen it is refused for an Empty pile -- without the reopen (the empty shape: `reopen` with no items) its client keeps the pile as
    /// it was, loot and all, until the pile expires.
    static std::vector<std::string> dormant_recipients(const std::vector<Window>& windows);
};

}  // namespace aoc::net
