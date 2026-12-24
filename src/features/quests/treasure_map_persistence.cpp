#include "features/quests/treasure_map_persistence.h"
#include "storage/postgres/story_quest_store.h"
#include "world/game_clock.h"
#include "world/world_ground.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace aoc::features::quests {
namespace {
using namespace world;
using treasure_persistence::Operation;
using Outcome = TreasureCommitResult;
using Repository = items::PostgresInventoryRepository;
using Store = storage::pg::StoryQuestStore;
void require(bool value, const char* diagnostic) {
    if (!value) throw std::invalid_argument(diagnostic);
}
TreasurePersistenceResult answer(Outcome outcome, std::string diagnostic = {}) {
    TreasurePersistenceResult result;
    result.outcome = outcome;
    result.diagnostic = std::move(diagnostic);
    return result;
}
// A row read back from the store is held to the shared rules, and a prepared-but-unsent dig is not one the store can restore.
void validate_bound(const StoryQuestInstance& q, const StoryQuestCatalog& catalog) {
    validate_treasure_binding(q, catalog); // mandatory before ANY restored state publication
    require(q.treasure->lifecycle != StoryTreasureLifecycle::DigPrepared, "stored prepared dig requires recovery; do not reroll");
}
void validate_journal(std::span<const StoryQuestInstance> journal, const StoryQuestCatalog& catalog) {
    std::set<uint64_t> quests;
    std::set<StoryGuid> instances, active_maps;
    for (const auto& q : journal) {
        require(quests.insert(q.quest).second && instances.insert(q.instance).second, "ambiguous stored quest identity");
        if (!story_treasure_scope(q.quest) && !q.treasure) continue;
        // A finished hunt (a completed dig, a cancellation) is history, not state to restore: a later export that drops or moves its socket must
        // not refuse every accept, dig and abandon of this character from then on. Only a hunt still running is held to the catalog.
        if (q.status != StoryQuestStatus::Active) continue;
        validate_bound(q, catalog);
        require(active_maps.insert(q.treasure->map_instance).second, "duplicate active map binding");
    }
}
void validate_item(const TreasureOwnedItem& item) {
    require(item.record && item.type && item.instance != StoryGuid{} && item.quantity &&
            static_cast<unsigned>(item.rarity) < 6, "invalid expected held item identity/quantity/rarity");
}
// An expected inventory is made of real stacks (validate_item); which stack a GUID names is the shared rule.
const TreasureOwnedItem* held(std::span<const TreasureOwnedItem> owned, StoryGuid id) {
    for (const auto& item : owned) validate_item(item);
    return held_treasure_item(owned, id);
}
bool inventory_matches(std::span<const TreasureOwnedItem> owned, TreasureOwnedItem expected, bool consumed) {
    const auto* item = held(owned, expected.instance);
    if (consumed && --expected.quantity == 0) return !item;
    return item && *item == expected;
}
// The map as an operation expects it: the exact stack (one less once the operation took it), or -- an abandon whose map had left the bags --
// no stack of the bound GUID at all.
bool map_matches(std::span<const TreasureOwnedItem> owned, const std::optional<TreasureOwnedItem>& map, StoryGuid bound, bool consumed) {
    return map ? inventory_matches(owned, *map, consumed) : !held(owned, bound);
}
bool exact_transition(Operation operation, const StoryQuestInstance& current, const StoryQuestInstance& final) {
    if (!current.treasure || current.status != StoryQuestStatus::Active ||
        current.treasure->lifecycle != StoryTreasureLifecycle::Searching) return false;
    auto expected = current;
    if (operation == Operation::Dig) {
        expected.status = StoryQuestStatus::Completed;
        expected.completed_at = final.completed_at;
        expected.treasure->lifecycle = StoryTreasureLifecycle::Committed;
        expected.treasure->pile = final.treasure->pile;
        auto& o = expected.objectives.front();
        o.count = 1;
        o.active = false;
        o.completed = o.succeeded = true;
        o.failed = false;
    } else if (operation == Operation::Abandon) {
        expected.status = StoryQuestStatus::Failed;
        expected.treasure->lifecycle = StoryTreasureLifecycle::Cancelled;
        for (auto& o : expected.objectives) { o.active = false; o.failed = true; }
    } else return false;
    return same_treasure_quest(expected, final);
}
std::string raw_id(const items::InventorySnapshot& snapshot, StoryGuid guid) {
    std::string id;
    snapshot.for_each_carried([&](const items::ItemInstance& item) {
        if (commission_guid_of(item.id) == std::optional<StoryGuid>(guid)) {
            require(id.empty(), "duplicate carried GUID");
            id = item.id; // preserve the exact stored token (including valid hex casing)
        }
    });
    require(!id.empty(), "expected item is not carried");
    return id;
}
} // namespace

