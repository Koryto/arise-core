#pragma once
// The treasure-map rules (accept, dig, abandon) and the checks every hunt row passes, stored or live.
// No GameServer, storage or packet adapter.
#include "world/story_quest_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace aoc::world {

// Adapter-owned, authoritative owned-inventory view, never fields copied from a request.
// Actual rarity comes from the held item/ItemDefinitionCatalog, not its default quality.
struct TreasureOwnedItem {
    uint64_t record = 0, type = 0;
    StoryGuid instance{};
    StoryTreasureRarity rarity = StoryTreasureRarity::Common;
    uint32_t quantity = 0;
    bool operator==(const TreasureOwnedItem&) const = default;
};

// Uses existing item/payout types. The roller must preserve variations and quantities,
// normal table selection, predicates and expression semantics. No fallback loot.
// Items are unminted ordinary LootPileItems; this component assigns stable item GUIDs.
struct TreasureRoll {
    std::vector<LootPileItem> items;
    std::vector<items::RolledCurrency> currencies;
    std::vector<items::RolledExperience> experience;
    std::vector<std::string> notes;
};
using TreasureRoller = std::function<TreasureRoll(std::span<const uint64_t>, StoryTreasureRarity)>;
struct TreasureEntropy {
    std::function<size_t(size_t)> socket_index; // index in [0, count)
    std::function<double()> unit;              // value in [0, 1)
    std::function<StoryGuid()> guid;            // fresh, nonzero identity
};

struct TreasureDigPlan {
    TreasureOwnedItem map, kit; // exact expected snapshots; remove ONE of each, not entire stacks
    StoryQuestInstance quest;  // final completed quest, including immutable pile receipt
    // INFERRED ordinary pile, not TreasureLootPile_C wire parity (docs/treasure-maps.md).
    // Its identity, socket position, expiry and contents are in quest.treasure.
};
enum class TreasureCommitResult { Committed, Rejected, Unknown };
struct TreasureDigResult {
    TreasureCommitResult outcome = TreasureCommitResult::Rejected;
    std::string error;
};

class ITreasureMapSink {
public:
    virtual ~ITreasureMapSink() = default;
    // Atomic existing inventory companion transaction: exact kit/map removal, final
    // completed quest receipt and ONE persistent pile. No publication in this hook.
    // Rejected guarantees no write; uncertain/throwing commits are Unknown, never Rejected.
    virtual TreasureCommitResult commit(const TreasureDigPlan& plan) = 0;
    // Reconcile the EXACT plan's durable receipt, inventory and pile identity. Rejected
    // means definitely absent/rolled back; Unknown keeps this same plan locked in place.
    virtual TreasureCommitResult reconcile(const TreasureDigPlan& plan) = 0;
    // Called once after known success. Publish inventory/quest/marker updates and only
    // the EXISTING durable live pile: read the exact pile row, respect now/expiry and
    // looted/deleted state. NEVER recreate a pile from the quest receipt's contents.
    // No database insertion or new GUIDs here. Adapter handles delivery/reconnect retries.
    virtual void publish(const TreasureDigPlan& plan, double now) = 0;
};

struct TreasureBindingResult {
    std::optional<StoryQuestInstance> quest;
    std::string error;
};
struct TreasureAbandonPlan {
    // Atomic removal of one exact bound map, NO kit. None when the map has left the bags (the player deleted it): there is then nothing to
    // take, and the hunt still ends.
    std::optional<TreasureOwnedItem> map;
    StoryQuestInstance quest;
};
struct TreasureAbandonResult {
    std::optional<TreasureAbandonPlan> plan;
    std::string error;
};

