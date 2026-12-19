#pragma once
// Per-node Reliquary state: stored & active FRelicInstance entries, node
// essence & active relic slot accounting, ZOI character effects (passive when
// stored, active when slotted), and relic-unlocked crafting station recipe sets.
#include "features/nodes/data/node_relic_catalog.h"
#include "features/nodes/data/node_relic_state.h"
#include <functional>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class NodeRelics {
public:
    using LoadFn = std::function<world::NodeRelicSnapshot()>;
    using SaveFn = std::function<uint64_t(const world::NodeRelicSnapshot&)>;
    using BoundedSaveFn = std::function<uint64_t(const world::NodeRelicSnapshot&, const world::NodeRelicDef&)>;
    using PairedSaveFn = std::function<uint64_t(const world::NodeRelicSnapshot&, const std::function<void()>&)>;
    using UnixSecondsFn = std::function<int64_t()>;
    explicit NodeRelics(world::NodeRelicCatalog catalog, LoadFn load = {}, SaveFn save = {}, UnixSecondsFn unix_seconds = {});
    void set_paired_save(PairedSaveFn paired);
    void set_bounded_save(BoundedSaveFn bounded);
    // A persistence failure reloads authoritative state. If that also fails,
    // writes and quantity admission stay shut until a successful reload.
    void reload();
    bool available() const;
    world::NodeRelicSnapshot snapshot() const;

    const world::NodeRelicCatalog& catalog() const { return catalog_; }

    // Available instances of `relic_name` across the world:
    // QuantityLimit - (stored across all nodes + carried_in_world).
    int32_t instances_available(const std::string& relic_name, int32_t carried_in_world = 0) const;

    int32_t stored_count(uint64_t relic_id) const;

    void fill_summary(aoc::protocol::emit::NodeSummary& summary, bool has_construction_house_slot) const;

    std::vector<aoc::protocol::emit::NodeSummaryRelicInstance> relics_for_node(int64_t node_id) const;

    std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> give_node_relic(
        int64_t node_id,
        uint64_t relic_or_item_id,
        bool force = false,
        const std::string& context_info = {},
        const std::function<void()>& goods = {},
        std::string* out_error = nullptr);

    // The supplied save removes the owned storage item and writes this candidate
    // in ONE transaction. Used by caravan delivery; inventory deposits keep their
    // existing paired-save callback. A thrown/unknown commit is read, never retried.
    std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> transfer_node_relic(
        int64_t node_id, uint64_t relic_or_item_id, const std::string& context_info,
        const SaveFn& transfer_save, std::string* out_error = nullptr);

    bool take_node_relic_action(
        int64_t node_id,
        uint32_t guid_a,
        uint32_t guid_b,
        uint32_t guid_c,
        uint32_t guid_d,
        uint8_t slot,
        int32_t node_level,
        bool has_construction_house_slot,
        std::string* out_error = nullptr);

    bool set_relic_slot_by_index(
        int64_t node_id,
        size_t relic_index,
        uint8_t slot,
        int32_t node_level,
        bool has_construction_house_slot,
        std::string* out_error = nullptr);

    bool add_active_relic_slots(int64_t node_id, int32_t amount, std::string* out_error = nullptr);
    int32_t bonus_active_relic_slots(int64_t node_id) const;

    size_t remove_all_relics(int64_t node_id, std::string* out_error = nullptr);
    size_t remove_relic_type(int64_t node_id, uint64_t relic_or_item_id, std::string* out_error = nullptr);

    // Character ZOI effects from stored (passive_mods) and active (active_mods) relics on `node_id`.
    std::vector<world::NodeBoonEffect> zoi_effects(int64_t node_id) const;

    // FNodeModificationRecord ids from stored (passive_mods) and active (active_mods) relics on `node_id`.
    std::vector<int64_t> active_modifications(int64_t node_id) const;

    // The sum of FNodeModificationRecord::ServiceBuildingMaintenanceCostReduction over the same mods (each counted once), clamped to
    // 0..1: the share of the node's building maintenance its relics take off (features/nodes/data/node_maintenance.h). 0 for a node
    // without relics.
    double maintenance_cost_reduction(int64_t node_id) const;

    // FCraftingRecipeSetRecord ids unlocked by stored (passive_mods) and active (active_mods) relics on `node_id`.
    std::vector<int64_t> crafting_recipe_sets(int64_t node_id) const;

private:
    struct Limits {
        uint8_t current_essence = 0;
        uint8_t max_essence = 0;
        uint8_t active_slots = 0;
    };

    Limits compute_limits_locked(
        int64_t node_id, int32_t node_level, bool has_construction_house_slot) const;

    world::NodeRelicCatalog catalog_;
    mutable std::mutex mu_;
    mutable world::NodeRelicSnapshot state_;
    LoadFn load_;
    SaveFn save_;
    PairedSaveFn paired_save_;
    BoundedSaveFn bounded_save_;
    UnixSecondsFn unix_seconds_;
    mutable bool available_ = true;
    bool recover_locked() const;
    int32_t stored_count_locked(uint64_t relic_id) const;
    bool commit_locked(world::NodeRelicSnapshot next, const std::function<void()>& goods,
                       std::string* out_error, const world::NodeRelicDef* limit = nullptr,
                       const SaveFn& transfer_save = {});
    std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> give_node_relic_impl(
        int64_t node_id, uint64_t relic_or_item_id, bool force, const std::string& context_info,
        const std::function<void()>& goods, std::string* out_error, const SaveFn& transfer_save);
    bool take_action_locked(int64_t node_id, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                            uint8_t slot, int32_t node_level, bool has_construction_house_slot,
                            std::string* out_error);
};

}  // namespace aoc::net

