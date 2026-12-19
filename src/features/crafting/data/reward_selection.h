#pragma once
// Recipe reward containers select a reward once for the job, before its
// item quantities are multiplied by the job quantity (docs/crafting.md,
// "Animal husbandry reward selection"). Both station catalogs keep this
// selection context beside each output; items in one reward stay together.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace aoc::world {

struct CraftRewardSelection {
    std::string_view selection;
    std::string_view reward_group;
    uint32_t reward_index = 0;
    std::optional<uint32_t> weight;
    int32_t number_to_select = 0;
};

// Output indices, with All outputs first, then the selected rewards in
// container order. A draw is in [0, 1); no draw means zero. Invalid or
// incomplete random metadata is refused rather than rolled uniformly.
std::vector<size_t> select_craft_outputs(std::span<const CraftRewardSelection> outputs,
                                       const std::function<double()>& uniform);

}  // namespace aoc::world
