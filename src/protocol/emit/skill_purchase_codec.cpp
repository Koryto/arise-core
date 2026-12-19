// Holds the bodies moved out of skill_purchase_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/skill_purchase_codec.h"

#include <utility>

namespace aoc::protocol::emit {

std::vector<SkillPointAllocationChange> SkillPurchaseCodec::decode(const uint8_t* data, size_t bit_count, size_t pos) {
    RpcParameterReader in(data, bit_count, pos);
    const auto count = in.array_count();
    if (!count) throw std::invalid_argument("Skill build parameter is not sent");
    if (*count > kMaxChanges) throw std::invalid_argument("Too many skill changes in one build");
    std::vector<SkillPointAllocationChange> changes;
    changes.reserve(*count);
    for (size_t i = 0; i < *count; ++i) {
        SkillPointAllocationChange change;
        change.skill_rank = design_id(in);
        change.skill_tree = design_id(in);
        change.leveling_type = design_id(in);
        change.purchase = in.boolean();
        changes.push_back(std::move(change));
    }
    return changes;
}

DesignObjectId SkillPurchaseCodec::design_id(RpcParameterReader& in) {
    DesignObjectId id;
    id.guid = in.leaf(64);
    id.type_id = in.leaf(64);
    const auto name = in.fname();
    id.name = name.hardcoded ? std::string{} : name.text; // empty for NAME_None
    return id;
}

}  // namespace aoc::protocol::emit
