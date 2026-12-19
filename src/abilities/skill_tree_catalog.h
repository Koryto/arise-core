#pragma once
// The skill trees of the design data (docs/abilities.md).
//
// `design generator export` writes every tree of the client into
// `skill-trees.json`: the tree, its nodes, the skill behind each node and the
// ranks of that skill. That walk only sees a node a tree places. Thirteen
// auto-granted nodes at level 10 or below sit in the archive on no tree
// (`design/unplaced-auto-grants.json`, beside the export). `load` merges that
// file, so a re-export does not drop them and login grants them with the rest.
// Two node flags are what this catalog exists for --
// `bAutoGranted` and `LevelRequirement`. A rank behind an auto-granted node is
// not bought with skill points; the character simply has it once its level is
// high enough, which is what a player means by "the level-one skill you start
// with". Without them a freshly created character owns no rank at all, and the
// client treats every ability it knows as unavailable.
//
// A node holds a skill or a slot. A slot is a choose-one -- the player picks
// one of its skills in the tree and buys that skill's rank -- and the export
// lists its skills under `slot_skills` (design generator). 128
// nodes are slots, 42 distinct ones, and the 91 skills they offer are
// reachable through nothing else:
// `Mage_Firebolt`, the Rogue's poisons, the Summoner's summons, the Tank's
// `Tank_TremoringStrike`. A rank behind a slot is a rank like any other to
// everything below; only `automatic_ranks` leaves slots alone, because a
// choice is the player's to make and no slot node is auto-granted.
//
// The catalog is read-only design data. What a character actually owns is a
// `world::SkillPurchase` per rank, stored per character like a bought one.
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <filesystem>
#include <string>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::abilities {

// One rank of one skill. `ability` is the record `KnownAbilities` carries; a
// rank that only grants an effect (a pure passive) leaves it zero.
//
// A rank has no level of its own. The export used to carry a
// `required_level`, read from +0xB0 of the rank record, and this catalog
// honoured it as a gate; the SDK has `FExpansionId ExpansionId` there
// (FSkillRankRecordBase), and what came out was the low half of an id, in 178
// ServiceBuilding ranks and no class rank. The level gate is the node's.
struct SkillPointCost {
    uint64_t type = 0;
    int quantity = 0;
};
struct SkillRank {
    uint64_t id = 0;
    uint64_t ability = 0;
    uint64_t effect = 0;
    // The ExpansionRecord this rank unlocks (design/skill-trees.json
    // ranks[].expansion_id), 0 for the 1813 of 1991 ranks that grant none --
    // 178 ServiceBuilding ranks carry one (protocol notes,
    // "Plot model": NodePlots::runtime_states' "last purchased rank whose
    // expansion replaces the building" rule reads this).
    uint64_t expansion = 0;
    std::vector<SkillPointCost> cost_points;
    // FSkillCost::CommodityCosts and CurrencyCosts (design/skill-trees.json cost_commodities / cost_currencies): what a
    // ServiceBuilding expansion rank takes from the node's stockpile and treasury when the mayor buys it (749,
    // NodePlots::purchase_expansion). `type` here is a CommodityDef guid. Copper is the only currency any rank names.
    std::vector<SkillPointCost> cost_commodities;
    int cost_copper = 0;
};

// One skill a slot node offers: `Mage_Fireball_Slot` offers `Mage_Fireball`
// and `Mage_Fireball_Combo`, whose rank grants `Mage_Firebolt`.
struct SkillChoice {
    uint64_t skill = 0;
    std::string name;
    std::vector<SkillRank> ranks;
};

// What a node needs bought first: the node, the skill on it and the points the requirement record
// (FSkillRequirementRecord +0xB0) names -- 1 on every one of the 1576 prerequisites of the export
// (design generator, design/skill-trees.json "prerequisites").
struct SkillPrerequisite {
    uint64_t node = 0;
    uint64_t skill = 0;
    int points = 0;
};

