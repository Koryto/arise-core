#pragma once
// Which record each of an ability's keys names (docs/abilities.md, "What a
// creature swings, and when").
//
// A montage's hit notify carries a key, not a record: `SkeletonWarrior_AxeSwing`
// lands on key 2 and the retail guard's `Bandit_Raider_BrutalCleave` on key 1
// (design/ability-gates.json, read off the notify objects by
// design generator). What a key means is the ability record's own:
// `FAoCAbilityRecordBase::HitsIds` is a `TMap<int32, FAbilityHitId>`, and ten
// more maps like it follow it -- the projectiles, the targeting records, the
// effects. `design generator` reads all eleven out of CacheDB
// for all 2130 abilities, and each projectile record's own `HitsIds` with
// them, into `design/ability-hits.json`, and writes nothing unless the eight
// swings of config/monsters/npc-attacks.json, the guard's cleave against
// packet 328 of its capture, and every row the running client's own reading
// of the join carries (design/ability-damage.json) all come out of it.
//
// This reads the two the server acts on: the hits, and the projectiles with
// theirs. It is keyed by ability id, the way `AbilityCatalog` knows an
// ability -- by name, 72 of CacheDB's records would not match the running
// client's (`NPC_Wolf_ShatterClaw_ABL_1` is `NPC_Wolf_ShatterClaw_ABL` there).
#include "abilities/reaction_catalog.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// One ability's keys, as its record maps them.
struct AbilityKeys {
    std::string name;                      // CacheDB's name for the record, for the log
    std::map<int, uint64_t> hits;          // `HitsIds`: key -> hit record; 0 is a key that names none
    std::map<int, uint64_t> projectiles;   // `ProjectilesIds`: key -> projectile record
    std::map<int, std::string> targeting;  // `TargetingIds`: key -> targeting record's name
    std::map<int, uint64_t> targeting_ids; // the same keys -> the targeting record's id
    // `LingeringEffectsIds`: key -> the lingering record's name, which is
    // what design/lingering-zones.json knows a zone by. Only a montage's
    // `UAoCAnimNotifyState_LingeringZone` indexes it (abilities/timing_catalog.h,
    // `ZoneWindow`).
    std::map<int, std::string> lingering;
    // `EffectsIds`: key -> effect record id (used by montage `UAoCAnimNotify_Effect` notifies).
    std::map<int, uint64_t> effects;
    // `ConditionalBranchesIds` names `CancelOnMove`: the montage branches out
    // when the caster moves, on the client alone -- the three Summons and the
    // Cleric's Resurrect (whose montages carry `AoCAnimNotifyState_ConditionalBranch`;
    // `Cleric_Judgment` and `Cleric_ChainsOfRestraint` carry no conditional-branch
    // notify window in their montages and cast while moving). Nothing is sent when
    // it does (net/connection/pending_hit_release.h, `take_moved_out_casts`).
    bool cancels_on_move = false;
};

class AbilityHitCatalog {
public:
    /// The table types the two maps' values carry. An entry typed otherwise
    /// is not a hit or a projectile, whatever it says, and is left out.
    static constexpr uint64_t kHitType = kHitRecordType;
    static constexpr uint64_t kProjectileType = 0x0d982bf662f617afULL;
    /// `TargetingIds`' value type (design/ability-hits.json, every "targeting" entry).
    static constexpr uint64_t kTargetingType = 0x37828b94df75379aULL;
    /// `LingeringEffectsIds`' value type (design/ability-hits.json, every
    /// "lingering" entry: `Bard_Dance_Maddening`'s key 1 among them).
    static constexpr uint64_t kLingeringType = 0x6c2867af26f674ebULL;
    /// `EffectsIds`' value type (design/ability-hits.json, every "effects" entry).
    static constexpr uint64_t kEffectType = 0x2ede5e9038c1bc65ULL;
    /// The conditional branch a cast that a step ends names (design/ability-hits.json).
    static constexpr const char* kCancelOnMove = "CancelOnMove";

    /// `ConditionalBranchesIds` entries whose montages carry no
    /// `AoCAnimNotifyState_ConditionalBranch` window (`design generator`):
    /// the client never registers `UAbilityInst::ConditionalBranches` for them
    /// and lets the caster move while casting.
    static constexpr bool montage_ignores_cancel_on_move(uint64_t ability_id) {
        return ability_id == 0x0000634ecfac5679ULL    // Cleric_Judgment
            || ability_id == 0x000063457bc05678ULL    // Cleric_ChainsOfRestraint
            || ability_id == 0x5429e4c5a3750298ULL;   // Siege_ControlPoint_Channel_cancel
    }

