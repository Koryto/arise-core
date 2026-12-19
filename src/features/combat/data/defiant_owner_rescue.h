#pragma once

#include <cstdint>

namespace aoc::abilities {
class EffectRecordCatalog;
class ReactionCatalog;
}

namespace aoc::combat {

// Defiant's saving reaction is cast by its protected Owner, regardless of
// that player's class. Resolve the actual exported saving rule, rather
// than granting all Cleric-named hits a foreign-caster exception.
bool is_defiant_owner_rescue(const aoc::abilities::EffectRecordCatalog& records,
                            const aoc::abilities::ReactionCatalog& reactions,
                            uint64_t hit, uint64_t reaction, uint64_t owner, uint64_t recipient);

}  // namespace aoc::combat
