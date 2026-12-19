#pragma once
// The stat system's design data, as exported from the client by
// design generator (design/stat-definitions.json, stat-initializers.json,
// stat-equations.json, stat-curves.json; see docs/stat-system.md).
#include "stats/rich_curve.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aoc::stats {

// Design type ids that record references (`$#type:guid$`) name.
constexpr uint64_t kStatTypeDefType = 5365104778484440215ULL;
constexpr uint64_t kStatEquationType = 7180619218012719533ULL;
constexpr uint64_t kStatCurveType = 7037248826340794574ULL;
constexpr uint64_t kEffectType = 3377240744094973029ULL;
constexpr uint64_t kStatFormulaType = 4547065559311335368ULL;

// EReplicationRules bits of FStatTypeDefRecord::Replication.
enum ReplicationRules : uint8_t { kRepNone = 0, kRepAutonomous = 1, kRepSimulated = 2, kRepProxy = 4 };

// What a stat does when its owner spawns, dies or is revived
// (`EStatResetBehavior`, docs/client type layout): nothing, down to its minimum, up to
// its maximum, or recomputed from its base. `Unknown` is the export's "?" --
// eighteen records in the stat map are not stat definitions and their flag
// byte is not theirs to read (design generator) -- and is treated as
// `None`, since a reset that cannot be read is not one to perform.
enum class StatReset { None, SetMin, SetMax, Refresh, Unknown };

inline StatReset stat_reset_of(std::string_view name) {
    if (name == "set_min") return StatReset::SetMin;
    if (name == "set_max") return StatReset::SetMax;
    if (name == "refresh") return StatReset::Refresh;
    if (name == "none") return StatReset::None;
    return StatReset::Unknown;
}

struct StatDefinition {
    struct GrantedEffect {
        uint64_t effect_id = 0;
        std::string should_grant;
        int32_t stacks = 1;
    };
    uint64_t id = 0;
    std::string name;
    std::string type;                // float, int32, bool, float_array
    std::string base, value_min, value_max, regen_rate;
    std::vector<GrantedEffect> granted_effects;
    uint8_t replication = 0;
    bool hidden = false, persist_value = false, regen_while_dead = false, recalculate_on_combat_state = false;
    bool replicates_base_and_equipment_buckets = false;
    StatReset on_spawn = StatReset::None, on_death = StatReset::None, on_revive = StatReset::None;
    // How the stat's modifiers combine: `bClampStatFinalValue` (+0x7A),
    // `bMultiplyStatMods` (+0x7B) and `bMultiplyCompliment` (+0x7C) of
    // FStatTypeDefRecord. The client folds a stat's mods as a product only
    // when the first two are both set (protocol-ref, protocol-ref), and as a
    // product of `1 - mod` when the third is set as well (protocol-ref). 42
    // real stats multiply: 25 as compliments -- every *Mitigation, the
    // Penetrations, SiegeMitigation and `Bard_Inspiration->Inspired` -- and
    // 17 plain, DamageMult, PowerMult, HealingMult, GravityScale, the
    // *PowerMults and the *DamageMults. Every one of them has the clamp flag
    // too. See `fold_mods`.
    bool clamp_final_value = false, multiply_stat_mods = false, multiply_compliment = false;
    bool multiplies_mods() const { return clamp_final_value && multiply_stat_mods; }
    bool replicated_to_owner() const { return (replication & kRepAutonomous) != 0; }
    /// A stat that moves on a clock of its own: it has a rate and reaches
    /// its owner. The three pools are these too and are kept by `VitalPool`
    /// instead. This answers *decay* and nothing else -- `Tank_Courage` has
    /// no rate and is a resource all the same, which is a lesson this rule
    /// cost once (docs/abilities.md).
    bool has_own_rate() const {
        return replicated_to_owner() && !regen_rate.empty() && regen_rate != "0";
    }
    /// A stat a moment in its owner's life resets. Ten of them beside the
    /// pools, the class resources and the `Status_*` counters among them.
    bool has_lifecycle() const {
        const auto set = [](StatReset r) { return r != StatReset::None && r != StatReset::Unknown; };
        return replicated_to_owner() && type == "float"
            && (set(on_spawn) || set(on_death) || set(on_revive));
    }
};

