#pragma once
// What the design data says against a skill purchase: a level the node needs, a second choice in a slot, a node that has
// to be bought first. A pure function of the catalog and of what the character holds; the server decides what to do with
// the answer (game_server.cpp, handle_skill_purchase; docs/open-defects.md "A purchase is not validated").
//
// What is judged is what the data says outright:
//   * `level_requirement` (+0xB8 of FSkillTreeNodeRecord) against the character's level;
//   * one choice per slot: retail holds one rank per slot (docs/abilities.md, "Who knows which ability");
//   * `prerequisites` (SkillsRequired +0x138, `all_prerequisites_required` = bAllAreRequired): the node holds a rank.
// PointRequirement sums existing rank SkillPointCosts in the explicitly requested
// tree, excluding the candidate. The same rule applies across classes and trees.
// For refunds and repair, the separately approved emulator hardening policy uses
// exported paid cost_points to fund PointRequirement and protects grants.
// Native upper-level Stage/main-tree UI remapping remains untraced; this helper
// validates the actual tree and purchased-rank list supplied by its caller.
// A prerequisite whose node is not in the tree is judged only where an alternative in the tree exists (links_refusal,
// #1847); a node with an entry that CacheDB leaves empty is not judged either. Two more judgements need to know who buys (`PurchaseContext`, docs/anticheat.md
// "Skills"): a class tree is the character's own class's (or the Universal tree), and the ranks bought on the character's
// own clock cost no more skill points than its level has handed out. Nor is a tree with no root, a node a character can buy with nothing held: the five
// Destiny_Novice_* trees are a web in which every node needs one of its neighbours (any one), so the data does not say
// how a character starts in one, and judging them would refuse every purchase there.
#include "abilities/skill_build_validator.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

namespace skill_rules {

inline bool node_holds(const SkillTreeNode& node, uint64_t tree, const std::vector<HeldRank>& held) {
    const auto has = [&](const std::vector<SkillRank>& ranks) {
        return std::any_of(ranks.begin(), ranks.end(), [&](const SkillRank& rank) {
            return std::any_of(held.begin(), held.end(),
                               [&](const HeldRank& h) { return h.tree == tree && h.rank == rank.id; });
        });
    };
    if (has(node.ranks)) return true;
    return std::any_of(node.choices.begin(), node.choices.end(), [&](const SkillChoice& c) { return has(c.ranks); });
}

/// Whether a character can start in the tree by buying: some node needs nothing bought first.
inline bool has_root(const SkillTree& tree) {
    return std::any_of(tree.nodes.begin(), tree.nodes.end(), [](const SkillTreeNode& node) {
        return node.prerequisites.empty() && node.unresolved_prerequisites == 0 && (!node.ranks.empty() || !node.choices.empty());
    });
}

/// Why `node`'s links (SkillsRequired +0x138, bAllAreRequired) are not met in `tree` by `held`: "needs X first", or empty.
/// A weapon node is one record shared by every weapon tree, and its any-one list names each tree's copy of what it hangs
/// on (2H Sword's Weapon_ExtendedFinisher_Proc_Chance: its own Weapon_ExtendedFinisher_Choice, or the Longbow's Hit4+, the
/// Book's choice, ...; design/skill-trees.json). Only the copy in this tree can be held here, so an alternative outside the
/// tree satisfies nothing while one inside it exists (#1847: counted as met, it opened the 11-point ExtendedFinisher row
/// from zero points). A list with no node in the tree, and an all-of entry outside it, stay unjudged as before.
inline std::string links_refusal(const SkillTree& tree, const SkillTreeNode& node, const std::vector<HeldRank>& held) {
    const auto in_tree = [&](uint64_t id) -> const SkillTreeNode* {
        const auto found = std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SkillTreeNode& n) { return n.id == id; });
        return found == tree.nodes.end() ? nullptr : &*found;
    };
    const bool any_in_tree = std::any_of(node.prerequisites.begin(), node.prerequisites.end(),
                                         [&](const SkillPrerequisite& needed) { return in_tree(needed.node) != nullptr; });
    std::string missing;
    bool any_met = false;
    bool all_met = true;
    for (const auto& needed : node.prerequisites) {
        const auto* found = in_tree(needed.node);
        const bool met = found ? node_holds(*found, tree.id, held) : (node.all_prerequisites_required || !any_in_tree);
        any_met = any_met || met;
        all_met = all_met && met;
        if (!met && found && missing.empty())
            missing = !found->name.empty() ? found->name : !found->slot_name.empty() ? found->slot_name : "node " + std::to_string(found->id);
    }
    return (node.all_prerequisites_required ? all_met : any_met) ? std::string{} : "needs " + missing + " first";
}

} // namespace skill_rules

