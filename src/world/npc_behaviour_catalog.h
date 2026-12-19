#pragma once
// What a creature's own AI StateTree says about how it fights
// (design/npc-behaviours.json, design generator).
//
// Two things: how far from its target it stops to fight, and the abilities
// the tree fires. A raider's tree moves to 200 cm, the Highwayman healer's to
// 2000, the archer's to 3750 -- and a server that ran every monster to melee
// reach had the archer walk into the player's face and loose its bow
// point-blank. The abilities matter as much: the archer's tree fires
// `Bandit_Aerialist_LongbowShot`, and the bow attack a name match found
// instead, `BanditLongbow_BasicBowAttack`, plays the same montage but keeps
// its arrow under another key, so the client drew the bow and never spawned
// the arrow. A class that names no tree fights the way its parent's does, so
// every lookup walks the lineage from the most derived class up.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

// One `AoCSTT_UseAbility` task of a tree.
struct NpcTreeAbility {
    uint64_t ability_id = 0;
    double cooldown = 0;     // seconds, the task's own
    bool at_enemy = true;    // no TargetExpression: aimed at whoever it fights
};

class NpcBehaviourCatalog {
public:
    static NpcBehaviourCatalog load(const std::filesystem::path& path) {
        NpcBehaviourCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        try { input >> document; } catch (const std::exception&) { return catalog; }
        if (!document.is_object()) return catalog;
        // Iterated in place: a range-for over `value(...).items()` outlives
        // the temporary `value` returns and reads freed memory.
        if (const auto trees = document.find("trees"); trees != document.end() && trees->is_object())
            for (const auto& [tree, summary] : trees->items()) {
                if (!summary.is_object()) continue;
                auto& entry = catalog.trees_[tree];
                entry.engage_cm = summary.value("engage_cm", 0.0);
                if (const auto uses = summary.find("abilities"); uses != summary.end() && uses->is_array())
                    for (const auto& use : *uses) {
                        if (!use.is_object() || !use.contains("ability_id")) continue;
                        NpcTreeAbility ability;
                        try {
                            ability.ability_id = std::stoull(use.at("ability_id").get<std::string>(), nullptr, 0);
                        } catch (const std::exception&) { continue; }
                        ability.cooldown = use.value("cooldown", 0.0);
                        ability.at_enemy = use.value("at_enemy", true);
                        entry.abilities.push_back(ability);
                    }
            }
        if (const auto classes = document.find("classes"); classes != document.end() && classes->is_object())
            for (const auto& [klass, tree] : classes->items())
                if (tree.is_string()) catalog.tree_of_[klass] = tree.get<std::string>();
        return catalog;
    }

    bool empty() const { return tree_of_.empty(); }

    /// The distance the creature's tree stops at, or zero when neither it nor
    /// any ancestor names a tree this catalog knows. `lineage` is most
    /// derived last, as the monster catalog keeps it.
    double engage_cm(const std::vector<std::string>& lineage) const {
        const auto* tree = tree_for(lineage);
        return tree ? tree->engage_cm : 0.0;
    }

    /// The abilities that tree fires, in its own order; empty when it names
    /// none or there is no tree.
    const std::vector<NpcTreeAbility>& abilities(const std::vector<std::string>& lineage) const {
        static const std::vector<NpcTreeAbility> none;
        const auto* tree = tree_for(lineage);
        return tree ? tree->abilities : none;
    }

private:
    struct Tree {
        double engage_cm = 0;
        std::vector<NpcTreeAbility> abilities;
    };

    const Tree* tree_for(const std::vector<std::string>& lineage) const {
        for (auto it = lineage.rbegin(); it != lineage.rend(); ++it) {
            const auto named = tree_of_.find(*it);
            if (named == tree_of_.end()) continue;
            const auto tree = trees_.find(named->second);
            return tree == trees_.end() ? nullptr : &tree->second;
        }
        return nullptr;
    }

    std::map<std::string, std::string> tree_of_;
    std::map<std::string, Tree> trees_;
};

} // namespace aoc::world