/// A stat's value with the modifiers effects hold on it folded in, the way
/// the client's stats component folds them (CL439850, protocol-ref-
/// protocol-ref applying one, protocol-ref-protocol-ref taking one off):
///
///   additive      value + (the mods summed)
///   multiply      value * (the mods multiplied)        a mod within 1e-8 of 0 is skipped
///   compliment    value * (each 1 - mod, multiplied)   a mod within 1e-8 of 1 is skipped
///
/// The client keeps three floats per stat -- two buckets and the mods'
/// accumulator -- and totals them as a sum, or as a product when the stat
/// multiplies; `value` here is the two buckets already put together, which
/// is this server's reading (which bucket is base and which is gear was not
/// read, and an NPC's second bucket being one is inferred). The accumulator
/// is a float, each step taken in double and rounded back, as the client
/// does.
///
/// So `Status_Volatile`'s -0.15 on `MagicalMitigation` -- the share of a hit
/// that gets through -- is x1.15, and the capture agrees to the last bit:
/// Prismatic Beam's 103.813 lands as 119.385 on a Volatile target, a ratio
/// of 1.14999997, float32(1.15) (pcaps/mage_combat_ability_rotation.zip,
/// hit confirmations 163-454). Read as a sum, the same debuff would have
/// protected what it hits. `Tank_Grit_Mitigation`'s +0.2 is x0.8,
/// `Mage_ArcaneCircle_Power`'s 1.2 on `MagicalPowerMult` is x1.2.
///
/// Not clamped here: the bounds are the definition's expressions, which the
/// caller evaluates and applies to what comes out.
inline double fold_mods(const StatDefinition& definition, double value, std::span<const float> mods) {
    if (!definition.multiplies_mods()) {
        float sum = 0;
        for (const auto mod : mods) sum = static_cast<float>(static_cast<double>(sum) + mod);
        return static_cast<float>(value) + sum;
    }
    float product = 1.0f;
    for (const auto mod : mods) {
        const double by = mod;
        if (definition.multiply_compliment) {
            if (std::abs(by - 1.0) > 1e-8) product = static_cast<float>((1.0 - by) * product);
        } else if (std::abs(by) > 1e-8) {
            product = static_cast<float>(product * by);
        }
    }
    return static_cast<float>(value) * product;
}

