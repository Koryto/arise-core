#pragma once
// What an effect does once it is on something (docs/abilities.md).
//
// A hit does two things. It deals damage -- which `DamageCatalog` covers --
// and it applies effects, which nothing covered, so
// `Mage_MagmaField_LingeringHitBurning` read as a hit that does nothing at
// all. It deals no damage: it is the entire burn half of Magma Field's own
// description, "applies $effect:Status_BurningStat$ at
// $hit:Mage_MagmaField_LingeringHitBurning$ power".
//
// `design generator` writes `design/effect-records.json` out of the
// design database:
//
//     effect -> its duration, stacking rule and tick timer
//            -> seven lists of hits, by the moment they fire
//            -> how a second application stacks (design generator)
//     hit    -> its application requirement and its stat modifiers
//     stat modifier -> which stat it moves, and the expression for how much
//
// `Status_BurningStat` reads as a one-second effect that does not tick at
// all: it deals its damage as it is applied, reduces itself, and recalculates
// when it expires. The damage is `burn / Max(burnd, 1.0)` in the target's own
// `Status_Burning` and `Status_BurningDur` -- an expression in the language
// `stats::StatSheet` already evaluates, so nothing here invents a number.
//
// A magnitude's number is in `terms`, never in `value`: nearly every
// magnitude in the game shares one `EvalFormula(...)` as its value, and the
// coefficient that tells `Mage_MagmaField_Dmg` from `Mage_Frostbolt_Dmg` is
// the term. Reading `value` and calling it the damage would make every
// ability in the game hit for the same amount.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// A record id as the design data's expressions write it -- in decimal,
/// inside `$#<type>:<id>$` -- read as the number it is, at compile time, so a
/// record can be spelled once, as the text a magnitude is searched for by,
/// and still be matched as a number (`EffectMagnitude::kDamageModFormulaId`).
constexpr uint64_t decimal_record_id(const char* digits) {
    uint64_t value = 0;
    for (; *digits >= '0' && *digits <= '9'; ++digits) value = value * 10 + static_cast<uint64_t>(*digits - '0');
    return value;
}

/// One effect a hit hangs on what it lands on, with the record's own
/// expressions for how many stacks and for how long. Both are usually empty,
/// which means the effect record decides.
struct AppliedEffect {
    std::string effect;
    uint64_t effect_id = 0;
    std::string stacks;
    std::string requirement;
    std::string duration;
};

/// A stat modifier: which stat it moves and the expression for how much.
struct EffectMagnitude {
    std::string name;
    uint64_t id = 0;
    std::string stat;                 // Health, Status_Burning, Status_BurningDur, ...
    std::string value;                // the shared formula; rarely the number
    std::vector<std::string> terms;   // where the number actually lives
    // The record id of each term, in the same order. `GetTerm` names a term
    // by id, and the same id carries a different number in every magnitude
    // that binds it -- 0x5429e5cb9fb50003 is 0.2 in
    // `Tank_IndomitableSpirit_MaxHP` and 3.0 in `Cleric_DefiantLight_Heal`
    // -- so the values alone cannot answer one. 350 magnitudes write an
    // expression that asks.
    std::vector<uint64_t> term_ids;

    /// The bindings a `GetTerm` in `value` needs, as id and expression.
    std::vector<std::pair<uint64_t, std::string>> bindings() const {
        std::vector<std::pair<uint64_t, std::string>> out;
        for (size_t at = 0; at < terms.size() && at < term_ids.size(); ++at)
            if (term_ids[at]) out.emplace_back(term_ids[at], terms[at]);
        return out;
    }
    // Whether the client draws a number for it -- `bShowFloatingText`, the
    // game's own answer, and a different question from "is this damage": the
    // burn's damage carries it, the stat moves that set the burn up do not.
    // True when the export does not say, which is what an export made before
    // the flag was read means.
    bool shows_text = true;

    /// The expression that decides the amount: the first term when there is
    /// one, and the value only when there is not.
    const std::string& amount() const { return terms.empty() ? value : terms.front(); }

