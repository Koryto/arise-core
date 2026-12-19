#pragma once
// Claim to Warehouse (the processing station's destination dialog, 842 RequestType 4 with bWarehouse 1; docs/warehouse.md "Claim to
// Warehouse"): what the two station pipelines -- the starting places' (net/game_server/processing_jobs.inl) and the town and plot
// benches' (features/crafting/net/processing_jobs.cpp) -- hand GameServer's one door (processing_warehouse.inl), what it hands back,
// and the storage events retail sends for it.
//
// Retail, SEEN (red ink pkt694/695/698/699, ruby pkt492/493/494/497): 299 Claimed, then one 240 a roll a container, the last roll first,
// each event an Add into the material tab with the "Acquired" toast of the stack, nothing else; then the XP. A warehouse event differs
// from a bag claim's only in its target GUID, the slot reference, the instance, the times and the quantities.
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/storage_event_replies.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace aoc::world {

/// One ItemRoll of the job: what the claim places.
struct WarehouseClaimLine {
    uint64_t item = 0;
    uint32_t quantity = 0;
    uint32_t quality = 1;
    uint64_t created = 0;  // the roll's CreatedTime, which every stack it makes keeps (7 of 7 retail stacks)
};

/// One container as the claim changed it.
struct WarehouseClaimChange {
    protocol::emit::FIntrepidNetworkGUID storage;  // its component: {id, 0, 0} on this server, retail's in a test
    std::map<uint32_t, items::ItemInstance> before, after;
};

/// How the door ended. Done: stored, the job row gone; nothing sent yet. NoRoom: the listed containers do not take it all, nothing stored.
/// Unavailable: no warehouse is listed for the connection (or the service is off), nothing stored. Failed: the transaction rolled back,
/// nothing stored. Unknown: the outcome could not be told (the connection died around the COMMIT); the caller reads the store again.
struct WarehouseClaimResult {
    enum class Outcome { Done, NoRoom, Unavailable, Failed, Unknown } outcome = Outcome::Unavailable;
    std::vector<std::vector<protocol::emit::ItemStorageEventWire>> batches;  // Done: the 240s in send order, the last roll first, one a container
    std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> given;              // Done: (item, count, quality) a placement, for the Destinies
    int64_t node = 0;                                                         // Done: the warehouse's node record
    std::string where;                                                        // Done: where each stack went, for the log
    std::string why;                                                          // not Done: why, for the log
};

/// The Adds of a claim into the warehouse (pkt695/698): per container of `changes`, in its order, its difference
/// (StorageEventReplies::container_events: a new stack's Add, or the joined stack with its new total in ItemData and the share in the slot),
/// each with `toast`'s callout of the share (type 6, "Acquired"), as craft_storage_events puts it on a bag claim's (recipe_craft.h). Throws
/// what container_events throws: a changed stack without creation state cannot be told.
inline std::vector<protocol::emit::ItemStorageEventWire> warehouse_claim_events(
    const std::vector<WarehouseClaimChange>& changes, const std::string& instigator,
    const std::function<protocol::emit::LootCalloutWire(const protocol::emit::PlainItemWireState&, uint8_t)>& toast) {
    namespace emit = protocol::emit;
    std::vector<emit::ItemStorageEventWire> events;
    for (const auto& change : changes)
        for (auto& event : emit::StorageEventReplies::container_events(change.storage, change.before, change.after, instigator)) {
            if (event.item && toast) {
                // ItemAssociated carries the count moved: a new stack's whole, or the share that joined a stack held.
                const uint32_t moved = emit::ItemStorageEventCodec::moved_quantity(event);
                auto shown = *event.item;
                shown.quantity = moved;
                event.loot = toast(shown, emit::LootCalloutWire::kLoot);
                event.loot->quantity = moved;
            }
            events.push_back(std::move(event));
        }
    return events;
}

}  // namespace aoc::world