/// A bound written as a plain number -- `0`, `1`, `0.2`, which is how every
/// multiplying stat writes its `value_min` and `value_max` -- or nothing, for
/// an empty bound or one that is an expression, which takes a sheet to
/// evaluate.
inline std::optional<double> literal_bound(const std::string& source) {
    if (source.empty()) return std::nullopt;
    char* end = nullptr;
    const double value = std::strtod(source.c_str(), &end);
    while (end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (!end || end == source.c_str() || *end || !std::isfinite(value)) return std::nullopt;
    return value;
}

struct StatInitializer { uint64_t stat_id = 0; std::string expression; };
struct StatInitializerList {
    uint64_t id = 0;
    std::string name;
    std::vector<StatInitializer> stats;
    // Indices into `stats` with non-empty expressions, per stat id, in list order.
    // Built once at load time so StatSheet never rebuilds an initializer map per evaluation.
    std::unordered_map<uint64_t, std::vector<size_t>> by_stat;
};
struct StatEquation { uint64_t id = 0; std::string name, equation; };

// A formula is not an equation. It carries no expression of its own: it names
// an equation and binds that equation's inputs, each a term id with an
// expression (docs/stat-system.md). `NPC_Base` is written against these, so an
// NPC's stats cannot be computed without them.
struct StatTerm { uint64_t id = 0; std::string value; bool optional = false; };
struct StatFormula { uint64_t id = 0; std::string name; uint64_t equation = 0; std::vector<StatTerm> terms; };

// A curve key is UE's FRichCurveKey: time, value, interpolation mode and the
// arrive/leave tangents a cubic span is bent by (stats/rich_curve.h).
using CurveKey = RichKey;
struct StatCurve {
    uint64_t id = 0;
    std::string name;
    std::vector<CurveKey> keys; // ascending time
    // UE's FRichCurve::Eval (stats/rich_curve.h): constant holds the key's
    // value until the next, linear is a straight line, cubic is UE's Bezier
    // span bent by the left key's leave and the right key's arrive tangent;
    // outside the key range the end values.
    //
    // Cubic is not linear and the difference decides real numbers: a mob's
    // rank-zero health boost runs 0.8 at level 0 to 1.0 at level 25, and at
    // level one that is 0.80094 cubic against 0.808 linear -- the gap between
    // a goblin's health landing on the retail server's value and missing it
    // by a percent (docs/stat-system.md).
    //
    // The tangents decide them too. The export used to carry none, and every
    // cubic span was evaluated flat (3t^2 - 2t^3, which a zero-tangent span
    // still gives to the bit). Four curves are bent by theirs
    // (design generator): NPC_LowLevelOffset_MaxHealth puts
    // a level 4 Skeleton at 309.156 health, the retail server's number, where
    // the flat span gave 400.459, and NPC_EliteRankGrowth_Rank0_Boost_Damage
    // is 0.68457 at level 8 where it gave 0.6299 (docs/stat-system.md,
    // "Curve tangents").
    //
    // On a key's own time the span that key starts decides, as UE's lower
    // bound picks it. That differs from the old reading only on a constant
    // key: Crate_TurnIn_Mult(26) is 1.0, the key at 26, not 1.2 -- which is
    // what world/trade_payout.h's own brackets already said.
    float evaluate(float x) const { return rich_curve_eval(keys, x); }
};

class StatDesignData {
public:
    // `formulas` may be empty: a deployment without the export keeps working,
    // with every EvalFormula refused the way it was before they existed.
    struct Paths { std::string definitions, initializers, equations, curves, formulas; };
    static StatDesignData load(const Paths& paths,
                               const std::filesystem::path& design_corrections = {}) {
        StatDesignData data;
        for (const auto& row : records(paths.definitions)) {
            StatDefinition d;
            d.id = id_of(row.at("stat_id"));
            d.name = row.at("name");
            d.type = row.at("stat_type");
            d.base = row.at("base"); d.value_min = row.at("value_min"); d.value_max = row.at("value_max"); d.regen_rate = row.at("regen_rate");
            d.replication = row.at("replication").get<uint8_t>();
            d.hidden = row.at("hidden"); d.persist_value = row.at("persist_value");
            d.regen_while_dead = row.at("regen_while_dead"); d.recalculate_on_combat_state = row.at("recalculate_on_combat_state");
            d.replicates_base_and_equipment_buckets = row.at("replicates_base_and_equipment_buckets");
            d.clamp_final_value = row.value("clamp_final_value", false);
            d.multiply_stat_mods = row.value("multiply_stat_mods", false);
            d.multiply_compliment = row.value("multiply_compliment", false);
            d.on_spawn = stat_reset_of(row.value("on_spawn", "none"));
            d.on_death = stat_reset_of(row.value("on_death", "none"));
            d.on_revive = stat_reset_of(row.value("on_revive", "none"));
            if (const auto granted = row.find("granted_effects");
                granted != row.end() && granted->is_array()) {
                for (const auto& entry : *granted) {
                    StatDefinition::GrantedEffect item;
                    item.effect_id = id_of(entry.at("effect_id"));
                    item.should_grant = entry.value("should_grant", std::string{});
                    item.stacks = entry.value("stacks", 1);
                    d.granted_effects.push_back(std::move(item));
                }
            }
            if (!d.granted_effects.empty()) data.definitions_with_granted_effects_.push_back(d.id);
            data.definitions_.emplace(d.id, std::move(d));
        }
        for (const auto& row : records(paths.initializers)) {
            StatInitializerList list;
            list.id = id_of(row.at("list_id"));
            list.name = row.at("name");
            for (const auto& entry : row.at("stats")) {
                const size_t idx = list.stats.size();
                list.stats.push_back({id_of(entry.at("stat_id")), entry.at("expression")});
                if (!list.stats.back().expression.empty())
                    list.by_stat[list.stats.back().stat_id].push_back(idx);
            }
            data.lists_by_name_.emplace(list.name, list.id);
            data.lists_.emplace(list.id, std::move(list));
        }
        for (const auto& row : records(paths.equations)) {
            StatEquation e{id_of(row.at("equation_id")), row.at("name"), row.at("equation")};
            data.equations_.emplace(e.id, std::move(e));
        }
        if (!paths.formulas.empty()) {
            std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> term_rewrites;
            const auto corrections_path = design_corrections.empty()
                ? (std::filesystem::path(paths.formulas).parent_path().parent_path() / "config" / "design-corrections.json")
                : design_corrections;
            if (std::ifstream corr_in(corrections_path); corr_in) {
                const auto corr = nlohmann::json::parse(corr_in, nullptr, false);
                if (corr.is_object()) {
                    for (const auto& rule : corr.value("formula_term_rewrites", nlohmann::json::array())) {
                        if (!rule.is_object()) continue;
                        const auto fname = rule.value("formula", std::string{});
                        const auto from = rule.value("from", std::string{});
                        const auto to = rule.value("to", std::string{});
                        if (!fname.empty() && !from.empty())
                            term_rewrites[fname].emplace_back(from, to);
                    }
                }
            }
            for (const auto& row : records(paths.formulas)) {
                StatFormula f;
                f.id = id_of(row.at("formula_id"));
                f.name = row.at("name");
                f.equation = id_of(row.at("equation_id"));
                for (const auto& term : row.at("terms"))
                    f.terms.push_back({id_of(term.at("term_id")), term.at("value"),
                                       term.value("optional", false)});
                if (const auto rw = term_rewrites.find(f.name); rw != term_rewrites.end())
                    for (auto& term : f.terms)
                        for (const auto& [from, to] : rw->second)
                            if (term.value == from) term.value = to;
                data.formulas_.emplace(f.id, std::move(f));
            }
        }
        for (const auto& row : records(paths.curves)) {
            StatCurve c;
            c.id = id_of(row.at("curve_id"));
            c.name = row.at("name");
            // The tangents are optional: an export from before
            // design generator carries none, and its cubic
            // spans keep the flat reading they always had.
            const auto curve_float = [&](double value) {
                // a321daa's finite-key guard, checked before narrowing:
                // a valid JSON double such as 1e100 is not a runtime float.
                if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
                    throw std::invalid_argument("Stat curve " + c.name + " has a key outside finite float range");
                return static_cast<float>(value);
            };
            for (const auto& key : row.at("keys")) {
                CurveKey k;
                k.time = curve_float(key.at("time").get<double>());
                k.value = curve_float(key.at("value").get<double>());
                const auto& interp = key.at("interp");
                k.interp = interp == "constant" ? kRichConstant : interp == "cubic" ? kRichCubic : kRichLinear;
                k.arrive = curve_float(key.value("arrive_tangent", 0.0));
                k.leave = curve_float(key.value("leave_tangent", 0.0));
                c.keys.push_back(k);
            }
            std::stable_sort(c.keys.begin(), c.keys.end(),
                             [](const CurveKey& a, const CurveKey& b) { return a.time < b.time; });
            data.curves_.emplace(c.id, std::move(c));
        }
        if (data.definitions_.empty() || data.lists_.empty()) throw std::invalid_argument("Stat design data is incomplete");
        data.definitions_by_name_ = index_by_name(data.definitions_);
        data.equations_by_name_ = index_by_name(data.equations_);
        data.formulas_by_name_ = index_by_name(data.formulas_);
        data.curves_by_name_ = index_by_name(data.curves_);
        if (const auto* damage_mod = data.formula_named("DamageMod")) {
            data.damage_mod_equation_id_ = damage_mod->equation;
            for (const auto& term : damage_mod->terms) {
                if (term.value.find("CalculateDamageMultiplier") != std::string::npos)
                    data.damage_mult_term_id_ = term.id;
                else if (term.value.find("CalculateDamageCritical") != std::string::npos)
                    data.critical_damage_term_id_ = term.id;
                else if (term.value.find("CalculateDamagePenetration") != std::string::npos)
                    data.penetration_term_id_ = term.id;
            }
        }
        if (const auto* crit = data.formula_named("UniversalCriticalChance")) {
            for (const auto& term : crit->terms) {
                if (term.value.find("GetInstigator()") != std::string::npos) {
                    data.critical_chance_term_id_ = term.id;
                    break;
                }
            }
        }
        if (const auto* miss = data.formula_named("UniversalMissChance")) {
            for (const auto& term : miss->terms) {
                if (term.value.find("GetInstigator()") != std::string::npos) {
                    data.accuracy_term_id_ = term.id;
                    break;
                }
            }
        }
        for (const uint64_t stat_id : data.definitions_with_granted_effects_) {
            const auto* def = data.definition(stat_id);
            if (!def) continue;
            for (const auto& grant : def->granted_effects) {
                if (grant.effect_id && grant.should_grant.find("> 0.0") != std::string::npos)
                    data.positive_stat_passives_.push_back({def->name, def->id, grant.effect_id});
            }
        }
        const auto* combat = data.list_named("CombatStats");
        const auto* base = data.list_named("Player_Base");
        const auto* artisan = data.list_named("Base_Artisan_Stats");
        constexpr std::string_view kPlayerBasePrefix = "Player_Base_";
        for (const auto& [id, list] : data.lists_) {
            if (!list.name.starts_with(kPlayerBasePrefix)) continue;
            std::set<uint64_t> stats;
            for (const auto* part : {combat, base, &list, artisan})
                if (part) for (const auto& init : part->stats) stats.insert(init.stat_id);
            data.player_stat_sets_.emplace(list.name.substr(kPlayerBasePrefix.size()), std::move(stats));
        }
        return data;
    }

    struct PositiveStatPassive {
        std::string stat_name;
        uint64_t stat_id = 0;
        uint64_t effect_id = 0;
    };

    /// DamageMod, UniversalCriticalChance and UniversalMissChance ids, resolved from design/stat-formulas.json.
    uint64_t damage_mod_equation_id() const { return damage_mod_equation_id_; }
    uint64_t damage_mult_term_id() const { return damage_mult_term_id_; }
    uint64_t critical_damage_term_id() const { return critical_damage_term_id_; }
    uint64_t penetration_term_id() const { return penetration_term_id_; }
    uint64_t critical_chance_term_id() const { return critical_chance_term_id_; }
    uint64_t accuracy_term_id() const { return accuracy_term_id_; }
    /// Stat-granted passives activated when their stat is > 0.0 (design/stat-definitions.json).
    const std::vector<PositiveStatPassive>& positive_stat_passives() const { return positive_stat_passives_; }

    const StatDefinition* definition(uint64_t id) const { return find(definitions_, id); }
    /// By name, hashed (`index_by_name`): a sheet refresh, a damage
    /// multiplier and every resource decay read stats this way, and the scan
    /// over all 1364 definitions it replaced cost microseconds a call (#973).
    const StatDefinition* definition_named(std::string_view name) const { return find_named(definitions_, definitions_by_name_, name); }
    const StatInitializerList* list(uint64_t id) const { return find(lists_, id); }
    const StatInitializerList* list_named(std::string_view name) const {
        const auto it = lists_by_name_.find(name);
        return it == lists_by_name_.end() ? nullptr : list(it->second);
    }
    /// Prebuilt immutable stat id set for a player class's default initializer lists, or nullptr if no Player_Base_<class> exists.
    const std::set<uint64_t>* player_stat_set(std::string_view class_name) const {
        const auto it = player_stat_sets_.find(class_name);
        return it == player_stat_sets_.end() ? nullptr : &it->second;
    }
    const StatEquation* equation(uint64_t id) const { return find(equations_, id); }
    const StatFormula* formula(uint64_t id) const { return find(formulas_, id); }
    /// By the record's name, for a reference written `$E:Coeff_Power$` or
    /// `$Formula:DamageMod$` rather than by id.
    const StatEquation* equation_named(std::string_view name) const { return find_named(equations_, equations_by_name_, name); }
    const StatFormula* formula_named(std::string_view name) const { return find_named(formulas_, formulas_by_name_, name); }
    const StatCurve* curve(uint64_t id) const { return find(curves_, id); }
    /// By the record's name ("Base_Kill_XP"): a processing job's adventuring
    /// XP reads two curves by name (world/artisan_xp.h).
    const StatCurve* curve_named(std::string_view name) const { return find_named(curves_, curves_by_name_, name); }
    /// For the operator's design overrides (features/live_rates/data/design_overrides.h): a curve key's value or an equation's text,
    /// patched in place on the copy a creature's loot roll reads (DesignLibrary::apply_design_overrides). The names index ids, so
    /// nothing derived goes stale; the DamageMod and critical term ids are read off formulas, which are not patched.
    StatCurve* mutable_curve(uint64_t id) {
        const auto it = curves_.find(id);
        return it == curves_.end() ? nullptr : &it->second;
    }
    StatEquation* mutable_equation(uint64_t id) {
        const auto it = equations_.find(id);
        return it == equations_.end() ? nullptr : &it->second;
    }
    const std::map<uint64_t, StatDefinition>& definitions() const { return definitions_; }
    const std::vector<uint64_t>& definitions_with_granted_effects() const {
        return definitions_with_granted_effects_;
    }
    /// Every formula, for a census over what binds a given term (test_effect_engine).
    const std::map<uint64_t, StatFormula>& formulas() const { return formulas_; }
    /// Every curve, for a census over how they evaluate (test_npc_stats).
    const std::map<uint64_t, StatCurve>& curves() const { return curves_; }

private:
    template <class M> static const typename M::mapped_type* find(const M& m, uint64_t id) {
        const auto it = m.find(id);
        return it == m.end() ? nullptr : &it->second;
    }
    // A record's name to its id, hashed, looked up by `string_view` without
    // building a string. It holds ids rather than pointers, so a copy of the
    // data answers with its own records and never with the original's.
    struct NameHash {
        using is_transparent = void;
        size_t operator()(std::string_view name) const noexcept { return std::hash<std::string_view>{}(name); }
    };
    using NameIndex = std::unordered_map<std::string, uint64_t, NameHash, std::equal_to<>>;
    // Names are not unique: 15 definition names are carried by more than one
    // record (Weapon_Wand_Hit by five), 2 equation names and 1 formula name
    // by two. The records are walked in ascending id and the first one a
    // name meets stays, so a name gives the lowest id, the record the linear
    // scan this replaced returned.
    template <class M> static NameIndex index_by_name(const M& records) {
        NameIndex index;
        index.reserve(records.size());
        for (const auto& [id, record] : records) index.try_emplace(record.name, id);
        return index;
    }
    template <class M>
    static const typename M::mapped_type* find_named(const M& records, const NameIndex& index, std::string_view name) {
        const auto it = index.find(name);
        return it == index.end() ? nullptr : find(records, it->second);
    }
    static uint64_t id_of(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }
    static nlohmann::json records(const std::string& path) {
        std::ifstream in(path);
        if (!in) throw std::invalid_argument("Cannot open " + path);
        nlohmann::json document;
        in >> document;
        return document.at("records");
    }
    std::map<uint64_t, StatDefinition> definitions_;
    std::vector<uint64_t> definitions_with_granted_effects_;
    std::map<uint64_t, StatInitializerList> lists_;
    NameIndex lists_by_name_;
    std::unordered_map<std::string, std::set<uint64_t>, NameHash, std::equal_to<>> player_stat_sets_;
    std::map<uint64_t, StatEquation> equations_;
    std::map<uint64_t, StatFormula> formulas_;
    std::map<uint64_t, StatCurve> curves_;
    // Built once by `load`, the only place the records above are written.
    NameIndex definitions_by_name_, equations_by_name_, formulas_by_name_, curves_by_name_;
    uint64_t damage_mod_equation_id_ = 0;
    uint64_t damage_mult_term_id_ = 0;
    uint64_t critical_damage_term_id_ = 0;
    uint64_t penetration_term_id_ = 0;
    uint64_t critical_chance_term_id_ = 0;
    uint64_t accuracy_term_id_ = 0;
    std::vector<PositiveStatPassive> positive_stat_passives_;
};
}