// One node of a tree: the skill it holds and the rules for reaching it.
struct SkillTreeNode {
    uint64_t id = 0;
    uint64_t skill = 0;
    std::string name;
    bool auto_granted = false;
    bool unplaced = false;   // from design/unplaced-auto-grants.json: keep for passive/query lookups, omit from SkillTreePurchasesFastMap (#231/#1307/#1308)
    bool auto_add_to_hotbar = false;
    int level_requirement = 0;
    int point_requirement = 0;
    // The nodes to buy first (the node's SkillsRequired): all of them when `all_prerequisites_required`
    // (bAllAreRequired), any one otherwise. `unresolved_prerequisites` entries named a requirement CacheDB leaves
    // empty; a node with one is not judged (what an empty entry means is not known).
    std::vector<SkillPrerequisite> prerequisites;
    bool all_prerequisites_required = true;
    int unresolved_prerequisites = 0;
    int hotbar_bank = 0;
    int hotbar_slot = 0;
    std::vector<SkillRank> ranks;
    // A slot node's: `skill` is zero and the skills are here instead.
    uint64_t slot = 0;
    std::string slot_name;
    std::vector<SkillChoice> choices;
};

struct SkillTree {
    uint64_t id = 0;
    std::string name; // the record name, "Mage" or "Weapon_2H_Sword"
    uint64_t leveling_type = 0, leveling_type_type = 0;
    bool contains_auto_buy_skills = false;
    std::vector<SkillTreeNode> nodes;
};

// A rank a character is owed, with everything a purchase and a hotbar slot
// need. The caller turns it into a `world::SkillPurchase`; keeping the world
// type out of the catalog keeps the design data free of game state.
struct SkillGrant {
    uint64_t tree = 0, tree_type = 0;
    uint64_t rank = 0, rank_type = 0;
    uint64_t leveling = 0, leveling_type = 0;
    uint64_t ability = 0;
    std::string skill_name;
    bool auto_add_to_hotbar = false;
    int level_requirement = 0;
    int hotbar_bank = 0, hotbar_slot = 0;
};

class SkillTreeCatalog {
public:
    // Reads the export; a missing file leaves the catalog empty, which means
    // no character is given a rank.
    static SkillTreeCatalog load(const std::filesystem::path& path);

    bool empty() const { return trees_.empty(); }
    size_t size() const { return trees_.size(); }
    uint64_t tree_type() const { return tree_type_; }
    uint64_t rank_type() const { return rank_type_; }
    const std::vector<SkillTree>& trees() const { return trees_; }

    const SkillTree* find(std::string_view name) const;

    const SkillTree* find_by_id(uint64_t tree_id) const {
        const auto it = std::find_if(trees_.begin(), trees_.end(),
                                     [&](const auto& tree) { return tree.id == tree_id; });
        return it == trees_.end() ? nullptr : &*it;
    }

    /// The ability a rank grants, whichever tree it belongs to, a slot's
    /// ranks included.
    ///
    /// A purchased rank is an id and nothing more -- what it unlocks is in the
    /// tree beside it, `granted_ability_id` on the rank. This is how the
    /// retail client itself reads a purchase: protocol-ref walks
    /// `SkillTreePurchasesFastMap`, resolves each rank and adds its ability
    /// to `KnownAbilities` (docs/abilities.md).
    uint64_t ability_of_rank(uint64_t rank) const {
        const auto* held = rank_by_id(rank);
        return held ? held->ability : 0;
    }

    /// Every ability a class tree hands out without being asked, at this
    /// level. The universal tree's come with it, the same pairing
    /// `automatic_ranks_for_character` uses.
    std::vector<uint64_t> automatic_abilities(std::string_view class_name, int level) const;

