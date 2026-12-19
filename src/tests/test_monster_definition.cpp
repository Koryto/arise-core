// Every branch of world/monster_definition.h at its exact limits: the capsule
// constants and the two heights they add up to, `NpcIntelligence::aggressive`'s
// read/zero/unread split, `MonsterDefinition::elite_rank_at`'s upper_bound step
// function, and the three shared_ptr helpers (nullptr, zero record, no boss tag).
#include "world/monster_definition.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>

using aoc::world::has_appearance_record;
using aoc::world::ignores_crowd_control;
using aoc::world::kDefaultCapsuleHalfHeightCm;
using aoc::world::kGroundClearanceCm;
using aoc::world::kPlayerStandingHeightCm;
using aoc::world::MonsterDefinition;
using aoc::world::NpcIntelligence;
using aoc::world::stat_scaling_for;

int main() {
    // ---- the two measured capsule numbers and the two heights they make ----
    // 96.0 is the player's own capsule half-height, 22.0 its radius, both
    // measured on the live client (docs/character-customization-wire.md, "The
    // dwarf floats"); the captured Sickly Goblin (scale 1.5) stands
    // 1.5 x 96.0 + 2.0 = 146.0 cm, which fixes the 2.0 clearance.
    assert(kDefaultCapsuleHalfHeightCm == 96.0);
    assert(kGroundClearanceCm == 2.0);
    assert(kPlayerStandingHeightCm == 98.0);
    // The relationship, not the transcription: player height = half-height +
    // clearance, and the goblin capture is 1.5 x half-height + clearance.
    assert(kPlayerStandingHeightCm == kDefaultCapsuleHalfHeightCm + kGroundClearanceCm);
    assert(1.5 * kDefaultCapsuleHalfHeightCm + kGroundClearanceCm == 146.0);
    // The clearance is the gap, so it is strictly below the half-height: an
    // off-by-one in either constant shows up as a violation here.
    assert(kGroundClearanceCm < kDefaultCapsuleHalfHeightCm);
    assert(kGroundClearanceCm > 0.0);

    // ---- a hand-built definition: every default the header states ----
    const MonsterDefinition d;
    assert(d.stat_scaling == "NPC_Elite_Scalar");
    assert(d.scale == 1.0);
    assert(d.body_radius_cm == 22.0);
    // The default standing height is the player's own: the same expression
    // spelled out in the member initialiser.
    assert(d.standing_height_cm == kDefaultCapsuleHalfHeightCm + kGroundClearanceCm);
    assert(d.standing_height_cm == kPlayerStandingHeightCm);
    assert(d.appearance_record == 0);
    assert(d.hides_nameplate == false);
    assert(d.untouchable == false);
    assert(d.boss_tag == false);
    assert(d.default_outgoing_relationship == 0);
    assert(d.run_speed_cm_s.has_value() == false);
    assert(d.gear.empty());
    assert(d.weights.empty());
    assert(d.elite_ranks.empty());
    assert(d.alignments.empty());
    assert(d.inheritance.empty());
    assert(d.mesh.empty() && d.animation.empty());
    assert(d.archetype.empty() && d.class_path.empty());
    assert(d.display_name.empty() && d.display_name_source.empty() && d.source.empty());
    // The supported NPC component wire profile is exactly eight ordered slots,
    // every one empty on a definition nobody filled in.
    assert(d.components.size() == 8);
    for (const auto& component : d.components) assert(component.empty());

    // The instigator alignment is a fixed 64-bit constant; world/
    // relationships.h and world/languid_definition.h carry the same number in
    // decimal (6064630243140894720), and it is positive as a signed value.
    assert(MonsterDefinition::kInstigatorAlignment == 0x5429e51308810000ULL);
    assert(MonsterDefinition::kInstigatorAlignment == 6064630243140894720ULL);
    assert(static_cast<int64_t>(MonsterDefinition::kInstigatorAlignment) > 0);

    // ---- NpcIntelligence::aggressive: read && aggro_radius_cm > 0 ----
    // All four zero-initialised fields, and read false: nothing is known about
    // this creature, so it does not start fights -- but it is a gap, not a
    // refusal, so the radius/zero fields are not what decides it.
    const NpcIntelligence unread;
    assert(unread.read == false);
    assert(unread.aggro_radius_cm == 0.0);
    assert(unread.sight_vertical_cm == 0.0);
    assert(unread.leash_distance_cm == 0.0);
    assert(unread.threat_cooldown_seconds == 0.0);
    assert(!unread.aggressive());
    // The other half of the data: a component that was there and says
    // AggroRadius 0 (a deer, a raven, a villager) also does not fight, but
    // unlike the unread case it is a positive statement.
    NpcIntelligence declared_calm;
    declared_calm.read = true;
    declared_calm.aggro_radius_cm = 0.0;
    assert(!declared_calm.aggressive());
    // Just outside the limit: a negative radius is not > 0 either.
    declared_calm.aggro_radius_cm = -1.0;
    assert(!declared_calm.aggressive());
    // Just inside: the smallest radius the export carries, NPCPawn's 2000 cm
    // AggroRadius (world/monster_definition.h, the NpcIntelligence comment).
    declared_calm.aggro_radius_cm = 2000.0;
    assert(declared_calm.aggressive());
    // The read flag is load-bearing: the same 2000 cm with nothing read is
    // still not aggressive.
    NpcIntelligence unread_but_wide;
    unread_but_wide.aggro_radius_cm = 2000.0;
    assert(unread_but_wide.read == false);
    assert(!unread_but_wide.aggressive());
    // The three fields aggressive() does not read must not leak into it.
    NpcIntelligence sight_only;
    sight_only.read = true;
    sight_only.sight_vertical_cm = 650.0;   // NPCPawn's SightVerticalTolerance
    sight_only.leash_distance_cm = 14000.0; // NPCPawn's LeashDistance
    sight_only.threat_cooldown_seconds = 2.0; // NPCPawn's ThreatCooldownPeriod
    assert(sight_only.aggro_radius_cm == 0.0);
    assert(!sight_only.aggressive());
    // An infinitely wide radius is still just wide.
    NpcIntelligence huge;
    huge.read = true;
    huge.aggro_radius_cm = std::numeric_limits<double>::infinity();
    assert(huge.aggressive());
    NpcIntelligence not_a_number;
    not_a_number.read = true;
    not_a_number.aggro_radius_cm = std::numeric_limits<double>::quiet_NaN();
    assert(!(not_a_number.aggro_radius_cm > 0.0));  // the same comparison aggressive() makes
    assert(!not_a_number.aggressive());

    // ---- MonsterDefinition::elite_rank_at: upper_bound, then step back ----
    // An empty curve: upper_bound == begin on every level, so 0.
    assert(d.elite_rank_at(0) == 0);
    assert(d.elite_rank_at(25) == 0);
    assert(d.elite_rank_at(std::numeric_limits<int>::max()) == 0);
    assert(d.elite_rank_at(std::numeric_limits<int>::min()) == 0);

    MonsterDefinition ranked;
    ranked.elite_ranks = {{5, 1}, {10, 2}, {25, 3}};
    // Below the first level: upper_bound is begin, the `it == begin()` early
    // return, 0. Level 0 and level 1 are the edges of that branch.
    assert(ranked.elite_rank_at(0) == 0);
    assert(ranked.elite_rank_at(4) == 0);
    assert(ranked.elite_rank_at(-1) == 0);
    // Exactly on a level: upper_bound is *past* it, so the rank is that level's
    // own -- a level is in effect from the level it is listed at.
    assert(ranked.elite_rank_at(5) == 1);
    assert(ranked.elite_rank_at(10) == 2);
    assert(ranked.elite_rank_at(25) == 3);
    // The step: a level between two curve levels keeps the lower one, and the
    // step happens at exactly the listed level and one below it.
    assert(ranked.elite_rank_at(6) == 1);
    assert(ranked.elite_rank_at(9) == 1);
    assert(ranked.elite_rank_at(11) == 2);
    assert(ranked.elite_rank_at(24) == 2);
    assert(ranked.elite_rank_at(26) == 3);
    // Above the last level: upper_bound is end(), never begin(), so
    // std::prev(end()) is the last rank -- the highest listed rank holds.
    assert(ranked.elite_rank_at(100) == 3);
    assert(ranked.elite_rank_at(std::numeric_limits<int>::max()) == 3);
    // Every level from the first curve level up returns a rank the curve
    // actually lists, and it never decreases as the level grows.
    int previous = -1;
    for (int level = -2; level <= 60; ++level) {
        const int rank = ranked.elite_rank_at(level);
        assert(rank >= previous);
        assert(rank == 0 || rank == 1 || rank == 2 || rank == 3);
        previous = rank;
    }
    // A single-entry curve: below it 0, at and above it that rank, and end() is
    // reachable from the very first query past it.
    MonsterDefinition single;
    single.elite_ranks = {{7, 4}};
    assert(single.elite_rank_at(6) == 0);
    assert(single.elite_rank_at(7) == 4);
    assert(single.elite_rank_at(8) == 4);
    assert(single.elite_rank_at(std::numeric_limits<int>::max()) == 4);
    // A curve whose only level is 0: every level at or above 0 gets its rank,
    // and the negative levels are the `it == begin()` branch.
    MonsterDefinition from_zero;
    from_zero.elite_ranks = {{0, 2}};
    assert(from_zero.elite_rank_at(-1) == 0);
    assert(from_zero.elite_rank_at(0) == 2);
    assert(from_zero.elite_rank_at(1) == 2);
    // A listed rank of 0 is still a listed rank, not the early return.
    MonsterDefinition zero_ranked;
    zero_ranked.elite_ranks = {{3, 0}, {9, 5}};
    assert(zero_ranked.elite_rank_at(2) == 0);
    assert(zero_ranked.elite_rank_at(3) == 0);
    assert(zero_ranked.elite_rank_at(8) == 0);
    assert(zero_ranked.elite_rank_at(9) == 5);
    assert(zero_ranked.elite_rank_at(100) == 5);
    // elite_rank_at is const and reads the map, not a cached copy: a curve
    // filled in after the definition was built is visible to it.
    MonsterDefinition filled;
    assert(filled.elite_rank_at(50) == 0);
    filled.elite_ranks[50] = 3;
    assert(filled.elite_rank_at(50) == 3);
    assert(filled.elite_rank_at(49) == 0);

    // ---- stat_scaling_for: the definition's own list, else the default ----
    // No definition at all (a roster NPC or a `!event` / `!boss` spawn) gets
    // the default every roster/CapturedTemplate spawn has always used.
    assert(stat_scaling_for(nullptr) == "NPC_Elite_Scalar");
    // A definition that was never given a list of its own still spells out
    // the same default in its member initialiser.
    const auto hand = std::make_shared<MonsterDefinition>();
    assert(hand->stat_scaling == "NPC_Elite_Scalar");
    assert(stat_scaling_for(hand) == "NPC_Elite_Scalar");
    assert(stat_scaling_for(hand) == hand->stat_scaling);
    // The node guards' own third list passes through untouched -- this is the
    // case `on_npc_spawned` and `npc_damage` were both fixed to use.
    const auto guard = std::make_shared<MonsterDefinition>();
    guard->stat_scaling = "NPC_Elite_Scalar_Guard_Overtuned";
    assert(stat_scaling_for(guard) == "NPC_Elite_Scalar_Guard_Overtuned");
    assert(stat_scaling_for(guard) == guard->stat_scaling);
    // An empty list is the definition's own value, not a reason to fall back.
    const auto blank = std::make_shared<MonsterDefinition>();
    blank->stat_scaling.clear();
    assert(stat_scaling_for(blank).empty());
    // The helper is a value, so a caller cannot mutate the definition through
    // the string it got back.
    const auto copied = stat_scaling_for(guard);
    assert(copied == "NPC_Elite_Scalar_Guard_Overtuned");
    assert(guard->stat_scaling == "NPC_Elite_Scalar_Guard_Overtuned");

    // ---- has_appearance_record: a record, or nothing to mint ----
    assert(!has_appearance_record(nullptr));
    // A creature that carries its mesh on its own Blueprint (a goblin) has a
    // zero record: nothing to mint.
    assert(!has_appearance_record(hand));
    // The smallest record that is not zero, and a large one: both mint.
    hand->appearance_record = 1;
    assert(has_appearance_record(hand));
    hand->appearance_record = 0x7fffffffffffffffULL;
    assert(has_appearance_record(hand));
    // Only the record matters: gear entries and a name do not mint a GUID.
    hand->appearance_record = 0;
    hand->gear.push_back(aoc::world::AppearanceEntry{uint64_t{1234}, uint64_t{5678}, uint8_t{0}, uint8_t{1}});
    hand->display_name = "Bandit";
    assert(!has_appearance_record(hand));
    hand->appearance_record = 1234;
    assert(has_appearance_record(hand));
    assert(hand->gear.size() == 1 && hand->gear.front().record_guid == 1234);
    // The two shapes of creature the rule exists for, side by side.
    const auto modular = std::make_shared<MonsterDefinition>();
    modular->appearance_record = 0x0123456789abcdefULL;
    const auto self_meshed = std::make_shared<MonsterDefinition>();
    assert(has_appearance_record(modular) != has_appearance_record(self_meshed));

    // ---- ignores_crowd_control: the Boss actor tag, and only that ----
    // A creature with no definition (a roster NPC) carries no tags this
    // server reads, so crowd control takes on it as before.
    assert(!ignores_crowd_control(nullptr));
    assert(!ignores_crowd_control(hand));
    const auto boss = std::make_shared<MonsterDefinition>();
    boss->boss_tag = true;
    assert(boss->boss_tag);
    assert(ignores_crowd_control(boss));
    // Only the tag decides it: a definition that is otherwise untouchable or
    // scaled up is still locked by every stun, knockdown, sleep, root and
    // snare.
    const auto ordinary = std::make_shared<MonsterDefinition>();
    ordinary->untouchable = true;
    ordinary->scale = 2.5;
    ordinary->intelligence.read = true;
    ordinary->intelligence.aggro_radius_cm = 2000.0;
    assert(!ignores_crowd_control(ordinary));
    // Flipping the tag alone is the whole decision.
    ordinary->boss_tag = true;
    assert(ignores_crowd_control(ordinary));
    ordinary->boss_tag = false;
    assert(!ignores_crowd_control(ordinary));

    // A definition passed as a shared_ptr<const MonsterDefinition>, which is
    // the signature every caller in the tree uses (net/game_server/*.inl).
    const std::shared_ptr<const MonsterDefinition> as_const = boss;
    assert(ignores_crowd_control(as_const));
    assert(has_appearance_record(std::shared_ptr<const MonsterDefinition>(hand)));
    assert(stat_scaling_for(as_const) == "NPC_Elite_Scalar");
    assert(as_const->elite_rank_at(0) == 0);

    // The four helpers agree with the definition they were handed: the same
    // shared_ptr<const MonsterDefinition> through every one of them.
    const std::shared_ptr<const MonsterDefinition> guard_const = guard;
    assert(!has_appearance_record(guard_const));
    assert(!ignores_crowd_control(guard_const));
    assert(stat_scaling_for(guard_const) == "NPC_Elite_Scalar_Guard_Overtuned");
    assert(guard_const->intelligence.read == false && !guard_const->intelligence.aggressive());

    std::cout << "monster_definition: capsule " << kDefaultCapsuleHalfHeightCm
              << " + clearance " << kGroundClearanceCm << " = standing "
              << kPlayerStandingHeightCm << " cm, elite rank 3 at level 25, "
              << "instigator alignment " << MonsterDefinition::kInstigatorAlignment << "\n";
    return 0;
}