std::vector<world::TreasureOwnedItem> treasure_owned_inventory(
    const items::InventorySnapshot& snapshot, const world::StoryQuestCatalog& story_catalog,
    const items::ItemDefinitionCatalog& definitions) {
    using namespace world;
    std::set<uint64_t> maps, kits, available_maps;
    for (const auto* q : story_catalog.quests()) {
        if (const auto scope = story_treasure_scope(q->id)) maps.insert(scope->map_item);
        for (const auto& objective : q->objectives) if (objective.treasure_map) {
            const auto& s = *objective.treasure_map;
            maps.insert(s.map_item);
            kits.insert(s.kit_items.begin(), s.kit_items.end());
            if (s.available) available_maps.insert(s.map_item);
        }
    }
    std::vector<TreasureOwnedItem> result;
    std::set<StoryGuid> ids;
    const auto relevant = [&](const items::ItemInstance& item) {
        return maps.contains(item.variant.item_id) || kits.contains(item.variant.item_id);
    };
    snapshot.for_each_carried([&](const items::ItemInstance& item) {
        if (!relevant(item)) return;
        // A map whose hunt is unavailable (Dunir: no TabletopMountains socket) is refused at its own offer; held
        // beside a Riverlands map it must not stop that hunt (#356 review), so it is left out here.
        if (maps.contains(item.variant.item_id) && !available_maps.contains(item.variant.item_id)) return;
        const auto id = commission_guid_of(item.id);
        require(id && *id != StoryGuid{} && ids.insert(*id).second && item.quantity && !item.variant.variation_id,
                "malformed/unsupported held map or kit GUID/variant/quantity");
        require(item.creation.has_value(), "held map or kit has no actual quality");
        item.creation->validate();
        const auto tier = definitions.rarity(item.variant.item_id, item.creation->quality);
        require(tier < 6 && story_catalog.types().item, "unsupported actual held map or kit rarity/type");
        result.push_back({item.variant.item_id, story_catalog.types().item, *id,
                          static_cast<StoryTreasureRarity>(tier), item.quantity});
    });
    for (const auto& [slot, item] : snapshot.equipment) {
        (void)slot;
        require(!relevant(item), "worn treasure maps/kits are unsupported");
    }
    // A relevant GUID must not alias even an unrelated inventory record.
    for (const auto& owned : result) {
        size_t matches = 0;
        const auto count = [&](const items::ItemInstance& item) {
            if (commission_guid_of(item.id) == std::optional<StoryGuid>(owned.instance)) ++matches;
        };
        snapshot.for_each_carried(count);
        for (const auto& [slot, item] : snapshot.equipment) { (void)slot; count(item); }
        require(matches == 1, "treasure GUID aliases another held item");
    }
    return result;
}