    /// The two formulas whose magnitudes are coefficients rather than
    /// amounts. `DamageMod` and `HealingMod` end in native code the server
    /// cannot evaluate -- CalculateDamage(), GetHitInProgress() -- so a
    /// magnitude that names one is read as its Base term and scaled by the
    /// caster's power where it lands, the way every hit's damage already is.
    /// 955 magnitudes name DamageMod and 103 HealingMod; the rest are plain
    /// numbers or expressions the target answers (docs/abilities.md).
    /// These are the ids' only spellings: whoever needs one as a number
    /// reads it out of the text (`decimal_record_id`).
    static constexpr const char* kDamageModFormula = "6064629862506364928";
    static constexpr const char* kHealingModFormula = "6064629247910805510";
    /// The third of them. `BurnFormula` is written exactly like `DamageMod`
    /// -- the same GlobalMod, Base, BaseAdd chain ending in native code --
    /// and 16 magnitudes name it: every burn in the game, the Mage's
    /// Prismatic Beam and Magma Field among them. It is not scaled by the
    /// caster's power the way damage and healing are; it is a number of
    /// stacks, and the number is the first term.
    static constexpr const char* kBurnFormula = "6064631359490035967";
    /// DamageMod's formula record as a number, and its `Base` term: the one
    /// `GetTerm` in the DamageMod equation that a magnitude's own number is
    /// bound to, `const Base = GetTerm($#6137747221710071900:6064631035951644675$)`
    /// in equation_id 0x5429e4ba694c0001 (design/stat-equations.json). The
    /// one reader of a DamageMod coefficient matches these
    /// (`abilities/damage_mod_coefficient.h`, used by both
    /// `NpcAttackCatalog::coefficient_of` and
    /// `EffectEngine::damage_coefficient`).
    static constexpr uint64_t kDamageModFormulaId = decimal_record_id(kDamageModFormula);
    /// HealingMod's formula record as a number, read the same way
    /// (`EffectEngine::heal_coefficient`). Its own equation binds the same
    /// term id as `Base` under a different name, `BV`:
    /// `const BV = GetTerm($#6137747221710071900:6064631035951644675$)` in
    /// equation_id 0x5429e42b78080009 (design/stat-equations.json:952-953)
    /// -- `kBaseTerm` below is both.
    static constexpr uint64_t kHealingModFormulaId = decimal_record_id(kHealingModFormula);
    static constexpr uint64_t kBaseTerm = 0x5429e5cb9fb50003ULL;
    /// The term both formulas add on top of what the caster's power scales:
    /// HealingMod's `BVAdd` and DamageMod's `BaseAdd`, one record under two
    /// names -- `const BVAdd = GetTerm($#6137747221710071900:6064631210309517324$)`
    /// in equation_id 0x5429e42b78080009 (design/stat-equations.json:953) and
    /// `const BaseAdd = GetTerm($#6137747221710071900:6064631210309517324$)`
    /// in equation_id 0x5429e4ba694c0001 (design/stat-equations.json:798).
    /// 6064631210309517324 is 0x5429e5f4383f000c.
    static constexpr uint64_t kBaseAddTerm = 0x5429e5f4383f000cULL;
    /// The term the formulas read as `max`: `const max =
    /// GetTerm($#6137747221710071900:6064631120485482497$)`, beside the `min`
    /// of 6064631120485154816 (0x5429e5df4e4c0000), in
    /// `Bard_Misc_Gambit_Solace` (design/ability-effects.json:430) and
    /// `Mage_Lightning_Dmg` (`DamageCatalog::charged_range`,
    /// abilities/damage_catalog.h:125-136). A slot each record fills with its
    /// own number, left unnamed by the data (`"name": null`,
    /// design/ability-damage.json:1155). Both Hymn mana gains,
    /// `Bard_Song_Hymn_ManaGain_AOE` and `_ST`, carry it as their second term
    /// beside `kBaseAddTerm` (design/effect-records.json:96744-96747 and
    /// :98771-98774); their trigger reads it as `add + max * magic`, `magic`
    /// the caster's MagicalPower (design/ability-damage.json:1146 and :1164;
    /// design/stat-definitions.json:25970-25971). `EffectEngine::amount_of`
    /// folds it into those two as a share of the target's MaxMana instead
    /// (develop's 19900886e): this constant names the id and does not decide
    /// between the two readings. 6064631120485482497 is 0x5429e5df4e510001.
    static constexpr uint64_t kMaxTerm = 0x5429e5df4e510001ULL;
    bool damages() const { return value.find(kDamageModFormula) != std::string::npos; }
    bool heals() const { return value.find(kHealingModFormula) != std::string::npos; }
    /// Whether the one term it binds is `kBaseAddTerm`, so that `kBaseTerm`
    /// (`BV`) is left unbound: an additive amount, not a power coefficient.
    /// An omitted `BV` is not a zero but the formula's default of one, which
    /// `EffectEngine::restore_heal` puts on top of the number
    /// `EffectEngine::flat_health` reads.
    bool binds_only_base_add() const {
        const auto bound = bindings();
        return bound.size() == 1 && bound.front().first == kBaseAddTerm;
    }
    /// Whether the value is one of the three formulas that end in native
    /// code, which makes the first term the number and the value unreadable.
    bool native_value() const { return scaled() || value.find(kBurnFormula) != std::string::npos; }
    /// Whether the amount is written as a share of the hit that triggered
    /// it. Outside the reaction it was written for there is no such hit, and
    /// reading the expression anyway would answer nothing where the term
    /// alone at least answers something.
    bool reads_hit_event() const {
        return value.find("GetHitEvent()") != std::string::npos
            || value.find("GetHitInProgress()") != std::string::npos;
    }
    /// Whether the amount is a coefficient for the caster's power, of
    /// whatever stat it moves: Health for a heal, `TempHealth` for the
    /// Mage's Shell, Mana for a plant's pollen.
    bool scaled() const { return damages() || heals(); }
};

/// A hit this hit fires in turn, and the targeting record that says where.
///
/// `FAbilityHitRecordBase::RecursiveHit`. The origin of the targeting is the
/// actor the hit struck, not the caster: `Mage_LightningStrike_Hit` recurses
/// into `Mage_LightningStrike_Hit_Recurse` on `Default_Recursive` -- the
/// struck target itself, where its requirement (the amplified passive and a
/// full charge) is asked -- and that recurses into `_RecurseDmg` on
/// `Mage_LightningStrike_AOE`, a 500 cm sphere around the target, with
/// `GetSource() != GetTarget()` keeping the target out of its own spread.
/// `Mage_ChainLightning_Hit` recurses into itself on a 1250 cm sphere, which
/// is the chain.
struct RecursiveHit {
    std::string hit;
    uint64_t hit_id = 0;
    std::string targeting;
    uint64_t targeting_id = 0;
};

/// How many a hit may strike, each an expression and empty where the
/// record's flag is off: `MaxTargetsPerHit` per firing, `MaxHitsPerTarget`
/// per target per use, `MaxHitsGlobally` per use. `Mage_ChainLightning_Hit`
/// reads 1, 1 and 6 -- one target per jump, each once, six landings in all
/// -- which is what makes a chain a chain rather than a flood.
struct HitCaps {
    std::string max_targets, max_per_target, max_global;
    bool any() const { return !max_targets.empty() || !max_per_target.empty() || !max_global.empty(); }
};

/// `FApplyToSelfEffect`: one entry of `EffectsAppliedToSelf`, what a landed
/// hit puts on its own caster rather than on what it struck -- Doublestrike's
/// whole mechanism, which reaches the rogue only this way
/// (design generator). `behavior` is
/// `EApplyOnHitBehavior::ApplyIfHit` or `::ApplyForEachHit`; only the first is
/// read anywhere in this server (docs/open-defects.md). `max_applications` is
/// `MaxNumApplications`, zero meaning the record does not cap it.
struct SelfAppliedEffect {
    std::string behavior;
    std::string effect;
    uint64_t effect_id = 0;
    std::string stacks;
    int max_applications = 0;
};

