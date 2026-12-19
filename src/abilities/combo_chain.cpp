#include "abilities/combo_chain.h"

namespace aoc::abilities {

std::vector<int> combo_chain_steps(const AbilityTiming& timing, bool proc, bool extended) {
    std::vector<int> chain;
    for (int press = 0; press < static_cast<int>(timing.steps.size()); ++press) {
        const auto step = combo_step(timing, press, proc, extended);
        if (!step || (press > 0 && *step == chain.front())) break;
        chain.push_back(*step);
    }
    return chain;
}

int combo_press_of(const AbilityTiming& timing, int step) {
    for (const bool proc : {false, true}) {
        const auto chain = combo_chain_steps(timing, proc);
        for (size_t press = 0; press < chain.size(); ++press)
            if (chain[press] == step) return static_cast<int>(press) + 1;
    }
    return 0;
}

bool has_tag(const std::vector<std::string>& tags, std::string_view first, std::string_view second) {
    for (const auto& tag : tags)
        if (tag == first || tag == second) return true;
    return false;
}

std::vector<const EffectHit*> step_hit_records(uint64_t ability, const AbilityTiming& timing, int step,
                                                      const AbilityHitCatalog& hits, const EffectRecordCatalog& records,
                                                      const DamageCatalog& damage) {
    std::vector<const EffectHit*> out;
    const auto& one = timing.for_step(step);
    for (const auto& notify : one.hits)
        for (const auto& hit : notify_hits(ability, notify, hits, records, damage)) out.push_back(hit.record);
    // A shot lands under its spawn's key (the book, bows and wand have no hit notify).
    if (one.hits.empty())
        for (const auto& spawn : one.spawns)
            for (const auto& hit : notify_hits(ability, spawn, hits, records, damage)) out.push_back(hit.record);
    return out;
}

ComboExpectation combo_expectation(uint64_t ability, const AbilityTiming& timing,
                                          const AbilityHitCatalog& hits, const EffectRecordCatalog& records,
                                          const DamageCatalog& damage) {
    ComboExpectation out;
    const auto chain = combo_chain_steps(timing);
    out.length = static_cast<int>(chain.size());
    for (size_t press = 0; press < chain.size(); ++press)
        for (const auto* record : step_hit_records(ability, timing, chain[press], hits, records, damage)) {
            if (!out.finisher_press && has_tag(record->tags, "ComboStep.End", "ComboStep.EndSecondary"))
                out.finisher_press = static_cast<int>(press) + 1;
            if (!out.extended_press && has_tag(record->tags, "ComboStep.End2", "ComboStep.End2Secondary"))
                out.extended_press = static_cast<int>(press) + 1;
        }
    return out;
}

}  // namespace aoc::abilities