/// Who buys, for the judgements the catalog alone cannot make. A default context judges none of them.
struct PurchaseContext {
    /// The character's class ("Mage"); empty: trees are not judged against it.
    std::string class_name;
    /// The skill points the character's level has handed out on the Adventuring clock, by point type (LevelingType::skill_points_at);
    /// null: no budget is judged. A point type the clock hands out nothing of is not judged either.
    const std::map<uint64_t, int>* points = nullptr;
    /// Optional per-clock character levels (keyed by SkillTree::leveling_type), for non-Adventuring clocks such as Weapon_* trees.
    const std::map<uint64_t, int>* levels_by_clock = nullptr;
    /// Optional per-clock handed-out skill points (keyed by SkillTree::leveling_type -> point_type -> budget).
    const std::map<uint64_t, std::map<uint64_t, int>>* points_by_clock = nullptr;
};

namespace skill_rules {

/// A tree on the Adventuring clock (the one Universal listens to: docs/abilities.md "Which trees are a character's") that is not the
/// Universal tree, the class's own, or its `<class>_Stage` duplicate: another class's tree. Weapon, gathering and Destiny_Novice
/// trees listen to other clocks and are never foreign.
inline bool foreign_class_tree(const SkillTreeCatalog& catalog, const SkillTree& tree, std::string_view class_name) {
    const auto* universal = catalog.find(SkillTreeCatalog::kUniversalTree);
    if (class_name.empty() || !universal || tree.leveling_type != universal->leveling_type) return false;
    return tree.name != SkillTreeCatalog::kUniversalTree && tree.name != class_name &&
           tree.name != std::string(class_name) + "_Stage";
}

/// The skill points `held` has spent on `leveling_type`, by point type: the cost_points of every purchased rank of a tree on
/// that clock, an auto-granted node's excepted (a grant spends nothing).
inline std::map<uint64_t, int64_t> points_spent_on_clock(const SkillTreeCatalog& catalog,
                                                         const std::vector<HeldRank>& held,
                                                         uint64_t leveling_type) {
    std::map<uint64_t, int64_t> spent;
    if (!leveling_type) return spent;
    for (const auto& rank : held) {
        if (!rank.purchased) continue;
        const auto* tree = catalog.find_by_id(rank.tree);
        const auto* node = catalog.node_of_rank(rank.tree, rank.rank);
        const auto* found = catalog.rank_by_id(rank.rank);
        if (!tree || tree->leveling_type != leveling_type || !found || (node && node->auto_granted)) continue;
        for (const auto& cost : found->cost_points) spent[cost.type] += cost.quantity;
    }
    return spent;
}

/// The skill points `held` has spent on the Adventuring clock, by point type.
inline std::map<uint64_t, int64_t> points_spent(const SkillTreeCatalog& catalog, const std::vector<HeldRank>& held) {
    const auto* universal = catalog.find(SkillTreeCatalog::kUniversalTree);
    return universal ? points_spent_on_clock(catalog, held, universal->leveling_type) : std::map<uint64_t, int64_t>{};
}

/// Points spent in `tree_id` on purchased, non-auto-granted ranks strictly below
/// `point_requirement` (excluding `rank_id`). Counting only strictly lower tiers
/// matches step-by-step purchase validity: the first node of a tier can only be
/// bought once enough points are spent in lower tiers, preventing same- or
/// higher-tier picks in a single ESC-save batch from mutually bootstrapping each
/// other's `point_requirement` (#1847).
inline int64_t spent_below_tier(const SkillTreeCatalog& catalog, uint64_t tree_id, uint64_t rank_id,
                                int point_requirement, const std::vector<HeldRank>& held) {
    int64_t spent = 0;
    std::set<uint64_t> counted;
    for (const auto& h : held) {
        if (h.tree != tree_id || h.rank == rank_id || !h.purchased
            || !counted.insert(h.rank).second || !catalog.tree_has_rank(tree_id, h.rank))
            continue;
        const auto* other_node = catalog.node_of_rank(tree_id, h.rank);
        if (!other_node || other_node->auto_granted || other_node->point_requirement >= point_requirement)
            continue;
        if (const auto* rank = catalog.rank_by_id(h.rank))
            for (const auto& cost : rank->cost_points) spent += cost.quantity;
    }
    return spent;
}

} // namespace skill_rules

