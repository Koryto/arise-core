#pragma once
// ============================================================================
//  damage_math.h — how a use becomes a number.
//
//  The arithmetic between "this ability landed on that creature" and the
//  damage the client draws: which coefficient the design data gives for this
//  hit, the caster's power, what the target mitigates, what the level
//  difference costs, and what a kill is worth.
//
//  This is the part of combat that is *only* arithmetic. It was measured out
//  of game_server_combat.inl, where 146 of 1 567 lines turned out to touch no
//  connection, no client and no socket -- the other 1 421 do, because combat
//  there is a protocol adapter rather than a domain model. Those 146 are
//  worth having on their own: they are the numbers a player argues about,
//  they were the only part of combat with no test at all, and a formula that
//  changes quietly is exactly the kind of thing that is noticed three weeks
//  later.
//
//  The stat design is passed in per call rather than held, and may be null.
//  It is loaded lazily by the server, and a class that cached it would be
//  wrong the first time it was asked; every function here falls back to
//  "no modifier" when it is missing, which is what the server did before.
// ============================================================================

#include "abilities/ability_catalog.h"
#include "abilities/damage_catalog.h"
#include "abilities/scaled_inputs.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/live_rates.h"
#include "stats/stat_design_data.h"
#include "world/character.h"
#include "world/monster_definition.h"
#include "world/npc_combat.h"
#include "world/npc_stats.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

class DamageMath {
public:
    DamageMath(const DamageCatalog& damage, const AbilityCatalog& abilities,
               const aoc::world::NpcStatCatalog& npc_stats)
        : damage_(damage), abilities_(abilities), npc_stats_(npc_stats) {}

    /// What an ability with no readable coefficient falls back to. A number
    /// rather than nothing, so a use that plainly should hurt does, and a
    /// warning beside it so nobody mistakes it for a reading.
    static constexpr int32_t kSwingDamage = 25;
    /// `NpcLevelPenaltyMit`: what attacking above your level costs.
    static constexpr uint64_t kNpcLevelPenaltyMitCurve = 0x5429e85d892738b3ULL;
    /// `BaseKillExperience`: what a kill is worth before its multipliers.
    static constexpr uint64_t kBaseKillExperienceCurve = 0x5429e56f4b0e001bULL;

    /// Which of the caster's two powers a hit scales off. `Auto` is the older
    /// stand-in, the greater of the two.
    enum class School { Auto, Physical, Magical };

    // Existing single-school callers retain their greater-power fallback.
    // A resolved item-tag read names source power and recipient defence
    // independently (native_damage_school.cpp; docs/tank-fixes.md).
    struct Schools {
        School power = School::Auto;
        School defence = School::Auto;
        bool resolved = false;
        // The caster's hit mods' Penetration rows, multiplied (Merge_Multiply): `scaled_damage` multiplies them into
        // CalculateDamagePenetration's `1 - share`, as EvaluateFormula merges them (docs/weapon-pass.md).
        double penetration = 1.0;
        Schools(School legacy = School::Auto) : power(legacy), defence(legacy) {}
        Schools(School source, School target) : power(source), defence(target), resolved(true) {}
    };

    /// Which power a hit scales off, from its tags.
    ///
    /// `Element.Physical` (or a child such as `Element.Physical.Slash`) is
    /// Physical Power; `Element.Magical` is Magical Power. Both, or neither,
    /// is `Auto`: the greater of the two.
    ///
    /// `ability.SwapStatScaling` also stays `Auto` here. The formulas'
    /// `CalculateDamage` (protocol-ref) reads GetHitInProgressDamageTags
    /// (protocol-ref): the larger power, Physical on a tie, mitigated on the
    /// Element tag's side. `GameServer::hit_schools` resolves that pair for a
    /// player's hit through `npc_hit_school` (docs/weapon-type-scaling.md).
    static School school_from_tags(const std::vector<std::string>& tags) {
        const auto has = [&](const char* tag) {
            const std::string name = tag;
            return std::any_of(tags.begin(), tags.end(), [&](const std::string& t) {
                return t == name || t.rfind(name + ".", 0) == 0;
            });
        };
        if (has("ability.SwapStatScaling")) return School::Auto;
        const bool physical = has("Element.Physical");
        const bool magical = has("Element.Magical");
        if (physical == magical) return School::Auto;
        return physical ? School::Physical : School::Magical;
    }

