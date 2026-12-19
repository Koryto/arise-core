#pragma once
// The hidden effects one ability leaves on its caster for another to read.
//
// `Rogue_Doublestrike`'s activation requirement opens with
//
//     const lacerate = GetEffectCount(GetInstigator(), Rogue_Doublestrike_Lacerate) == 1;
//
// and the client refused it on every target -- "Can't use right now", or a
// bare "Error" -- while Flurry, asking the same `IsApplicableTarget`, hit the
// same goblin. The effect it counts is one no ability export names: a hidden,
// endless record whose own requirement is `GetSkillPurchased(<Double Strike>)`.
// Retail puts it on the rogue when Lacerate lands (aoc_rogue_skill_lacerate:
// Lacerate triggered at 21.444, the effect sent at 21.782), and Stab and Thump
// leave its siblings Rogue_Doublestrike_Stab and _Thump the same way; the
// rogue that used Double Strike in aoc_rogue_skill_double_strike had used
// Lacerate earlier and was still carrying it.
//
// The link is in the names and nowhere else this server can read: a flag is
// called `<skill>_<trigger>`, gated on the skill being bought, and left by the
// ability `<class>_<trigger>`. Of the 14 effects gated by `GetSkillPurchased`,
// the three Double Strike flags are the ones that read that way; the rest name
// no ability and are left alone.
//
// These three have one applier, this table (`GameServer::apply_combo_flags`,
// `spend_combo_flags`, shown to the client as hidden entries), which was seen
// live letting Double Strike through and spending the Stab and Thump windows.
// The same records are also named by the triggers' hits' EffectsAppliedToSelf
// (`EffectHit::self_effects`), which the effect engine puts on when a hit
// lands; that path leaves alone any effect id listed here, so a flag is never
// put on twice.
#include "abilities/ability_catalog.h"
#include "abilities/effect_record_catalog.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::abilities {

struct ComboFlag {
    uint64_t effect_id = 0;
    std::string name;          // Rogue_Doublestrike_Lacerate
    std::string requirement;   // the record's own gate: the skill bought
    std::string duration;
    bool infinite = false;
    uint64_t skill_ability = 0;   // the ability that reads it: Rogue_Doublestrike
    // The effect group the record is in (`Rogue_Doublestrike`, STACK_OverrideAlways
    // with one slot per source): putting one member on takes the others off, so
    // the group holds only the LAST of Stab, Lacerate and Thump -- which is what
    // Double Strike repeats. Empty when the record names no group.
    std::string group;
    // Whether using that ability spends it. Retail's double-strike capture
    // takes Rogue_Doublestrike_Stab off as Double Strike lands, a flag Stab
    // had left twenty seconds before; the two that name a duration (Stab's
    // and Thump's, 5) are the combo windows, and the Lacerate one, with none,
    // stays for the next.
    bool spent() const { return !duration.empty() || skill_ability == 0x5429e75c49fb1a77ULL; }
};

/// Trigger ability id -> the flags using it leaves on the caster.
inline std::map<uint64_t, std::vector<ComboFlag>> combo_flags(const EffectRecordCatalog& effects,
                                                              const AbilityCatalog& abilities) {
    std::map<uint64_t, std::vector<ComboFlag>> out;
    for (const auto& [name, record] : effects.all_effects()) {
        if (record.requirement.find("GetSkillPurchased") == std::string::npos) continue;
        const auto cut = name.rfind('_');
        const auto first = name.find('_');
        if (cut == std::string::npos || first == std::string::npos || first == cut) continue;
        const auto skill = name.substr(0, cut);                        // Rogue_Doublestrike
        const auto trigger = name.substr(0, first) + name.substr(cut);  // Rogue_Lacerate
        const auto* reader = abilities.find_by_name(skill);
        if (!reader) continue;
        const auto* ability = abilities.find_by_name(trigger);
        if (!ability) continue;
        out[ability->id].push_back({record.id, name, record.requirement, record.duration,
                                    record.infinite_duration, reader->id, record.stack.group});
    }
    return out;
}

/// The flags using `ability` spends, out of the table `combo_flags` made.
inline std::vector<ComboFlag> spent_by(const std::map<uint64_t, std::vector<ComboFlag>>& flags,
                                       uint64_t ability) {
    std::vector<ComboFlag> out;
    for (const auto& [trigger, left] : flags)
        for (const auto& flag : left)
            if (flag.skill_ability == ability && flag.spent()) out.push_back(flag);
    return out;
}

/// The flags `flag` pushes out when it goes on: the other members of its effect
/// group (`STACK_OverrideAlways`, so the newest replaces the rest -- the client's
/// stacking function protocol-ref, protocol notes). That is how
/// Double Strike comes to repeat the last Stab, Lacerate or Thump and not the
/// first one still standing: Stab, then Thump, leaves Thump alone.
inline std::vector<ComboFlag> displaced_by(const std::map<uint64_t, std::vector<ComboFlag>>& flags,
                                           const ComboFlag& flag) {
    std::vector<ComboFlag> out;
    if (flag.group.empty()) return out;
    for (const auto& [trigger, left] : flags)
        for (const auto& other : left)
            if (other.group == flag.group && other.effect_id != flag.effect_id) out.push_back(other);
    return out;
}

} // namespace aoc::abilities
