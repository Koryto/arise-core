#pragma once
// A game master sets their own skill ranks: `!skill list`, `!skill buy
// <skill>`, `!skill refund <skill>`, `!skill set <skill> <rank>`.
//
// A passive round needs the passive bought, and until now only the skill tree
// in the game could buy one (Bard passives, round A: most never tested). This
// component reads the character's class tree and the Universal tree
// (`abilities::SkillTreeCatalog`), plans the change, and hands it to the
// server, which applies it through the same calls a purchase from the client
// takes (`GameServer::handle_skill_purchase`: `purchase_skill`, the stored
// build, the tree's confirmation to the client, the abilities resent), and
// logs the `[Skills] ... owns ...` line again. The drawn weapon's tree is
// offered too (`!skill buy Weapon_Passive_Finisher_Damage#2`).
//
// The tree's own either/or rule holds: a slot node offers several skills
// (Song Harmony or Dissonance, Dance Power or Energy, Crescendo or
// Counterpoint, the three instruments) and a character holds ranks of one of
// them. A buy or set of one while another of the same slot is owned is
// refused, naming the one to refund first.
//
// A rank is owned in ONE tree: 82 of the 85 ranks of a weapon tree have the
// same id in all fourteen weapon trees, so ownership is the (tree, rank) pair,
// never the rank id alone (Weapon pass round 3: a Sword pick showed as an Axe
// pick and stood as its passive). Skill points are counted the way the client
// does, per point type: a buy that would spend more than the character has
// been handed (Combat_Weapon from the weapon's own level, Combat_Archetype and
// Combat_Stamina from the adventuring level) is still made, with a warning in
// the reply. A rank costs its SkillCost (design/skill-trees.json `cost_points`): a
// free choice -- an instrument, Mock, Jest, a vessel -- costs nothing. `!skill clear` refunds every bought weapon rank, `!skill clear
// all` every bought rank.
#include "abilities/skill_tree_catalog.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// One skill a character can hold ranks of, as the tree offers it.
struct SkillEntry {
    uint64_t tree = 0;
    uint64_t leveling = 0, leveling_type = 0;
    uint64_t skill = 0;
    std::string name;
    std::vector<abilities::SkillRank> ranks;
    bool passive = false;                 // its ranks grant an effect, not an ability
    std::vector<uint64_t> rivals;          // the slot's other skills
    std::vector<std::string> rival_names;
    bool automatic = false;               // granted by the level, never bought, costs nothing
    std::string point_type;                // the points a rank costs: "Combat_Archetype", "Combat_Stamina", "Combat_Weapon"
};

/// One rank a character holds, in the tree it was bought in.
struct OwnedRank {
    uint64_t tree = 0;
    uint64_t rank = 0;
};

/// Every skill of a character's class tree, the Universal tree and the drawn
/// weapon's tree (`weapon_line`, its picks only; a skill stacked over several
/// nodes is "<name>", "<name>#2", "<name>#3"), in node order; a slot node's
/// skills each with the others as rivals.
std::vector<SkillEntry> skills_for(const abilities::SkillTreeCatalog& catalog, const std::string& class_name,
                                   const std::string& weapon_line = {});

/// The entries of one tree alone (its automatic weapon ranks left out, a
/// stacked skill told apart by "#n"), for refunding ranks of a weapon that is
/// not drawn.
std::vector<SkillEntry> entries_of_tree(const abilities::SkillTree& tree);

/// The entry a word names: its exact name (any case), or the one name that
/// ends with "_<word>" ("Dance_Power" for Bard_Passive_Dance_Power).
const SkillEntry* find_skill(const std::vector<SkillEntry>& skills, const std::string& word);

/// A planned change: ranks to buy and to refund, or why it is refused.
struct SkillChange {
    std::vector<abilities::SkillGrant> buy, refund;
    std::string refused;
};

