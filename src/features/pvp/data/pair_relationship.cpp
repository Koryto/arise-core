// Holds the bodies of pair_relationship.h; the header's own file comment explains the thing.
#include "features/pvp/data/pair_relationship.h"

#include <algorithm>
#include <utility>

namespace aoc::pvp {

void add_alignment(aoc::world::RelationshipSide& side, const aoc::protocol::emit::Alignment& alignment) {
    if (!side.carries(alignment.record_id)) side.alignments.push_back(alignment.record_id);
    auto& instances = (*side.instances)[alignment.record_id];
    const auto add = [&](const auto& instance) {
        if (std::find(instances.begin(), instances.end(), instance) == instances.end()) instances.push_back(instance);
    };
    if (alignment.instances.empty()) add(aoc::world::RelationshipSide::InstanceGuid{});
    else for (const auto& instance : alignment.instances) add(instance);
}

CombatPermissionInputs relationship_inputs(const aoc::world::RelationshipCatalog& catalog,
                                           const aoc::world::RelationshipSide& source,
                                           const aoc::world::RelationshipSide& target) {
    using aoc::world::RelationshipSide;
    CombatPermissionInputs input;
    const auto relationship = catalog.resolve(source, target);
    input.base_permissions = relationship.permits(false);
    if (const auto* matched = catalog.alignment(relationship.target_alignment))
        input.matched_flagging_actions = matched->flagging_actions;

    // protocol-ref walks target alignments, independently of the winning
    // context priority, and asks whether any carried source alignment meets
    // their relationship/instance pair. Current actor containers include
    // the actual inherited owner, party, guild and Instigator instances.
    for (const auto alignment : target.alignments) {
        const auto* record = catalog.alignment(alignment);
        if (!record || !(record->priority_agnostic_flagging_actions || record->unaffiliated_flagging_actions)) continue;
        bool affiliated = false;
        for (const auto& [other, ignored] : record->relationships) {
            (void)ignored;
            if (!source.carries(other)) continue;
            RelationshipSide from{{alignment}}, to{{other}};
            from.instances = RelationshipSide::Instances{{alignment, target.instances->at(alignment)}};
            to.instances = RelationshipSide::Instances{{other, source.instances->at(other)}};
            if (catalog.resolve(from, to).defined()) { affiliated = true; break; }
        }
        if (affiliated) input.priority_agnostic_flagging_actions |= record->priority_agnostic_flagging_actions;
        else input.unaffiliated_flagging_actions |= record->unaffiliated_flagging_actions;
    }
    if (const auto* tier = catalog.alignment("Combatant")) input.target_combatant = target.carries(tier->id);
    if (const auto* tier = catalog.alignment("Corrupted")) input.target_corrupted = target.carries(tier->id);
    return input;
}

}  // namespace aoc::pvp