    /// Whether a hit of `school` is priced on the magical side, from the caster's two powers: the school its
    /// tags name, or the greater power for `Auto`, a tie going magical. A named school with no power behind it
    /// falls back to the greater one rather than silencing the hit. `scaled_damage` takes its power and the
    /// target's mitigation from this answer, and a player's crit (`GameServer::roll_player_crit`) and a struck
    /// player's mitigation take theirs from it too, so a hit never crits or is mitigated on one school while its
    /// damage scales off the other.
    static bool uses_magical(double magical_power, double physical_power, School school) {
        if (school == School::Magical && magical_power > 0) return true;
        if (school == School::Physical && physical_power > 0) return false;
        return magical_power >= physical_power;
    }

    /// A stat's value on a character's sheet, zero where the sheet does not carry it.
    static float sheet_stat(const aoc::world::CharacterSnapshot& state, uint64_t stat_id) {
        const auto it = std::find_if(state.sheet_stats.begin(), state.sheet_stats.end(),
                                     [&](const auto& value) { return value.stat_id == stat_id; });
        return it == state.sheet_stats.end() ? 0.0f : it->value;
    }

    /// A player's blow of `raw` on another player, after the struck player's own mitigation (`sheet_mitigation`)
    /// on the side the blow was priced on: `uses_magical` from the striker's powers and the hit's school. Never
    /// below one. Every road a player's hit or field takes onto a player prices it this way; a player stand-in has
    /// no mitigation of its own, so the raw figure is the unmitigated one. DamageMod's ContestedMit contests that
    /// mitigation with the striker's penetration on any target, a player too (`DamageMod_ContestedMitigation`,
    /// design/stat-equations.json), so the striker's sheet penetration on the power's school, times the hit mods'
    /// rows (`schools.penetration`), is taken off it here as `scaled_damage` does for a creature.
    static int32_t player_blow_on_player(const stats::StatDesignData* design,
                                         const aoc::world::CharacterSnapshot& striker,
                                         const aoc::world::CharacterSnapshot& struck, int32_t raw, Schools schools) {
        if (raw <= 0) return raw;
        const bool power_magical = schools.resolved ? schools.power == School::Magical
            : uses_magical(sheet_stat(striker, aoc::world::kMagicalPowerStat),
                           sheet_stat(striker, aoc::world::kPhysicalPowerStat), schools.power);
        const bool magical = schools.resolved ? schools.defence == School::Magical : power_magical;
        const double share = sheet_share(striker,
            power_magical ? aoc::world::kMagicalPenetrationStat : aoc::world::kPhysicalPenetrationStat);
        const double penetration = std::clamp((1.0 - share) * schools.penetration, 0.0, 0.999);
        const double mitigation = contested_mitigation(design, sheet_mitigation(struck, magical), 1.0 - penetration);
        const double pve_f = balance::combat_factor(balance::CombatRate::PlayerDamagePve);
        const double pvp_ratio = pve_f > 0.0 ? balance::combat_factor(balance::CombatRate::PlayerDamagePvp) / pve_f : 1.0;
        return std::max(1, static_cast<int32_t>(std::lround(raw * mitigation * pvp_ratio)));
    }