/// Why `rank_id` of `tree_id` may not be bought by a character of `level` who holds `held` (the state the purchase
/// leaves, so a build that swaps one choice for the other, or buys a node and the next one, is judged as a whole);
/// empty when the data has nothing against it.
inline std::string purchase_refusal(const SkillTreeCatalog& catalog, int level, const std::vector<HeldRank>& held,
                                    uint64_t tree_id, uint64_t rank_id, const PurchaseContext& who = {}) {
    const auto* tree = catalog.find_by_id(tree_id);
    const auto* node = catalog.node_of_rank(tree_id, rank_id);
    if (!tree || !node) return "the rank is not in the tree";
    if (skill_rules::foreign_class_tree(catalog, *tree, who.class_name))
        return "the tree " + tree->name + " is not " + who.class_name + "'s";
    int effective_level = level;
    if (who.levels_by_clock && tree->leveling_type) {
        if (const auto it = who.levels_by_clock->find(tree->leveling_type); it != who.levels_by_clock->end())
            effective_level = it->second;
    }
    if (node->level_requirement > effective_level)
        return "needs level " + std::to_string(node->level_requirement) + ", the character is " + std::to_string(effective_level);

    for (const auto& choice : node->choices) {
        const bool chosen = std::any_of(choice.ranks.begin(), choice.ranks.end(),
                                        [&](const SkillRank& rank) { return rank.id == rank_id; });
        if (chosen) continue;
        const bool other_held = std::any_of(choice.ranks.begin(), choice.ranks.end(), [&](const SkillRank& rank) {
            return std::any_of(held.begin(), held.end(),
                               [&](const HeldRank& h) { return h.tree == tree_id && h.rank == rank.id; });
        });
        if (other_held) return "the slot already holds " + choice.name;
    }

    if (node->unresolved_prerequisites == 0 && !node->prerequisites.empty() && skill_rules::has_root(*tree))
        if (auto refusal = skill_rules::links_refusal(*tree, *node, held); !refusal.empty()) return refusal;
    // Native ValidatePurchase compares SpentPointTotal with node+0xB4
    // (protocol-ref). The total resolves each rank in this
    // tree and sums its actual SkillPointCosts, not rank count, for every tree.
    if (node->point_requirement > 0) {
        const int64_t spent = skill_rules::spent_below_tier(catalog, tree_id, rank_id, node->point_requirement, held);
        if (spent < node->point_requirement)
            return "needs " + std::to_string(node->point_requirement) + " spent points in this tree";
    }
    return {};
}

/// One change of a build, as the skill window sends it (ServerPurchaseSkillBuild, field 172).
struct BuildChange {
    uint64_t tree = 0;
    uint64_t rank = 0;
    bool purchase = false;
};

