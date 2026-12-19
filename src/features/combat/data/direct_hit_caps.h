#pragma once
// Native limits apply to montage hits as well as recursive hits. One firing
// may catch several actors; a use may fire the same record several times.
#include "abilities/effect_record_catalog.h"
#include "abilities/recursion_caps.h"

#include <functional>
#include <optional>
#include <string>

namespace aoc::abilities {

using HitCapEvaluator = std::function<std::optional<double>(const std::string&)>;

bool count_direct_hit(const HitCaps& caps, uint64_t actor, int firing, HitTally& tally,
                      const HitCapEvaluator& evaluate);

} // namespace aoc::abilities