    /// Reads the export; a missing file leaves the catalog empty, which a
    /// creature's swing that names no hit of its own is refused over rather
    /// than guessed for (`NpcAttackCatalog::resolve`).
    static AbilityHitCatalog load(const std::filesystem::path& path) {
        AbilityHitCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        const auto identifier = [](const nlohmann::json& object, const char* key) -> uint64_t {
            const auto text = object.value(key, std::string{});
            return text.empty() ? 0 : std::stoull(text, nullptr, 0);
        };
        const auto abilities = document.value("abilities", nlohmann::json::object());
        if (!abilities.is_object()) return catalog;
        for (const auto& [id, row] : abilities.items()) {
            AbilityKeys keys;
            keys.name = row.value("name", std::string{});
            for (const auto& entry : row.value("hits", nlohmann::json::array())) {
                if (identifier(entry, "type") != kHitType) { ++catalog.mistyped_; continue; }
                keys.hits[entry.value("key", 0)] = identifier(entry, "id");
            }
            for (const auto& entry : row.value("targeting", nlohmann::json::array()))
                if (identifier(entry, "type") == kTargetingType) {
                    keys.targeting[entry.value("key", 0)] = entry.value("name", std::string{});
                    if (const auto record = identifier(entry, "id")) keys.targeting_ids[entry.value("key", 0)] = record;
                }
            for (const auto& entry : row.value("lingering", nlohmann::json::array()))
                if (identifier(entry, "type") == kLingeringType)
                    keys.lingering[entry.value("key", 0)] = entry.value("name", std::string{});
            for (const auto& entry : row.value("effects", nlohmann::json::array()))
                if (identifier(entry, "type") == kEffectType)
                    if (const auto record = identifier(entry, "id")) keys.effects[entry.value("key", 0)] = record;
            const auto ability_id = std::stoull(id, nullptr, 0);
            for (const auto& entry : row.value("conditional_branches", nlohmann::json::array()))
                if (entry.value("name", std::string{}) == kCancelOnMove
                    && !montage_ignores_cancel_on_move(ability_id))
                    keys.cancels_on_move = true;
            for (const auto& entry : row.value("projectiles", nlohmann::json::array())) {
                if (identifier(entry, "type") != kProjectileType) { ++catalog.mistyped_; continue; }
                const auto projectile = identifier(entry, "id");
                keys.projectiles[entry.value("key", 0)] = projectile;
                // The projectile's own hits, the same under every ability
                // that launches it.
                if (!projectile || catalog.projectile_hits_.count(projectile)) continue;
                auto& landed = catalog.projectile_hits_[projectile];
                for (const auto& hit : entry.value("hits", nlohmann::json::array()))
                    landed.push_back(identifier(hit, "id"));
            }
            catalog.abilities_[ability_id] = std::move(keys);
        }
        return catalog;
    }

