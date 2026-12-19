#pragma once
// Where a weapon combo's finisher stands in its plain chain, read from the
// design data: the presses `combo_step` walks (timing_catalog.h), and which of
// them lands a hit tagged `ComboStep.End` / `End2` (the extended finisher).
// The combat log writes these next to a cast so a judge can compare the press
// a finisher landed on with the press the data puts it on; the client, not the
// server, chooses the step of a human's swing (docs/abilities.md).
#include "abilities/notify_hits.h"

#include <cstdint>
#include <vector>

namespace aoc::abilities {

struct ComboExpectation {
    int length = 0;          // presses in the plain chain
    int finisher_press = 0;  // 1-based; 0 when no plain step ends the combo
    int extended_press = 0;  // 1-based; 0 when none carries End2
};

/// The steps `combo_step` plays, in press order, once round (`proc`: the
/// variant chain of `!cast --proc`; `extended`: with an extended-finisher pick,
/// which adds the hit after the finisher).
std::vector<int> combo_chain_steps(const AbilityTiming& timing, bool proc = false, bool extended = true);

/// The 1-based press a step stands at, in the plain chain or else the proc
/// chain; 0 for a step neither plays (a beam, an `_Alt` montage).
int combo_press_of(const AbilityTiming& timing, int step);

bool has_tag(const std::vector<std::string>& tags, std::string_view first, std::string_view second);

/// The hits a step's notifies fire, as the landing resolves them.
std::vector<const EffectHit*> step_hit_records(uint64_t ability, const AbilityTiming& timing, int step,
                                               const AbilityHitCatalog& hits, const EffectRecordCatalog& records,
                                               const DamageCatalog& damage);

ComboExpectation combo_expectation(uint64_t ability, const AbilityTiming& timing, const AbilityHitCatalog& hits,
                                   const EffectRecordCatalog& records, const DamageCatalog& damage);

}  // namespace aoc::abilities
