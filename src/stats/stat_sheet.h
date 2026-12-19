#pragma once
// A player character's stats, computed from the design data the way the
// retail server's stat component does (docs/stat-system.md):
//
//   value(stat) = the definition's base expression, then each initializer
//                 list in order (CombatStats, Player_Base, Player_Base_<class>)
//                 replaces the value with its expression, in which
//                 GetStatInitRunningTotal() is the value so far
//               + equipment bucket (the worn items' stat blocks)
//   with the effects' modifiers folded in -- added, or multiplied for a
//   stat whose record says so (`fold_mods`, stats/stat_design_data.h) --
//   clamped to the definition's ValueMin / ValueMax expressions.
//
// So a class list's `Round(GetStatInitRunningTotal() + v * 0.3)` adds the
// class HP bonus on top of MaxHealth's `Constitution * 2 * 1.5`, while
// `GravityScale = 1.0` sets the value outright. Expressions reach other stats
// through GetStat(...), which resolves lazily and memoized. Combat state,
// effects, pets and skills are not modeled: IsInCombat comes from the input,
// effect counts are zero, shields are read from the input's flag.
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::stats {

// The design data spells a function's name inconsistently -- `EvalFormula`
// and `Evalformula` both appear (826 vs 227 calls, design/gathering-records.json),
// and the gathering equations write `Evalcurve` and `int` where the language
// elsewhere writes `EvalCurve`/`Int` (design/stat-equations.json:158,168,188).
// One case-insensitive comparison, used at every dispatch site, instead of a
// second spelling per name.
inline bool ci_equals(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return ascii_lower(x) == ascii_lower(y);   // stats/stat_expression.h
           });
}

// A second actor is needed only when an initializer explicitly reads a
// creature's owner. Ordinary player/NPC sheets keep their existing context.
struct StatSheetActorInput {
    uint32_t level = 1;
    std::function<std::optional<float>(uint64_t)> stat;
    std::vector<uint64_t> standing_effects;
    std::function<bool(uint64_t tree, uint64_t id)> skill_purchased;
};