    /// The damage one landing of an ability deals.
    ///
    /// `school_of` is asked for the landing's hit record (by id) and says
    /// which power it scales off, from the hit's `Element.Physical` /
    /// `Element.Magical` tag (`school_from_tags`); `Auto` where the hit
    /// carries neither, or both. A class ability is read the same way as a
    /// weapon combo: the retail script does not special-case the name.
    ///
    /// `on_source` is a landing back on the actor the hit came from: the
    /// book's split, which takes the primary share there and the splash
    /// elsewhere. `moment` is asked, by record name, for a coefficient the
    /// export carries none of, because the record's number depends on the
    /// caster and the target as they stand (`EffectEngine::damage_coefficient`).
    /// A hit key alone cannot ask it: `Rogue_Throw` has only projectile hits,
    /// so no key ever names a record in `DamageCatalog::record_names_`
    /// (damage_catalog.h, `load`), and a carried row asks for its own record
    /// rather than the ability's key-0 one.
    ///
    /// `may_borrow` false says this key must answer for itself: a caller
    /// that can see the whole cast has found another key arriving in it that
    /// deals the ability's damage, so this one is a hit of its own that
    /// moves something else, not the animation standing in for the damaging
    /// one (`DamageCatalog::base_for`). Such a key keeps a record of its own
    /// to be asked (`moment`), and is refused the loan and the swing.
    int32_t ability_damage(const stats::StatDesignData* design,
                           const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                           const aoc::world::NpcCombatant* target = nullptr, int hit_key = 0,
                           int projectile = 0, bool on_source = false,
                           const std::function<std::optional<double>(const std::string&)>& moment = {},
                           const std::function<double(const std::string&, uint64_t)>& factor = {},
                           const std::function<Schools(uint64_t)>& school_of = {},
                           bool may_borrow = true) const {
        // What a record's own constant `base` leaves out: the weapon tree's
        // multiplier on a combo hit (`EffectEngine::weapon_tree_multiplier`),
        // read for the hit that lands -- its tags say finisher or not (P153).
        const auto times = [&](double coefficient, const std::string& record, uint64_t landing) {
            return factor && !record.empty() ? coefficient * factor(record, landing) : coefficient;
        };
        const auto* definition = abilities_.find(ability_id);
        // A row named but with no constant `base` -- `Rogue_Throw`'s is
        // `SelectFloat(ricochet,1.25,1.0) - bounce*0.1`,
        // `WeaponCombo_Longbow_03+`'s is unread the same way -- is not zero:
        // `scaled_damage(0)` floors at 1, which would read as a hit landing
        // rather than as no coefficient at all. Ask `moment` for the row's
        // own record for what it gives right now, and only fall back to a
        // swing when nobody can read it (docs/abilities.md, "Rogue_Throw").
        // Shared by the carried branch below and the name-fallback tail
        // further down, which differ only in which record they ask for.
        // Every tagged hit scales off the school its tags name, not only a
        // weapon combo. The retail script picks PhysicalPower or MagicalPower
        // by the hit's element tag (`DamageMod_ORIGINAL_RECIPE_MAMA_MIA`,
        // design/stat-formulas.json:3238), and a class ability's hit carries
        // the same tags. Untagged, tagged both ways, or carrying
        // `ability.SwapStatScaling`, stays `Auto` (the greater). A cleric's
        // mace still scales off the mace's physical rating; a fighter's
        // Brutal Cleave scales off physical power even when spell power is
        // higher.
        const auto school = [&](uint64_t hit_id) -> Schools {
            return school_of && hit_id ? school_of(hit_id) : Schools{};
        };
        const auto price = [&](double coefficient, Schools how) {
            const auto dealt = scaled_damage(design, state, coefficient, target, how);
            // A known item override with zero source power is zero, not an
            // unread foreign coefficient that borrows the fallback swing.
            return dealt > 0 || how.resolved ? dealt : kSwingDamage;
        };
        const auto unread_or_swing = [&](const std::string& record, Schools how = School::Auto) -> int32_t {
            if (moment)
                if (const auto coefficient = moment(record); coefficient && *coefficient > 0) {
                    return price(*coefficient, how);
                }
            spdlog::warn("[Combat] {} carries {}, but its coefficient could not be read; "
                         "falling back to {}",
                         definition ? definition->name : std::to_string(ability_id), record, kSwingDamage);
            return kSwingDamage;
        };
        // A landing a projectile carried in, with no hit key of the
        // ability's named by the animation, is the projectile's own
        // (`DamageCatalog::carried_landing`): the shortbow's second arrow is
        // `WeaponCombo_Shortbow_Hit2`, not `Hit1` again.
        if (const auto* thrown = damage_.carried_landing(ability_id, hit_key, projectile)) {
            if (thrown->moves_nothing()) return 0;
            if (!thrown->base_read) return unread_or_swing(thrown->damage, school(thrown->hit_id));
            auto coefficient = on_source && thrown->base_on_source > 0
                ? thrown->base_on_source : thrown->base;
            if (moment && damage_.asks_moment(thrown->damage))
                if (const auto live = moment(thrown->damage); live && *live > 0)
                    coefficient = *live;
            return price(times(coefficient, thrown->damage, thrown->hit_id), school(thrown->hit_id));
        }
        // A hit of the ability's own that the join read and found moving
        // nothing deals nothing, rather than falling through to a swing. The
        // same is true of one the join read moving an explicit stat that is
        // not Health: `Mage_PrismaticBeam_Arcane_Mana`, key 1, reads `stat:
        // "Mana"` with a real base of 2.0 (design/ability-damage.json:13288-
        // 13296), so `moves_nothing()` alone (base <= 0) never catches it.
        // Its own record already answers what it moves, just not in Health,
        // and falling through to `record_name`'s empty read for a Mana-stat
        // key and then to `kSwingDamage` is what put a flat 25 on every
        // enemy the beam's key-1 window tick caught, beside its real key-11
        // hit (docs/open-defects.md, "Mage_PrismaticBeam").
        if (damage_.moves_no_health(ability_id, hit_key)) return 0;
        // By the ability's own hit records first; the name match is what is
        // left for an ability the join does not cover.
        auto base = damage_.base_for(ability_id, hit_key, may_borrow);
        if (on_source)
            if (const auto primary = damage_.base_on_source(ability_id, hit_key); primary > 0)
                base = primary;
        if (base <= 0 && definition && !damage_.in_join(ability_id))
            base = damage_.base_for(definition->name);
        // Where the ability's own hits say nothing, what the projectile
        // carries: the first of its hits that deals damage and may land on
        // an enemy. `Bard_Misc_QuickWit` keeps every hit it has on its two
        // projectiles and hit for nothing until this read them; its help,
        // whose hits are all for Self and Ally, still deals nothing here,
        // and says so rather than falling back to a swing. Own hits keep
        // the say where an ability has both, because for four abilities the
        // two disagree and neither answer is verified (docs/open-defects.md).
        uint64_t hit_id = damage_.hit_record(ability_id, hit_key);
        if (base <= 0 && projectile
            && !damage_.projectile_hits(ability_id, projectile).empty()) {
            const auto* thrown = damage_.projectile_landing(ability_id, projectile);
            // Unchanged by `projectile_landing`'s own unread-row fallback
            // (above): that one is scoped to the carried branch, which asks
            // `moment` for the row's own record. This path is reached only
            // when the ability's *own* hit under this key said nothing, so
            // an unread projectile row here is not "deals damage, the
            // number could not be read" for this landing -- it is the
            // ability's own hits and its projectile's disagreeing, which
            // `own_landing` above already decided in the own hits' favour.
            if (!thrown || !thrown->base_read) return 0;
            base = times(thrown->base, thrown->damage, thrown->hit_id);
            hit_id = thrown->hit_id;
        }
        if (base <= 0) {
            // An ability whose hit records name no damage record does no
            // damage. `Mage_Blink` is a teleport, and inventing a number for
            // it made the player's blink hit for 25.
            if (!damage_.damages(ability_id)) return 0;
            // Nor does a key the caller has told to answer for itself. This
            // is the loan again in another form: refusing `base_for` its
            // fall-through and then handing the key a swing's worth anyway
            // left Blizzard's chill dealing 25 four times over, and every
            // tick of Prismatic Beam's channel dealing 25 whether the key it
            // arrived under damages or not. Only its own record is asked --
            // a key the join read and named a coefficient for in an
            // expression still deals what that says -- and a key the join
            // never saw would be asking for the loan through `record_name`'s
            // own fall-through, so it deals nothing.
            if (!may_borrow) {
                if (hit_key && !damage_.read(ability_id, hit_key)) return 0;
                const auto own = damage_.record_name(ability_id, hit_key);
                if (moment && !own.empty())
                    if (const auto coefficient = moment(own); coefficient && *coefficient > 0) {
                        return price(*coefficient, school(hit_id));
                    }
                return 0;
            }
            return unread_or_swing(damage_.record_name(ability_id, hit_key), school(hit_id));
        }
        const auto record = damage_.record_name(ability_id, hit_key);
        if (moment && damage_.asks_moment(record))
            if (const auto live = moment(record); live && *live > 0)
                base = *live;
        return price(times(base, record, hit_id), school(hit_id));
    }

