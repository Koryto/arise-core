// Holds the bodies moved out of emberspring_attunement.h.
// The header's own file comment explains the thing.
#include "net/character/emberspring_attunement.h"

#include <algorithm>
#include <cmath>

namespace aoc::net {

std::vector<int32_t> attune_numbers(const world::EmberspringSet& shrines,
                                    const std::vector<uint64_t>& attuned, size_t* unknown) {
    std::vector<int32_t> out;
    size_t missing = 0;
    for (const auto record : attuned) {
        if (const auto* shrine = shrines.by_attune_record(record)) out.push_back(shrine->attune_index);
        else ++missing;
    }
    if (unknown) *unknown = missing;
    return out;
}

double attune_distance_cm(const world::Emberspring& shrine, const CharacterPosition& where) {
    return std::sqrt((shrine.attune_x_cm - where[0]) * (shrine.attune_x_cm - where[0]) +
                     (shrine.attune_y_cm - where[1]) * (shrine.attune_y_cm - where[1]) +
                     (shrine.attune_z_cm - where[2]) * (shrine.attune_z_cm - where[2]));
}

std::optional<size_t> discovered_shrine(const world::EmberspringSet& shrines,
                                        const std::vector<size_t>& candidates,
                                        const CharacterPosition& where, bool dead,
                                        const std::vector<uint64_t>& attuned) {
    if (dead) return std::nullopt;
    for (const auto index : candidates) {
        if (index >= shrines.shrines.size()) continue;
        const auto& shrine = shrines.shrines[index];
        if (std::find(attuned.begin(), attuned.end(), shrine.attune_record) != attuned.end()) continue;
        if (attune_distance_cm(shrine, where) <= shrine.discovery_radius_cm) return index;
    }
    return std::nullopt;
}

std::optional<protocol::emit::BunchWriter> AttunementReplication::due(const Blocks& now, int32_t home_index,
                                                                      double last_used) const {
        protocol::emit::BunchWriter out;
        const bool first = !started();
        if (first && home_index > 0) protocol::emit::WorldAttunementsCodec::write_home_attunement(out, home_index);
        const bool changed =
            protocol::emit::WorldAttunementsCodec::write_world_attunements(out, held_.value_or(Blocks{}), now);
        const bool stamp = last_used != held_last_used_;
        if (stamp) protocol::emit::WorldAttunementsCodec::write_home_attunement_last_used(out, last_used);
        if (!changed && !stamp && !(first && home_index > 0)) return std::nullopt;
        return out;
}

std::optional<size_t> shrine_for_interactable(
        const std::vector<EmberspringPlacement>& placements, const std::vector<size_t>& open,
        const protocol::emit::FIntrepidNetworkGUID& component) {
    for (const auto index : open) {
        if (index >= placements.size()) continue;
        const auto expected = EmberspringEmitter::interactable(placements[index].actor);
        if (expected.ObjectId == component.ObjectId && expected.ServerId == component.ServerId &&
            expected.Randomizer == component.Randomizer)
            return index;
    }
    return std::nullopt;
}

HomeAttuneDecision decide_home_attune(bool yes, bool attuned, uint64_t old_home_record,
                                      uint64_t new_home_record) {
    if (!yes) return {};
    if (!attuned) return {HomeAttuneOutcome::NotAttuned, false};
    return {HomeAttuneOutcome::SetHome, old_home_record != new_home_record};
}

}  // namespace aoc::net
