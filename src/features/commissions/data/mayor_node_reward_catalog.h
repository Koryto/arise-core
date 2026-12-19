#pragma once
// What a finished mayoral commission gives its node, as design data (design/mayor-node-rewards.json, written by
// design generator out of CacheDB; docs/mayor-commissions.md "Node boons").
//
// A commission's CommissionData.RewardId (t365, FNodeRewardId; world::MayoralCommissionTerms::node_reward) names a t215
// FNodeRewardRecord, whose NodeMods (FNodeModDuration: Mod, Duration) are t213 NodeModifications, each with t209 node effects
// whose ZOIEffects (FAreaOfInterestActorEffect) name the character effects (t4) that characters inside the node's zone of
// influence hold while the modification lasts (client type layout, :39331, :14353-14398). All 241 mods of
// the 92 rewards last 86 400 000 ms. One reward, MCOM_War_NodeReward (the five War Preparations'), has no NodeMods and names a
// war instead (WarDeclarationId / WarDeclarationV2Id): its node is given that war's token (`war_token`).
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace aoc::world {

/// One FAreaOfInterestActorEffect of a mod's node effects: a character effect and who gets it.
struct NodeBoonEffect {
    uint64_t effect = 0;           // t4 FEffectRecord the character holds
    std::string effect_name;
    bool characters = true;        // EffectClassifications is Character (the other kind in the data is Caravan)
    bool citizen_only = false;     // a NodeCitizen alignment or bRequireOrgAffiliation: the node's citizens only
    uint8_t min_rank = 0;          // MinimumReputationRank (ENodeReputationRank: 0 Peasant, 1 Commoner, ..)
    bool global = false;           // CanBeAppliedGlobally
    uint8_t global_min_rank = 0;   // MinimumReputationRankForGlobalApplication
    bool operator==(const NodeBoonEffect&) const = default;
};

/// A t213 NodeModification as a reward gives it.
struct NodeBoonMod {
    uint64_t mod = 0;
    std::string name;
    std::vector<NodeBoonEffect> effects;
};

class MayorNodeRewardCatalog {
public:
    /// Throws std::runtime_error when the file cannot be read or is malformed.
    static MayorNodeRewardCatalog load(const std::filesystem::path& path);

    /// One NodeMods entry of a reward: the modification and how long it lasts (FNodeModDuration.Duration).
    struct Grant {
        uint64_t mod = 0;
        int64_t duration_seconds = 0;
    };
    /// The NodeMods of `reward`, in order; empty for an unknown reward and for one that gives no modification (a War one).
    const std::vector<Grant>& grants(uint64_t reward) const;
    /// The modification, null when no reward names it.
    const NodeBoonMod* mod(uint64_t mod) const;
    /// The war token `reward` gives its node (docs/mayor-commissions.md "War tokens"): its WarDeclarationV2Id, a t355
    /// FWarRecordV2 (client type layout) -- the id retail's node summaries list in AvailableWars. 0 for an
    /// unknown reward and for one that names no war: every reward but MCOM_War_NodeReward (GLB_WAR_EVT_TerritoryControl).
    uint64_t war_token(uint64_t reward) const;
    /// The war record's name (`GLB_WAR_EVT_TerritoryControl`), empty when no reward names it.
    std::string war_name(uint64_t war) const;
    /// Every war a reward names, ascending: GLB_WAR_EVT_TerritoryControl alone (`!mayorcom ... wartoken` gives a token of it).
    std::vector<uint64_t> wars() const;
    size_t rewards() const { return rewards_.size(); }

private:
    std::map<uint64_t, std::vector<Grant>> rewards_;
    std::map<uint64_t, NodeBoonMod> mods_;
    std::map<uint64_t, uint64_t> war_tokens_;     // reward -> FWarRecordV2
    std::map<uint64_t, std::string> war_names_;  // FWarRecordV2 -> its name
};

}  // namespace aoc::world