    /// A coefficient times the caster's power, less what the target keeps
    /// off and what the level difference costs. Never below one: a hit that
    /// landed did something.
    int32_t scaled_damage(const stats::StatDesignData* design,
                          const aoc::world::CharacterSnapshot& state, double base,
                          const aoc::world::NpcCombatant* target, Schools schools = School::Auto) const {
        const auto magical = sheet_stat(state, aoc::world::kMagicalPowerStat);
        const auto physical = sheet_stat(state, aoc::world::kPhysicalPowerStat);
        const bool use_magical = schools.resolved ? schools.power == School::Magical
                                                 : uses_magical(magical, physical, schools.power);
        const float power = use_magical ? magical : physical;
        if (power <= 0) return 0;
        const bool magical_defence = schools.resolved ? schools.defence == School::Magical : use_magical;
        // Penetration on the power's school, mitigation on the defence's, as the native terms read them
        // (`CalculateDamagePenetration`, `CalculateDamageMitigation`; features/combat/data/native_damage_context.cpp).
        // The term is `1 - share` times the hit mods' rows, clamped to 0..0.999 (its FTermRecord, CacheDB).
        const double share =
            sheet_share(state, use_magical ? aoc::world::kMagicalPenetrationStat : aoc::world::kPhysicalPenetrationStat);
        const double penetration = std::clamp((1.0 - share) * schools.penetration, 0.0, 0.999);
        const double mitigation = contested_mitigation(design, target_mitigation(design, target, magical_defence),
            1.0 - penetration);
        const double level = npc_level_factor(design, state, target);
        // The operator's live damage_player factor (features/live_rates) is part of `mult`, so ScaledInputs still adds up.
        const double mult = caster_damage_mult(design, state) * live_rates::factor(live_rates::Rate::DamagePlayer);
        const double balance_mult = balance::combat_factor(balance::CombatRate::PlayerDamagePve);
        const double scaled = base * power * mitigation * level * mult * balance_mult;
        const auto result = std::max(1, static_cast<int32_t>(std::lround(scaled)));
        remember_scaled({base, power, mitigation, level, result, mult, who_key(state.identity.name), who_key(target ? target->id : std::string())});
        return result;
    }