/// Holding exactly the first `rank` ranks of `entry`, from `owned`.
SkillChange plan_set(const abilities::SkillTreeCatalog& catalog, const std::vector<SkillEntry>& skills,
                     const SkillEntry& entry, const std::vector<OwnedRank>& owned, int rank);

/// How many of `entry`'s ranks are owned in `entry`'s own tree.
int ranks_owned(const SkillEntry& entry, const std::vector<OwnedRank>& owned);

/// What buying `rank` costs, every point type together (FSkillRankRecordBase::SkillCost +0xE8,
/// `SkillPointCosts`; design/skill-trees.json ranks[].cost_points). 0 for a rank with no entry: retail's
/// SkillRank records of the free choices -- the Bard's instruments and standalone Mock and Jest, the
/// Summoner's vessels -- carry `SkillPointCosts: []` (docs/abilities.md "Free choices").
int rank_points(const abilities::SkillRank& rank);

/// Points spent in `entry`'s pool (same point type, same leveling type): the
/// SkillCost of every owned rank of a bought skill among `skills` -- 0 for a
/// free choice (the Bard's instruments and Mock / Jest, the Summoner's vessels).
int points_spent(const std::vector<SkillEntry>& skills, const SkillEntry& entry, const std::vector<OwnedRank>& owned);

/// The owned ranks that count while `weapon_line` is drawn: every Class and
/// Universal rank, and the ranks of that one weapon tree. 82 of a weapon
/// tree's 85 ranks have the same id in all fourteen trees, so a Sword pick
/// must not stand (or trigger anything) while an Axe is in hand.
std::vector<OwnedRank> ranks_standing(const abilities::SkillTreeCatalog& catalog, const std::vector<OwnedRank>& owned,
                                      const std::string& weapon_line);

/// The `[Skills] <who> owns N ranks, M passive: name=0xrank, ...` line.
std::string owns_line(const abilities::SkillTreeCatalog& catalog, const std::string& who,
                      const std::vector<uint64_t>& owned);

/// What `SkillCommand` asks of the server.
class ISkillSink {
public:
    virtual ~ISkillSink() = default;
    struct Owner {
        std::string name;
        std::string class_name;
        std::vector<OwnedRank> ranks;  // every rank the character holds, with its tree
        std::string weapon_line;       // the drawn weapon's tree name, empty when none
        std::vector<std::string> carried_lines;  // the tree of each equipped weapon, either hand
    };
    virtual std::optional<Owner> owner(const std::string& client_key) = 0;
    /// The points `entry`'s pool has been handed (its point type on its
    /// leveling clock, at that clock's level); nullopt when unknown, which
    /// leaves the buy unchecked.
    virtual std::optional<int> points_granted(const std::string& client_key, const SkillEntry& entry) {
        (void)client_key; (void)entry;
        return std::nullopt;
    }
    /// Applies `change` as a purchase from the client would, stores the
    /// build, confirms the trees to the client and logs the owns line.
    virtual void apply(const std::string& client_key, const SkillChange& change) = 0;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    /// `!skill buy`/`set` asked for ranks the character already holds: no
    /// purchase to apply, but a client that lost the server's state (a relog
    /// mid-round, a reset between test items) asked again because its own
    /// skill book still shows the rank as not bought -- resend it the way a
    /// real purchase would (summoner-pass round 9, Amplify/Reconstruct: both
    /// already owned from an earlier round, both "!skill buy" refusals the
    /// plan never resynced, both still greyed out in the skill book).
    virtual void resync(const std::string& client_key, uint64_t tree, uint64_t tree_type) = 0;
};

class SkillCommand {
public:
    SkillCommand(ISkillSink& sink, std::function<const abilities::SkillTreeCatalog&()> catalog)
        : sink_(sink), catalog_(std::move(catalog)) {}

    /// `!skill list|buy|refund|set|clear ...`
    void run(const std::string& client_key, const std::vector<std::string>& words);

private:
    ISkillSink& sink_;
    std::function<const abilities::SkillTreeCatalog&()> catalog_;
};

}  // namespace aoc::net