namespace treasure_persistence {
void validate_request(Operation operation, const StoryQuestInstance& final, const std::optional<TreasureOwnedItem>& map,
                      const std::optional<TreasureOwnedItem>& kit, const StoryQuestCatalog& catalog) {
    validate_bound(final, catalog);
    const auto& t = *final.treasure;
    if (map) {
        validate_item(*map);
        require(map->record == t.map_item && map->type == t.map_type && map->instance == t.map_instance && map->rarity == t.rarity,
                "expected map does not match the full binding");
    } else {
        // The map had left the bags (deleted from the Quest Items tab): the hunt can still end, with nothing to take.
        require(operation == Operation::Abandon, "only an abandon can go without the held map");
    }
    if (operation == Operation::Accept) {
        require(!kit && final.status == StoryQuestStatus::Active && t.lifecycle == StoryTreasureLifecycle::Searching,
                "accept needs an active searching binding");
    } else if (operation == Operation::Abandon) {
        require(!kit && final.status == StoryQuestStatus::Failed && t.lifecycle == StoryTreasureLifecycle::Cancelled &&
                catalog.quest(final.quest)->can_abandon, "abandon needs an allowed exact cancellation");
    } else {
        require(final.status == StoryQuestStatus::Completed && t.lifecycle == StoryTreasureLifecycle::Committed && kit,
                "dig needs a completed immutable receipt and expected kit");
        validate_item(*kit);
        const auto& s = treasure_settings(catalog, final.quest);
        require(kit->type == catalog.types().item && kit->instance != map->instance && kit->rarity == map->rarity &&
                std::find(s.kit_items.begin(), s.kit_items.end(), kit->record) != s.kit_items.end(),
                "expected kit record/type/rarity differs");
        std::set<StoryGuid> ids{map->instance, kit->instance, final.instance, t.objective_instance};
        require(ids.size() == 4 && ids.insert(t.pile->instance).second, "pile/quest/owned GUID collision");
        for (const auto& [slot, item] : t.pile->contents) {
            (void)slot;
            const auto id = commission_guid_of(item.instance_id);
            require(id && *id != StoryGuid{} && ids.insert(*id).second, "pile item GUID collision");
        }
    }
}

void validate_before(Operation operation, const StoryQuestInstance& final, const std::optional<TreasureOwnedItem>& map,
                     const std::optional<TreasureOwnedItem>& kit, std::span<const StoryQuestInstance> journal,
                     std::span<const TreasureOwnedItem> owned, const StoryQuestCatalog& catalog) {
    validate_request(operation, final, map, kit, catalog);
    validate_journal(journal, catalog);
    require(map_matches(owned, map, final.treasure->map_instance, false) && (!kit || inventory_matches(owned, *kit, false)),
            "held map/kit full identity, rarity or expected quantity changed");
    const StoryQuestInstance* current = nullptr;
    for (const auto& q : journal) {
        if (operation == Operation::Accept) {
            require(q.instance != final.instance, "accept quest instance already used");
            if (q.status == StoryQuestStatus::Active)
                require(q.quest != final.quest && (!q.treasure || q.treasure->map_instance != final.treasure->map_instance),
                        "active duplicate quest/map binding");
        } else if (q.quest == final.quest) current = &q;
    }
    if (operation != Operation::Accept)
        require(current && exact_transition(operation, *current, final), "current active stored quest/binding changed");
}

items::StagedInventory stage_inventory(Operation operation, items::InventorySnapshot snapshot,
                                      const std::optional<TreasureOwnedItem>& map, const std::optional<TreasureOwnedItem>& kit,
                                      const StoryQuestCatalog& catalog, const items::ItemDefinitionCatalog& definitions) {
    require(map || operation == Operation::Abandon, "only an abandon can go without the held map");
    const auto owned = treasure_owned_inventory(snapshot, catalog, definitions);
    if (map) validate_item(*map);
    if (kit) validate_item(*kit);
    // An abandon without a map has its absence checked by validate_before, against this same snapshot.
    require((!map || inventory_matches(owned, *map, false)) && (!kit || inventory_matches(owned, *kit, false)),
            "cannot stage a changed map/kit");
    const auto revision = snapshot.revision;
    if (operation != Operation::Accept) {
        const auto take = [&](const TreasureOwnedItem& expected) {
            const auto before = snapshot.take_carried(raw_id(snapshot, expected.instance), 1);
            require(before && *before == expected.quantity, "exact one-item take failed");
        };
        if (map) take(*map);   // an abandon whose map had left the bags takes nothing
        if (operation == Operation::Dig) { require(kit.has_value(), "dig has no kit"); take(*kit); }
        else require(!kit, "abandon must not take a kit");
    } else require(!kit, "accept must not take a kit");
    return {std::move(snapshot), revision};
}

void require_map_gone(storage::pg::Session& session, const StoryGuid& instance) {
    // item.instances holds every live item instance id once, with the table that keeps it: the bags' containers, a warehouse, a mule's bag, a
    // guild store, a stabled vehicle, a market listing, mail and a loot pile (docs/persistence.md "One place per item"). Nothing else holds a
    // map as an item (a crafting job's rolls and the turn-in counters are plans, not instances), so an id absent from it is a destroyed map.
    // lower(): commission_guid_hex writes the 32 digits lowercase and commission_guid_of reads either case; the registry keeps the spelling the
    // row was written in. The scan is one statement per abandon of a hunt whose map is gone, a rare action.
    const auto held = session.exec("select location from item.instances where lower(instance_id) = $1 limit 1", {commission_guid_hex(instance)});
    if (!held.empty())
        throw TreasureMapStoredElsewhere("the bound map is not in the bags but still exists in " + held.text(0, 0) + "; bring it back to abandon the hunt");
}

Outcome classify_failure(bool commit_lock_acquired, const std::exception& failure) {
    // save_together cannot send COMMIT until our companion returns. Even a lost
    // connection before lock_commit RETURNED is therefore definitely no COMMIT.
    if (!commit_lock_acquired) return Outcome::Rejected;
    // Same SQLSTATE classification as CharacterPersistence::nothing_committed.
    // More conservative for client exceptions AFTER the lock: save_together also
    // updates its cache after COMMIT, so even a logic_error there cannot prove rollback.
    if (const auto* db = dynamic_cast<const storage::pg::DatabaseError*>(&failure))
        if (!db->connection_gone()) return Outcome::Rejected;
    return Outcome::Unknown;
}

TreasurePersistenceResult decide_reconciliation(
    bool barrier_passed, Operation operation, const StoryQuestInstance& final,
    const std::optional<TreasureOwnedItem>& map, const std::optional<TreasureOwnedItem>& kit,
    std::span<const StoryQuestInstance> journal, std::span<const TreasureOwnedItem> owned,
    bool exact_pile_exists, const StoryQuestCatalog& catalog) {
    if (!barrier_passed) return answer(Outcome::Unknown, "prior owner commit has not ended");
    try {
        validate_request(operation, final, map, kit, catalog);
        validate_journal(journal, catalog);
        const StoryQuestInstance* current = nullptr;
        for (const auto& q : journal) if (q.quest == final.quest) current = &q;
        if (current && same_treasure_quest(*current, final)) {
            const bool consumed = operation != Operation::Accept;
            if (!map_matches(owned, map, final.treasure->map_instance, consumed) || (kit && !inventory_matches(owned, *kit, true)))
                return answer(Outcome::Unknown, "exact receipt contradicts expected inventory effects");
            auto result = answer(Outcome::Committed);
            result.quest = *current;
            return result; // a looted/expired pile is NOT required to prove a completed dig
        }
        if (exact_pile_exists) return answer(Outcome::Unknown, "pile exists without the exact terminal receipt");
        // This same production precondition proves rollback only when the original
        // receipt is absent AND the unchanged exact items and source still exist.
        validate_before(operation, final, map, kit, journal, owned, catalog);
        return answer(Outcome::Rejected, "barrier passed; exact receipt absent and original items/source unchanged");
    } catch (const std::exception& e) {
        return answer(Outcome::Unknown, std::string("inconclusive/corrupt durable state: ") + e.what());
    }
}

void validate_live_pile(const storage::pg::LootPileRow& row, const std::string& owner, const StoryQuestInstance& final,
                        double pile_z_cm) {
    require(final.treasure && final.treasure->pile, "live pile validation needs an immutable receipt");
    const auto& t = *final.treasure;
    require(t.pile && row.id == commission_guid_hex(t.pile->instance) && row.pile.owner_character_id() == owner &&
            row.pile.kind() == LootPileKind::Ordinary && row.x == t.socket_position_cm[0] &&
            row.y == t.socket_position_cm[1] && row.z == pile_z_cm && row.yaw == 0 &&
            std::isfinite(row.remaining_seconds) && row.remaining_seconds > 0, "live pile identity/owner/position differs");
    for (const auto& [slot, item] : row.pile.items()) {
        const auto original = t.pile->contents.find(slot);
        require(original != t.pile->contents.end(), "live pile has an unplanned slot");
        const auto& expected = original->second;
        require(!item.instance && item.instance_id == expected.instance_id && item.variant == expected.variant &&
                item.quality == expected.quality && item.quantity > 0 && item.quantity <= expected.quantity,
                "live pile contents contradict the immutable receipt");
    }
}

namespace {
// The ground the pile stands on over a buried socket: the landscape, or the top of a structure that sinks into its slab and pokes above
// it (one solid with it in `floors`, so `landscape_z` alone is inside the rock). `settle` from the landscape's z climbs out of that
// solid, with a rise that takes in a tower, but never to more than the dig's reach over the landscape (kBuriedLiftMaxCm, measured from
// the landscape the digger stood on, not from the socket, so a deep socket does not shrink it below the solid `drawn` is in): a taller
// cliff or mountain keeps the landscape (inside it, as it was) and not a summit the digger could not have reached.
double landscape_ground(const WorldGround& ground, double x, double y, double drawn) {
    world::SettleReach reach;
    reach.rise_cm = kBuriedLiftMaxCm;
    const auto top = ground.settle(x, y, drawn, {}, reach);
    return top && std::isfinite(top->z) ? std::max(drawn, top->z) : drawn;
}
} // namespace

double pile_ground_z(const WorldGround& ground, const std::array<double, 3>& socket_cm) {
    // The landscape drawn over the socket; none over a visibility hole (a cave mouth) or without ground data.
    const auto drawn = ground.landscape_z(socket_cm[0], socket_cm[1]);
    // The landscape counts only within the dig's reach of the socket: nobody standing on it digs from farther than the largest
    // MinItemUseDistance (3000 cm, design/story-quests.json), so a socket deeper than that was dug from underground (a cave
    // under the mountain), where the landscape is not the player's ground.
    const bool landscape = drawn && std::isfinite(*drawn) && *drawn - socket_cm[2] <= kBuriedLiftMaxCm;
    // The socket is the pile's feet, settled with the spawn's own reach (SettleReach's defaults).
    const auto floor = ground.settle(socket_cm[0], socket_cm[1], socket_cm[2]);
    if (!floor || !std::isfinite(floor->z)) {
        // Nothing within the reach. A socket buried deeper than the 7 m rise has the landscape over it: the pile goes up onto it.
        return landscape && socket_cm[2] < *drawn ? landscape_ground(ground, socket_cm[0], socket_cm[1], *drawn) : socket_cm[2];
    }
    // A floor under the drawn landscape (a rock sunk in the ground, a cellar under it, down to the 37 m reach) is under the ground the
    // pile was dug out of, where the player on the landscape does not see it: stand the pile on the landscape. A terrain floor is not buried
    // (a secondary cave landscape under the mountain's drawn surface, as in under_landscape): it stays.
    if (landscape && !floor->terrain && floor->z < *drawn - kUnderLandscapeMinCm) return landscape_ground(ground, socket_cm[0], socket_cm[1], *drawn);
    return floor->z;
}

double remaining_lifetime(const StoryQuestInstance& final, double synced_now) {
    require(final.treasure && final.treasure->pile && std::isfinite(synced_now) && synced_now >= 0,
            "missing pile receipt or invalid synchronized clock");
    const auto& pile = *final.treasure->pile;
    const double remaining = pile.expires_at - synced_now;
    require(std::isfinite(remaining) && remaining > 0 && std::isfinite(final.completed_at) &&
            final.completed_at <= synced_now && pile.expires_at > final.completed_at &&
            pile.expires_at - final.completed_at <= LootPile::kDefaultExpirySeconds,
            "prepared pile expired or exceeds the existing generic default lifetime");
    return remaining;
}
} // namespace treasure_persistence