    /// `DamageMod_ContestedMitigation` (design/stat-equations.json) on two shares of what gets through: the
    /// target's `mitigation` and the caster's `penetration`. The equation's Mit is `1 - mitigation` (the native
    /// `CalculateDamageMitigation`) and its Pen `1 - penetration` (`CalculateDamagePenetration`); both go to
    /// ratings over `Coeff_Mitigation` and `Coeff_Penetration`, the penetration's rating is taken off the
    /// mitigation's, and what is left goes back to a share. A caster with no penetration (a share of one) leaves
    /// the mitigation as it was; a target with none to contest (Mit at or below zero) is left alone, as the
    /// equation's `if (Mit > 0.0)` leaves it. Without the coefficients, uncontested.
    static double contested_mitigation(const stats::StatDesignData* design, double mitigation, double penetration) {
        const double mit = 1.0 - mitigation;
        if (!(mit > 0.0) || mit >= 1.0 || !design) return mitigation;
        const auto coefficient = [&](std::string_view name) -> std::optional<double> {
            const auto* equation = design->equation_named(name);
            return equation ? stats::literal_bound(equation->equation) : std::nullopt;
        };
        const auto mit_coeff = coefficient("Coeff_Mitigation"), pen_coeff = coefficient("Coeff_Penetration");
        if (!mit_coeff || !pen_coeff) return mitigation;
        const double pen = 1.0 - penetration;
        if (!(pen < 1.0)) return 1.0; // a share of none, all of it penetrating: the equation's rating is infinite
        const double mit_rating = -(mit * *mit_coeff) / (std::max(mit, 0.0001) - 1.0);
        const double pen_rating = -(pen * *pen_coeff) / (std::max(pen, 0.0001) - 1.0);
        const double contested = std::max(mit_rating - pen_rating, 0.0);
        return 1.0 - contested / (contested + *mit_coeff);
    }

    /// A share stat off a character's sheet (a mitigation, a penetration): one, the whole of it, where the sheet
    /// does not carry it or carries nothing finite.
    static double sheet_share(const aoc::world::CharacterSnapshot& state, uint64_t stat_id) {
        const auto it = std::find_if(state.sheet_stats.begin(), state.sheet_stats.end(),
                                     [&](const auto& value) { return value.stat_id == stat_id; });
        return it == state.sheet_stats.end() || !std::isfinite(it->value) ? 1.0 : static_cast<double>(it->value);
    }

    /// The `DamageMult` term of DamageMod: what the caster's standing effects
    /// hold on the stat, folded as the stat's record says (a plain product).
    /// Swordmaster's Swiftness' x1.15 is such a stat mod. One when nothing
    /// holds it; PhysicalSpeed and other stats stay timing, not damage.
    double caster_damage_mult(const stats::StatDesignData* design,
                              const aoc::world::CharacterSnapshot& state) const {
        const auto* definition = design ? design->definition_named("DamageMult") : nullptr;
        if (!definition) return 1.0;
        std::vector<float> mods;
        for (const auto& effect : state.status_effects)
            for (const auto& [stat, amount] : effect.moved)
                if (stat == definition->name) mods.push_back(amount);
        const auto folded = stats::fold_mods(*definition, 1.0, mods);
        return std::isfinite(folded) && folded > 0 ? folded : 1.0;
    }

    /// What the numbers `scaled_damage` made were made of, for the combat log.
    using ScaledInputs = aoc::abilities::ScaledInputs;
    static uint64_t who_key(const std::string& name) { return std::hash<std::string>{}(name); }
    static constexpr size_t kRecentScaled = 64;

