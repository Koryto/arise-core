// Unit tests for Wave 4 AI hot-path helpers:
//   - aoc::world::NpcClassPairCache (world/npc_class_pair_cache.h): hit/miss, asymmetry,
//     overwrite, clear, and catalog-reload address-reuse invalidation.
//   - aoc::world::perceives_stealther(const Character&, ...) (world/stealth_aggro.h):
//     exact parity with the CharacterSnapshot overload across non-stealthed, Rogue_Stealth,
//     Ranger_Camouflage, Summoner_PhaseOut, ability-path vs status-path effects, and
//     WorldState::for_each_seated_connection stealthed-player pre-pass.
#include "net/world_state/world_state.h"
#include "world/npc_class_pair_cache.h"
#include "world/stealth_aggro.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#undef NDEBUG
#include <cassert>

namespace {

class MemoryRepository final : public aoc::net::world_state::ICharacterRepository {
public:
    void add(aoc::world::CharacterIdentity identity) {
        experience_[identity.id] = 0;
        identities_.emplace(identity.id, std::move(identity));
    }
    std::optional<int64_t> experience(const std::string& id) const override {
        const auto it = experience_.find(id);
        return it == experience_.end() ? std::nullopt : std::optional<int64_t>(it->second);
    }
    void save_experience(const std::string& id, int64_t total) override { experience_[id] = total; }
    std::optional<aoc::world::CharacterIdentity> find(const std::string& id) const override {
        const auto it = identities_.find(id);
        return it == identities_.end() ? std::nullopt : std::optional<aoc::world::CharacterIdentity>(it->second);
    }

private:
    std::unordered_map<std::string, aoc::world::CharacterIdentity> identities_;
    std::unordered_map<std::string, int64_t> experience_;
};

void test_class_pair_cache() {
    aoc::world::MonsterDefinition guard;
    guard.class_path = "/Game/NPC/Guard.Guard_C";
    aoc::world::MonsterDefinition goblin;
    goblin.class_path = "/Game/NPC/Goblin.Goblin_C";

    aoc::world::NpcClassPairCache<std::pair<bool, bool>> cache;
    assert(cache.size() == 0);
    assert(cache.find(guard, goblin) == nullptr);

    cache.put(guard, goblin, {true, true});
    cache.put(goblin, guard, {false, true});
    assert(cache.size() == 2);

    const auto* g_to_gob = cache.find(guard, goblin);
    const auto* gob_to_g = cache.find(goblin, guard);
    assert(g_to_gob && g_to_gob->first && g_to_gob->second);
    assert(gob_to_g && !gob_to_g->first && gob_to_g->second);

    // Simulating a catalog reload reusing the same address for a different class must miss.
    goblin.class_path = "/Game/NPC/Deer.Deer_C";
    assert(cache.find(guard, goblin) == nullptr);
    assert(cache.find(goblin, guard) == nullptr);

    // Re-inserting overwrites the stale slot cleanly.
    cache.put(guard, goblin, {false, false});
    const auto* refreshed = cache.find(guard, goblin);
    assert(refreshed && !refreshed->first && !refreshed->second);

    cache.clear();
    assert(cache.size() == 0);
    assert(cache.find(guard, goblin) == nullptr);
    std::printf("  [ok] NpcClassPairCache hit/miss, asymmetry, and reload-safety\n");
}

void test_direct_stealth_perception_parity() {
    MemoryRepository repo;
    repo.add(aoc::world::CharacterIdentity{"plain", "world", "Plain", "Fighter", 0, 10});
    repo.add(aoc::world::CharacterIdentity{"rogue", "world", "Shade", "Rogue", 0, 10});
    repo.add(aoc::world::CharacterIdentity{"ranger", "world", "Scout", "Ranger", 0, 10});
    repo.add(aoc::world::CharacterIdentity{"summoner", "world", "Binder", "Summoner", 0, 10});

    aoc::net::world_state::WorldState world(repo);
    world.set_stat_design(std::make_shared<aoc::stats::StatDesignData>());
    assert(world.login("conn-plain", "plain"));
    assert(world.login("conn-rogue", "rogue"));
    assert(world.login("conn-ranger", "ranger"));
    assert(world.login("conn-summoner", "summoner"));

    const auto far_future = std::chrono::steady_clock::now() + std::chrono::seconds(60);

    // Rogue holds Rogue_Stealth as a status effect.
    aoc::world::StatusEffect rogue_stealth;
    rogue_stealth.name = "Rogue_Stealth";
    rogue_stealth.record = aoc::world::kStealthEffectIds[0];
    rogue_stealth.expires = far_future;
    assert(world.hold_status("rogue", rogue_stealth).landed());

    // Ranger holds Ranger_Camouflage as a status effect.
    aoc::world::StatusEffect camo;
    camo.name = "Ranger_Camouflage";
    camo.record = aoc::world::kRangerCamouflageEffectId;
    camo.expires = far_future;
    assert(world.hold_status("ranger", camo).landed());

    // Summoner holds Summoner_PhaseOut via ability press effect (ability path).
    aoc::world::Character::EffectRequest phase_out;
    phase_out.ability_id = 1;
    phase_out.effect_id = aoc::world::kSummonerPhaseOutEffectId;
    phase_out.name = "Summoner_PhaseOut";
    phase_out.fallback_seconds = 30.0;
    phase_out.flag = true;
    assert(world.apply_effect_request("summoner", phase_out));

    // Single-lock stealthed-connection pre-pass finds exactly the three stealthed players.
    std::unordered_set<std::string> stealthed;
    world.for_each_seated_connection([&](const std::string& conn, const aoc::world::Character& c) {
        if (c.any_effect_record([](uint64_t id) { return aoc::world::grants_stealth(id); }))
            stealthed.insert(conn);
    });
    assert(stealthed.size() == 3);
    assert(!stealthed.count("conn-plain"));
    assert(stealthed.count("conn-rogue"));
    assert(stealthed.count("conn-ranger"));
    assert(stealthed.count("conn-summoner"));

    // Verify exact parity between perceives_stealther(Character) and perceives_stealther(CharacterSnapshot)
    // across multiple geometries (close front, mid front, behind) and perception levels.
    const aoc::world::StealthGeometry geometries[] = {
        {0, 0, 0, 0.0, 200.0, 0.0, 0.0},    // 2 m in front (revealed at equal level)
        {0, 0, 0, 0.0, 1000.0, 0.0, 0.0},   // 10 m in front (detected, not revealed)
        {0, 0, 0, 0.0, -400.0, 0.0, 0.0},   // 4 m behind (hidden)
    };
    const double perception_levels[] = {5.0, 10.0, 20.0};
    const char* conns[] = {"conn-plain", "conn-rogue", "conn-ranger", "conn-summoner"};

    for (const char* conn : conns) {
        const auto snap = world.snapshot(conn);
        assert(snap.has_value());
        for (const auto& geom : geometries) {
            for (double perc : perception_levels) {
                const bool via_snap = aoc::world::perceives_stealther(*snap, geom, perc);
                const auto via_live = world.read(conn, [&](const aoc::world::Character& c) {
                    return aoc::world::perceives_stealther(c, geom, perc);
                });
                assert(via_live.has_value());
                assert(*via_live == via_snap);
            }
        }
    }

    // Plain player is always perceived; mid-range Rogue behind observer is not.
    const aoc::world::StealthGeometry behind{0, 0, 0, 0.0, -400.0, 0.0, 0.0};
    assert(world.read("conn-plain", [&](const auto& c) {
        return aoc::world::perceives_stealther(c, behind, 10.0);
    }).value_or(false));
    assert(!world.read("conn-rogue", [&](const auto& c) {
        return aoc::world::perceives_stealther(c, behind, 10.0);
    }).value_or(true));
    assert(!world.read("conn-summoner", [&](const auto& c) {
        return aoc::world::perceives_stealther(c, behind, 10.0);
    }).value_or(true));

    std::printf("  [ok] perceives_stealther(Character) matches CharacterSnapshot across all stealth paths\n");
}

}  // namespace

int main() {
    test_class_pair_cache();
    test_direct_stealth_perception_parity();
    return 0;
}
