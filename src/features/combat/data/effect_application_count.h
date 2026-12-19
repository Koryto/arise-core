#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace aoc::combat {

// A hit's effect application has its own native integer conversion. In
// particular, a bare record result uses this field's default stack count.
std::optional<int32_t> effect_application_count(std::string_view expression,
    const std::function<std::optional<double>()>& number);

}  // namespace aoc::combat