/// One binding of `FAbilityHitRecordBase::InputTerms`: what `GetTerm` reads
/// when nothing that applies the effect opens a formula scope of its own
/// around it. `Ranger_MarkOfTheBear`'s duration is a bare
/// `GetTerm($#...:RangerMark$)`, and the client answers it not from a
/// formula but from here -- the hit binds it once, against whatever it
/// struck, before its own effects go on (`EffectEngine::bind_hit_terms`,
/// docs/open-defects.md "`Ranger_MarkOfTheBear` never expires"). Exported by
/// `design generator`, which also carries `term` (the term
/// record's own name, for reading a dump rather than for code),
/// `keep_beyond_scope` (bKeepBeyondScope) and `merge` (MergeRuleOverride) in
/// `design/effect-records.json`. `merge` is read for the threat terms only
/// (world/threat_rules.h, docs/game/threat.md). `keep_beyond_scope` is:
/// a term bound with it reaches the hits this one fires in turn, which land
/// through a fresh chain of their own (`EffectEngine::terms_kept_beyond`,
/// `GameServer::walk_recursion`). `Bard_Misc_Gambit_Target` binds
/// `Bard_Gambit` that way so its recursive hit `Bard_Misc_Gambit_Self` can
/// ask `GetTerm(Bard_Gambit) < 0.0` of the Bard; without it `term_of` threw,
/// the requirement failed, and `Bard_Misc_Gambit_Solace` never went on the
/// Bard (docs/open-defects.md).
struct HitInputTerm {
    uint64_t term_id = 0;             // what `GetTerm` names it by
    std::string value;                // the expression this hit binds it to
    bool optional = false;            // bOptional: skipped when `filter` fails
    std::string filter;               // evaluated only when `optional`
    bool keep_beyond_scope = false;   // bKeepBeyondScope: its recursive hits read it too
    std::string merge;                // MergeRuleOverride, e.g. "EMergeRuleOverride::Merge_Add"
};

/// `FAbilityHitRecordBase::ProgressModifierIds`: a `FProgressDisruptionRecord`
/// the hit applies to the running cast of whom it lands on
/// (design generator). `DisruptionTrigger` says whether
/// it applies, `DisruptionSeconds` how far the cast's progress moves --
/// negative is sooner, and `Generic_CompleteCast`'s `-999` completes it.
/// Two hits in the game carry one: `Cleric_DivineInfusion` (that record,
/// trigger `true`) and `Mage_Blink_Accelerative` (its own record, behind the
/// Accelerative effect on the instigator).
struct ProgressModifier {
    std::string record;     // the progress-disruption record's name, for the log
    uint64_t id = 0;
    std::string trigger;    // DisruptionTrigger, an expression
    std::string seconds;    // DisruptionSeconds, an expression
};

/// Native FAbilityHitRecordBase miss/block/critical switches. ForceRoll
/// permits a roll; its selected rate still decides the outcome.
struct HitRollRules {
    bool force_roll = false;
    bool force_cant = false;
    bool override_default_rate = false;
    std::string rate;
    bool uses_item_tags = false; // CheckForDamageTag also asks the item when set.
};
using HitCriticalRules = HitRollRules;

/// A hit an effect fires, which is the same kind of record a montage fires.
struct EffectHit {
    std::string name;
    uint64_t id = 0;
    std::string requirement;               // ApplicationRequirements
    HitCaps caps;
    // Absent means the packed fields were not read; explicit false switches
    // and an empty rate are valid native defaults, not missing metadata.
    std::optional<HitCriticalRules> critical;
    std::optional<HitRollRules> miss;
    std::optional<HitRollRules> block;
    std::vector<std::string> stat_mods;    // magnitude names
    std::vector<AppliedEffect> effects;    // what it applies in turn
    std::vector<RecursiveHit> recursive;   // what it fires in turn, and where
    // `ProjectilesToSpawn`/`ProjectilesToFire`: the projectile records the
    // hit launches (design generator). 65 hits carry one;
    // `Bard_Misc_Discordance_Bounce1` launches the bounce, `_Bounce2` the next.
    std::vector<uint64_t> projectiles;
    // `EventTags`: what a reaction's trigger asks of the hit
    // (`HitHasTag(GetHitEvent(), "ComboStep.End")`, design generator).
    std::vector<std::string> tags;
    // `EffectsToRemoveIds`: the effects the hit takes off the struck, at
    // most `max_removed` of them (zero: all), those the filter lets through.
    // Elemental Empowerment's element stands alone because Mage_EE_Fire's
    // apply hits remove the other three this way; 295 hits remove something.
    std::vector<std::string> removes;
    int max_removed = 0;
    std::string removal_filter;
    // `bRemoveAsDispel` (+0x330, client type layout): the
    // removal is a dispel and leaves what is not `dispellable`
    // (`EffectEngine::visit_hit_removals`). 28 hits carry it.
    bool remove_as_dispel = false;
    // `ModifyEffectsIds`: the modify-effect records it fires on the struck,
    // after what it applies (`EffectRecordCatalog::modify`). 14 hits carry
    // one; `Mage_ThermalEquilibrium`, fired when a Mage's frozen target
    // was burning, is the one a Mage meets.
    std::vector<std::string> modifies;
    // `ApplicableTargets`, an EAffectedTarget mask -- Self 1, Enemy 2, Ally
    // 4, Party 8 -- read for every hit (design generator), where
    // design/ability-damage.json has it only for a hit that deals damage. An
    // extra key a notify fires may move no stat and still be the caster's
    // (`Bard_AddResonance`, Self) or the struck enemy's (`Rogue_Thump_Dazed`,
    // Enemy). Zero is for nobody: `Mage_Hoarfrost_Spawn`.
    uint8_t targets = 0;
    // `EffectsAppliedToSelf`: what the hit puts on its own caster once it has
    // landed, after `ApplyEffects` and `ModifyEffectsIds`. Empty for nearly
    // every hit; Doublestrike's five carry one each.
    std::vector<SelfAppliedEffect> self_effects;
    // `InputTerms`: bound once, before `effects` go on
    // (`EffectEngine::bind_hit_terms`). Empty for all but 55 of the table's
    // hits; the three Ranger marks each carry one, `RangerMark`.
    std::vector<HitInputTerm> input_terms;
    // `ProgressModifierIds`: what the hit does to the struck's running cast
    // (`ProgressModifier`). Divine Infusion's own hit carries nothing else.
    std::vector<ProgressModifier> progress_modifiers;
    // `ModifyCooldownsIds`: the modify-cooldown records it applies to the
    // cooldowns of whom it lands on, by name (`EffectRecordCatalog::
    // modify_cooldown`, design generator). 51 hits carry
    // one; `Summoner_Hex_Reset` (Hex's detonation) and `Summoner_Hex_KillReset`
    // (the mark's Lethal reaction) carry nothing else that does anything.
    std::vector<std::string> modify_cooldowns;
    // `bAppliesImpulse` and its fields (FAbilityHitRecordBase +0x680..+0x8A0,
    // design generator): the hit's own knockback, on 19 hits --
    // Get Off The Stage's 1000 at 35 degrees among them. `magnitude` and
    // `angle` are expressions (angle in degrees up from the ground plane),
    // `direction` the local [x, y] in the origin's orientation.
    struct Impulse {
        std::string magnitude;
        std::string angle;
        double direction_x = 1.0, direction_y = 0.0;
        bool velocity_change = false;
        std::string origin_location;     // Instigator, Target, Owner, ...
        std::string origin_orientation;  // Instigator, Target, TargetToOrigin, InstigatorToOrigin, ...
        std::string rotation;            // ImpulseRotationBehavior
    };
    std::optional<Impulse> impulse;
    // ResurrectId is separate from effects; an otherwise empty hit can revive.
    std::string resurrect;
    uint64_t resurrect_id = 0;
    // FAbilityHitRecordBase +0x52/+0x53 (SDK structs.hpp:24188):
    // EApplicableTargetType PC1/NPC2/Vehicle4 and LifeState Alive1/Dead2.
    // Missing metadata is unknown; a native zero mask is unrestricted.
    std::optional<uint8_t> applicable_types;
    std::optional<uint8_t> life_states;
    // Derived from a complete native record read, currently reviewed only
    // for Sword Slash1..3. Missing does not mean unexported stages are empty.
    std::optional<bool> native_nonstat_stages_empty;
    // Complete reviewed one-app CC shape; absent remains unknown.
    std::optional<bool> native_nc_only_application;
    // Complete Reflect stat-only shape, including its one constant input
    // term. Missing metadata cannot authorize the native player transaction.
    std::optional<bool> native_reflect_stat_only;
    // FAbilityHitRecordBase (`t2`) threat-sharing switches exported by
    // design generator: bShareThreats, bShareThreatValues, bCopyHate.
    bool share_threats = false;
    bool share_threat_values = false;
    bool copy_hate = false;
    bool shares_threat() const { return share_threats || share_threat_values || copy_hate; }
};