struct StatSheetInput {
    std::string class_name;                       // Bard, Cleric, ... selects Player_Base_<class>
    uint32_t level = 1;
    std::vector<std::pair<uint64_t, float>> equipment; // stat id -> value granted by worn items
    // What an active effect adds on top, the same way worn gear does: a
    // buff's stat modifier is a value against a stat, and the design data
    // gives it as an expression this sheet evaluates (docs/abilities.md).
    // One entry per modifier, not a total per stat: a stat that multiplies
    // its modifiers folds each on its own (`fold_mods`), and two -0.15s on a
    // mitigation are x1.3225, not the x1.3 their sum would say.
    std::vector<std::pair<uint64_t, float>> effects;
    bool in_combat = false;
    bool shield_equipped = false;
    // `GetSkillPurchased(<who>, <tree>, <id>)`: whether this character bought
    // the skill or rank `id`, in `tree` when the formula names one (0 = any).
    // The character answers it (`world::skill_purchased_in`,
    // world/skill_purchase.h); empty answers no.
    std::function<bool(uint64_t tree, uint64_t id)> skill_purchased;
    // The initializer lists to apply, in order. Empty means the player's own
    // chain; an NPC names its own ("NPC_Base", "Goblin_Base") because it has
    // no class (docs/stat-system.md). Last in the struct so every existing
    // aggregate initialisation keeps its meaning.
    std::vector<std::string> lists;
    // How an NPC's points are spread, `EStatDistributionStat` by name, as the
    // raw numbers its Blueprint class carries -- ten across the board for a
    // villager, weighted for a goblin. The sheet normalises them: the design
    // data reads a weight as a *share*, which is why `NPC_Base_AttribWeight`
    // divides by `1 - (hpWeight + mpWeight)` and `NPC_Base_Rating_HP`
    // subtracts an eighth. Empty leaves every share at that even eighth.
    std::map<std::string, int> stat_distribution;
    // An NPC's star rating. Zero is an ordinary mob, and the rank still
    // matters: `NPC_Elite_Scalar` scales a rank-zero NPC by a curve of its
    // own (docs/stat-system.md).
    int elite_rank = 0;
    // Who is being paid, when that is someone other than whoever this sheet
    // describes. `ExperienceDecay` is the one expression that needs two
    // levels at once: what a kill pays decays with the gap between the mob's
    // level and the player's (docs/abilities.md). Zero means the two are the
    // same, which is the gap of nothing every other expression assumes.
    uint32_t player_level = 0;
    // A caller's own functions, consulted before the unknown-function throw:
    // the gathering roll supplies Rand/RandRange/RandIntRange,
    // GetRolledItemQuality, GetItemRarity, GetSourceCertificationTier,
    // GetGatheringInteractionBaseDuration and GetGatherableActorRarity this
    // way rather than growing this sheet with roll-only functions no other
    // caller asks for. Nothing without one still throws "Unknown function".
    // Last, so no existing aggregate initialisation shifts.
    std::function<std::optional<float>(std::string_view, const std::vector<Argument>&)> extra;
    // (playtest 0463921d) The effect records standing on whoever this sheet
    // describes, by guid, from both halves of this server's effect world:
    // the engine's holder and the ability path's own list. `GetEffectCount`
    // reads them.
    //
    // A Fighter's stance is the reason this is here. All three Forms pay out
    // entirely through this function -- MoveSpeedMult, PhysicalSpeed,
    // Evasion, DisableEvasion and the two Player_Base_Fighter regeneration
    // initializers each multiply by the count of the standing Form -- so
    // with the count hardcoded to zero a Fighter paid Momentum and Mana to
    // enter a stance and received nothing at all. After `extra`, so every
    // existing aggregate initialisation keeps its meaning.
    std::vector<uint64_t> standing_effects;
    // The creature's own gameplay tags (`ANPCCharacter::GameplayTags`), for
    // `DoesNPCContainTag` in `RareSpawn_Reward_Mod` (0x5429e810f54f0001).
    // Empty for a player or an untagged NPC.
    std::vector<std::string> npc_tags;
    // Pet initializer GetCreatureOwner(GetOwner()) must read a separate
    // actor. CL439850 AddPetOwnerBindings protocol-ref subscribes the pet's
    // stats to owner OnStatUpdated; see docs/cleric-fixes.md, Effects and pets.
    // Unset preserves the original single-actor behavior for every caller.
    std::optional<StatSheetActorInput> creature_owner;
    // `GetPlayerProfessionLevel(GetActorGuid(GetInstigator()), "<name>")`: the
    // level of the named profession. Two stat bases read it, Sport_Power and
    // Sport_Keep_Lure (design/stat-definitions.json). Empty refuses the call.
    std::function<std::optional<uint32_t>(std::string_view)> profession_level;
};

// The two buckets a flagged stat replicates next to its value
// (docs/stat-system.md "Flagged stats"): the value before worn gear is added,
// and what worn gear adds. See `StatSheet::buckets`.
struct StatBuckets {
    float base = 0;
    float equipment = 0;
};

class StatSheet : private ExpressionContext {
public:
    // An evenly weighted NPC's share of each of the eight distribution stats.
    // A villager carries ten in all eight, which normalises to exactly this,
    // and `NPC_Base_Rating_HP` subtracts it so an even NPC gains no health
    // rating at all -- the "evenweight" its comments name (docs/stat-system.md).
    static constexpr float kEvenStatDistribution = 1.0f / 8.0f;