    /// The hits of every projectile no ability names in its own
    /// `ProjectilesIds` -- one only a hit launches (`EffectHit::projectiles`):
    /// `Bard_Song_Hymn_ST` launches `Bard_Song_Hymn_Proj`, which lands
    /// `Bard_Song_Hymn_ProjHit` (design/projectile-records.json `hits`,
    /// design generator). A projectile the abilities already
    /// gave hits keeps theirs. Returns how many projectiles gained hits.
    size_t adopt_projectile_hits(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        size_t adopted = 0;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto id = row.value("projectile_id", std::string{});
            const auto hits = row.value("hits", nlohmann::json::array());
            if (id.empty() || hits.empty()) continue;
            const auto projectile = std::stoull(id, nullptr, 0);
            if (projectile_hits_.count(projectile)) continue;
            auto& landed = projectile_hits_[projectile];
            for (const auto& hit : hits) {
                const auto text = hit.value("hit_id", std::string{});
                if (!text.empty()) landed.push_back(std::stoull(text, nullptr, 0));
            }
            ++adopted;
        }
        return adopted;
    }

    /// An ability's keys by its record id, or nothing for one the export
    /// does not carry.
    const AbilityKeys* find(uint64_t ability) const {
        const auto it = abilities_.find(ability);
        return it == abilities_.end() ? nullptr : &it->second;
    }

    /// The projectile record an ability's key launches, or 0 for a key that
    /// names none. It is what a confirmation of a landing that projectile
    /// carried names as its source: retail's seven for Arcane Volley's seven
    /// shots (docs/abilities.md, "A volley is seven confirmations").
    uint64_t projectile_of(uint64_t ability, int key) const {
        const auto* keys = find(ability);
        if (!keys) return 0;
        const auto it = keys->projectiles.find(key);
        return it == keys->projectiles.end() ? 0 : it->second;
    }

    /// What a landing names as its source -- the record type and guid of its
    /// hit confirmation's `SourceRecordType`/`SourceRecordGuid`, and what its
    /// reaction event answers `GetHitSourceRecord` with: the projectile
    /// `projectile_key` launches for the ability, and the ability itself
    /// where the key is 0 or names none. Retail's Book confirms every chain
    /// landing under its projectile, the split hit its bolt recursed into
    /// as well (`Book_Projectile_Split_Hit_3` under `Weapon_Book_Projectile_3`,
    /// Ward.pcap t=13.758), so a recursion hands its parent's key on
    /// (`ClientState::PendingHit::source_projectile`).
    std::pair<uint64_t, uint64_t> source_of(uint64_t ability, int projectile_key) const {
        if (const auto projectile = projectile_key ? projectile_of(ability, projectile_key) : 0)
            return {kProjectileType, projectile};
        return {kAbilityRecordType, ability};
    }

    /// The key under which an ability launches this projectile record, or 0.
    int projectile_key(uint64_t ability, uint64_t projectile) const {
        const auto* keys = find(ability);
        if (!keys || !projectile) return 0;
        for (const auto& [key, id] : keys->projectiles)
            if (id == projectile) return key;
        return 0;
    }

    /// The targeting record an ability's key names, or empty for none.
    std::string targeting_of(uint64_t ability, int key) const {
        const auto* keys = find(ability);
        if (!keys) return {};
        const auto it = keys->targeting.find(key);
        return it == keys->targeting.end() ? std::string{} : it->second;
    }

    /// The lingering record an ability's key names, or empty for none.
    std::string lingering_of(uint64_t ability, int key) const {
        const auto* keys = find(ability);
        if (!keys) return {};
        const auto it = keys->lingering.find(key);
        return it == keys->lingering.end() ? std::string{} : it->second;
    }

    /// Whether a move ends the ability's cast (`AbilityKeys::cancels_on_move`).
    bool cancels_on_move(uint64_t ability) const {
        const auto* keys = find(ability);
        return keys && keys->cancels_on_move;
    }

    /// The hits a projectile record lands: its own `HitsIds`, in the
    /// record's order. Nothing for one no ability launches.
    const std::vector<uint64_t>* projectile_hits(uint64_t projectile) const {
        const auto it = projectile_hits_.find(projectile);
        return it == projectile_hits_.end() ? nullptr : &it->second;
    }

    /// Whether `hit` is landed by a projectile `ability` throws: the shot's
    /// own hit, which a client runs on the thrower's proxy itself
    /// (`Summoner_Pet_Mystic_Attack_Projectile_Hit`), as against a hit the
    /// ability's montage keys (`Summoner_Pet_Mystic_EssenceEruption_Apply`).
    bool thrown_hit(uint64_t ability, uint64_t hit) const {
        const auto* keys = find(ability);
        if (!keys) return false;
        for (const auto& [key, projectile] : keys->projectiles)
            if (const auto* landed = projectile_hits(projectile))
                if (std::find(landed->begin(), landed->end(), hit) != landed->end()) return true;
        return false;
    }

    bool empty() const { return abilities_.empty(); }
    size_t size() const { return abilities_.size(); }
    /// How many abilities' `HitsIds` name anything at all.
    size_t with_hits() const {
        size_t out = 0;
        for (const auto& [id, keys] : abilities_) out += keys.hits.empty() ? 0 : 1;
        return out;
    }
    size_t projectiles() const { return projectile_hits_.size(); }
    /// Entries left out for a table type that was not their map's; zero for
    /// an export the tool wrote, which pins every map's type.
    size_t mistyped() const { return mistyped_; }
    const std::map<uint64_t, AbilityKeys>& all() const { return abilities_; }

private:
    std::map<uint64_t, AbilityKeys> abilities_;
    std::map<uint64_t, std::vector<uint64_t>> projectile_hits_;
    size_t mistyped_ = 0;
};
}