// FResurrectRecordBase (SDK structs.hpp:42441): prompt policy and the
// fractions of the target's maximum pools restored when it accepts.
struct EffectResurrect {
    std::string name;
    uint64_t id = 0;
    bool prompt = false;
    std::string health_ratio;
    std::string mana_ratio;
    std::string stamina_ratio;
};

// CL439850 GameStatProfile ExperienceDebt/ExperienceDebtCap and
// HealingMod's XDamp term. See docs/cleric-fixes.md.
struct ExperienceDebtProfile {
    double base_ratio = 0;
    double non_corrupt_threshold = 0;
    double combatant_multiplier = 0;
    double dampening_rate = 0;
    uint64_t corruption_tier_stat = 0;
    uint64_t corruption_multiplier_curve = 0;
    uint64_t debt_multiplier_stat = 0;
};

/// `FModifyCooldownRecord` (client type layout
/// 24864-24872): a change to the cooldown of an ability the struck already
/// has running, rather than to an effect. `abilities` is
/// `TargetCooldownAbility`, each an expression naming an ability -- a
/// `$#1841048597116038327:<id>$` reference, `GetAbilityRecordByName("...")`,
/// or something only a use can answer (`GetConsumedAbility()`);
/// `delta_seconds` moves its clock (negative is sooner:
/// `-GetInitialAbilityCooldown(<ability>)`, Hex's, is the whole cooldown
/// back); `delta_charges`, `should_trigger` (`ShouldTriggerCooldown`) and
/// `use_ability_cost` (`bUseAbilityCost`) as the record writes them, empty
/// or false where it writes nothing.
struct ModifyCooldown {
    std::string name;
    uint64_t id = 0;
    std::vector<std::string> abilities;
    bool use_ability_cost = false;
    std::string delta_seconds;
    std::string delta_charges;
    std::string should_trigger;

    /// One `TargetCooldownAbility` entry as far as it can be read without a
    /// use: the ability's record id when the entry is a reference to one, its
    /// name when it is `GetAbilityRecordByName("<name>")`, neither when it is
    /// any other expression (an ability only the use knows, or `"*"`).
    struct Target {
        uint64_t id = 0;
        std::string name;
    };
    static Target target_of(const std::string& expression) {
        static constexpr std::string_view kReference = "$#1841048597116038327:";
        static constexpr std::string_view kByName = "GetAbilityRecordByName(\"";
        Target out;
        if (expression.size() > kReference.size() + 1 && expression.rfind(kReference, 0) == 0
            && expression.back() == '$') {
            // `from_chars`, not `stoull`: digits past UINT64_MAX are no
            // ability, not an exception thrown from inside a hit's landing.
            const auto digits = std::string_view(expression).substr(kReference.size(),
                                                                    expression.size() - kReference.size() - 1);
            uint64_t id = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
            if (error == std::errc{} && end == digits.data() + digits.size()) out.id = id;
            return out;
        }
        if (expression.size() > kByName.size() + 2 && expression.rfind(kByName, 0) == 0
            && expression.compare(expression.size() - 2, 2, "\")") == 0) {
            auto name = expression.substr(kByName.size(), expression.size() - kByName.size() - 2);
            if (!name.empty() && name.find_first_of("\"*") == std::string::npos) out.name = std::move(name);
        }
        return out;
    }
};

/// `FModifyEffectRecord`: a change to effects already standing, rather than
/// a new one. Each target is an expression naming an effect record
/// (`GetEffectRecordByName("Status_Conflagrating")` or a `$#type:id$`
/// reference); `DeltaSeconds` moves each matching instance's remaining time
/// and `DeltaStacks` the record's stack count. What the client's own code
/// does with them (protocol-ref) is in docs/abilities.md, "Stacking".
struct ModifyEffect {
    std::string name;
    uint64_t id = 0;
    std::vector<std::string> targets;
    std::string delta_seconds;   // empty: the time is left alone
    std::string delta_stacks;    // empty: the stacks are left alone
};

/// How a second application of an effect lands on the first: the block of
/// `FEffectRecordBase` read off the `EEffectStackingType::` anchor
/// (design generator), or the same block of the effect group
/// the record names -- the client's readers (protocol-ref)
/// return the group's field whenever there is a group, and the effect's own
/// only when there is not.
///
/// Strings, as the records write them; `EffectEngine` reads them as rules.
/// The block's `collate_in_ui` is exported and not loaded: the client
/// collates a record's stacks into one icon from its own copy of the record.
struct EffectStacking {
    std::string rule;             // EEffectStackingType::STACK_...
    std::string refresh;          // EEffectStackDurationType::STACK_...
    bool compare_source = false;  // bCompareSourceWhenStacking: one per instigator
    int global_limit = 0;         // GlobalStackLimit; zero or less is none
    std::string in_place_limit;   // InPlaceStackLimit, an expression
    std::string extension;        // ExtensionAmount, an expression
    double extended_maximum = 0;  // ExtendedMaximum, seconds
    std::string group;            // the group it came from; empty for the record's own
    bool limit_stacks_from_instigator = false;
    int instigator_stack_limit = 0;
};