    /// The inputs of the number `scaled_damage` has just produced on this
    /// thread, or none when `damage` is not that number. Read right after
    /// pricing and carried on the landing (`ImpactLanding::inputs`,
    /// `PendingHit::inputs`): matching a result against older numbers at log
    /// time found another ability's equal one (Sword Hit5+ against Hit1).
    static std::optional<ScaledInputs> inputs_just_priced(int64_t damage) {
        const auto& ring = recent_scaled();
        if (damage <= 0 || ring.filled == 0) return std::nullopt;
        const auto& newest = ring.entries[(ring.next + kRecentScaled - 1) % kRecentScaled];
        return newest.result == damage ? std::optional<ScaledInputs>(newest) : std::nullopt;
    }

private:
    struct ScaledRing {
        ScaledInputs entries[kRecentScaled];
        size_t next = 0, filled = 0;
    };
    static ScaledRing& recent_scaled() {
        static thread_local ScaledRing ring;
        return ring;
    }
    static void remember_scaled(const ScaledInputs& inputs) {
        auto& ring = recent_scaled();
        ring.entries[ring.next] = inputs;
        ring.next = (ring.next + 1) % kRecentScaled;
        ring.filled = std::min(ring.filled + 1, kRecentScaled);
    }

public:

    /// The share of a hit that reaches the target: its mitigation stat, with
    /// what the effects standing on it hold on that stat folded in.
    double target_mitigation(const stats::StatDesignData* design,
                             const aoc::world::NpcCombatant* target, bool magical) const {
        if (!target || !design) return 1.0;
        const auto id = magical ? aoc::world::kMagicalMitigationStat : aoc::world::kPhysicalMitigationStat;
        // The scaling list, not only the weights: a guard's Overtuned list or
        // a boss's own (monster_catalog.h) changes every rating this reads,
        // not just MaxHealth. Left at the default "NPC_Elite_Scalar" here,
        // the target's own swing (npc_attacks.inl:798, which does pass it)
        // and what a player's hit takes off it were built from two different
        // creatures (docs/abilities.md, "Firebrand").
        const auto value = npc_stats_.stat(*design, target->archetype,
                                           static_cast<uint32_t>(target->level), id,
                                           target->elite_rank,
                                           target->monster_definition
                                               ? &target->monster_definition->weights : nullptr,
                                           target->monster_definition
                                               ? target->monster_definition->stat_scaling
                                               : std::string("NPC_Elite_Scalar"));
        // Nothing known about the mob is no mitigation of its own -- a share
        // of one -- but not a mob nothing can debuff: the effects standing
        // on it still fold onto that one. Returning early here left
        // Volatile doing nothing at all to an archetype the distributions
        // do not carry.
        double base = (value > 0 && std::isfinite(value)) ? static_cast<double>(value) : 1.0;
        if (balance::caravan_part_mitigation_enabled()) {
            const double part_rating = magical ? target->base_magical_mitigation_rating : target->base_physical_mitigation_rating;
            if (part_rating > 0.0 && std::isfinite(part_rating)) {
                const auto* mit_eq = design->equation_named("Coeff_Mitigation");
                if (const auto coeff = mit_eq ? stats::literal_bound(mit_eq->equation) : std::nullopt; coeff && *coeff > 0.0)
                    base = 1.0 - part_rating / (part_rating + *coeff);
            }
        }
        // `MagicalMitigation` and `PhysicalMitigation` are both built on
        // `Mitigation` (design/stat-definitions.json:25863-25865,
        // :29040-29042 list `kMitigationStat` first in their
        // `waterfall_base`), so an effect's modifier there reaches both
        // shares the same way Volatile's does its own stat below --
        // Ranger_MarkOfTheBear's -0.15 (design/effect-records.json:89277-
        // 89037) is x1.15 on magical and physical alike. `Bard_Dance_
        // Maddening_Vuln` and `Bard_Dance_Mesmerizing_Vuln` (:92375-92379,
        // :93228-93232) carry the same -0.2 shape but nothing in the export
        // ever puts either on a target: no effect's `stat_mods` names them,
        // so they stay inert magnitude-catalog entries, not a live case.
        // Folded as a factor of one, not a second base: this is only the
        // effects standing on `Mitigation`. The mob's own rating on it is
        // read already, through `npc_stats_.stat`'s own base expression
        // below (`GetStat(GetOwner(), Mitigation)` inside MagicalMitigation
        // and PhysicalMitigation's base, design/stat-definitions.json:25863,
        // :29041) -- adding it again here would count it twice.
        if (const auto* mitigation = design->definition(aoc::world::kMitigationStat)) {
            std::vector<float> mit_mods;
            for (const auto& effect : target->status.effects)
                for (const auto& [stat, amount] : effect.moved)
                    if (stat == mitigation->name) mit_mods.push_back(amount);
            auto factor = stats::fold_mods(*mitigation, 1.0, mit_mods);
            // `fold_mods` does not clamp (stats/stat_design_data.h): the
            // caller does, the way `StatSheet::resolve` clamps `Mitigation`
            // to its own `value_min 0` before another stat's base expression
            // reads it (stats/stat_sheet.h:186-187). Without this, two
            // modifiers past one on `Mitigation` and on `MagicalMitigation`/
            // `PhysicalMitigation` at once would cancel through a double
            // negative and let more through than an unmarked target -- there
            // is no such pair in the export today, but the clamp is what
            // keeps that true rather than assuming it.
            if (const auto low = stats::literal_bound(mitigation->value_min)) factor = std::max(factor, *low);
            if (const auto high = stats::literal_bound(mitigation->value_max)) factor = std::min(factor, *high);
            base *= factor;
        }
        const auto* definition = design->definition(id);
        if (!definition) return base;
        // The effects' modifiers on it, one per effect standing on the mob,
        // folded the way the stat's record says (`fold_mods`). Both
        // mitigations are compliments: `Status_Volatile`'s -0.15 is x1.15 on
        // what gets through, which is exactly what retail's Prismatic Beam
        // did on a Volatile target (pcaps/mage_combat_ability_rotation.zip:
        // 103.813, then 119.385 while it stood, 103.813 once it ran out).
        // Read as an amount to add, the same debuff protected what it hit,
        // which is why this used to leave it out. Each effect is read once,
        // however often it was refreshed: the capture's Bounce reapplies
        // Volatile three times and the hits stay x1.15.
        std::vector<float> mods;
        for (const auto& effect : target->status.effects)
            for (const auto& [stat, amount] : effect.moved)
                if (stat == definition->name) mods.push_back(amount);
        auto share = stats::fold_mods(*definition, base, mods);
        // The stat's own bounds, not a guess at them. Both are `value_min 0`
        // and no maximum, so a debuffed mob takes more than the whole hit --
        // that is the debuff -- and one holding a modifier past 1 takes
        // nothing, `1 - mod` having gone below zero; `scaled_damage` still
        // lands its floor of one. (A modifier of exactly 1 is skipped, as
        // the client skips it. By the same rule
        // `GoblinShaman_FireShieldAura_Buff`'s 1.5 on `FireMitigation`, a
        // stat nothing here reads yet, is immunity.) The [0.1, 1] clamp this
        // replaces would have held Volatile on a 0.994 goblin to +0.6% where
        // retail has +15%.
        if (const auto low = stats::literal_bound(definition->value_min)) share = std::max(share, *low);
        if (const auto high = stats::literal_bound(definition->value_max)) share = std::min(share, *high);
        return std::isfinite(share) ? share : 1.0;
    }

