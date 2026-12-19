#pragma once
// The answer to `GetSkillPurchased(<who>, <tree>, <id>)` for a set of ranks,
// which both places that ask it share: the character's own sheet (costs,
// cooldowns and charge counts, `Character::evaluate_expression`, which does
// not look at the tree: docs/open-defects.md, "A skill id is not unique to a
// tree") and the effect engine (hit requirements, stacks, magnitudes,
// `EffectEngine::skill_purchased`, which hands this only the ranks bought in
// the tree the expression names).
//
// The data passes the **skill** id in 27 of 28 uses in ability costs,
// cooldowns and charges (design/ability-definitions.json, every
// `GetSkillPurchased` in a `costs`, `cooldown` or `cooldown_charges`
// expression): `Fighter_FormOfCelerity`'s Momentum cost asks for
// `Fighter_Passive_ArtOfWar`'s skill 0x5429e57b4325024e, and
// `Bard_Misc_QuickWit`'s `cooldown_charges` for `Bard_Passive_QuickWit_Jest`'s
// skill 0x5429e594386b0002 (design/ability-definitions.json). A character
// owns **ranks** (`SkillPurchase::rank`: 0x5429e57b4327024f,
// 0x5429e59438710003; design/skill-trees.json). The sheet compared the id
// with the ranks alone, so every skill-id question read "not bought": Art of
// War never took the Forms' Momentum cost away, Quick Wit never had its second
// charge. A few records do name a rank (`Mage_ThermalEquilibrium`'s
// requirement), so a rank id still counts as well.
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace aoc::world {

/// The skill a rank belongs to, or nothing for a rank no tree names
/// (`abilities::SkillTreeCatalog::skill_of_rank`).
using SkillOfRank = std::function<std::optional<uint64_t>(uint64_t rank)>;

/// Whether `owned_ranks` answer yes to `id`: `id` is one of the ranks itself,
/// or the skill one of them belongs to. With no `skill_of_rank`, only a rank
/// id can be answered.
inline bool skill_purchased(const std::vector<uint64_t>& owned_ranks, uint64_t id,
                            const SkillOfRank& skill_of_rank) {
    if (!id) return false;
    for (const auto rank : owned_ranks) {
        if (rank == id) return true;
        if (skill_of_rank)
            if (const auto skill = skill_of_rank(rank); skill && *skill == id) return true;
    }
    return false;
}

/// A rank a character owns, with the tree it was bought in.
struct HeldRank {
    uint64_t tree = 0, rank = 0;
};

/// Whether a tree record is a weapon tree (`Weapon_*` in
/// design/skill-trees.json). Set by `WorldState` from the skill trees.
using WeaponTreeTest = std::function<bool(uint64_t tree)>;

/// `GetSkillPurchased(<who>, <tree>, <id>)` with its tree argument: 82 of a
/// weapon tree's 85 skill ids sit in all fourteen weapon trees
/// (design/skill-trees.json; `Weapon_Passive_Finisher_Damage` 0x5429e67051ee0015
/// in 14), so a Sword pick must not answer an Axe formula's question. With a
/// tree (`tree` != 0) only ranks bought in that tree count. All 187 literal
/// tree arguments in the design data name the tree that holds their skill, so
/// a class or universal formula is unaffected.
///
/// With none (0: a formula that names no tree) every class, universal and
/// other non-weapon rank counts, as `skill_purchased` above, but a rank bought
/// in a weapon tree counts only while that weapon is drawn
/// (`drawn_weapon_tree`): each weapon uses its own tree, and its talents apply
/// only while it is out -- the rule `net::ranks_standing` already keeps for
/// passives and procs. Without `is_weapon_tree` (no trees handed in) the
/// tree cannot be told, and every owned rank counts as before.
///
/// `drawn_weapon_tree` is the tree of the weapon skill line the server last
/// gave the character (`Character::weapon_skill_tree`, set in
/// `GameServer::send_weapon_skill_line`); 0 only before any line was given.
/// Taking every weapon off keeps the last line, so its picks keep counting,
/// exactly as that weapon's passives keep standing (`ranks_standing` reads
/// `ClientState::weapon_skill_line`, which is not cleared either) and as
/// `GetCurrentWeaponSkilltree` keeps answering it. Changing that is one rule
/// for all three, not something this function decides alone.
inline bool skill_purchased_in(const std::vector<HeldRank>& held, uint64_t tree, uint64_t id,
                               const SkillOfRank& skill_of_rank, const WeaponTreeTest& is_weapon_tree = {},
                               uint64_t drawn_weapon_tree = 0) {
    std::vector<uint64_t> ranks;
    for (const auto& rank : held) {
        if (tree) {
            if (rank.tree != tree) continue;
        } else if (is_weapon_tree && rank.tree != drawn_weapon_tree && is_weapon_tree(rank.tree)) {
            continue;   // another weapon's pick, or a weapon pick before any line was given
        }
        ranks.push_back(rank.rank);
    }
    return skill_purchased(ranks, id, skill_of_rank);
}

}  // namespace aoc::world