// FEffectRecordBase +0x1A0/+0x1A8/+0x1F8; SDK
// client type layout. Absence is unread metadata.
struct EffectApplicationRollRules {
    std::string immune;
    bool override_default_rate = false;
    std::string resist_rate;
};

// FResistanceRecordBase +0x40/+0x90, reached through the standing effect's
// ResistancesIds. Their filter is about the INCOMING effect record.
struct EffectResistanceRule {
    uint64_t id = 0;
    std::string name;
    std::string effect_filter;
    std::string proc_rate;
};

// FFragileEffectDefRecordBase, client type layout.
// Covers immediate FRAGILITY_Proc rules on AbilityEvents::Consume and HitEvents::OwnerHits.
struct EffectProcFragility {
    uint64_t id = 0;
    std::string name;
    std::string should_break_effect_immediately;
    bool on_owner_hits = false;
};

// FFragileEffectDefRecordBase (FRAGILITY_Proc with HitEvents OwnerIsHit bit):
// exported directly from CacheDB FragilityDefinitionsIds.
struct EffectHitFragility {
    uint64_t id = 0;
    std::string name;
    std::string should_break_immediately;
    std::string should_accumulate;
    std::string break_threshold;
    std::string accumulation_rate;
};

/// An effect record, and the seven moments it can act at.
struct EffectRecord {
    uint64_t id = 0;
    std::string name;
    std::string duration;      // an expression; empty means the record has none
    // `bInfiniteDuration`: the record stands until something takes it off,
    // whatever `duration` says. What tells a passive the skill tree grants
    // for good (Fighter_Passive_Momentum) from an effect the skill applies
    // for a moment (Mage_Passive_Fireball, "1"; design generator).
    bool infinite_duration = false;
    // `FEffectRecordBase::bSetUnkillable` (design generator):
    // while it stands, its bearer's Health cannot go below 1 -- Health's own
    // `value_min` is `IsUnkillable(GetInstigator())`, the stats component's
    // `UnkillableStacks` (design/stat-definitions.json; protocol notes).
    // Five records set it; `Cleric_DefiantLight_Unkillable` is the one a
    // player carries (`EffectEngine::unkillable`).
    bool set_unkillable = false;
    // SDK FEffectRecordBase +0x111. Native UpdateHasPVPOptInProtection
    // (146141560) counts standing effects that carry this exact flag.
    bool grants_pvp_opt_in_protection = false;
    // `FEffectRecordBase::bPersistsThroughDeath` (0x2f8, client type layout).
    // `UAoCStatsComponent::OnDeathInternal` (protocol-ref, protocol notes)
    // removes every active effect whose record has this flag false and keeps those with true.
    bool persists_through_death = false;
    // `FEffectRecordBase::bPersistsRelog` (0x2f9, client type layout; design generator):
    // 244 records, every meal, drink, elixir and scroll among them. Retail keeps such an effect in the character's
    // `FCharacterData::Effects` (`FPersistedEffect`, :23454) over a logout; this server parks it when the character leaves
    // and puts it back at the next login (world/parked_effects.h, docs/persistence.md "Effects across a relog").
    bool persists_relog = false;
    std::string stacking;      // EEffectStackingType::..., the record's own
    // How it stacks, resolved: the record's own block, or its group's when it
    // names one. `stacking` above stays the record's own rule.
    EffectStacking stack;
    std::string category;      // EEffectCategory::...
    // `FEffectRecordBase::ApplicationRequirements`: what has to hold for it
    // to go on at all. `Status_BurningStat` carries
    // `GetStat(GetTarget(), Status_Burning) > 0`, and that is the only thing
    // between a burn that puts itself back on every second and one that never
    // stops -- its own expiry hit re-applies it.
    std::string requirement;
    // Its gameplay tags: `Debuff.Chilled`, `CrowdControlConstraint.Movement`,
    // `Element.Magical` -- what `EffectHasTag(GetEffect(), ...)` in a
    // disable's duration asks about.
    std::vector<std::string> tags;
    std::optional<EffectApplicationRollRules> application_roll;
    // `FEffectRecordBase::CrowdControlId` (+0x5A8, design generator):
    // which row of `CrowdControlRecordCatalog` (design/crowd-control-records.json)
    // says what this effect locks or snares with, when it does either. Zero
    // for the 2650-odd effects that name none, which includes every stun
    // and trip this table found no capture or decoded record for
    // (docs/abilities.md, "What makes a tripped creature fall").
    uint64_t crowd_control_id = 0;
    // `FEffectRecordBase::EffectFXId` (design generator): non-zero when the effect
    // carries a client-side Niagara/visual EffectFX record (e.g. `CyclopsShaman_TreeActivation_VFX`
    // 0x5429e464e3b304b4), even if `category` is `EFFECT_Hidden`.
    uint64_t effect_fx_id = 0;
    double tick_timer = 0;     // seconds; zero means it does not tick
    bool ignore_initial_tick = false;
    // FEffectRecordBase::bRecalculateHitOnTick (+0x4E0, SDK :25856).
    bool recalculate_on_tick = false;
    std::vector<std::string> pre_apply, apply, tick, consume, remove, expire, end;
    std::vector<std::string> stat_mods;

    std::vector<EffectProcFragility> proc_fragilities;
    std::vector<EffectHitFragility> hit_fragilities;

    // Missing is unread metadata; an explicit empty array is known none.
    // Read by the effect application roll (effect_application.cpp, EffectEngine).
    std::optional<std::vector<EffectResistanceRule>> resistances;
    // FEffectRecordBase::bDispellable (+0xC8, SDK structs.hpp:25811).
    // Missing remains unknown for old exports; pet AI requires explicit true.
    std::optional<bool> dispellable;