    /// The share of a hit that reaches a character: its mitigation as the
    /// sheet has it, the same `ContestedMit` term and the same reading as a
    /// mob's: the stat is what gets *through*, not what is taken off
    /// (docs/abilities.md; `player_blow_on_player`). The sheet has already
    /// folded in what the character's effects hold on the stat --
    /// multiplied, both mitigations being compliments (`fold_mods`) -- and
    /// clamped it to the record's own bounds, `value_min 0` and no maximum,
    /// so nothing more is done to it here. The [0.1, 1] clamp that used to
    /// stand in this read was this server's, not the record's: it held a
    /// Brittle character at a share of one where the debuff makes it 1.2
    /// times the stat. A sheet without the stat, or with nothing positive
    /// in it, is no mitigation.
    static double sheet_mitigation(const aoc::world::CharacterSnapshot& target, bool magical) {
        const auto id = magical ? aoc::world::kMagicalMitigationStat : aoc::world::kPhysicalMitigationStat;
        const auto it = std::find_if(target.sheet_stats.begin(), target.sheet_stats.end(),
                                     [&](const auto& value) { return value.stat_id == id; });
        if (it == target.sheet_stats.end() || !(it->value > 0) || !std::isfinite(it->value)) return 1.0;
        return static_cast<double>(it->value);
    }

    /// What attacking something above your own level costs.
    double npc_level_factor(const stats::StatDesignData* design,
                            const aoc::world::CharacterSnapshot& state,
                            const aoc::world::NpcCombatant* target) const {
        if (!target || !design) return 1.0;
        const auto* curve = design->curve(kNpcLevelPenaltyMitCurve);
        if (!curve) return 1.0;
        const auto difference =
            std::max(0, target->level - static_cast<int32_t>(state.identity.level));
        const auto mult = curve->evaluate(static_cast<float>(difference));
        return mult > 0 ? 1.0 / mult : 1.0;
    }