    /// A rank by its record id, across the trees: what a character's
    /// purchase names, and where the passive it grants is written
    /// (`SkillRank::effect`).
    ///
    /// A slot's ranks are found too: the Bard's instruments, the Rogue's
    /// toolbelt and the weapon-choice passives are all slot ranks, and until
    /// the slots were exported none of their effects could stand.
    const SkillRank* rank_by_id(uint64_t rank_id) const;
    /// Whether `rank_id` is one of `tree_id`'s own ranks -- a node's or a
    /// slot choice's. `rank_by_id` alone is not enough to validate a
    /// purchase: a rank id is not unique to one tree (1991 rank entries for
    /// 1131 distinct ids across the export), so a real rank bought under an
    /// unrelated tree GUID passes `rank_by_id` although it does not belong
    /// there. `world::Character::same_rank` dedupes purchases on the
    /// (rank, tree) pair, so nothing else catches that mismatch.
    bool tree_has_rank(uint64_t tree_id, uint64_t rank_id) const;
    /// The node of `tree_id` that holds `rank_id`, as a node's own rank or as a rank of one of its slot choices;
    /// null for a rank or tree the catalog does not know.
    const SkillTreeNode* node_of_rank(uint64_t tree_id, uint64_t rank_id) const;

    /// Whether this class has a tree at all. A class without one keeps
    /// whatever its caller did before: a tree that says nothing must not be
    /// read as a tree that grants nothing.
    bool has_tree(std::string_view class_name) const { return find(class_name) != nullptr; }

    /// The nodes of a tree that hold neither a skill nor a slot's choices.
    ///
    /// None does in the committed export. It is what an export that did not
    /// read the slots looks like: before 2026-09-22 every one of the 128
    /// slot nodes came out as `skill_id 0x0` with nothing behind it, and a
    /// live re-export whose `SkillTrees.slot()` cannot find the slot record
    /// still writes only `skill_slot_id`. Read as it stands, such a tree
    /// takes `Mage_Firebolt`, the Bard's songs, the Rogue's poisons and the
    /// Summoner's summons from every character without a word.
    size_t hollow_nodes(std::string_view tree_name) const;

    /// Whether this class's tree, and the universal tree beside it, can be
    /// read as everything the class may know: the class has a tree and
    /// neither has a hollow node. When not, a caller keeps what it did
    /// before (`AbilityLoadout::whole_class_abilities`).
    bool complete(std::string_view class_name) const {
        return has_tree(class_name) && !hollow_nodes(class_name) && !hollow_nodes(kUniversalTree);
    }

    /// Every tree with a hollow node, and how many: what the server names in
    /// its log when it loads the export, since nothing else would show it.
    std::vector<std::pair<std::string, size_t>> hollow_trees() const;

    /// A tree by its record name, `$SkillTree:Bard$`.
    std::optional<uint64_t> tree_named(std::string_view name) const {
        for (const auto& tree : trees_) if (tree.name == name) return tree.id;
        return std::nullopt;
    }
    /// A skill by its record name, `$Skill:Bard_Passive_QuickWit_Jest$`:
    /// the node that holds it is named after it.
    /// A skill a slot offers is found by its own name.
    std::optional<uint64_t> skill_named(std::string_view name) const;

    /// A skill's record name, `Bard_Passive_QuickWit_Jest`, for the log;
    /// empty for a skill no tree names.
    std::string skill_name(uint64_t skill) const {
        for (const auto& tree : trees_)
            for (const auto& node : tree.nodes) {
                if (node.skill == skill) return node.name;
                for (const auto& choice : node.choices)
                    if (choice.skill == skill) return choice.name;
            }
        return {};
    }

    /// The skill a rank belongs to, a slot's skills included; nothing for a
    /// rank no tree names. What `world::skill_purchased` asks to answer a
    /// skill id against the ranks a character owns (world/skill_purchase.h).
    std::optional<uint64_t> skill_of_rank(uint64_t rank) const {
        const auto it = skill_of_rank_.find(rank);
        return it == skill_of_rank_.end() ? std::nullopt : std::optional<uint64_t>(it->second);
    }

