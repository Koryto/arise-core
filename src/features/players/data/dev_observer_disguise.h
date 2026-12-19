#pragma once
// Observer-only gear disguise for developer accounts when the <DEV> tag is off
// (docs/gm-tag-replication.md "Developer observer disguise").
//
// Applies strictly to accounts holding developer privileges (`commands.dev` or
// the local development account) while their <DEV> badge is off; plain GM
// accounts (`!gm`) and regular players are never disguised. The character keeps
// 100% of its real equipped stats, procs, enchantments, and HUD; only the
// observer-facing wire projections (appearance/held enchantment glow, rarity-
// tiered set-bonus icons, and target/party-frame vitals) present as Common +0.

#include "world/appearance.h"

#include <cstdint>
#include <vector>

namespace aoc::players {

class DevObserverDisguise {
public:
    /// Observer-projected current and maximum values for one vital pool.
    struct ObserverVitals {
        int32_t current = 0;
        int32_t maximum = 0;
        bool operator==(const ObserverVitals&) const = default;
    };

    /// Whether observer-only disguise is active for this character: requires developer privilege (`!dev`,
    /// never plain `!gm`), the `<DEV>` tag currently off, and the runtime kill-switch enabled.
    static bool active(bool has_dev_privilege, bool dev_tag_active, bool enabled = true);

    /// Returns a copy of `entries` with every `enchantment_level` cleared to 0 so observers do not see
    /// high-enchantment armor glow while item records and slots remain unchanged.
    static std::vector<aoc::world::AppearanceEntry> disguise_appearance(
        const std::vector<aoc::world::AppearanceEntry>& entries);

    /// Returns a copy of `entries` with every `enchantment_level` cleared to 0 so observers do not see
    /// high-enchantment weapon glow while held item records and slots remain unchanged.
    static std::vector<aoc::world::HeldItemEntry> disguise_held_items(
        const std::vector<aoc::world::HeldItemEntry>& entries);

    /// Projects a vital pool onto the character's Common +0 maximum (`common_maximum`) while preserving the
    /// exact `real_current / real_maximum` ratio. Never inflates above `real_maximum`, keeps `0` at `0`,
    /// and clamps positive alive values to at least `1` when `keep_min_one_when_positive` is true.
    static ObserverVitals disguise_vital(double real_current, double real_maximum, double common_maximum,
                                         bool keep_min_one_when_positive);
};

}  // namespace aoc::players