    /// One tick of a field standing on a creature.
    int32_t zone_damage(const stats::StatDesignData* design,
                        const std::optional<aoc::world::CharacterSnapshot>& state,
                        const std::string& record, const aoc::world::NpcCombatant& target) const {
        const auto base = damage_.base_for(record);
        if (!state || base <= 0) return 0;
        return scaled_damage(design, *state, base, &target);
    }

    /// Whether this landing is one the design data says moves nothing --
    /// which is different from one whose coefficient could not be read.
    /// A projectile that carries nothing in but effects is one too: Sleep
    /// Dart's dart, whose only hit is `Rogue_SleepDart`, lands for the
    /// sleep it puts on (`DamageCatalog::carried_effect_only`, playtest
    /// 3c68c859; `ability_damage` already deals it 0, never a swing).
    bool lands_without_damage(uint64_t ability_id, int hit_key, int projectile) const {
        if (const auto* thrown = damage_.carried_landing(ability_id, hit_key, projectile))
            return thrown->moves_nothing();
        const auto* own = damage_.own_landing(ability_id, hit_key);
        if (own && own->moves_nothing()) return true;
        return damage_.carried_effect_only(ability_id, hit_key, projectile) != nullptr;
    }

    /// `NPC_Base_Reward_Multiplier` for this creature: its archetype's health against the baseline for its level
    /// (`NpcStatCatalog::reward_multiplier`). `kill_experience` scales the kill curve by it and a kill's node
    /// experience is scaled by it (`NodeXpRules::kill_amount`). One for an archetype nothing is known about.
    /// `rare_spawn` is the creature's spawn records' tag (`NpcCombatant::rare_spawn`), added to its class's own
    /// (`with_rare_spawn_tag`): no Blueprint carries npc.stature.rareSpawn, so the class alone never pays the factor
    /// (docs/monster-population.md, "The rare-spawn tag"). No default: a caller says which it means.
    float reward_multiplier(const stats::StatDesignData& design, const std::string& archetype, int32_t level,
                            int32_t elite_rank, const aoc::world::MonsterDefinition* definition,
                            bool rare_spawn) const {
        // The formula reads the creature's elite rank
        // (`NPC_EliteRankReward_AdditiveMult`), its MaxHealth against the
        // even-weight rank-0 baseline and its gameplay tags
        // (`RareSpawn_Reward_Mod`, `DoesNPCContainTag`).
        // The scaling list travels with the weights, the same pair
        // `target_mitigation` above passes: a boss built from its own
        // list (Firebrand's `ElderDragon_Base`, 300 000 flat HP) must be
        // paid out by that list's health, not the default elite curve's.
        const std::vector<std::string>* tags = definition ? &definition->gameplay_tags : nullptr;
        std::vector<std::string> spawn_tags;   // the class's with the spawn's, only where the spawn adds one
        if (rare_spawn) {
            spawn_tags = aoc::world::with_rare_spawn_tag(tags ? *tags : std::vector<std::string>(), true);
            tags = &spawn_tags;
        }
        return npc_stats_.reward_multiplier(design, archetype, static_cast<uint32_t>(level), elite_rank,
                                            definition ? &definition->weights : nullptr,
                                            definition ? definition->stat_scaling : std::string("NPC_Elite_Scalar"),
                                            tags);
    }

    /// What killing this creature is worth to a character of that level,
    /// after the decay that stops a high level farming low ones.
    int64_t kill_experience(const stats::StatDesignData* design,
                            const aoc::world::NpcStrike& strike, uint32_t player_level) const {
        if (!design) return strike.experience;
        int64_t reward = strike.experience;
        if (reward <= 0) {
            const auto* curve = design->curve(kBaseKillExperienceCurve);
            if (!curve) return 0;
            const auto base = curve->evaluate(static_cast<float>(strike.level));
            const auto multiplier = reward_multiplier(*design, strike.archetype, strike.level, strike.elite_rank,
                                                      strike.monster_definition.get(), strike.rare_spawn);
            reward = static_cast<int64_t>(base * multiplier);
        }
        const auto decay = aoc::world::NpcStatCatalog::experience_decay(
            *design, static_cast<uint32_t>(strike.level), player_level);
        return static_cast<int64_t>(static_cast<float>(reward) * decay);
    }

private:
    const DamageCatalog& damage_;
    const AbilityCatalog& abilities_;
    const aoc::world::NpcStatCatalog& npc_stats_;
};

}  // namespace aoc::abilities