    StatSheet(const StatDesignData& data, StatSheetInput input) : data_(data), input_(std::move(input)) {
        if (!input_.equipment.empty()) {
            equipment_.reserve(input_.equipment.size());
            for (const auto& [stat, value] : input_.equipment) equipment_[stat] += value;
        }
        lists_ = resolve_lists();
        if (input_.lists.empty()) base_stat_set_ = data_.player_stat_set(input_.class_name);
        if (!input_.effects.empty()) {
            effects_.reserve(input_.effects.size());
            for (const auto& [stat, value] : input_.effects) {
                effects_[stat].push_back(value);
                if (base_stat_set_ && !has_extra_effect_stats_ && !base_stat_set_->contains(stat))
                    has_extra_effect_stats_ = true;
            }
        }
    }
    // The stats the character has: every stat an initializer list names.
    const std::set<uint64_t>& stats() const {
        if (base_stat_set_ && !has_extra_effect_stats_) return *base_stat_set_;
        if (!stat_set_built_) {
            if (base_stat_set_) {
                stat_set_ = *base_stat_set_;
            } else {
                for (const auto* list : lists_)
                    for (const auto& initializer : list->stats) stat_set_.insert(initializer.stat_id);
            }
            for (const auto& [stat, value] : input_.effects) stat_set_.insert(stat);
            stat_set_built_ = true;
        }
        return stat_set_;
    }
    // Final value of a stat (0 for stats the character does not have and
    // for expressions that fail; failures are recorded in `errors()`).
    float value(uint64_t stat) { return resolve(stat); }
    float value(std::string_view name) {
        const auto* d = data_.definition_named(name);
        return d ? resolve(d->id) : 0;
    }
    // A stat's two buckets, for the stats whose replicated item carries them.
    // `base` is the value before worn gear is added -- the definition's base
    // expression, then the initializer lists, exactly what `resolve` holds
    // just before the equipment is added -- and `equipment` is the sum the
    // worn items grant (0 for none). Both are 0 for a stat without a
    // definition. The effects' modifiers and the min/max clamp come after the
    // two and are in neither: with no effect and no clamp, `base + equipment`
    // is `value(stat)`, which this does not change. Where an effect's part of
    // a flagged stat belongs is not shown by the capture, so none is guessed.
    // `base` is recomputed on each call; `resolve` stores nothing for it.
    StatBuckets buckets(uint64_t stat) {
        const auto* d = data_.definition(stat);
        if (!d) return StatBuckets{};
        StatBuckets out;
        {
            const ResolvingScope scope(resolving_, stat);
            out.base = value_before_worn(*d, stat);
        }
        if (const auto worn = equipment_.find(stat); worn != equipment_.end()) out.equipment = worn->second;
        return out;
    }
    // The definition's RegenRate expression, per second (0 without one).
    float regen_rate(uint64_t stat) {
        const auto* d = data_.definition(stat);
        if (!d || d->regen_rate.empty()) return 0;
        return evaluate_or_zero(d->regen_rate, "regen of ", d->name);
    }
    std::map<uint64_t, float> all() {
        std::map<uint64_t, float> out;
        for (const auto stat : stats()) out[stat] = resolve(stat);
        return out;
    }
    // One of the design data's expressions in this character's context, for
    // a caller that holds an expression of its own: an effect's stat
    // modifier, for instance. Failures land in `errors()` and read as zero.
    float evaluate(const std::string& source, const std::string& what) {
        return source.empty() ? 0 : evaluate_or_zero(source, what);
    }