// What a treasure hunt's quest row is held to wherever it is read: the component below and the persistence seam
// (features/quests/treasure_map_persistence.cpp) both call these, so a stored row and a live one are judged by one rule.
// The checks throw std::runtime_error with the reason.
//
// The export's settings for `quest`'s hunt, or a refusal: a quest that is not a Riverlands treasure map, one with generic
// payouts or actions, a biome the export has no sockets for, rarity rows that differ from the retail ones.
const StoryTreasureSettings& treasure_settings(const StoryQuestCatalog& catalog, uint64_t quest);
// A bound hunt row in whichever lifecycle it is in: the catalog gate (story_validate_treasure), the settings above, its
// clocks and objective for that lifecycle, the socket and tag it is bound to, the marker's skew, and for a receipt the
// pile's lifetime. A prepared-but-unsent dig is valid here; a store that cannot restore one refuses it itself.
void validate_treasure_binding(const StoryQuestInstance& quest, const StoryQuestCatalog& catalog);
// The two rows are the same quest in the same state (the objectives compared as stored).
bool same_treasure_quest(const StoryQuestInstance& a, const StoryQuestInstance& b);
// The stack `id` names, or none when no stack of it is held (a stack of no items is not held). Two stacks of one GUID, or a
// zero id, are a refusal.
const TreasureOwnedItem* held_treasure_item(std::span<const TreasureOwnedItem> inventory, StoryGuid id);

// One instance per character session; D serializes all inventory/quest operations.
// The catalog is immutable and outlives the component. Unknown plans MUST survive
// adapter/session transitions until exact durable reconciliation; never blind-retry
// a Searching quest after losing an ambiguous plan. D owns that durable recovery.
class TreasureMaps {
public:
    TreasureMaps(const StoryQuestCatalog& catalog, ITreasureMapSink& sink,
                 TreasureEntropy entropy, TreasureRoller roller);
    TreasureMaps(const TreasureMaps&) = delete;
    TreasureMaps& operator=(const TreasureMaps&) = delete;

    // ACCEPT only: fresh active unbound candidate + authoritative journal/inventory.
    // Caller atomically persists the returned binding before publishing acceptance.
    // Decline has no operation and consumes nothing. Existing bindings never reroll.
    TreasureBindingResult bind(const StoryQuestInstance& candidate,
                              std::span<const StoryQuestInstance> journal,
                              std::span<const TreasureOwnedItem> inventory, StoryGuid map);
    std::optional<std::string> validate_dig(const StoryQuestInstance& quest,
                                         std::span<const TreasureOwnedItem> inventory, StoryGuid kit,
                                         const std::array<double, 3>& position) const;
    // Success is nullopt; rejection is a reason. Repeated preparation retains all IDs/roll.
    std::optional<std::string> prepare(const StoryQuestInstance& quest,
                                     std::span<const TreasureOwnedItem> inventory, StoryGuid kit,
                                     const std::array<double, 3>& position, double now, double lifetime);
    const TreasureDigPlan* pending() const { return plan_ ? &*plan_ : nullptr; }
    // A dig whose commit answered Unknown: it must reconcile before anything else (a committed plan stays held).
    bool unknown() const { return plan_ && outcome_ == TreasureCommitResult::Unknown; }
    TreasureDigResult commit(const StoryQuestInstance& quest, std::span<const TreasureOwnedItem> inventory,
                             const std::array<double, 3>& position, double now);
    TreasureDigResult reconcile(double now);
    TreasureAbandonResult abandon(const StoryQuestInstance& quest,
                                 std::span<const TreasureOwnedItem> inventory) const;
    // D calls ONLY after known atomic bound-map removal + cancelled quest commit.
    // No retirement on a candidate, rollback or ambiguity. Unknown digs reconcile first.
    std::optional<std::string> cancelled(const StoryQuestInstance& durable_receipt);

private:
    void require_idle() const;
    TreasureDigResult finish(TreasureCommitResult result, double now);
    const StoryQuestCatalog& catalog_;
    ITreasureMapSink& sink_;
    TreasureEntropy entropy_;
    TreasureRoller roller_;
    std::optional<TreasureDigPlan> plan_;
    std::optional<StoryQuestInstance> source_;
    std::optional<TreasureCommitResult> outcome_;
    // Only known terminal receipts go here: completed digs or acknowledged cancellation.
    std::set<StoryGuid> terminal_;
};

} // namespace aoc::world