/// The refusal of each change of a build, "" for an allowed change. Refund hardening
/// refuses the whole batch if it refunds a grant. A refund that leaves a retained paid rank
/// without what it needs is allowed, and that rank goes with it: it lands in `cascaded`
/// for the caller to refund too (#153: refusing the batch put the whole respec back).
/// Purchases still use the recovered explicit purchase checks.
/// The build is judged as a whole, as the handler applies it: with `purchases_enforced`
/// (AOC_SKILL_PURCHASE_CHECK=enforce) a refused purchase cannot support a retained rank;
/// log and off buy it anyway, so there it does. A refused purchase of a rank already held
/// leaves that rank held.
inline std::vector<std::string> judge_build(const SkillTreeCatalog& catalog, int level, std::vector<HeldRank> held,
                                            const std::vector<BuildChange>& changes, bool purchases_enforced = true,
                                            const PurchaseContext& who = {},
                                            std::vector<RefundedRank>* cascaded = nullptr) {
    const auto before = held;
    for (const auto& change : changes) {
        if (change.purchase) continue;
        const auto* node = catalog.node_of_rank(change.tree, change.rank);
        const bool grant = std::any_of(before.begin(), before.end(), [&](const auto& h) {
            return h.tree == change.tree && h.rank == change.rank && !h.purchased;
        });
        if (grant || (node && node->auto_granted))
            return std::vector<std::string>(changes.size(), "level-granted ranks cannot be refunded");
    }
    const auto same = [](const HeldRank& a, uint64_t tree, uint64_t rank) { return a.tree == tree && a.rank == rank; };
    std::vector<bool> added(changes.size());
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto& change = changes[i];
        const auto at = std::find_if(held.begin(), held.end(), [&](const HeldRank& h) { return same(h, change.tree, change.rank); });
        if (change.purchase && at == held.end()) {
            held.push_back({change.tree, change.rank});
            added[i] = true;
        }
        if (!change.purchase && at != held.end()) held.erase(at);
    }
    const auto applied = held; // what log and off apply: every purchase, refused or not
    std::vector<std::string> out(changes.size());
    // The points: what the build holds on the Adventuring clock may not cost more than the level has handed out -- or than the character
    // already held before the build, so a baseline over the budget (a GM-lowered level, bonus points, a grant) is not flagged on every later
    // purchase: only a build that spends MORE than both is. The purchases of this build are taken back, the last first, until it fits.
    const auto* universal = catalog.find(SkillTreeCatalog::kUniversalTree);
    const uint64_t adventuring_clock = universal ? universal->leveling_type : 0;
    const auto baseline = who.points ? skill_rules::points_spent(catalog, before) : std::map<uint64_t, int64_t>{};
    std::map<uint64_t, std::map<uint64_t, int64_t>> clock_baselines;
    if (who.points_by_clock) {
        for (const auto& [clock_id, _] : *who.points_by_clock)
            clock_baselines.emplace(clock_id, skill_rules::points_spent_on_clock(catalog, before, clock_id));
    }
    const auto trim_budget = [&] {
        bool trimmed = false;
        const bool has_any_budget = who.points || (who.points_by_clock && !who.points_by_clock->empty());
        for (size_t i = changes.size(); has_any_budget && i-- > 0;) {
            const auto* rank = catalog.rank_by_id(changes[i].rank);
            const auto* tree = catalog.find_by_id(changes[i].tree);
            if (!changes[i].purchase || !added[i] || !out[i].empty() || !rank || !tree) continue;
            const uint64_t clock_id = tree->leveling_type;
            const std::map<uint64_t, int>* budget_map = nullptr;
            const std::map<uint64_t, int64_t>* base_map = nullptr;
            if (clock_id && who.points_by_clock) {
                if (const auto it = who.points_by_clock->find(clock_id); it != who.points_by_clock->end()) {
                    budget_map = &it->second;
                    base_map = &clock_baselines[clock_id];
                }
            }
            if (!budget_map && who.points && clock_id == adventuring_clock) {
                budget_map = who.points;
                base_map = &baseline;
            }
            if (!budget_map) continue;
            const auto spent = skill_rules::points_spent_on_clock(catalog, held, clock_id);
            for (const auto& cost : rank->cost_points) {
                const auto budget = budget_map->find(cost.type);
                const auto used = spent.find(cost.type);
                if (budget == budget_map->end() || used == spent.end()) continue;
                const auto before_spent = base_map->find(cost.type);
                const int64_t allowed = std::max<int64_t>(budget->second, before_spent == base_map->end() ? 0 : before_spent->second);
                if (used->second <= allowed) continue;
                out[i] = "costs " + std::to_string(cost.quantity) + " skill points of a kind the character's level has handed out " +
                         std::to_string(budget->second) + " of";
                held.erase(std::remove_if(held.begin(), held.end(),
                                          [&](const HeldRank& h) { return same(h, changes[i].tree, changes[i].rank); }),
                           held.end());
                trimmed = true;
                break;
            }
        }
        return trimmed;
    };
    // Rounds: a purchase taken back -- for its prerequisites or for its points -- can leave a dependent without what it needs, so the
    // others are judged again until nothing more is dropped (in enforce mode a dependent of a refused rank is not kept).
    for (size_t round = 0; round <= changes.size() * 2; ++round) {
        bool dropped = false;
        for (size_t i = 0; i < changes.size(); ++i) {
            if (!changes[i].purchase || !out[i].empty()) continue;
            out[i] = purchase_refusal(catalog, level, held, changes[i].tree, changes[i].rank, who);
            if (out[i].empty() || !added[i]) continue;
            held.erase(std::remove_if(held.begin(), held.end(),
                                      [&](const HeldRank& h) { return same(h, changes[i].tree, changes[i].rank); }),
                       held.end());
            dropped = true;
        }
        if (trim_budget()) dropped = true;
        if (!dropped) break;
    }
    if (cascaded) *cascaded = SkillBuildValidator(catalog).invalidated(before, purchases_enforced ? held : applied);
    return out;
}

