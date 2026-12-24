#pragma once
// #356: real inventory/quest/pile persistence only; no sink, packets or world actors.
#include "items/item_definition_catalog.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/loot_pile_store.h"
#include "world/treasure_maps.h"

#include <array>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::world { class WorldGround; }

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
// Validates identity/owner/position and any remaining (possibly partially looted) contents. The pile stands at the socket's x and y and
// at `pile_z_cm`, the ground the dig put it on (`pile_ground_z`). A plain number, like the dig's own, so no caller validates against the
// socket's z by leaving it out.
void validate_live_pile(const storage::pg::LootPileRow& row, const std::string& owner,
                        const world::StoryQuestInstance& final, double pile_z_cm);
// The z a dug-up pile lies at: the floor under the hunt's socket, found as a creature's spawn point finds its floor (WorldGround::settle
// with the spawn's reach: down onto the first floor within 37 m, up to 7 m out of a solid or the ground the socket is buried in), but
// never a structure floor under the drawn landscape: within 30 m of it (the largest MinItemUseDistance: dug from the ground) a socket
// buried deeper than the 7 m rise (nothing settles) and a structure's top sunk in the ground (a rock; a cellar,
// WorldGround::under_landscape's band and past it) put the pile on the landscape over the socket (WorldGround::landscape_z), not under
// the ground it was dug out of (or the top of a structure poking above the landscape, if that is within 30 m over it). Kept
// as they are: a settled terrain floor (a secondary cave landscape), a socket more than 30 m under the landscape (dug from underground),
// and anything over a visibility hole (verra-holes: no landscape is drawn). So the pile lies on the
// landscape or on a floor over it, not at the socket's own z ("A dug-up treasure pile floats in the air", docs/open-defects.md). The
// socket's z when no floor answers there and none of those lifts it (no ground data, a hole, deeper than 30 m, nothing within reach).
// x and y stay the socket's.
double pile_ground_z(const world::WorldGround& ground, const std::array<double, 3>& socket_cm);
/// How far under the landscape a socket is still a dig from the ground: the largest min_item_use_distance_cm in design/story-quests.json
/// (pinned against the catalog in test_treasure_map_persistence). Deeper, `pile_ground_z` keeps the socket's z.
inline constexpr double kBuriedLiftMaxCm = 3000.0;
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
    // `pile_z_cm`: the z the dig's pile is written and read back at (`treasure_persistence::pile_ground_z`). A plain number, so no dig
    // path writes the socket's z by leaving it out. A reconcile of a dig must be given its commit's z.
    TreasurePersistenceResult commit_dig(const std::string& owner, const world::TreasureDigPlan& plan, double pile_z_cm);
    TreasurePersistenceResult commit_abandon(const std::string& owner, const world::TreasureAbandonPlan& plan);
    TreasurePersistenceResult reconcile_accept(const std::string& owner, const world::StoryQuestInstance& bound_candidate,
                                               const world::TreasureOwnedItem& expected_map);
    TreasurePersistenceResult reconcile_dig(const std::string& owner, const world::TreasureDigPlan& plan, double pile_z_cm);
    TreasurePersistenceResult reconcile_abandon(const std::string& owner, const world::TreasureAbandonPlan& plan);

private:
    TreasurePersistenceResult commit(const std::string& owner, treasure_persistence::Operation operation,
                                     const world::StoryQuestInstance& final, const std::optional<world::TreasureOwnedItem>& map,
                                     const std::optional<world::TreasureOwnedItem>& kit, std::optional<double> pile_z_cm);
    TreasurePersistenceResult reconcile(const std::string& owner, treasure_persistence::Operation operation,
                                        const world::StoryQuestInstance& final, const std::optional<world::TreasureOwnedItem>& map,
                                        const std::optional<world::TreasureOwnedItem>& kit, std::optional<double> pile_z_cm);
    std::optional<storage::pg::LootPileRow> live_pile(const std::string& owner,
                                                     const world::StoryQuestInstance& final, double pile_z_cm);
    storage::pg::Database& database_;
    items::PostgresInventoryRepository& inventory_;
    const world::StoryQuestCatalog& story_catalog_;
    const items::ItemDefinitionCatalog& definitions_;
};

} // namespace aoc::features::quests
