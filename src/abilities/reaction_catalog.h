#pragma once
// The reactions and hit mods of the effect records (design/effect-reactions.json,
// docs/abilities.md "Reactions").
//
// An effect standing on a combatant can answer what happens to it: a
// reaction binds an event -- the owner hits something, is hit, consumes an
// ability, dies -- to a trigger expression over that event and to the hits
// it fires when the trigger passes, on the owner, on the hit's instigator or
// on its targets. The passives the skill tree grants are made of these:
// `Fighter_Passive_Momentum` reacts to every damaging hit of its owner with
// `Fighter_CombatMomentum_Gen_1`, `Tank_Passive_Courageous` to a weapon
// combo's last step, `Cleric_DivinePower_Gen` to a heal. A hit mod lays stat
// mods on a hit when its trigger passes -- `bLock`'s is any hit another actor
// lands on its owner -- and is read here and not applied in general; Guard's
// block names `bLock` by name (abilities/guard_block.h).
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::abilities {

/// The design record types a trigger compares against
/// (`GetRecordTypeId(GetHitSourceRecord(GetHitEvent())) != GetReactionTypeId()`).
inline constexpr uint64_t kReactionType = 0x5488762bb16d13f8ULL;
inline constexpr uint64_t kHitModType = 0x3b3fd106c4e41982ULL;
inline constexpr uint64_t kHitRecordType = 3672506661632452365ULL;
inline constexpr uint64_t kAbilityRecordType = 1841048597116038327ULL;

/// Which events a reaction listens to (`FAbilitySystemEventSelector`).
struct ReactionEvents {
    bool owner_hits = false, owner_is_hit = false;                 // hit events
    bool ability_trigger = false, ability_consume = false;         // ability events
    bool owner_dies = false;                                       // stat events
    std::vector<std::string> others;                               // what this server does not fire
};

/// Whom a reaction's hits come from and land on (`EReactionTarget`, a
/// uint16 bitmask: Owner 1, Instigator 2, HitSource 4, Targets 8,
/// HitInstigator 16, and ten more for a pet or an instigator's instigator
/// this server does not model -- client type layout
/// client type layout).
struct ReactionTargets {
    bool owner = false, instigator = false, targets = false, hit_source = false;
    // Whoever fired the event this reaction answers -- the striker of an
    // `OwnerIsHit`, the owner of a `Consume`, the killer of an `OwnerDies`
    // (`EffectEngine::owner_hits`/`owner_is_hit`/`ability_consumed`/
    // `owner_dies`, the `instigator` each hands `react()`). Distinct from
    // `instigator` above, which is the standing effect's own instigator
    // (`GetEffectInstigator()`) -- retail resolves the two through separate
    // client lookups (docs/abilities.md, "`HitInstigator` lands, and a
    // reaction's own Health moves").
    bool hit_instigator = false;
    bool hit_instigators_pet = false;
    std::vector<std::string> others;
};

struct ReactionHit {
    uint64_t id = 0;
    std::string name;
};

struct Reaction {
    uint64_t id = 0;
    std::string name;
    ReactionEvents events;
    std::string trigger;             // empty passes
    bool evaluate_applying_hit = false;
    ReactionTargets instigator, targets;
    std::vector<ReactionHit> hits;
    int instigator_proc_limit = 0;   // zero: no limit
    int global_proc_limit = 0;
    bool proc_on_apply = false;
};

struct HitModPostProcess {
    uint64_t target_stat = 0;
    std::string expression;
};

struct HitModTerm {
    uint64_t term_id = 0;
    std::string expression;
    bool optional = false;
    bool keep_beyond_scope = false;
    std::string filter;
    std::string merge;
};

struct HitMod {
    uint64_t id = 0;
    std::string name;
    std::string trigger;
    std::vector<std::string> stat_mods;   // magnitude names
    std::vector<HitModPostProcess> stat_mod_post_process;
    std::vector<HitModTerm> terms;
};

class ReactionCatalog {
public:
    static ReactionCatalog load(const std::filesystem::path& path) {
        ReactionCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("effects", nlohmann::json::array())) {
            const auto effect = identifier(entry, "effect_id");
            if (!effect) continue;
            auto& row = catalog.by_effect_[effect];
            for (const auto& source : entry.value("reactions", nlohmann::json::array())) {
                auto reaction = reaction_of(source);
                for (const auto& hit : reaction.hits) if (hit.id) catalog.delivered_.insert(hit.id);
                row.reactions.push_back(std::move(reaction));
                ++catalog.reactions_;
            }
            for (const auto& source : entry.value("hit_mods", nlohmann::json::array())) {
                HitMod mod;
                mod.id = identifier(source, "hit_mod_id");
                mod.name = source.value("name", std::string{});
                mod.trigger = source.value("trigger", std::string{});
                for (const auto& stat_mod : source.value("stat_mods", nlohmann::json::array()))
                    mod.stat_mods.push_back(stat_mod.value("name", std::string{}));
                for (const auto& process : source.value("stat_mod_post_process", nlohmann::json::array()))
                    mod.stat_mod_post_process.push_back({identifier(process, "target_stat_id"),
                        process.value("expression", std::string{})});
                for (const auto& term : source.value("terms", nlohmann::json::array()))
                    mod.terms.push_back({identifier(term, "term_id"),
                        term.value("expression", std::string{}), term.value("optional", false),
                        term.value("keep_beyond_scope", false), term.value("filter", std::string{}),
                        term.value("merge", std::string{})});
                row.hit_mods.push_back(std::move(mod));
                ++catalog.hit_mods_;
            }
        }
        for (const auto& entry : document.value("hits", nlohmann::json::array())) {
            const auto hit = identifier(entry, "hit_id");
            if (!hit) continue;
            auto& row = catalog.by_hit_[hit];
            for (const auto& source : entry.value("reactions", nlohmann::json::array())) {
                auto reaction = reaction_of(source);
                for (const auto& delivered : reaction.hits)
                    if (delivered.id) catalog.delivered_.insert(delivered.id);
                row.push_back(std::move(reaction));
                ++catalog.hit_reactions_;
            }
        }
        return catalog;
    }

    /// Reactions attached directly to a hit (ReactionsIds), evaluated with
    /// that applying hit's event instead of requiring a standing effect.
    const std::vector<Reaction>& reactions_of_hit(uint64_t hit_id) const {
        const auto it = by_hit_.find(hit_id);
        return it == by_hit_.end() ? none_ : it->second;
    }
    size_t hit_reactions() const { return hit_reactions_; }

    /// The reactions of one effect record, by its id; none for a record
    /// that has none, which is most of them.
    const std::vector<Reaction>& reactions_of(uint64_t effect_id) const {
        const auto it = by_effect_.find(effect_id);
        return it == by_effect_.end() ? none_ : it->second.reactions;
    }
    const std::vector<HitMod>& hit_mods_of(uint64_t effect_id) const {
        const auto it = by_effect_.find(effect_id);
        return it == by_effect_.end() ? no_mods_ : it->second.hit_mods;
    }
    /// Whether some effect's reaction lands this hit record.
    ///
    /// Such a hit belongs to the effect's trigger, not to a use of the
    /// ability that lists it. `Mage_Elemental_Empowerment` lists
    /// `Mage_EE_Ice_Damage` among its own hits, but it is `Mage_EE_Ice`'s
    /// reaction to `OwnerHits` that lands it -- the empowered mage's other
    /// spells carry it -- so pressing the toggle must not.
    bool delivers(uint64_t hit_id) const { return delivered_.count(hit_id) != 0; }
    bool empty() const { return by_effect_.empty() && by_hit_.empty(); }
    size_t effects() const { return by_effect_.size(); }
    size_t reactions() const { return reactions_; }
    size_t hit_mods() const { return hit_mods_; }

private:
    static Reaction reaction_of(const nlohmann::json& source) {
        Reaction reaction;
        reaction.id = identifier(source, "reaction_id");
        reaction.name = source.value("name", std::string{});
        const auto events = source.value("events", nlohmann::json::object());
        for (const auto& [kind, flags] : events.items())
            for (const auto& flag : flags) {
                const auto name = flag.get<std::string>();
                if (kind == "hit" && name == "OwnerHits") reaction.events.owner_hits = true;
                else if (kind == "hit" && name == "OwnerIsHit") reaction.events.owner_is_hit = true;
                else if (kind == "ability" && name == "Trigger") reaction.events.ability_trigger = true;
                else if (kind == "ability" && name == "Consume") reaction.events.ability_consume = true;
                else if (kind == "stat" && name == "OwnerDies") reaction.events.owner_dies = true;
                else reaction.events.others.push_back(kind + "." + name);
            }
        reaction.trigger = source.value("trigger", std::string{});
        reaction.evaluate_applying_hit = source.value("evaluate_applying_hit", false);
        reaction.instigator = targets_of(source.value("instigator", nlohmann::json::array()));
        reaction.targets = targets_of(source.value("targets", nlohmann::json::array()));
        for (const auto& hit : source.value("hits", nlohmann::json::array())) {
            reaction.hits.push_back({identifier(hit, "hit_id"), hit.value("name", std::string{})});
        }
        reaction.instigator_proc_limit = source.value("instigator_proc_limit", 0);
        reaction.global_proc_limit = source.value("global_proc_limit", 0);
        reaction.proc_on_apply = source.value("proc_on_apply", false);
        return reaction;
    }
    struct Row {
        std::vector<Reaction> reactions;
        std::vector<HitMod> hit_mods;
    };
    static uint64_t identifier(const nlohmann::json& entry, const char* field) {
        const auto text = entry.value(field, std::string{});
        if (text.empty()) return 0;
        try { return std::stoull(text, nullptr, 0); } catch (...) { return 0; }
    }
    static ReactionTargets targets_of(const nlohmann::json& flags) {
        ReactionTargets out;
        for (const auto& flag : flags) {
            const auto name = flag.get<std::string>();
            if (name == "Owner") out.owner = true;
            else if (name == "Instigator") out.instigator = true;
            else if (name == "Targets") out.targets = true;
            else if (name == "HitSource") out.hit_source = true;
            else if (name == "HitInstigator") out.hit_instigator = true;
            // The striker's pet, which `EffectEngine::react` finds through `pet_of`. Kept in `others` as
            // well, so a check for an owner-only target (defiant_owner_rescue.cpp) does not take it for one.
            else if (name == "HitInstigatorsPet") {
                out.hit_instigators_pet = true;
                out.others.push_back(name);
            }
            else out.others.push_back(name);   // another pet (OwnersPet) or an instigator's instigator: unresolved
        }
        return out;
    }
    std::map<uint64_t, Row> by_effect_;
    std::map<uint64_t, std::vector<Reaction>> by_hit_;
    std::set<uint64_t> delivered_;   // every hit some reaction lands
    std::vector<Reaction> none_;
    std::vector<HitMod> no_mods_;
    size_t reactions_ = 0, hit_mods_ = 0, hit_reactions_ = 0;
};

}  // namespace aoc::abilities