    /// Whether a player ever sees it. 1366 of the table are hidden, and
    /// `Status_BurningStat` is one: the burn a field applies is a one-second
    /// worker the game goes out of its way not to show. What a player reads
    /// as "Burning" is `Status_BurningAura`, which that worker's own hit
    /// applies in turn.
    ///
    /// An effect with no category is not hidden. A record that says nothing
    /// must not take something off the screen.
    bool hidden() const { return category.find("EFFECT_Hidden") != std::string::npos; }

    /// Whether the effect carries a visual EffectFX record on the client, even when hidden from buff UI.
    bool has_fx() const { return effect_fx_id != 0; }

    /// Whether the effect acts on its own clock rather than only when
    /// applied. `Status_BurningStat` does not: its timer is zero and its
    /// hits are all on `apply`, which is why it lasts one second and is put
    /// back on by whatever applied it.
    bool ticks() const { return tick_timer > 0 && !tick.empty(); }

    /// A hidden `...Tracker` is a timer, not a toggle: it carries
    /// `infinite_duration` beside a real countdown (`Weapon_Passive_Concussion_Tracker`
    /// "5 * ProcDuration", `Weapon_Passive_Heartseeker_Tracker` "5"), and the proc reads
    /// the window that countdown makes.
    bool counts_down() const {
        constexpr std::string_view kSuffix = "Tracker";
        return infinite_duration && hidden() && name.size() > kSuffix.size()
               && name.compare(name.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0;
    }

    /// Whether the record stands until its group pushes it out, whatever
    /// duration sits beside `infinite_duration`: an infinite record in a
    /// group that keeps a bounded number and drops the oldest
    /// (`STACK_OverrideOldest`, `GlobalStackLimit` > 0). Only `Bard_Notes`
    /// is shaped so -- Tragedy, Mystery, Comedy, each "60" beside the flag,
    /// limit 3 (design/effect-records.json "effect_groups"). All six Stories
    /// share one 30 s cooldown (`shared_cooldown_tag` Bard_Story,
    /// design/ability-definitions.json), so notes that ran out at 60 s could
    /// never reach the three every Saga asks for (Bard round 2, 13:23-13:26:
    /// never more than two). The other four groups whose records carry both
    /// are `STACK_OverrideAlways` and keep the engine's reading, where a
    /// computed duration wins (docs/open-defects.md, `Cleric_DivineFocus`).
    bool stands_until_pushed_out() const {
        return infinite_duration && !stack.group.empty() && stack.global_limit > 0
               && stack.rule == "EEffectStackingType::STACK_OverrideOldest";
    }
};

/// Whether a hit fired on one actor sends its recursive `next` back to that
/// same actor: both for Self (`ApplicableTargets` bit 1), neither for an Enemy
/// (bit 2). Everything `EffectEngine` fires is fired on one actor, so a Self
/// hit's actor is its caster, and a Self recursion from it lands back there --
/// the Party half of a Music's `_Recurse_AoE` would need a party. A Bard
/// Music's hidden `_Self` ticks every 2 s into `_Self_Tick` (Self), whose only
/// job is to recurse into `_Self_Recurse_AoE` (Self + Party), the hit that puts
/// the 2.5 s music buff back on. 13 links in the records
/// (test_music_self_tick.cpp pins them): the five Musics, `Bard_Glee`'s tick
/// FX, and fishing and an unused event this server never puts on. No
/// damage-over-time or heal-over-time is one.
inline bool fires_back_on_self(const EffectHit& fired, const EffectHit& next) {
    constexpr uint8_t kSelf = 1, kEnemy = 2;
    return (fired.targets & kSelf) && !(fired.targets & kEnemy) && (next.targets & kSelf)
           && !(next.targets & kEnemy);
}

/// Whether a Self hit's recursive `next` is for the caster's party and not for
/// the caster: Party (bit 8), neither Self nor Enemy. A weapon proc's party
/// buff: `Weapon_Proc_Unstoppable` puts `_Unstoppable_2` on the wielder itself
/// and recurses into `_Unstoppable_Aura` (Party) through `Weapon_Proc_Aura`,
/// 500 cm all round (design/effect-records.json, design/ability-targeting.json);
/// Bullseye's `_BuffHit_Apply` -> `_Group` and Swordmaster's Swiftness ->
/// `_Aura` are the same shape. `fires_back_on_self` refuses these, so the
/// aura landed on nobody.
inline bool relays_to_party(const EffectHit& fired, const EffectHit& next) {
    constexpr uint8_t kSelf = 1, kEnemy = 2, kParty = 8;
    return (fired.targets & kSelf) && !(fired.targets & kEnemy) && (next.targets & kParty)
           && !(next.targets & (kSelf | kEnemy));
}

/// Whether a hit for the enemy alone, fired by a standing effect on the actor
/// it struck, fires its recursive `next` on that same actor: a
/// `Default_Recursive` link -- no volume, the struck target itself
/// (design/ability-targeting.json; `GameServer::walk_recursion` reads it the
/// same way for an ability's own landing) -- into a hit for the enemy alone.
/// `Rogue_ShadowCascade_Pop`, the mark's `end`, recurses this way into
/// `_Pop_Recurse`, the hit that bleeds; `Summoner_Shear_Dispel`, Shear's tick,
/// into `_Enervating_Enemy`. Those two are every such link an effect's list
/// reaches in this export (test_effect_engine.cpp pins them). A link that
/// names an area, or `Target_Instigator`, or `General_SingleTarget`, is not
/// this shape and is left alone: the engine has no world to search an area
/// in, and the other two name somebody else.
inline bool recurses_on_struck(const EffectHit& fired, const EffectHit& next, std::string_view targeting) {
    constexpr uint8_t kSelf = 1, kEnemy = 2;
    return (fired.targets & kEnemy) && !(fired.targets & kSelf) && targeting == "Default_Recursive"
           && (next.targets & kEnemy) && !(next.targets & kSelf);
}

/// Whether a hit for the enemy alone, fired by a standing effect, fires its
/// recursive `next` back on the effect's instigator: a `Default_Self` link
/// into a hit for Self alone, as `GameServer::walk_recursion` lands one on the
/// caster for an ability's landing and `EffectEngine::react` for a
/// reaction's. `Summoner_SpiritShred_Damage`, Spirit Shred's tick, recurses
/// this way into `Summoner_EssenceGen_1` (+1 `Summoner_Essence`), and
/// `Summoner_Hex_Detonate`, the mark's `end`, into `Summoner_Hex_Reset`: every
/// such link an effect's list reaches in this export (test_effect_engine.cpp).
/// `Fighter_Rupture_MoveTick`'s `Default_Self` link names a hit for the enemy
/// and is not this shape. A `Target_Instigator` link names the instigator
/// outright, whatever its hit is for: the Ranger marks' `_Expire` into their
/// `_Return_Hit` (Self+Enemy), which hands the Hunt back empowered, are the
/// three such links from a hit for the enemy alone (#634).
inline bool recurses_onto_instigator(const EffectHit& fired, const EffectHit& next, std::string_view targeting) {
    constexpr uint8_t kSelf = 1, kEnemy = 2;
    if (!(fired.targets & kEnemy) || (fired.targets & kSelf)) return false;
    if (targeting == "Target_Instigator") return true;
    return targeting == "Default_Self" && (next.targets & kSelf) && !(next.targets & kEnemy);
}

inline std::string lowercase(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

class EffectRecordCatalog {
public:
    EffectRecordCatalog() = default;
    EffectRecordCatalog(const EffectRecordCatalog& other);
    EffectRecordCatalog& operator=(const EffectRecordCatalog& other);
    EffectRecordCatalog(EffectRecordCatalog&& other) noexcept;
    EffectRecordCatalog& operator=(EffectRecordCatalog&& other) noexcept;

    /// Reads the export; a missing file leaves the catalog empty, which means
    /// a hit's effects are known but nothing is known about them, and the
    /// server applies none of them.
    static EffectRecordCatalog load(const std::filesystem::path& path);

    /// The terms `ability-damage.json` binds for a magnitude of the same id.
    ///
    /// A magnitude and a damage record are one record read twice. The effect
    /// export keeps the expression and the damage export keeps the terms
    /// that expression asks for, so a magnitude whose number lives entirely
    /// in a term reaches `GetTerm` with nothing bound: the call throws and
    /// the whole modifier is dropped without a word. Two of the Bard's songs
    /// are written that way -- `Bard_Music_Menacing` is one term and that
    /// term is the whole DamageMult the Menacing song grants,
    /// `Bard_Music_Pensive` is two and they are its whole mana return -- and
    /// so is the longbow's third combo hit.
    ///
    /// Only a term the expression actually reads and does not itself bind is
    /// taken. A damage record has terms for eight magnitudes that bind none,
    /// but five of those eight do not ask for one: adopting there would move
    /// `amount()` off the value and change a number that already reads, for
    /// no gain. Three magnitudes bind a term the damage record binds
    /// differently, and which of the two is right is not a question this
    /// join should answer either.
    ///
    /// Returns how many magnitudes gained a term.
    size_t adopt_damage_terms(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        const auto identifier = [](const nlohmann::json& object, const char* key) -> uint64_t {
            const auto text = object.value(key, std::string{});
            return text.empty() ? 0 : std::stoull(text, nullptr, 0);
        };
        // Named, not `document.value(...)` in the loop: that returns a
        // temporary the range-for owns only for the length of the loop, and
        // the map below outlives it.
        const auto& records = document["records"];
        if (!records.is_array()) return 0;
        std::map<uint64_t, const nlohmann::json*> bound;
        for (const auto& row : records)
            if (row.contains("terms")) bound[identifier(row, "damage_id")] = &row;
        size_t adopted = 0;
        for (auto& [name, magnitude] : magnitudes_) {
            const auto found = bound.find(magnitude.id);
            if (!magnitude.id || found == bound.end()) continue;
            auto asked = terms_read(magnitude.value);
            if (asked.empty() && (magnitude.damages() || magnitude.heals())
                && magnitude.value.find("EvalFormula") != std::string::npos) {
                // A magnitude evaluating a formula (like DamageMod) whose terms live in ability-damage.json.
                // BaseAdd is asked too: Fighter_BloodFusion_Health binds Base 0.0 in the
                // effect export and keeps its whole amount in the BaseAdd term only the
                // damage export carries (design/ability-damage.json:2471), so without it
                // `flat_health` found nothing to heal with.
                asked.push_back(EffectMagnitude::kBaseTerm);
                asked.push_back(EffectMagnitude::kBaseAddTerm);
            }
            if (asked.empty()) continue;
            bool gained = false;
            for (const auto& term : found->second->at("terms")) {
                const auto id = identifier(term, "term_id");
                const auto expression = term.value("expression", std::string{});
                if (!id || expression.empty()) continue;
                if (std::find(asked.begin(), asked.end(), id) == asked.end()) continue;
                if (std::find(magnitude.term_ids.begin(), magnitude.term_ids.end(), id)
                    != magnitude.term_ids.end())
                    continue;
                magnitude.term_ids.push_back(id);
                magnitude.terms.push_back(expression);
                gained = true;
            }
            adopted += gained;
        }
        return adopted;
    }

    /// The stacking block of an effect or a group entry, as exported.
    static EffectStacking stacking_of(const nlohmann::json& entry);

    const EffectRecord* find(std::string_view name) const;
    /// A record by its id, which is how a skill rank names the passive it
    /// grants (`SkillRank::effect`). A walk, not an index: it is asked when
    /// a character's skills change, not per hit.
    const EffectRecord* find_by_id(uint64_t id) const;
    const EffectHit* hit(std::string_view name) const;
    /// The same, by the id a confirmation carries. An ability knows its hit
    /// as a record id, not as a name, so this is the way in from that side.
    const EffectHit* hit_by_id(uint64_t id) const;
    const ModifyEffect* modify(std::string_view name) const;
    size_t modifies() const { return modifies_.size(); }
    /// A modify-cooldown record by name (`EffectHit::modify_cooldowns`).
    const ModifyCooldown* modify_cooldown(std::string_view name) const;
    size_t modify_cooldowns() const { return modify_cooldowns_.size(); }
    const EffectResurrect* resurrect(std::string_view name) const;
    size_t resurrects() const { return resurrects_.size(); }
    size_t groups() const { return groups_.size(); }
    /// The record ids of an effect group's members, by the group's name
    /// (`EffectStacking::group`); empty for no group.
    const std::vector<uint64_t>& members(const std::string& group) const;
    const EffectMagnitude* magnitude(std::string_view name) const;

    /// The name of the magnitude with this record id; empty when there is none.
    std::string magnitude_name(uint64_t id) const {
        const auto it = magnitude_name_by_id_.find(id);
        return it == magnitude_name_by_id_.end() ? std::string{} : it->second;
    }

    /// The magnitude and the effect record with this id, to patch in place: the operator's design overrides
    /// (features/live_rates/data/design_overrides.h) rewrite a magnitude's value or terms (its Base term among them) and an effect's
    /// duration on the game thread under `client_mu_`, the lock every reader of this catalog holds. Null when there is none.
    EffectMagnitude* mutable_magnitude_by_id(uint64_t id) {
        const auto it = mutable_magnitude_by_id_idx_.find(id);
        return it == mutable_magnitude_by_id_idx_.end() ? nullptr : it->second;
    }
    EffectRecord* mutable_effect_by_id(uint64_t id) {
        const auto it = mutable_effect_by_id_idx_.find(id);
        return it == mutable_effect_by_id_idx_.end() ? nullptr : it->second;
    }

    /// The hit that moves a magnitude, for a magnitude whose name no hit
    /// carries; nothing when none lists it.
    const EffectHit* hit_moving(std::string_view magnitude_name) const {
        const auto it = hit_of_magnitude_idx_.find(magnitude_name);
        return it == hit_of_magnitude_idx_.end() ? nullptr : it->second;
    }

    /// The magnitudes one of an effect's hits moves, resolved.
    std::vector<const EffectMagnitude*> moved_by(std::string_view hit_name) const;

    bool empty() const { return effects_.empty(); }
    size_t size() const { return effects_.size(); }
    size_t hits() const { return hits_.size(); }
    /// Every effect record by name.
    const std::map<std::string, EffectRecord>& all_effects() const { return effects_; }
    /// Every hit record by name, for a caller looking for the one that applies an effect.
    const std::map<std::string, EffectHit>& all_hits() const { return hits_; }
    const std::string& default_critical_rate() const { return default_critical_rate_; }
    const std::string& default_miss_rate() const { return default_miss_rate_; }
    const std::string& default_block_rate() const { return default_block_rate_; }
    const std::string& default_effect_resist_rate() const { return default_effect_resist_rate_; }
    /// The resist rate `record` rolls as it goes on: its own ResistRate when it
    /// overrides the default, else GameStatProfile's (UniversalResistChance).
    /// Empty when the record's application roll was never read.
    const std::string& resist_rate_of(const EffectRecord& record) const {
        static const std::string none;
        if (!record.application_roll) return none;
        return record.application_roll->override_default_rate ? record.application_roll->resist_rate
                                                              : default_effect_resist_rate_;
    }
    const std::optional<std::vector<std::string>>& boss_ignore_tags() const { return boss_ignore_tags_; }
    const std::optional<ExperienceDebtProfile>& experience_debt_profile() const { return experience_debt_profile_; }
    size_t magnitudes() const { return magnitudes_.size(); }
    /// Every magnitude by name, for anything that has to walk them all --
    /// the expression audit (src/tools/audit_effect_expressions.cpp).
    const std::map<std::string, EffectMagnitude>& all_magnitudes() const { return magnitudes_; }

private:
    struct TransparentHash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    template <class T>
    using NameIndex = std::unordered_map<std::string_view, T, TransparentHash, std::equal_to<>>;

    void rebuild_indexes();

    /// The ids a `GetTerm($#<type>:<id>$)` in an expression names, in order.
    /// A plain scan: the record reference has one shape and nothing else in
    /// the language spells it, so matching the call and reading the digits
    /// after the colon is exact enough to decide what an expression asks for.
    static std::vector<uint64_t> terms_read(const std::string& expression) {
        static constexpr std::string_view kCall = "GetTerm(";
        std::vector<uint64_t> out;
        for (size_t at = expression.find(kCall); at != std::string::npos;
             at = expression.find(kCall, at + kCall.size())) {
            const auto open = expression.find("$#", at + kCall.size());
            const auto close = expression.find('$', open + 2);
            if (open == std::string::npos || close == std::string::npos) continue;
            const auto colon = expression.find(':', open);
            if (colon == std::string::npos || colon > close) continue;
            const auto digits = expression.substr(colon + 1, close - colon - 1);
            if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) continue;
            out.push_back(std::stoull(digits));
        }
        return out;
    }

    std::map<std::string, EffectRecord> effects_;
    std::map<std::string, EffectHit> hits_;
    std::string default_critical_rate_;
    std::string default_miss_rate_;
    std::string default_block_rate_;
    std::string default_effect_resist_rate_;
    std::optional<std::vector<std::string>> boss_ignore_tags_;
    std::optional<ExperienceDebtProfile> experience_debt_profile_;
    std::map<uint64_t, std::string> by_effect_id_;
    std::map<uint64_t, std::string> by_hit_id_;
    std::map<std::string, EffectMagnitude> magnitudes_;
    std::map<std::string, std::string> magnitude_by_folded_name_;   // lowercase name -> name
    std::map<uint64_t, std::string> magnitude_name_by_id_;
    std::map<std::string, std::string> hit_of_magnitude_;           // magnitude -> the hit that moves it
    std::map<std::string, ModifyEffect> modifies_;
    std::map<std::string, ModifyCooldown> modify_cooldowns_;
    std::map<std::string, EffectResurrect> resurrects_;
    std::map<std::string, EffectStacking> groups_;   // by group id, as the effects name it
    std::map<std::string, std::vector<uint64_t>> members_;   // by group name

    // Secondary O(1) indexes referencing the owning std::map nodes above; rebuilt on copy and preserved across moves.
    NameIndex<const EffectRecord*> effects_by_name_;
    std::unordered_map<uint64_t, const EffectRecord*> effect_by_id_idx_;
    std::unordered_map<uint64_t, EffectRecord*> mutable_effect_by_id_idx_;
    NameIndex<const EffectHit*> hits_by_name_;
    std::unordered_map<uint64_t, const EffectHit*> hit_by_id_idx_;
    NameIndex<const EffectMagnitude*> magnitudes_by_name_;
    NameIndex<const EffectMagnitude*> magnitudes_by_folded_idx_;
    std::unordered_map<uint64_t, EffectMagnitude*> mutable_magnitude_by_id_idx_;
    NameIndex<const EffectHit*> hit_of_magnitude_idx_;
    NameIndex<const ModifyEffect*> modifies_by_name_;
    NameIndex<const ModifyCooldown*> modify_cooldowns_by_name_;
    NameIndex<const EffectResurrect*> resurrects_by_name_;
    NameIndex<const std::vector<uint64_t>*> members_by_name_;
};
}
