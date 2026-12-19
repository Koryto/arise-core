#include "features/crafting/data/reward_selection.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace aoc::world {

std::vector<size_t> select_craft_outputs(std::span<const CraftRewardSelection> outputs,
                                       const std::function<double()>& uniform) {
    struct Reward {
        uint32_t index;
        std::optional<uint32_t> weight;
        std::vector<size_t> outputs;
    };
    struct Group {
        CraftRewardSelection context;
        std::vector<Reward> rewards;
    };
    std::vector<Group> groups;
    std::vector<size_t> selected;
    for (size_t i = 0; i < outputs.size(); ++i) {
        const auto& output = outputs[i];
        if (output.selection == "All" || output.selection.empty()) {
            selected.push_back(i);
            continue;
        }
        if (output.selection != "PureRandom" && output.selection != "PerElementWeightedRandom")
            throw std::invalid_argument("unsupported recipe reward selection");
        // The Horse container uses zero here and selects one of six rewards.
        // See the CacheDB extraction described in docs/crafting.md.
        if (output.number_to_select != 0 && output.number_to_select != 1)
            throw std::invalid_argument("recipe reward selection does not select one reward");
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& g) {
            return g.context.reward_group == output.reward_group &&
                   (output.reward_group.empty() ? g.context.selection == output.selection : true);
        });
        if (group == groups.end()) {
            groups.push_back({output, {}});
            group = groups.end() - 1;
        }
        if (group->context.selection != output.selection ||
            group->context.number_to_select != output.number_to_select)
            throw std::invalid_argument("inconsistent recipe reward container");
        // Old hand-built recipes have no group metadata: each output is its
        // own reward. Exported groups carry the original FRewardDef index.
        const auto index = output.reward_group.empty() ? static_cast<uint32_t>(i) : output.reward_index;
        auto reward = std::find_if(group->rewards.begin(), group->rewards.end(),
                                   [&](const Reward& r) { return r.index == index; });
        if (reward == group->rewards.end()) {
            group->rewards.push_back({index, output.weight, {i}});
        } else {
            if (reward->weight != output.weight)
                throw std::invalid_argument("inconsistent recipe reward weight");
            reward->outputs.push_back(i);
        }
    }
    for (const auto& group : groups) {
        double total = 0;
        for (const auto& reward : group.rewards) {
            if (group.context.selection == "PerElementWeightedRandom" && !reward.weight)
                throw std::invalid_argument("recipe reward weight is missing");
            total += group.context.selection == "PureRandom" ? 1.0 : *reward.weight;
        }
        if (!(total > 0)) throw std::invalid_argument("recipe reward weights have no positive total");
        const double raw = uniform ? uniform() : 0.0;
        const double draw = !std::isfinite(raw) || raw < 0 ? 0.0 :
                            raw >= 1 ? std::nextafter(1.0, 0.0) : raw;
        double at = draw * total;
        // Clamp the product too: rounding may otherwise reach total.
        at = std::min(at, std::nextafter(total, 0.0));
        for (const auto& reward : group.rewards) {
            const double weight = group.context.selection == "PureRandom" ? 1.0 : *reward.weight;
            if (at < weight) {
                selected.insert(selected.end(), reward.outputs.begin(), reward.outputs.end());
                break;
            }
            at -= weight;
        }
    }
    return selected;
}

}  // namespace aoc::world
