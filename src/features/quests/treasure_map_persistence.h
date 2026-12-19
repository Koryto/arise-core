#pragma once
// #356: real inventory/quest/pile persistence only; no sink, packets or world actors.
#include "items/item_definition_catalog.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/loot_pile_store.h"
#include "world/treasure_maps.h"

#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::features::quests {

struct TreasurePersistenceResult {
    world::TreasureCommitResult outcome = world::TreasureCommitResult::Unknown;
    std::string diagnostic;
    std::optional<items::InventorySnapshot> inventory;
    std::optional<world::StoryQuestInstance> quest;
    // Only an existing live row; an absent (looted/expired) pile is valid after success.
    std::optional<storage::pg::LootPileRow> pile;
    // Rejected because an abandon had no map in the bags but the map's item instance still exists somewhere else (treasure_persistence::
    // require_map_gone): the player is told to bring it back, not that the hunt cannot be abandoned.
    bool map_stored_elsewhere = false;
};

// An abandon without the held map was refused: the map's item instance is still registered (a warehouse, mail, a market listing, a mule's bag, ...).
struct TreasureMapStoredElsewhere : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Throws std::invalid_argument (or the catalog's validation exception) on malformed,
// unsupported or ambiguous held map/kit identities. Never guesses missing creation
// quality. Returns actual rarity and FULL expected stack quantity. Worn map/kits
// are unsupported; only carried stacks can be consumed by the existing take operation.
std::vector<world::TreasureOwnedItem> treasure_owned_inventory(
    const items::InventorySnapshot& snapshot, const world::StoryQuestCatalog& story_catalog,
    const items::ItemDefinitionCatalog& definitions);

// Production pure decision seams, also used by the focused no-DB tests.
namespace treasure_persistence {
enum class Operation { Accept, Dig, Abandon };
// `map` is the exact held map; none only for an abandon whose bound map has left the bags (nothing to take, the hunt still ends).
void validate_request(Operation operation, const world::StoryQuestInstance& final,
                      const std::optional<world::TreasureOwnedItem>& map, const std::optional<world::TreasureOwnedItem>& kit,
                      const world::StoryQuestCatalog& catalog);
void validate_before(Operation operation, const world::StoryQuestInstance& final,
                     const std::optional<world::TreasureOwnedItem>& map, const std::optional<world::TreasureOwnedItem>& kit,
                     std::span<const world::StoryQuestInstance> journal,
                     std::span<const world::TreasureOwnedItem> owned, const world::StoryQuestCatalog& catalog);
// Takes a COPY and uses InventorySnapshot::take_carried, then records a revision-guarded stage.
items::StagedInventory stage_inventory(Operation operation, items::InventorySnapshot snapshot,
                                      const std::optional<world::TreasureOwnedItem>& map,
                                      const std::optional<world::TreasureOwnedItem>& kit,
                                      const world::StoryQuestCatalog& catalog,
                                      const items::ItemDefinitionCatalog& definitions);
// The companion's proof for an abandon that goes without the held map, inside the abandon's own transaction: the bound map's item instance
// is in no table that keeps items any more (item.instances, migration 31, docs/persistence.md "One place per item"), so it was destroyed and
// cannot come back under the old binding. Throws TreasureMapStoredElsewhere when it is registered anywhere (the bags included).
void require_map_gone(storage::pg::Session& session, const world::StoryGuid& instance);
world::TreasureCommitResult classify_failure(bool commit_lock_acquired, const std::exception& failure);
TreasurePersistenceResult decide_reconciliation(
    bool barrier_passed, Operation operation, const world::StoryQuestInstance& final,
    const std::optional<world::TreasureOwnedItem>& map, const std::optional<world::TreasureOwnedItem>& kit,
    std::span<const world::StoryQuestInstance> journal, std::span<const world::TreasureOwnedItem> owned,
    bool exact_pile_exists, const world::StoryQuestCatalog& catalog);
// Validates identity/owner/position and any remaining (possibly partially looted) contents.
void validate_live_pile(const storage::pg::LootPileRow& row, const std::string& owner,
                        const world::StoryQuestInstance& final);
double remaining_lifetime(const world::StoryQuestInstance& final, double synced_now);
} // namespace treasure_persistence

// Game-thread/session boundary, like PostgresInventoryRepository: caller serializes
// ALL operations for the owner, including other inventory/quest writers. The referenced
// repository/catalogs must outlive this object; do not share its repository concurrently.
class TreasureMapPersistence {
public:
    TreasureMapPersistence(storage::pg::Database& database, items::PostgresInventoryRepository& inventory,
                           const world::StoryQuestCatalog& story_catalog,
                           const items::ItemDefinitionCatalog& definitions);
    TreasurePersistenceResult commit_accept(const std::string& owner, const world::StoryQuestInstance& bound_candidate,
                                            const world::TreasureOwnedItem& expected_map);
    TreasurePersistenceResult commit_dig(const std::string& owner, const world::TreasureDigPlan& plan);
    TreasurePersistenceResult commit_abandon(const std::string& owner, const world::TreasureAbandonPlan& plan);
    TreasurePersistenceResult reconcile_accept(const std::string& owner, const world::StoryQuestInstance& bound_candidate,
                                               const world::TreasureOwnedItem& expected_map);
    TreasurePersistenceResult reconcile_dig(const std::string& owner, const world::TreasureDigPlan& plan);
    TreasurePersistenceResult reconcile_abandon(const std::string& owner, const world::TreasureAbandonPlan& plan);

private:
    TreasurePersistenceResult commit(const std::string& owner, treasure_persistence::Operation operation,
                                     const world::StoryQuestInstance& final, const std::optional<world::TreasureOwnedItem>& map,
                                     const std::optional<world::TreasureOwnedItem>& kit);
    TreasurePersistenceResult reconcile(const std::string& owner, treasure_persistence::Operation operation,
                                        const world::StoryQuestInstance& final, const std::optional<world::TreasureOwnedItem>& map,
                                        const std::optional<world::TreasureOwnedItem>& kit);
    std::optional<storage::pg::LootPileRow> live_pile(const std::string& owner,
                                                     const world::StoryQuestInstance& final);
    storage::pg::Database& database_;
    items::PostgresInventoryRepository& inventory_;
    const world::StoryQuestCatalog& story_catalog_;
    const items::ItemDefinitionCatalog& definitions_;
};

} // namespace aoc::features::quests
