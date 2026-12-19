// Holds the bodies moved out of skill_tree_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/skill_tree_catalog.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::abilities {

namespace {

// A cost's `quantity`: an integer from 0 to INT_MAX, as every one in the export
// is; a missing one is 0, as before. Anything else -- a string, a float, a
// number past int's range -- cannot be read.
std::optional<int> cost_quantity(const nlohmann::json& cost) {
    if (!cost.is_object()) return std::nullopt;
    const auto it = cost.find("quantity");
    if (it == cost.end()) return 0;
    if (it->is_number_unsigned()) {
        const auto n = it->get<uint64_t>();
        return n <= static_cast<uint64_t>(INT_MAX) ? std::optional<int>(static_cast<int>(n)) : std::nullopt;
    }
    if (it->is_number_integer()) {
        const auto n = it->get<int64_t>();
        return n >= 0 && n <= INT_MAX ? std::optional<int>(static_cast<int>(n)) : std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

SkillTreeCatalog SkillTreeCatalog::load(const std::filesystem::path& path) {
        SkillTreeCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        catalog.tree_type_ = identifier(document, "tree_type_id");
        catalog.rank_type_ = identifier(document, "rank_type_id");
        for (const auto& entry : document.value("trees", nlohmann::json::array())) {
            SkillTree tree;
            tree.id = identifier(entry, "tree_id");
            if (!tree.id) continue;
            tree.name = entry.value("name", std::string{});
            tree.leveling_type = identifier(entry, "leveling_type_id");
            tree.leveling_type_type = identifier(entry, "leveling_type_type_id");
            tree.contains_auto_buy_skills = entry.value("contains_auto_buy_skills", false);
            for (const auto& node_entry : entry.value("nodes", nlohmann::json::array())) {
                SkillTreeNode node;
                node.id = identifier(node_entry, "node_id");
                node.skill = identifier(node_entry, "skill_id");
                node.name = node_entry.value("name", std::string{});
                node.auto_granted = node_entry.value("auto_granted", false);
                node.auto_add_to_hotbar = node_entry.value("auto_add_to_hotbar", false);
                node.level_requirement = node_entry.value("level_requirement", 0);
                node.point_requirement = node_entry.value("point_requirement", 0);
                for (const auto& needed : node_entry.value("prerequisites", nlohmann::json::array()))
                    node.prerequisites.push_back({identifier(needed, "node_id"), identifier(needed, "skill_id"),
                                                  needed.value("points", 0)});
                node.all_prerequisites_required = node_entry.value("all_prerequisites_required", true);
                node.unresolved_prerequisites = node_entry.value("unresolved_prerequisites", 0);
                node.hotbar_bank = node_entry.value("hotbar_bank_hint", 0);
                node.hotbar_slot = node_entry.value("hotbar_slot_hint", 0);
                node.ranks = ranks_of(node_entry, tree.name, node.name);
                node.slot = identifier(node_entry, "skill_slot_id");
                node.slot_name = node_entry.value("slot_name", std::string{});
                for (const auto& skill_entry : node_entry.value("slot_skills", nlohmann::json::array())) {
                    SkillChoice choice;
                    choice.skill = identifier(skill_entry, "skill_id");
                    if (!choice.skill) continue;
                    choice.name = skill_entry.value("name", std::string{});
                    choice.ranks = ranks_of(skill_entry, tree.name, choice.name);
                    node.choices.push_back(std::move(choice));
                }
                tree.nodes.push_back(std::move(node));
            }
            catalog.trees_.push_back(std::move(tree));
        }
        // The tree walk that writes skill-trees.json only sees nodes a tree
        // places. Thirteen bAutoGranted nodes at level 10 or below are in the
        // archive and on no tree (design/unplaced-auto-grants.json). Merge
        // them here so a re-export of the placed trees does not drop them,
        // and so login's reconcile grants them with the rest.
        {
            const auto side = path.parent_path() / "unplaced-auto-grants.json";
            std::ifstream extra(side);
            if (extra) {
                nlohmann::json recovered;
                extra >> recovered;
                for (const auto& entry : recovered.value("nodes", nlohmann::json::array())) {
                    const auto tree_name = entry.value("tree", std::string{});
                    auto tree = std::find_if(catalog.trees_.begin(), catalog.trees_.end(),
                                             [&](const SkillTree& candidate) { return candidate.name == tree_name; });
                    if (tree == catalog.trees_.end()) {
                        spdlog::warn("unplaced auto-grant {} names unknown tree {}",
                                     entry.value("name", std::string{}), tree_name);
                        continue;
                    }
                    SkillTreeNode node;
                    node.id = identifier(entry, "node_id");
                    if (!node.id) continue;
                    if (std::any_of(tree->nodes.begin(), tree->nodes.end(),
                                    [&](const SkillTreeNode& existing) { return existing.id == node.id; }))
                        continue;
                    node.skill = identifier(entry, "skill_id");
                    node.name = entry.value("name", std::string{});
                    node.auto_granted = entry.value("auto_granted", true);
                    node.unplaced = true;
                    node.level_requirement = entry.value("level_requirement", 0);
                    node.ranks = ranks_of(entry, tree->name, node.name);
                    if (node.ranks.empty()) {
                        spdlog::warn("unplaced auto-grant {} has no rank", node.name);
                        continue;
                    }
                    tree->nodes.push_back(std::move(node));
                }
            }
        }
        std::sort(catalog.trees_.begin(), catalog.trees_.end(),
                  [](const auto& left, const auto& right) { return left.name < right.name; });
        catalog.index_ranks();
        return catalog;
    }

void SkillTreeCatalog::index_ranks() {
        rank_places_.clear();
        skill_of_rank_.clear();
        // try_emplace keeps the first: a rank id stands in several trees (1991 entries, 1131 ids), and the walk this
        // replaces returned the first it met.
        for (uint32_t t = 0; t < trees_.size(); ++t)
            for (uint32_t n = 0; n < trees_[t].nodes.size(); ++n) {
                const auto& node = trees_[t].nodes[n];
                for (uint32_t r = 0; r < node.ranks.size(); ++r) {
                    rank_places_.try_emplace(node.ranks[r].id, RankPlace{t, n, -1, r});
                    if (node.skill) skill_of_rank_.try_emplace(node.ranks[r].id, node.skill);
                }
                for (uint32_t c = 0; c < node.choices.size(); ++c)
                    for (uint32_t r = 0; r < node.choices[c].ranks.size(); ++r) {
                        rank_places_.try_emplace(node.choices[c].ranks[r].id, RankPlace{t, n, static_cast<int32_t>(c), r});
                        if (node.choices[c].skill) skill_of_rank_.try_emplace(node.choices[c].ranks[r].id, node.choices[c].skill);
                    }
            }
    }

const SkillTree* SkillTreeCatalog::find(std::string_view name) const {
        const auto it = std::find_if(trees_.begin(), trees_.end(),
                                     [&](const auto& tree) { return tree.name == name; });
        return it == trees_.end() ? nullptr : &*it;
    }

std::vector<uint64_t> SkillTreeCatalog::automatic_abilities(std::string_view class_name, int level) const {
        std::vector<uint64_t> out;
        for (const auto& grant : automatic_ranks_for_character(class_name, level))
            if (grant.ability) out.push_back(grant.ability);
        return out;
    }

const SkillRank* SkillTreeCatalog::rank_by_id(uint64_t rank_id) const {
        if (!rank_id) return nullptr;
        const auto it = rank_places_.find(rank_id);
        if (it == rank_places_.end()) return nullptr;
        const auto& place = it->second;
        const auto& node = trees_[place.tree].nodes[place.node];
        return place.choice < 0 ? &node.ranks[place.rank] : &node.choices[static_cast<size_t>(place.choice)].ranks[place.rank];
    }

bool SkillTreeCatalog::tree_has_rank(uint64_t tree_id, uint64_t rank_id) const {
        if (!tree_id || !rank_id) return false;
        for (const auto& tree : trees_) {
            if (tree.id != tree_id) continue;
            for (const auto& node : tree.nodes) {
                for (const auto& rank : node.ranks) if (rank.id == rank_id) return true;
                for (const auto& choice : node.choices)
                    for (const auto& rank : choice.ranks) if (rank.id == rank_id) return true;
            }
            return false;
        }
        return false;
    }

const SkillTreeNode* SkillTreeCatalog::node_of_rank(uint64_t tree_id, uint64_t rank_id) const {
        if (!tree_id || !rank_id) return nullptr;
        const auto* tree = find_by_id(tree_id);
        if (!tree) return nullptr;
        for (const auto& node : tree->nodes) {
            for (const auto& rank : node.ranks) if (rank.id == rank_id) return &node;
            for (const auto& choice : node.choices)
                for (const auto& rank : choice.ranks) if (rank.id == rank_id) return &node;
        }
        return nullptr;
    }

size_t SkillTreeCatalog::hollow_nodes(std::string_view tree_name) const {
        const auto* tree = find(tree_name);
        if (!tree) return 0;
        return static_cast<size_t>(std::count_if(tree->nodes.begin(), tree->nodes.end(), [](const auto& node) {
            return !node.skill && node.choices.empty(); }));
    }

std::vector<std::pair<std::string, size_t>> SkillTreeCatalog::hollow_trees() const {
        std::vector<std::pair<std::string, size_t>> out;
        for (const auto& tree : trees_)
            if (const auto hollow = hollow_nodes(tree.name)) out.emplace_back(tree.name, hollow);
        return out;
    }

std::optional<uint64_t> SkillTreeCatalog::skill_named(std::string_view name) const {
        for (const auto& tree : trees_)
            for (const auto& node : tree.nodes) {
                if (node.name == name && node.skill) return node.skill;
                for (const auto& choice : node.choices)
                    if (choice.name == name) return choice.skill;
            }
        return std::nullopt;
    }

std::vector<SkillGrant> SkillTreeCatalog::automatic_ranks(std::string_view tree_name, int level) const {
        std::vector<SkillGrant> grants;
        const auto* tree = find(tree_name);
        if (!tree) return grants;
        for (const auto& node : tree->nodes) {
            if (!node.auto_granted || node.level_requirement > level) continue;
            for (const auto& rank : node.ranks) {
                grants.push_back({tree->id, tree_type_, rank.id, rank_type_,
                                  tree->leveling_type, tree->leveling_type_type, rank.ability,
                                  node.name, node.auto_add_to_hotbar, node.level_requirement,
                                  node.hotbar_bank, node.hotbar_slot});
            }
        }
        return grants;
    }

std::vector<SkillGrant> SkillTreeCatalog::automatic_ranks_for_character(std::string_view class_name, int level) const {
        auto grants = automatic_ranks(class_name, level);
        if (class_name != kUniversalTree) {
            auto universal = automatic_ranks(kUniversalTree, level);
            grants.insert(grants.end(), std::make_move_iterator(universal.begin()),
                          std::make_move_iterator(universal.end()));
        }
        return grants;
    }

std::vector<SkillRank> SkillTreeCatalog::ranks_of(const nlohmann::json& skill_entry,
                                                  std::string_view tree_name,
                                                  std::string_view node_name) {
        std::vector<SkillRank> ranks;
        for (const auto& rank_entry : skill_entry.value("ranks", nlohmann::json::array())) {
            SkillRank rank;
            rank.id = identifier(rank_entry, "rank_id");
            if (!rank.id) continue;
            rank.ability = identifier(rank_entry, "granted_ability_id");
            rank.effect = identifier(rank_entry, "granted_effect_id");
            rank.expansion = identifier(rank_entry, "expansion_id");
            // A cost that cannot be read ends the skill at this rank. Ranks are
            // bought in order (`plan_set`), so the ones before it stand as
            // exported, and this one and every later one are not offered:
            // skipping the bad entry alone left the rank cheaper, or free.
            size_t unreadable = 0;
            const auto read_costs = [&](const char* list, const char* key, std::vector<SkillPointCost>& into) {
                for (const auto& cost : rank_entry.value(list, nlohmann::json::array())) {
                    const auto type = identifier(cost, key);
                    const auto quantity = cost_quantity(cost);
                    if (!type || !quantity) {
                        ++unreadable;
                        continue;
                    }
                    into.push_back({type, *quantity});
                }
            };
            read_costs("cost_points", "type", rank.cost_points);
            read_costs("cost_commodities", "commodity_def", rank.cost_commodities);
            std::vector<SkillPointCost> currencies;
            read_costs("cost_currencies", "currency", currencies);
            for (const auto& [currency, quantity] : currencies) {
                // design/vendors.json "copper"; a currency other than copper would be a cost this server cannot take.
                if (currency != 0x5429e4107d6e0000ULL || quantity > INT_MAX - rank.cost_copper) ++unreadable;
                else rank.cost_copper += quantity;
            }
            if (unreadable) {
                spdlog::warn("[Skills] Tree {} node {} rank {:#x}: {} cost(s) cannot be read; this rank and "
                             "the ones after it are not offered",
                             tree_name.empty() ? "(unnamed)" : tree_name,
                             node_name.empty() ? "(unnamed)" : node_name, rank.id, unreadable);
                break;
            }
            ranks.push_back(std::move(rank));
        }
        return ranks;
    }

} // namespace aoc::abilities
