#pragma once
// How much threat a hit or a heal puts on a creature's hate map, and the
// GM readout of that map (docs/game/threat.md).
//
// Retail works a hit's threat out as one stat equation, `Threat`
// (design/stat-formulas.json, equation 0x5429e3bbf2fc0000), with three
// terms: Base x Multiplier + Additive. Its two formulas are
//
//   ThreatToTarget (0x5429e3bbf4b20001, design/stat-formulas.json L5160):
//     Base = Max(-hpDelta, 0)                 -- the health the hit took
//     Mult = 1.0 on a hit tagged `ability.weaponcombo`, else the
//            instigator's ThreatGeneration
//     Add  = 0
//   ThreatObserved (0x5429e3bd27f60000, design/stat-formulas.json L5136):
//     Base = Max(hpDelta, 0) * 0.3            -- 30 % of the health healed
//     Mult = the healer's ThreatGeneration
//     Add  = 0
//
// and a hit's own `InputTerms` (design/effect-records.json hits[].input_terms)
// bind one of those three terms with a merge rule. That is how Tank_Taunt_Hit
// adds 2 x MaxHealth to its Base, Tank_ShieldAssault sets its Multiplier to
// 3.0, and Tank_Grapple_Hit adds CharacterLevel x 100.
//
// Nothing here knows about the wire, the effect engine or the hate map: the
// caller evaluates each term's expression (`EffectEngine::threat_terms`) and
// hands the numbers in, so `test_threat_rules` runs it with no server.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world::threat {

/// The three terms of retail's `Threat` equation, by the term id a hit's
/// `InputTerms` binds (design/stat-formulas.json L5164-5185).
enum class Term { Base, Multiplier, Additive };
inline constexpr uint64_t kBaseTermId = 0x5429e3ef83680000ULL;
inline constexpr uint64_t kAdditiveTermId = 0x5429e3ef83680002ULL;
inline constexpr uint64_t kMultiplierTermId = 0x5429e3ef83680003ULL;

/// Which threat term `term_id` is, or none for any other term.
std::optional<Term> term_of(uint64_t term_id);

/// A bound term's `EMergeRuleOverride` (design/effect-records.json
/// hits[].input_terms[].merge).
enum class Merge { Default, Add, Multiply };

/// `EMergeRuleOverride::Merge_Add` and `::Merge_Multiply`; anything else,
/// `Merge_Default` included, is `Default`.
Merge merge_of(std::string_view text);

/// One of a hit's own threat terms, its expression already evaluated.
struct BoundTerm {
    Term term = Term::Base;
    Merge merge = Merge::Default;
    double value = 0;
};

/// 30 % of the health healed (ThreatObserved's Base,
/// design/stat-formulas.json L5141: `Max(hpDelta, 0.0) * 0.3`).
inline constexpr double kHealThreatFactor = 0.3;

/// The instigator's multiplier when its sheet carries no ThreatGeneration:
/// the stat's own `1 + rating / 1000` at rating 0 (docs/game/threat.md 1.2).
inline constexpr double kNoThreatGeneration = 1.0;

/// What a hit puts in the Threat column of the creature it struck:
/// Base x Multiplier + Additive, each term the formula's default unless
/// one of `terms` binds it. Negative only where a term makes it so
/// (Bard_Misdirection_Recursive, `whole_override`).
///
/// SERVER reading of the merge rules (not seen in retail code, evidence.md
/// section 1): `Merge_Default` replaces the formula's term, `Merge_Add` adds
/// to it, `Merge_Multiply` multiplies it. Several terms on one hit apply in
/// the order the record lists them.
double damage_threat(double health_taken, double threat_generation, bool weapon_combo,
                     const std::vector<BoundTerm>& terms = {});

/// What a heal puts on every creature fighting the healed player:
/// Max(healed, 0) x 0.3 x the healer's ThreatGeneration.
double heal_threat(double healed, double threat_generation);

/// A hit whose ThreatToTarget or ObservedThreat retail overrides whole
/// (`bOverrideDefaultThreatToTarget` / `bOverrideDefaultObservedThreat`,
/// archive extracted/design-data/AbilityHit.json -- not exported into this
/// repo's design/effect-records.json): the override's value, or none.
/// `magical_power` is the instigator's MagicalPower stat.
/// Pre-load threat overrides from an explicit design/effect-records.json path.
void load_threat_overrides(const std::filesystem::path& path);
/// Load threat overrides once if not already loaded.
void ensure_threat_overrides_loaded(const std::filesystem::path& path);

std::optional<double> whole_override(std::string_view hit_name, bool observed, double magical_power);

/// The instigator's ThreatGeneration as a multiplier: a value the sheet
/// does not carry, or one at or below zero, is `kNoThreatGeneration`.
double threat_generation_or_default(std::optional<double> sheet_value);

/// Whether a hit carries threat of its own, apart from the health it takes: a whole override
/// (`whole_override`) or an input term binding one of the ThreatToTarget terms (`term_of`). A hit that
/// takes nothing and carries none -- a stun, root, snare or fear that only applies its effect -- puts
/// no hate on a creature and does not start its fight. That is retail: DefaultThreatToTarget is
/// `Max(-hpDelta, 0) x ...` (archive extracted/design-data/StatFormulaType.json, ThreatToTarget), and
/// the creature's hit-received path (protocol-ref -> protocol-ref) skips a hit whose threat is within
/// 1e-8 of zero before it reaches TryAddHate (docs/game/combat-state.md).
template <class Hit>
bool carries_own_threat(const Hit& hit) {
    if (whole_override(hit.name, false, 0).has_value()) return true;
    for (const auto& term : hit.input_terms)
        if (term_of(term.term_id).has_value()) return true;
    return false;
}

/// One row of a creature's map, for `format_threat_table`.
struct ThreatRow {
    std::string name;         // the player's name, or key when unknown
    double threat = 0;        // the Threat column
    double damage = 0;        // the Damage column
    double healing = 0;       // the Healing column: what they healed on players it fights
    bool target = false;      // who it fights now
    double taunt_seconds = 0; // seconds of taunt lock left on this row, 0 for none
    /// What the map ranks this row on, when that is not the Threat column
    /// alone: threat + damage under the legacy rule (`HateEntry::rank`).
    /// Unset, the Threat column.
    std::optional<double> standing;
    double ranked() const { return standing.value_or(threat); }
};

/// The `!threat` readout of one creature: a header line, then one line per
/// row in rank order -- `#rank name threat dmg heal pct-of-top [*] [taunt Ns]`.
/// Rows are sorted here by what the map ranks on (`ThreatRow::ranked`),
/// highest first, name breaking ties; the percent is of the top's.
std::vector<std::string> format_threat_table(const std::string& creature, std::vector<ThreatRow> rows);

/// `!threat me` for one creature: where `me` stands on its map -- rank, the
/// count, what it ranks on and the gap to the top (or the lead over the
/// next, when it is the top). Empty when `me` is not on it.
std::string format_threat_standing(const std::string& creature, std::vector<ThreatRow> rows,
                                   const std::string& me);

}  // namespace aoc::world::threat