TreasureMapPersistence::TreasureMapPersistence(storage::pg::Database& database, Repository& inventory,
                                             const StoryQuestCatalog& story_catalog,
                                             const items::ItemDefinitionCatalog& definitions)
    : database_(database), inventory_(inventory), story_catalog_(story_catalog), definitions_(definitions) {}

std::optional<storage::pg::LootPileRow> TreasureMapPersistence::live_pile(
    const std::string& owner, const StoryQuestInstance& final, double pile_z_cm) {
    if (!final.treasure || !final.treasure->pile) return std::nullopt;
    auto pile = storage::pg::LootPileStore(database_).find(commission_guid_hex(final.treasure->pile->instance));
    if (!pile) return std::nullopt;
    // find is a read, never purge/load/save; do not expose an expired row even if a
    // provider returns one. NaN is corruption, not expiry.
    if (std::isfinite(pile->remaining_seconds) && pile->remaining_seconds <= 0) return std::nullopt;
    treasure_persistence::validate_live_pile(*pile, owner, final, pile_z_cm);
    return pile;
}

TreasurePersistenceResult TreasureMapPersistence::commit(
    const std::string& owner, Operation operation, const StoryQuestInstance& final,
    const std::optional<TreasureOwnedItem>& map, const std::optional<TreasureOwnedItem>& kit, std::optional<double> pile_z_cm) {
    bool commit_lock_acquired = false;
    bool acknowledged = false;
    try {
        require(!owner.empty(), "treasure commit needs an owner");
        treasure_persistence::validate_request(operation, final, map, kit, story_catalog_);
        require(operation != Operation::Dig || (pile_z_cm && std::isfinite(*pile_z_cm)), "treasure pile height is not a number");
        // Also blocks operations after disconnect when an old unknown transaction
        // still owns the commit lock. No pre-barrier read-back or implicit retry.
        if (!inventory_.resync_after_commit(owner)) return answer(Outcome::Unknown, "prior owner commit still pending");
        auto before = inventory_.load(owner);
        require(before && before->owner_id == owner, "authoritative owner inventory is absent");
        auto staged = treasure_persistence::stage_inventory(operation, *before, map, kit, story_catalog_, definitions_);
        const auto saved = inventory_.with_reason(storage::pg::ItemTag{storage::pg::ItemReason::ItemUse, {}, {}}, [&] {
            return inventory_.save_together({std::move(staged)}, [&](storage::pg::Session& session) {
                // replace_inventory has locked/revision-checked the owner header.
                // Compare the exact pre-write snapshot plus transaction-local quest
                // binding, not the already-consumed inventory rows in this session.
                auto journal = Store::load(session, owner);
                const auto owned = treasure_owned_inventory(*before, story_catalog_, definitions_);
                treasure_persistence::validate_before(operation, final, map, kit, journal.quests, owned, story_catalog_);
                // An abandon that takes no map: it must be gone for good. One stored elsewhere (warehouse, mail, a trade to another character)
                // could be taken back and read again, and `bind` only compares ACTIVE hunts: the ended one would give it a new socket, for free.
                if (operation == Operation::Abandon && !map) treasure_persistence::require_map_gone(session, final.treasure->map_instance);
                Store::save(session, owner, final);
                if (operation == Operation::Dig) {
                    const auto& t = *final.treasure;
                    const double remaining = treasure_persistence::remaining_lifetime(final, GameClock::seconds());
                    storage::pg::LootPileStore::insert_new(session, commission_guid_hex(t.pile->instance),
                        LootPile(owner, t.pile->contents, LootPileKind::Ordinary),
                        t.socket_position_cm[0], t.socket_position_cm[1], *pile_z_cm, remaining, 0);
                }
                // MUST be last: save_together itself does not take this lock.
                Repository::lock_commit(session, owner);
                commit_lock_acquired = true;
            });
        });
        if (saved == Repository::SavedTogether::Stale) return answer(Outcome::Rejected, "stale inventory revision; nothing stored");
        acknowledged = true;
        auto result = answer(Outcome::Committed);
        result.quest = final;
        result.inventory = inventory_.load(owner);
        if (operation == Operation::Dig) result.pile = live_pile(owner, final, *pile_z_cm);
        return result;
    } catch (const TreasureMapStoredElsewhere& e) {
        // Thrown by the companion before lock_commit: nothing was stored.
        auto result = answer(Outcome::Rejected, e.what());
        result.map_stored_elsewhere = true;
        return result;
    } catch (const std::exception& e) {
        if (acknowledged) {
            auto result = answer(Outcome::Committed, std::string("committed; authoritative result read failed: ") + e.what());
            result.quest = final;
            return result;
        }
        return answer(treasure_persistence::classify_failure(commit_lock_acquired, e), e.what());
    } catch (...) {
        return answer(acknowledged ? Outcome::Committed : (commit_lock_acquired ? Outcome::Unknown : Outcome::Rejected),
                      "treasure transaction/result failed with a non-standard exception");
    }
}