/// A stored weapon tree the rules refuse, reset whole: every purchased rank of it goes, its points are free again.
struct WeaponTreeReset {
    uint64_t tree = 0;
    std::string reason;
    std::vector<HeldRank> removed;
    std::map<uint64_t, int64_t> points;   // by point type, what `removed` had cost
};

/// The weapon trees of `held` to reset at login (#1847, owner decision 2026-12-07: give the points back, the player spends
/// them again): a tree with a purchased rank whose links or PointRequirement are not met (SkillBuildValidator::repair), or
/// that spends more points than its clock has handed out (`points_by_clock`: clock -> point type -> handed out; a clock
/// not in it, or a point type it hands out none of, is not budget-judged, as in judge_build). Class trees and valid weapon trees are never touched; grants are never removed.
inline std::vector<WeaponTreeReset> weapon_tree_resets(const SkillTreeCatalog& catalog, const std::vector<HeldRank>& held,
                                                       const std::map<uint64_t, std::map<uint64_t, int>>& points_by_clock) {
    const SkillBuildValidator validator(catalog);
    const auto plan = validator.repair(held);
    std::vector<WeaponTreeReset> out;
    std::set<uint64_t> seen;
    for (const auto& h : held) {
        const auto* tree = catalog.find_by_id(h.tree);
        if (!tree || !SkillTreeCatalog::is_weapon_tree(*tree) || !seen.insert(h.tree).second) continue;
        WeaponTreeReset reset{h.tree};
        for (const auto& refund : plan.refunds)
            if (refund.held.tree == h.tree) { reset.reason = refund.reason; break; }
        if (reset.reason.empty())
            if (const auto budget = points_by_clock.find(tree->leveling_type); budget != points_by_clock.end())
                for (const auto& [type, spent] : skill_rules::points_spent_on_clock(catalog, held, tree->leveling_type)) {
                    const auto given = budget->second.find(type);   // a type the clock hands out none of: not judged, as judge_build
                    if (given != budget->second.end() && spent > given->second) {
                        reset.reason = "spends " + std::to_string(spent) + " points, its level has handed out " + std::to_string(given->second);
                        break;
                    }
                }
        if (reset.reason.empty()) continue;
        for (const auto& r : held) {
            if (r.tree != h.tree || !validator.purchased(r)) continue;
            reset.removed.push_back(r);
            if (const auto* rank = catalog.rank_by_id(r.rank))
                for (const auto& cost : rank->cost_points) reset.points[cost.type] += cost.quantity;
        }
        if (!reset.removed.empty()) out.push_back(std::move(reset));
    }
    return out;
}

} // namespace aoc::abilities
