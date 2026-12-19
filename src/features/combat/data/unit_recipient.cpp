#include "features/combat/data/unit_recipient.h"

#include <cstdint>
#include <limits>

namespace aoc::abilities {

UnitRecipient unit_recipient(std::optional<unsigned> applicable_targets, std::string_view fallback,
    const aoc::world::HitCandidate* selected, const aoc::world::HitCandidate& self) {
    if (!applicable_targets || *applicable_targets > std::numeric_limits<uint8_t>::max())
        return UnitRecipient::None;
    const auto mask = static_cast<uint8_t>(*applicable_targets);
    // Supported Always-unit records use All types and Alive life state;
    // actual hit masks and permissions are checked again at delivery.
    constexpr uint8_t kTypes = 0;
    constexpr auto kAlive = aoc::world::applicable_life_state::kAlive;
    if (selected && aoc::world::hit_is_for(mask, kTypes, kAlive, *selected)) return UnitRecipient::Selected;
    if (fallback == "SelfOnly" && self.is_source
        && aoc::world::hit_is_for(mask, kTypes, kAlive, self)) return UnitRecipient::Self;
    return UnitRecipient::None;
}

}  // namespace aoc::abilities