TreasurePersistenceResult TreasureMapPersistence::reconcile(
    const std::string& owner, Operation operation, const StoryQuestInstance& final,
    const std::optional<TreasureOwnedItem>& map, const std::optional<TreasureOwnedItem>& kit, std::optional<double> pile_z_cm) {
    try {
        require(!owner.empty(), "treasure reconciliation needs an owner");
        // No read of inventory, quest or pile is permitted before this barrier.
        if (!inventory_.resync_after_commit(owner)) return answer(Outcome::Unknown, "prior owner commit still pending");
        auto snapshot = inventory_.load(owner);
        require(snapshot && snapshot->owner_id == owner, "authoritative owner inventory is absent");
        auto journal = Store(database_).load(owner);
        const auto owned = treasure_owned_inventory(*snapshot, story_catalog_, definitions_);
        treasure_persistence::validate_request(operation, final, map, kit, story_catalog_);
        require(operation != Operation::Dig || (pile_z_cm && std::isfinite(*pile_z_cm)), "treasure pile height is not a number");
        auto pile = operation == Operation::Dig ? live_pile(owner, final, *pile_z_cm) : std::nullopt;
        auto result = treasure_persistence::decide_reconciliation(true, operation, final, map, kit,
                                                                 journal.quests, owned, pile.has_value(), story_catalog_);
        if (result.outcome != Outcome::Unknown) {
            result.inventory = std::move(snapshot);
            result.pile = std::move(pile);
        }
        return result;
    } catch (const std::exception& e) { return answer(Outcome::Unknown, e.what()); }
    catch (...) { return answer(Outcome::Unknown, "reconciliation failed; exact plan remains blocked"); }
}

