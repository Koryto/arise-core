#pragma once
// The hidden passives a stat puts on the character holding it (design/stat-granted-effects.json,
// design generator): FStatTypeDefRecordBase::GrantedEffects, each an FStatGrantedEffect with a
// ShouldGrant expression, an EffectId and NumStacks (client type layout). A worn
// Necrotic Weapon Damage rating raises NecroticWeaponDamageAdd above 0, which grants
// Passive_Stat_NecroticWeaponDamageAdd; its OwnerHits reaction lands the extra necrotic hit on a weapon combo
// (design/effect-reactions.json). The same holds for Fire, Ice, Lightning and Radiant, and for Thorns.
//
// Read: the rows whose ShouldGrant is "GetStat(GetInstigator(), <its own stat>) > 0.0" -- every row of the client's
// data but the corruption tiers (granted by the PvP code, features/pvp), the rogue's 2-stack advantage FX (an equality)
// and the test stat. Passive_Stat_Lifesteal is left to the effect engine, which grants and revokes it as an effect
// moves Lifesteal (net/effect_engine.cpp `kPassiveStatLifesteal`); two owners would take it off each other.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

struct StatGrantedEffect {
    std::string stat;
    uint64_t stat_id = 0;
    std::string effect;
    uint64_t effect_id = 0;
};

class StatGrantedEffects {
public:
    static constexpr const char* kFile = "stat-granted-effects.json";

    /// The rows this server grants by; a missing file is none. Throws on a malformed one.
    static StatGrantedEffects load(const std::filesystem::path& path);

    /// The effects `stat_of` earns: every row whose stat is above 0.
    std::set<uint64_t> wanted(const std::function<float(uint64_t)>& stat_of) const;

    const std::vector<StatGrantedEffect>& rows() const { return rows_; }
    size_t skipped() const { return skipped_; }

private:
    std::vector<StatGrantedEffect> rows_;
    size_t skipped_ = 0;
};

}  // namespace aoc::net
