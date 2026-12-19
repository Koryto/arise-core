#pragma once
// Hunting-carcass interaction ids, per population asset record id --
// design/hunting-interactions.json,
// design generator (docs/gathering-wire.md "Hunting
// carcass"). The two ids are what the vendor-capture InteractableComponent
// payload (protocol/emit/npc_interactable_probe.h) replicates as h5
// ComponentDefId.Guid and h14 [0].PlayerInteractDefinition.Guid; this
// catalog is the creature's own values to overwrite them with, read live
// out of the client's own design data and cross-checked against the willow
// chain (docs/gathering-wire.md "The actor path"). Keyed by the record id,
// which a population placement carries as `definition_guid`, not by name:
// the client's own record names drift from the blueprints they spawn
// (Hunting_Tidensapper spawns Hunting_Tidesnapper, Hunting_Bear spawns
// Hunting_BrewBear, and HuntingTest and Hunting_Wolf both spawn
// Hunting_Wolf). A lookup miss means no carcass interaction, not the
// vendor's own ids.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace aoc::world {

struct HuntingInteraction {
    // The GatheringInteraction (world/gathering.h) this carcass's harvest
    // resolves through -- design/gathering-records.json's own chain, keyed
    // the same way FPopulationAssetRecordBase's own +0x388
    // GatheringInteractionDataId names it for the willow (docs/gathering-wire.md
    // "Hunting carcass").
    uint64_t gathering_interaction_id = 0;
    uint64_t component_def_id = 0;          // h5 ComponentDefId.Guid
    uint64_t player_interaction_def_id = 0; // h14 [0].PlayerInteractDefinition.Guid
};

class HuntingInteractionCatalog {
public:
    static HuntingInteractionCatalog load(const std::filesystem::path& path);

    size_t size() const { return entries_.size(); }

    /// By population asset record id (`NpcPlacement::definition_guid`)
    /// (docs/gathering-wire.md "Hunting carcass").
    const HuntingInteraction* find(uint64_t population_asset_id) const {
        const auto it = entries_.find(population_asset_id);
        return it == entries_.end() ? nullptr : &it->second;
    }

private:
    std::unordered_map<uint64_t, HuntingInteraction> entries_;
};

} // namespace aoc::world