TreasurePersistenceResult TreasureMapPersistence::commit_accept(const std::string& owner,
    const StoryQuestInstance& candidate, const TreasureOwnedItem& map) {
    return commit(owner, Operation::Accept, candidate, map, std::nullopt, std::nullopt);
}
TreasurePersistenceResult TreasureMapPersistence::commit_dig(const std::string& owner, const TreasureDigPlan& plan,
                                                             double pile_z_cm) {
    return commit(owner, Operation::Dig, plan.quest, plan.map, plan.kit, pile_z_cm);
}
TreasurePersistenceResult TreasureMapPersistence::commit_abandon(const std::string& owner, const TreasureAbandonPlan& plan) {
    return commit(owner, Operation::Abandon, plan.quest, plan.map, std::nullopt, std::nullopt);
}
TreasurePersistenceResult TreasureMapPersistence::reconcile_accept(const std::string& owner,
    const StoryQuestInstance& candidate, const TreasureOwnedItem& map) {
    return reconcile(owner, Operation::Accept, candidate, map, std::nullopt, std::nullopt);
}
TreasurePersistenceResult TreasureMapPersistence::reconcile_dig(const std::string& owner, const TreasureDigPlan& plan,
                                                                double pile_z_cm) {
    return reconcile(owner, Operation::Dig, plan.quest, plan.map, plan.kit, pile_z_cm);
}
TreasurePersistenceResult TreasureMapPersistence::reconcile_abandon(const std::string& owner, const TreasureAbandonPlan& plan) {
    return reconcile(owner, Operation::Abandon, plan.quest, plan.map, std::nullopt, std::nullopt);
}
} // namespace aoc::features::quests