    /// The same, with terms the expression may ask for by id.
    ///
    /// A `GetTerm` only ever resolved inside a formula, because a formula is
    /// the only thing that binds terms in the stat data. An effect
    /// magnitude binds its own -- `Tank_IndomitableSpirit_MaxHP` is
    /// `GetStat(GetTarget(), MaxHealth) * GetTerm(<id>)` with that id bound
    /// to 0.2 -- and there was nowhere to put them, so the call threw
    /// "GetTerm outside a formula" and the whole modifier was lost. 350
    /// magnitudes are written that way.
    float evaluate(const std::string& source, const std::string& what,
                   const std::vector<std::pair<uint64_t, std::string>>& terms) {
        if (source.empty()) return 0;
        if (terms.empty()) return evaluate_or_zero(source, what);
        // A formula of its own, standing in for the magnitude, so GetTerm's
        // existing scope walk finds the bindings where it already looks.
        StatFormula holder;
        holder.name = what;
        for (const auto& [id, value] : terms) holder.terms.push_back({id, value});
        bound_ = std::move(holder);
        terms_.push_back(&*bound_);
        const auto result = evaluate_or_zero(source, what);
        terms_.pop_back();
        bound_.reset();
        return result;
    }
    const std::vector<std::string>& errors() const { return errors_; }

private:
    // Player initializer lists in application order.
    std::vector<const StatInitializerList*> resolve_lists() const {
        std::vector<const StatInitializerList*> out;
        if (!input_.lists.empty()) {
            out.reserve(input_.lists.size());
            for (const auto& name : input_.lists)
                if (const auto* l = data_.list_named(name)) out.push_back(l);
            return out;
        }
        out.reserve(4);
        for (const auto* name : {"CombatStats", "Player_Base"})
            if (const auto* l = data_.list_named(name)) out.push_back(l);
        constexpr std::string_view kPrefix = "Player_Base_";
        if (input_.class_name.size() <= 48) {
            char buf[64];
            std::copy_n(kPrefix.data(), kPrefix.size(), buf);
            std::copy_n(input_.class_name.data(), input_.class_name.size(), buf + kPrefix.size());
            if (const auto* l = data_.list_named(std::string_view(buf, kPrefix.size() + input_.class_name.size())))
                out.push_back(l);
        } else if (const auto* l = data_.list_named("Player_Base_" + input_.class_name)) {
            out.push_back(l);
        }
        // Artisanship ratings (design/stat-initializers.json:175, 224 stats,
        // 204 owner-replicated) -- retail sends these as a stat-array delta
        // about 150ms after an artisan item equips (docs/stat-system.md
        // "Artisan stats"). Appended last so the ReplicationIDs of every
        // stat already above keep their positions; only these are new.
        if (const auto* l = data_.list_named("Base_Artisan_Stats")) out.push_back(l);
        return out;
    }
    // `stat` standing on `resolving_` for the length of a scope: a GetStat of
    // it from inside its own expressions reads as a cycle, not as a recursion.
    struct ResolvingScope {
        std::vector<uint64_t>& stack;
        ResolvingScope(std::vector<uint64_t>& s, uint64_t stat) : stack(s) { stack.push_back(stat); }
        ResolvingScope(const ResolvingScope&) = delete;
        ResolvingScope& operator=(const ResolvingScope&) = delete;
        ~ResolvingScope() { stack.pop_back(); }
    };
    // A stat's value before worn gear: the definition's base expression, then
    // each initializer list that names it, in order. The caller holds a
    // `ResolvingScope` for `stat` (the guard `resolve` and `buckets` share).
    float value_before_worn(const StatDefinition& d, uint64_t stat) {
        float value = d.base.empty() ? 0 : evaluate_or_zero(d.base, "base of ", d.name);
        for (const auto* list : lists_) {
            if (const auto init = list->by_stat.find(stat); init != list->by_stat.end()) {
                for (const size_t idx : init->second) {
                    running_totals_.push_back(value);
                    value = evaluate_or_zero(list->stats[idx].expression, "initializer of ", d.name);
                    running_totals_.pop_back();
                }
            }
        }
        return value;
    }
    float resolve(uint64_t stat) {
        if (const auto it = values_.find(stat); it != values_.end()) return it->second;
        if (std::find(resolving_.begin(), resolving_.end(), stat) != resolving_.end()) {
            errors_.push_back("Cycle through stat " + std::to_string(stat));
            return 0;
        }
        const auto* d = data_.definition(stat);
        if (!d) return 0;
        const ResolvingScope scope(resolving_, stat);
        float value = value_before_worn(*d, stat);
        if (const auto worn = equipment_.find(stat); worn != equipment_.end()) value += worn->second;
        // The effects' modifiers, summed or multiplied as the stat's own
        // flags say (`fold_mods`). Summed, `PowerMult`'s 1.0 and Arcane
        // Circle's 1.2 came to 2.2, and Grit's +0.2 on `PhysicalMitigation`
        // -- a share that gets through -- let *more* through. A complement
        // stat takes each mod as a factor of one minus it, which the Guard
        // capture shows: in "aoc character active BLOCK action mode damage
        // taken" (pcap_zip_all.zip) Guard's item arrives at frame 446 and the
        // player's BlockMitigation goes 0.75 -> 0.7125, its
        // PhysicalBlockMitigation 0.707881 -> 0.672487 and its
        // MagicalBlockMitigation 0.75 -> 0.7125, all three x0.95 for
        // `General_Guard_Mitigation`'s 0.05, and all three back at frame 1022
        // when Guard ends.
        if (const auto buff = effects_.find(stat); buff != effects_.end())
            value = static_cast<float>(fold_mods(*d, value, buff->second));
        if (!d->value_min.empty()) value = std::max(value, evaluate_or_zero(d->value_min, "minimum of ", d->name));
        if (!d->value_max.empty()) value = std::min(value, evaluate_or_zero(d->value_max, "maximum of ", d->name));
        values_[stat] = value;
        return value;
    }
    float evaluate_or_zero(const std::string& source, const std::string& what) { return evaluate_or_zero(source, what, {}); }
    // `what` is `prefix` + `name`, built only for an error: every stat a sheet resolves evaluated two to four of
    // these, and each built its string on the heap first.
    float evaluate_or_zero(const std::string& source, std::string_view prefix, std::string_view name) {
        // Variables belong to one script: nested GetStat calls run their own
        // programs, so each evaluation gets a fresh evaluator.
        try {
            Evaluator evaluator(*this);
            return evaluator.run(Parser::cached(source));
        } catch (const std::exception& e) {
            errors_.push_back(std::string(prefix).append(name).append(": ").append(e.what()));
            return 0;
        }
    }
    static float round_half_up(float v) { return std::floor(v + 0.5); }
    static const RecordRef& record(const std::vector<Argument>& args, size_t index, std::string_view function) {
        if (index >= args.size() || !args[index].record) throw ExpressionError(std::string(function) + " expects a record reference");
        return *args[index].record;
    }
    static float number(const std::vector<Argument>& args, size_t index, std::string_view function) {
        if (index >= args.size() || args[index].record || args[index].text) throw ExpressionError(std::string(function) + " expects a number");
        return args[index].number;
    }
    bool reads_creature_owner(const std::vector<Argument>& args) const {
        // These are expression-local handles, never actor GUIDs or wire data.
        return input_.creature_owner && !args.empty() && !args.front().record
            && !args.front().text && args.front().number == 1;
    }
    // The design data's own records by name: a stat, a formula, an equation.
    std::optional<RecordRef> named(std::string_view type, std::string_view name) override {
        if (type == "Stat") if (const auto* d = data_.definition_named(name)) return RecordRef{kStatTypeDefType, d->id};
        if (type == "Formula") if (const auto* f = data_.formula_named(name)) return RecordRef{kStatFormulaType, f->id};
        if (type == "E" || type == "Equation") if (const auto* e = data_.equation_named(name)) return RecordRef{kStatEquationType, e->id};
        return std::nullopt;
    }
    // A bare enum literal, asked for as a value (ExpressionContext::literal).
    // Reuses `extra` rather than a second hook field: a literal's own text
    // always carries "::" (`EBiomeType::TabletopMountains`), which no
    // function name ever does, so there is no collision between "call this
    // function with no arguments" and "this literal" sharing one hook.
    std::optional<float> literal(std::string_view text) override {
        return input_.extra ? input_.extra(text, {}) : std::nullopt;
    }
    float call(std::string_view function, const std::vector<Argument>& args) override {
        // Actor handles normally alias this sheet. Only an explicit
        // creature-owner input separates that actor from the current one.
        //
        // `GetTarget` was the one left out, and it is not a rare word: it is
        // how a self-buff asks about the character it is going on.
        // `Tank_IndomitableSpirit` raises max health by
        // `GetStat(GetTarget(), MaxHealth) * 0.2`, and the throw took the
        // whole modifier with it -- the buff went on the character with its
        // healing half and no health at all, which is what "tut die Stats
        // nicht erhöhen wie die Beschreibung sagt" was.
        if (ci_equals(function, "GetCreatureOwner")) return input_.creature_owner ? 1 : 0;
        if (ci_equals(function, "GetPlayerProfessionLevel") && input_.profession_level) {
            for (const auto& argument : args)
                if (argument.text) {
                    const auto level = input_.profession_level(*argument.text);
                    if (!level) throw ExpressionError("No profession " + *argument.text);
                    return static_cast<float>(*level);
                }
            throw ExpressionError("GetPlayerProfessionLevel without a profession name");
        }
        if (ci_equals(function, "GetOwner") || ci_equals(function, "GetInstigator") || ci_equals(function, "GetSelf")
            || ci_equals(function, "GetActorGuid")
            || ci_equals(function, "GetSource")
            || ci_equals(function, "GetTarget")) return 0;
        if (ci_equals(function, "GetStat")) {
            const auto& ref = record(args, 1, function);
            if (ref.type != kStatTypeDefType) throw ExpressionError("GetStat with a non-stat record");
            if (reads_creature_owner(args)) {
                const auto value = input_.creature_owner->stat
                    ? input_.creature_owner->stat(ref.guid) : std::nullopt;
                if (!value) throw ExpressionError("Creature owner has no stat " + std::to_string(ref.guid));
                return *value;
            }
            return resolve(ref.guid);
        }
        // ponytail: a tool's or a buff's own modification of an artisanship
        // rating is not modelled -- this reads the character's plain stat,
        // the same GetStat already resolves. Upgrade when a tool's own
        // bonus needs to move the gathering roll.
        if (ci_equals(function, "GetArtisanshipModifiedStat")) {
            const auto& ref = record(args, 1, function);
            if (ref.type != kStatTypeDefType) throw ExpressionError("GetArtisanshipModifiedStat with a non-stat record");
            return resolve(ref.guid);
        }
        if (ci_equals(function, "EvalE") || ci_equals(function, "EvalEquation")) {
            const auto& ref = record(args, 0, function);
            const auto* e = data_.equation(ref.guid);
            if (!e) throw ExpressionError("Unknown equation " + std::to_string(ref.guid));
            return evaluate_or_zero(e->equation, "equation ", e->name);
        }
        if (ci_equals(function, "EvalCurve")) {
            const auto& ref = record(args, 0, function);
            const auto* c = data_.curve(ref.guid);
            if (!c) throw ExpressionError("Unknown curve " + std::to_string(ref.guid));
            return c->evaluate(number(args, 1, function));
        }
        if (ci_equals(function, "EvalFormula") || ci_equals(function, "EvalF")) {
            // A formula binds an equation's inputs and then evaluates it.
            // The equation reaches the bindings through GetTerm, so the terms
            // are pushed as a scope for exactly the length of that evaluation
            // -- one formula may be evaluated inside another's term.
            const auto& ref = record(args, 0, function);
            const auto* f = data_.formula(ref.guid);
            if (!f) throw ExpressionError("Unknown formula " + std::to_string(ref.guid));
            const auto* e = data_.equation(f->equation);
            if (!e) throw ExpressionError("Formula " + f->name + " names no equation");
            terms_.push_back(f);
            const auto value = evaluate_or_zero(e->equation, "formula ", f->name);
            terms_.pop_back();
            return value;
        }
        if (ci_equals(function, "GetTerm")) {
            const auto& ref = record(args, 0, function);
            // A term is looked up through the whole enclosing scope, innermost
            // first -- not in the innermost formula alone. The NPC health
            // chain needs this: `NPC_Base_HP` binds the mob's level as a term
            // of `NPC_Base_HP_Owner`, then reaches for it again from inside
            // `NPC_Base_EvenWeight_MaxHP` and `..._CON`, which bind no terms
            // of their own. Reading only the innermost scope left the level at
            // zero there, so the even-weight baseline stopped scaling and the
            // kill reward multiplier grew with every level instead of holding
            // near one (docs/abilities.md).
            for (size_t depth = terms_.size(); depth > 0; --depth) {
                const auto& bound = terms_[depth - 1]->terms;
                const auto it = std::find_if(bound.begin(), bound.end(),
                                             [&](const StatTerm& term) { return term.id == ref.guid; });
                if (it == bound.end()) continue;
                // The term's own expression is evaluated outside the formula
                // that binds it: it is an input, and a term that reached for
                // GetTerm would be reading its own bindings.
                auto scope = std::move(terms_);
                terms_.assign(scope.begin(), scope.begin() + static_cast<std::ptrdiff_t>(depth - 1));
                const auto value = evaluate_or_zero(it->value, "term of ", scope[depth - 1]->name);
                terms_ = std::move(scope);
                return value;
            }
            // An input nothing in scope binds: optional terms are simply
            // absent, which the game reads as nothing. No scope at all is
            // the same answer and used to be a throw (playtest 932faea0),
            // which made a magnitude that binds no term of its own lose its
            // whole modifier over a term a magnitude with one would have read
            // as zero. Four are written that way once the damage records are
            // joined: the Bard's Gambit, whose wager nothing in the static
            // data binds, and the Pensive song's weapon reaction.
            return 0;
        }
        // (playtest 9ff47bac) Whether the two have no standing between them.
        // Answered the same way the effect context answers it and for the
        // same reason: this server models a player and the monsters that
        // fight them, and every pair of those has a standing, so nothing is
        // neutral (world/npc_effect_context.h has the full note).
        if (ci_equals(function, "IsNeutral")) return 0;
        if (ci_equals(function, "GetCharacterLevel") || ci_equals(function, "GetNPCLevel"))
            return reads_creature_owner(args) ? input_.creature_owner->level : input_.level;
        // Unset, the player stands at the level of whoever this sheet is for,
        // which is the level gap of nothing.
        if (ci_equals(function, "GetPlayerLevel") || ci_equals(function, "GetPlayerLootMaxLevel"))
            return input_.player_level ? static_cast<float>(input_.player_level)
                                       : static_cast<float>(input_.level);
        if (ci_equals(function, "GetNpcEliteRank")) return static_cast<float>(input_.elite_rank);
        if (ci_equals(function, "GetNpcStatDistribution")) {
            // GetNpcStatDistribution(owner, EStatDistributionStat::Constitution)
            if (args.size() < 2 || !args[1].text) throw ExpressionError("GetNpcStatDistribution wants a stat name");
            auto name = *args[1].text;
            if (const auto colons = name.rfind("::"); colons != std::string::npos) name = name.substr(colons + 2);
            const auto it = input_.stat_distribution.find(name);
            if (it == input_.stat_distribution.end()) return kEvenStatDistribution;
            float total = 0;
            for (const auto& [_, weight] : input_.stat_distribution) total += static_cast<float>(weight);
            if (total <= 0) return kEvenStatDistribution;
            return static_cast<float>(it->second) / total;
        }
        if (ci_equals(function, "GetStatInitRunningTotal")) {
            if (running_totals_.empty()) throw ExpressionError("GetStatInitRunningTotal outside an initializer");
            return running_totals_.back();
        }
        if (ci_equals(function, "Float")) return number(args, 0, function);
        if (ci_equals(function, "Round")) return round_half_up(number(args, 0, function));
        if (ci_equals(function, "Floor")) return std::floor(number(args, 0, function));
        // `selectFloat` in lower case is not a typo to be pitied: one record
        // writes it that way -- `Tank_Vengeance_TempHP` -- and the design
        // language accepts it, so the temporary health that skill grants was
        // being thrown away over a capital letter. Case-insensitive dispatch
        // (above) is what catches it now, the same as `Float`/`float` and
        // `Max`/`max`.
        if (ci_equals(function, "SelectFloat") || ci_equals(function, "SelectInt"))
            return number(args, 0, function) != 0 ? number(args, 1, function) : number(args, 2, function);
        if (ci_equals(function, "Abs")) return std::abs(number(args, 0, function));
        if (ci_equals(function, "Ceil")) return std::ceil(number(args, 0, function));
        if (ci_equals(function, "Int")) return std::trunc(number(args, 0, function));
        if (ci_equals(function, "IsInCombat")) return input_.in_combat ? 1 : 0;
        // Not answered on purpose, both of them, and the throw is the point:
        //
        //   GetPrimaryArchetype is compared against an enum literal --
        //   `GetPrimaryArchetype(GetTarget()) == ECharacterClass::Mage` --
        //   and this language carries an enum name as text, so a number
        //   returned here compares false against every class. Six potions
        //   would go from failing loudly to being silently inert.
        //   GetHealthPercentage has no answer in a sheet with no damage in
        //   it. Saying 1.0 is saying "never hurt", which is what
        //   Zombie_VigorOfDeath_Heal scales by.
        //
        // A wrong number that looks like an answer costs more than a
        // refusal, because only the refusal reaches
        // src/tools/audit_effect_expressions.cpp.
        if (ci_equals(function, "IsMoving") || ci_equals(function, "IsUnkillable")) return 0;
        if (ci_equals(function, "Lerp")) return number(args, 0, function)
            + (number(args, 1, function) - number(args, 0, function)) * number(args, 2, function);
        // Clamp(value, min, max). The exported data is not consistent about
        // the order: the commodity price equations read as Clamp(min, max,
        // value), while `NPC_Base_Reward_Multiplier` -- the one this server
        // evaluates -- reads as value first. Value first is what the retail
        // numbers agree with: a level one `Goblin_LanguidGoblin` pays 68
        // experience, which is the kill curve times a clamp of 1.3648, and
        // the other order cannot produce it (docs/abilities.md). The
        // commodity equations are not evaluated anywhere yet; whichever way
        // they are meant to be read, they do not reach this function.
        if (ci_equals(function, "Max")) return std::max(number(args, 0, function), number(args, 1, function));
        if (ci_equals(function, "Min")) return std::min(number(args, 0, function), number(args, 1, function));
        if (ci_equals(function, "Clamp")) {
            const auto value = number(args, 0, function);
            return std::min(std::max(value, number(args, 1, function)), number(args, 2, function));
        }
        // Whether this NPC carries the gameplay tag or a child of it
        // ("npc.stature.rareSpawn" matches itself and "npc.stature.rareSpawn.*",
        // case-insensitively, as `items::gameplay_tag_matches` does for loot).
        // `RareSpawn_Reward_Mod` (0x5429e810f54f0001) asks
        // `DoesNPCContainTag("npc.stature.rareSpawn")` to scale
        // `NPC_Base_Reward_Multiplier` by 1.5 / 2.0 / 2.5 / 3.0 / 3.5 across
        // elite ranks 0..4.
        if (ci_equals(function, "DoesNPCContainTag")) {
            if (args.empty() || !args.back().text) throw ExpressionError("DoesNPCContainTag expects a tag name");
            const std::string_view asked = *args.back().text;
            if (asked.empty()) return 0;
            for (const auto& carried : input_.npc_tags) {
                if (carried.size() < asked.size()) continue;
                if (!ci_equals(std::string_view(carried.data(), asked.size()), asked)) continue;
                if (carried.size() == asked.size() || carried[asked.size()] == '.') return 1;
            }
            return 0;
        }
        // No ability is progressed on the server yet, so a song is at its start.
        if (ci_equals(function, "GetAbilityProgressRatio")) return 0;
        // Whether a skill (or one of its ranks) was bought. Costs, cooldowns
        // and charge counts read it -- `General_Dodge` cuts its 0.65 s to 0.4,
        // Art of War takes the Forms' Momentum cost away, Quick Wit gets a
        // second charge. The id is the last argument; the tree before it, when
        // it is a record, narrows the answer to ranks bought in that tree. The
        // character answers (`StatSheetInput::skill_purchased`).
        // A skill id is not unique to one tree (128 of the 1000 in
        // design/skill-trees.json stand in more than one), which is why the tree counts.
        if (ci_equals(function, "GetSkillPurchased")) {
            if (args.empty()) return 0;
            const auto& id = record(args, args.size() - 1, function);
            const uint64_t tree = args.size() >= 3 && args[args.size() - 2].record ? args[args.size() - 2].record->guid : 0;
            if (reads_creature_owner(args)) {
                const auto& purchased = input_.creature_owner->skill_purchased;
                return purchased && purchased(tree, id.guid) ? 1 : 0;
            }
            return input_.skill_purchased && input_.skill_purchased(tree, id.guid) ? 1 : 0;
        }
        // (playtest 0463921d) How many of that effect stand on this
        // character. The record is the last argument; whichever actor the
        // expression names ahead of it is this one, because a sheet only ever
        // describes itself.
        if (ci_equals(function, "GetEffectCount")) {
            if (args.empty()) return 0;
            const auto& effect = record(args, args.size() - 1, function);
            if (reads_creature_owner(args))
                return static_cast<float>(std::count(input_.creature_owner->standing_effects.begin(),
                    input_.creature_owner->standing_effects.end(), effect.guid));
            return static_cast<float>(std::count(input_.standing_effects.begin(),
                                                 input_.standing_effects.end(), effect.guid));
        }
        // Still zero. The tags an effect carries are not on the sheet's
        // input -- only the records are -- so this would have to answer by
        // looking each record's tags up in design data the sheet does not
        // hold. Answering zero is wrong for the abilities that read it;
        // answering a guess would be worse.
        if (ci_equals(function, "GetEffectCountByTag")) return 0;
        if (ci_equals(function, "EquippedItemInSlotHasTag")) {
            if (args.size() >= 2 && args[0].text && args[1].text && *args[0].text == "EEquipSlot::Secondary" && *args[1].text == "Item.Gear.Weapon.Shield")
                return input_.shield_equipped ? 1 : 0;
            return 0;
        }
        // A caller's own functions -- the gathering roll's Rand/RandRange,
        // GetRolledItemQuality and the rest (world/gathering.h) -- get a
        // turn before this sheet refuses the call outright.
        if (input_.extra) if (const auto answer = input_.extra(function, args)) return *answer;
        throw ExpressionError("Unknown function " + std::string(function));
    }

    const StatDesignData& data_;
    StatSheetInput input_;
    std::vector<const StatInitializerList*> lists_;
    const std::set<uint64_t>* base_stat_set_ = nullptr;
    bool has_extra_effect_stats_ = false;
    mutable std::set<uint64_t> stat_set_;
    mutable bool stat_set_built_ = false;
    std::unordered_map<uint64_t, float> equipment_, values_;
    std::unordered_map<uint64_t, std::vector<float>> effects_;   // per stat, one entry per modifier
    std::vector<uint64_t> resolving_;
    std::vector<float> running_totals_;
    // The formulas being evaluated, innermost last; GetTerm reads the last.
    std::vector<const StatFormula*> terms_;
    // A caller's own bindings, standing in as a formula while they are in
    // scope. One at a time: a magnitude's expression cannot nest another.
    std::optional<StatFormula> bound_;
    static std::string terms_scope_name(const std::vector<const StatFormula*>& scope) {
        return scope.empty() ? std::string("a formula") : scope.back()->name;
    } // one per initializer being evaluated (nested through GetStat)
    std::vector<std::string> errors_;
};
}
