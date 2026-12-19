#pragma once
// Which cooldown entry an ability's use counts against, the way retail's
// client keeps them (game client in the archive):
//
// - `SharesCooldown` (protocol-ref) is true for two records when they are
//   the same record (`+0x08`), or when the first has a shared-cooldown tag
//   (`+0x340`, non-null) equal to the second's.
// - The cooldown component's lookup (protocol-ref) walks the `Cooldowns`
//   array (`+0xB18`, count `+0xB20`) and returns the first entry whose
//   ability `SharesCooldown` with the one asked about. The charge spend
//   (protocol-ref, call at protocol-ref) and the remaining-time query
//   (protocol-ref, call at protocol-ref) both go through that lookup.
//
// So a tag has one entry. The first sharer used opens it with its own
// cooldown and charges. A sharer used while the entry runs spends from that
// same entry, and is refused when no charge is left. The client greys out
// every sharer from that one entry. `cooldown_holder` is that lookup over
// the server's ledger (`ClientState::cooldowns`, keyed by ability id).
#include "abilities/ability_catalog.h"

#include <cstdint>
#include <cstdlib>

namespace aoc::abilities {

/// The key of the entry in `cooldowns` that `ability_id`'s use counts
/// against: its own entry when it has one, else the entry of a record that
/// shares its cooldown tag, else `ability_id` itself (no entry yet, so the
/// use opens one under its own id). `Ledger` is any map keyed by ability id
/// whose values carry `seconds` (`ChargedCooldown`).
///
/// A sharer's window of zero seconds is passed over: it is back the moment
/// it opens and only waits for the tick to take it out. The weapon combos
/// tagged `GCD_Prototype` carry a cooldown of 0, and the next step of a
/// combo pressed during the last one's cast must not be refused for it.
/// Server choice, not read off retail: retail's entries for a 0 s cooldown
/// have not been decoded.
///
/// A record with no cooldown of its own (`cooldown` empty, e.g.
/// `Mage__Ice_Comet` in Mage_MeteorStorm, the old staff combos in
/// GCD_Prototype) or a cooldown of 0 (the live weapon combos in
/// GCD_Prototype) keeps its own key: it is never refused for a sharer's
/// window, so a 2 s `Prototype_Assassin_*` cast cannot stop basic attacks.
/// Also a server choice.
inline bool has_own_cooldown(const AbilityDefinition& definition) {
    const auto& text = definition.cooldown;
    if (text.empty()) return false;
    char* end = nullptr;
    const double seconds = std::strtod(text.c_str(), &end);
    return !(end == text.c_str() + text.size() && seconds <= 0.0);
}

template <class Ledger>
uint64_t cooldown_holder(const Ledger& cooldowns, const AbilityCatalog& catalog, uint64_t ability_id) {
    if (cooldowns.empty() || cooldowns.count(ability_id)) return ability_id;
    const auto* asked = catalog.find(ability_id);
    if (!asked || !has_own_cooldown(*asked)) return ability_id;
    for (const auto other : catalog.sharing_cooldown(ability_id)) {
        if (other == ability_id) continue;
        const auto owed = cooldowns.find(other);
        if (owed != cooldowns.end() && owed->second.seconds > 0.0f) return other;
    }
    return ability_id;
}

}  // namespace aoc::abilities