    // Every rank the tree hands a character of this level, in node order.
    // Each auto-granted node of the export holds exactly one rank, and the
    // level gate is the node's `LevelRequirement` -- a rank has none (see
    // `SkillRank`). No slot node is auto-granted, and a slot's choice is the
    // player's, so a slot is never handed out here.
    std::vector<SkillGrant> automatic_ranks(std::string_view tree_name, int level) const;

    // The tree every character carries beside its class tree. It runs on the
    // same leveling type as the class tree -- Adventuring, the one the
    // experience delta uses -- so its nodes gate on the character level like
    // a class node does. It cannot be derived from the leveling type alone:
    // the `<Class>_Stage` trees share it and are duplicates of the class
    // trees, so the name is the distinguishing mark.
    static constexpr const char* kUniversalTree = "Universal";
    static constexpr std::string_view kWeaponTreePrefix = "Weapon_";

    /// Whether this tree name is a weapon tree.
    static bool is_weapon_tree(std::string_view name) {
        return name.rfind(kWeaponTreePrefix, 0) == 0;
    }

    /// Whether this tree is a weapon tree.
    static bool is_weapon_tree(const SkillTree& tree) {
        return is_weapon_tree(tree.name);
    }

    /// Whether this tree is a weapon tree by record id.
    bool is_weapon_tree(uint64_t tree_id) const {
        const auto* tree = find_by_id(tree_id);
        return tree && is_weapon_tree(tree->name);
    }

    // Every rank a character of this class and level is given, its class tree
    // and the universal tree together. A weapon tree is deliberately not in
    // here: its nodes gate on the weapon's own leveling type, and no weapon
    // level is tracked yet (docs/abilities.md).
    std::vector<SkillGrant> automatic_ranks_for_character(std::string_view class_name, int level) const;

    // Every rank a wielded weapon's tree hands out. The tree is the one whose
    // record name is the weapon's skill line name -- the same name the item
    // records carry as `skill_line_name` -- and its nodes gate on that
    // weapon's own level, not on the character's.
    std::vector<SkillGrant> automatic_ranks_for_weapon(std::string_view skill_line_name, int weapon_level) const {
        return automatic_ranks(skill_line_name, weapon_level);
    }

private:
    static std::vector<SkillRank> ranks_of(const nlohmann::json& skill_entry,
                                           std::string_view tree_name,
                                           std::string_view node_name);

    // Every id in the export is a hexadecimal string, the way every other
    // design export writes them. Anything else, or one that does not read,
    // is 0: no id.
    static uint64_t identifier(const nlohmann::json& entry, const char* field) {
        if (!entry.is_object() || !entry.contains(field)) return 0;
        const auto& val = entry[field];
        if (!val.is_string()) return 0;
        const auto& text = val.get_ref<const std::string&>();
        if (text.empty()) return 0;
        try {
            return std::stoull(text, nullptr, 0);
        } catch (...) {
            return 0;
        }
    }

    // Where each rank id first stands in the walk `rank_by_id` and `skill_of_rank` answer by (trees in order, a
    // node's own ranks before its choices'), built once by `load`. Both used to walk every tree on every call, and
    // the effect engine asks them on every check of every character: 11 % of the live server's CPU (perf,
    // 2026-10-31, 61 players). Indices, not pointers, so a copied catalog does not point into the one it came from.
    struct RankPlace {
        uint32_t tree = 0, node = 0;
        int32_t choice = -1;   // -1: the node's own ranks
        uint32_t rank = 0;
    };
    void index_ranks();

    std::vector<SkillTree> trees_;
    uint64_t tree_type_ = 0, rank_type_ = 0;
    std::unordered_map<uint64_t, RankPlace> rank_places_;
    std::unordered_map<uint64_t, uint64_t> skill_of_rank_;   // only places whose node or choice names a skill
};
}
