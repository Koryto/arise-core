#pragma once
#include "world/appearance.h"
#include "world/race_gender.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

// `CapsuleComponent::CapsuleHalfHeight`, when no lineage in
// config/monsters/blueprints sets one. There is no protocol notes of
// `NPCCharacter`'s constructor to read this from; it is inferred from two
// measurements that agree: the player's own capsule, 96.0 cm half-height and
// 22.0 cm radius, measured on the live client
// (docs/character-customization-wire.md, "The dwarf floats"), and retail's
// captured Sickly Goblin (scale 1.5, protocol/actors/npc_templates/
// goblin_languid_goblin.h), which stands exactly 1.5 x 96.0 + 2.0 = 146.0 cm
// above verra-heights.bin's ground at its captured position.
inline constexpr double kDefaultCapsuleHalfHeightCm = 96.0;

// The gap between a standing capsule's bottom and the ground under it, the
// other term the goblin capture above fixes: 146.0 - 1.5 x 96.0 = 2.0.
inline constexpr double kGroundClearanceCm = 2.0;

// A player's own standing height: the same clearance over the same measured
// capsule (docs/character-customization-wire.md, "The dwarf floats"), since
// nothing scales a player.
inline constexpr double kPlayerStandingHeightCm = kDefaultCapsuleHalfHeightCm + kGroundClearanceCm; // 98.0

// What a creature's own `AIIntelligenceComponent` says about who it fights.
//
// This is the game's aggro data and it has been sitting in the Blueprint
// exports untouched: `NPCPawn` carries an `IntelligenceComponent` with a
// 2000 cm `AggroRadius`, a 650 cm `SightVerticalTolerance`, a 14000 cm
// `LeashDistance` and a two second `ThreatCooldownPeriod`, and 920 of the
// 923 exported classes inherit or override it. Eight classes set
// `AggroRadius` to 0, which is the data's own way of saying a creature does
// not start fights -- a deer, a raven, a villager.
//
// With no component at all `read` is false and the radius and leash stay at
// zero, which is not the same as a radius of zero: an unread component means
// nothing is known about the creature's temper, and the server does not make
// it attack. A read radius of zero means the game says it does not.
//
// A component that is there but leaves a field unset in every class of its
// lineage has the `UAIIntelligenceComponent` constructor's own value for it
// (protocol-ref in the CL439850 client, SEEN): AggroRadius 1000,
// SightRadius 3000, SightConeAngle 45, HearingRadius 2000,
// AggroProximityLinkInterval 3, PCDetectionInterval 2, LeashDistance 100000,
// bDetectPlayers true, sight and hearing off, tolerances and the link radius
// 0. `MonsterCatalog::load` reads them so (world/monster_catalog.h); the
// perception fields' initialisers below are the same values, for a
// definition a test builds by hand. No placed class leaves AggroRadius or
// LeashDistance unset -- NPCPawn sets both -- so those two defaults change
// nothing placed.
//
// The perception fields are what retail's own notice test reads
// (client_routine, docs/creature-ai.md "Notice"): a 3D distance under the
// level-scaled AggroRadius, then heard (within HearingRadius, |dz| under
// HearingVerticalTolerance) or seen (within SightRadius, |dz| under
// SightVerticalTolerance, inside SightConeAngle of its facing). A tolerance
// of zero or less is no vertical limit at all: the test is skipped (SEEN).
struct NpcIntelligence {
    bool read = false;                  // whether the component was there at all
    double aggro_radius_cm = 0;         // AggroRadius (constructor 1000 when unset)
    double sight_vertical_cm = 0;       // SightVerticalTolerance
    double leash_distance_cm = 0;       // LeashDistance (constructor 100000 when unset)
    double threat_cooldown_seconds = 0; // ThreatCooldownPeriod
    bool sight_enabled = false;         // bEnableSight
    double sight_radius_cm = 3000;      // SightRadius
    double sight_cone_deg = 45;         // SightConeAngle, a half-angle about its facing
    bool hearing_enabled = false;       // bEnableHearing
    double hearing_radius_cm = 2000;    // HearingRadius
    double hearing_vertical_cm = 0;     // HearingVerticalTolerance
    // AggroRadiusNpcLevelCurve's object path, its export index (`.0`) cut
    // off: "/Game/DesignAssets/Population/NPC/NPCAggroCurve_NPCAbsoluteLevelAdjustment"
    // for NPCPawn and everything under it, empty where a class sets the
    // curve to null (the guards, Hoarder, Ram_Docile, Defector_Healer) --
    // no curve, the radius as written at every level.
    std::string level_curve_path;
    double link_radius_cm = 0;          // AggroProximityLinkRadius
    double link_interval_s = 3.0;       // AggroProximityLinkInterval
    double detection_interval_s = 2.0;  // PCDetectionInterval
    // bDetectPlayers: false on one export of the 923,
    // `Ancient_Boss_Base_HeWhoBeguiles`, which does not fight here whatever
    // the field says.
    bool detect_players = true;
    // The NPC half of its detection (docs/creature-ai.md, "Guards"; the
    // constructor protocol-ref, SEEN): bDetectNPCs (false, NPCPawn
    // sets it true; Guard_PhoenixSentinel and HeWhoBeguiles false again),
    // gathered every NPCDetectionInterval (5, NPCPawn 10), every
    // HeightenedNPCDetectionInterval (2) while it fights or within
    // DetectedHostileCooldown (10) of the last hostile it spotted (tick
    // protocol-ref). bProtectFriendlyPlayers (every guard class):
    // a friendly player it noticed is protected, and whoever lands an enemy
    // hit on them goes on its map; the binding is renewed every
    // UpdateProtectedPlayersInterval (6) (protocol-ref, protocol-ref).
    bool detect_npcs = false;
    double npc_detection_interval_s = 5.0;
    double heightened_npc_detection_interval_s = 2.0;
    double detected_hostile_cooldown_s = 10.0;
    bool protect_friendly_players = false;
    double update_protected_players_interval_s = 6.0;
    /// AIIntelligenceComponent.Properties.OnSpawnAbilityEffects: effects retail
    /// grants to the NPC on spawn (e.g. SkeletonReaper_Tracker, Tag_Minotaur,
    /// Tag_Raptor, PlantMonster_Poison_PoisonAffinity).
    struct SpawnEffect {
        uint64_t effect_id = 0;
        uint32_t stacks = 1;
    };
    std::vector<SpawnEffect> on_spawn_effects;

    /// Whether the data says this creature starts fights. An unread
    /// component is not a creature that refuses to fight, it is a creature
    /// nothing is known about, and both end up not fighting -- but only one
    /// of them is a gap in the export.
    bool aggressive() const { return read && aggro_radius_cm > 0; }
};

// Immutable instance input. Keep it alive across catalog reloads so existing
// monsters retain the same class, health distribution and combat calculations.
struct MonsterDefinition {
    std::string archetype, class_path, display_name, source;
    std::string display_name_source;
    // A house rule over `display_name` (config/design-corrections.json `creature_name_overrides`): the name shown where
    // retail's own Blueprint names the class wrong -- Hunting_Crab_C, a crab whose actor CharacterName is "Iguana"
    // (#1768). Empty: none. `display_name` stays retail's; world::npc_display_name decides which one is shown.
    std::string display_name_override;
    // Set when the blueprint hides the nameplate, which is also the only case
    // where `display_name` is allowed to be empty.
    bool hides_nameplate = false;
    // NPCCombatInfo's own bInvulnerable or bNotTargetable on the Hunting_Base_C
    // lineage (config/monsters/blueprints/Hunting_Base.json:349-352), or any
    // creature carrying the HuntingCreature alignment (0x5429e6f44f57003b,
    // design/character-relationships.json): retail cannot damage, anger, or
    // heal a huntable creature -- only harvest it (#1687). Every
    // "Hunting_" archetype carries this (including the six harvest-only
    // blueprints that do not descend from Hunting_Base_C: Hunting_Alligator,
    // Hunting_BroodTyrant, Hunting_Hawk, Hunting_MountainLion, Hunting_Ram,
    // and Hunting_SoulmawDevourer); an ordinary hostile does not. A handful of
    // unrelated blueprints (Ancient_Boss_Base_HeWhoBeguiles,
    // Raven_Perched1_Passive) also set bInvulnerable for their own reasons and
    // are deliberately left out; see monster_catalog.h for why matching on the
    // flag alone is wrong.
    // The town critters (Chicken_Base, Duckling and what derives from them) are untouchable too, by
    // class: their flag is set at runtime by the ambient state tree, not on the blueprint.
    bool untouchable = false;
    // What its open sends as CombatInfo's bNotTargetable (NpcEmitter::build_monster_open); unset sends nothing
    // and leaves the class default. True for an ambient critter (the same class list), so the client cannot
    // select it either. False for the hunting lineage whose blueprint sets it: players select huntables with
    // Target Nearest Ally on retail (#1166), which the class default would refuse; they stay untouchable.
    std::optional<bool> not_targetable;
    // ABaseCharacter::AttachedCharacterSpawnData (client type layout, ABaseCharacter+0xBE0;
    // FAttachedCharacterSpawnData in client type layout): the class of a second character spawned
    // with this one and held at a socket of its mesh -- Tumok's totem tree (CyclopsShaman.json:271-277,
    // CyclopsShaman_TotemTree_C at hand_weapon_rSocket). ActorPath's full class path, empty for none. The
    // property is Edit only, not replicated, so the client learns of the pair only through the attached
    // character's own AttachmentReplication (monster_population.inl; INFERRED, no capture shows it).
    std::string attached_character_class;
    std::string attached_character_socket;
    // The third list of the stat chain, by name. NPC_Elite_Scalar for most,
    // NPC_Elite_Scalar_Guard_Overtuned for the node guards.
    std::string stat_scaling = "NPC_Elite_Scalar";
    // The appearance record a modular creature's body is assembled from, zero
    // for one that carries its mesh on its own Blueprint. A bandit, a cultist
    // or a node guard has one; a goblin does not. MonsterCatalog::load enforces
    // it: a class with a creature mesh (not SK_PC_MASTER, not under
    // /Game/Characters/PC/) keeps the record its CDO names only when a look comes
    // with it (NpcAppearanceCatalog::keeps_record): the Construct Dunzenkell do.
    uint64_t appearance_record = 0;
    // The class's BaseCharacterInfo Race and Gender, lineage resolved; Kaelar and Male where no class in the chain sets
    // one (UCharacterInfo's properties are ZeroConstructor). Picks the look that suits the body when a record is worn by
    // several races (NpcAppearanceCatalog::find_look).
    RaceGender race_gender;
    // What that record's outfit puts on the body, from design/npc-appearances.json.
    std::vector<AppearanceEntry> gear;
    // Retail's shared appearance guid + customization for that record, when a capture has it
    // (design generator; NpcAppearanceCatalog::find_look).
    std::optional<NpcLook> look;
    double scale = 1.0;
    double body_radius_cm = 22.0;
    // Its own standing height above the ground: `CapsuleComponent::
    // CapsuleHalfHeight`, the lineage-resolved property `body_radius_cm`
    // above reads the same way, scaled and given the clearance every capsule
    // leaves above the ground (`aoc::world::standing_height_cm`,
    // world/standing_height.h). What a GM spawn, a population creature at
    // rest and a chase's own aim all stand a creature at
    // (net/game_server/npc_movement.inl). `MonsterCatalog::load` overwrites
    // this for every definition it resolves; the default is only ever seen
    // by a `MonsterDefinition` a test builds by hand and never scales.
    double standing_height_cm = kDefaultCapsuleHalfHeightCm + kGroundClearanceCm;
    std::map<std::string, int> weights;
    std::map<int, int> elite_ranks;
    int elite_rank_at(int level) const {
        auto it = elite_ranks.upper_bound(level);
        return it == elite_ranks.begin() ? 0 : std::prev(it)->second;
    }
    std::vector<uint64_t> alignments;
    // `ABaseCharacter::DefaultOutgoingRelationship` (+0xEB0): what this
    // creature is to anyone whose alignments and its own say nothing about
    // each other -- the client's resolver falls back on the *target's*
    // (world/relationships.h). Zero for none, which is every class but
    // `Quest_NPC_Master` and the one that derives from it: Friendly.
    uint64_t default_outgoing_relationship = 0;
    // NPCCombatInfo's `AlignmentContextRecordGuid`: the context the
    // relationship lookup walks first when this creature asks
    // (world/relationships.h). Zero for none; GuardAlignmentContext
    // (0x5429e57ec5a001d1) on the town guards, its NodeWar twin on theirs.
    uint64_t alignment_context = 0;
    // Its temper, from the `IntelligenceComponent` the CDO binds.
    NpcIntelligence intelligence;
    // How fast it runs: `MaxRunSpeed` on the `AoCCharacterMovement` the CDO
    // binds as `CharacterMovement`. `NPCPawn` sets 600 cm/s and 632 of the
    // 925 exported classes run at it; the rest set another or inherit one --
    // the wolf 1200, the bear 800, 31 classes 200, the Cyclops shaman's
    // totem 0. What a chase and a walk home go at
    // (net/game_server/npc_movement.inl). Empty when the export binds no
    // movement component or it names no speed.
    std::optional<double> run_speed_cm_s;
    // What its AIIntelligenceComponent and CharacterMovement say about how it
    // behaves once a player is near, NPCPawn's own defaults where the class
    // says nothing: 20 m, 140 m and 600 cm/s, for a reader that wants a number
    // rather than "not known". An aggro radius of zero is a creature that
    // minds its own business until it is hit -- the Languid goblin, the deer --
    // and a read zero stays zero here; only an unread component falls back. A
    // read leash of zero is no leash the data gives, so it falls back too.
    double aggro_radius_or_default() const { return intelligence.read ? intelligence.aggro_radius_cm : 2000.0; }
    double leash_or_default() const {
        return intelligence.read && intelligence.leash_distance_cm > 0 ? intelligence.leash_distance_cm : 14000.0;
    }
    double run_speed_or_default() const { return run_speed_cm_s.value_or(600.0); }
    // `AActor::Tags` on the CDO, resolved through the lineage, carries `Boss`:
    // 13 of the exported classes set it and 6 more inherit it -- the three
    // Ancient Ones from Ancient_One_Base, a Cyclops totem from CyclopsShaman,
    // the cultist and tropics giants from Giant_Base. Crowd control does not
    // reach such a creature (`ignores_crowd_control`, below). Not the
    // population's own `boss` (NpcPlacement::boss), which the population
    // asset's tags decide: Giant_Cultist and Giant_Tropics carry this one and
    // are not placed as bosses.
    bool boss_tag = false;
    // `AActor::bAlwaysRelevant` on the CDO, resolved through the lineage
    // (`ElderDragon_Fire.json:452` sets `bAlwaysRelevant: true`).
    bool always_relevant = false;
    // `ANPCCharacter::GameplayTags` on the CDO, unioned across the Blueprint
    // lineage the same way `design/creature-loot.json` collects `classes[].gameplay_tags`
    // (`design generator`). What `DoesNPCContainTag` in
    // `StatSheet` and `NpcStatCatalog::reward_multiplier` read. The class's own: npc.stature.rareSpawn is none of them (0 of
    // the 936 Blueprints carry it), because retail adds it from the spawn's records. A spawn's `NpcPlacement::rare_spawn`
    // says it does, and `with_rare_spawn_tag` puts it in beside these (docs/monster-population.md, "The rare-spawn tag").
    std::vector<std::string> gameplay_tags;
    // Order is the supported NPC component wire profile, not export array order.
    std::array<std::string, 8> components;
    std::vector<std::string> inheritance;
    std::string mesh, animation;
    static constexpr uint64_t kInstigatorAlignment = 0x5429e51308810000ULL;
    // NPC_PlayerEnemy: what NPCPawn starts with, and what a goblin, a wolf or
    // a bear keeps. A guard replaces its list without it and a hunting
    // animal carries its own; neither should ever come for a player.
    static constexpr uint64_t kPlayerEnemyAlignment = 6064629454762803230ULL;
    bool player_enemy() const {
        return std::find(alignments.begin(), alignments.end(), kPlayerEnemyAlignment) != alignments.end();
    }
    // HuntingCreature (design/character-relationships.json, 0x5429e6f44f57003b):
    // carried by every harvest-only huntable class, including the six blueprints
    // that do not descend from Hunting_Base_C (#1687).
    static constexpr uint64_t kHuntingCreatureAlignment = 0x5429e6f44f57003bULL;
    bool hunting_creature() const {
        return std::find(alignments.begin(), alignments.end(), kHuntingCreatureAlignment) != alignments.end();
    }
};

// The tag `RareSpawn_Reward_Mod` asks `DoesNPCContainTag` for (design/stat-equations.json:1238): a rare spawn's kill
// experience, its node's experience and its glint are scaled by it. It is the spawn's, not the class's: retail adds the
// GameplayTags of the instance, asset set, asset and population set records a creature was made from to its own
// (protocol-ref), `NpcPlacement::rare_spawn` is what design/population-placements.json makes of them.
inline constexpr std::string_view kRareSpawnTag = "npc.stature.rareSpawn";

// `tags`, a creature's class's own, with `kRareSpawnTag` among them where its spawn records give it one. The class's tag
// counts all the same: a class that names it (a test's, a future Blueprint's) is not told twice.
inline std::vector<std::string> with_rare_spawn_tag(std::vector<std::string> tags, bool rare_spawn) {
    if (rare_spawn) {
        const std::string tag(kRareSpawnTag);
        if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
    }
    return tags;
}

// The scaling list a spawned instance's stats come off: the definition's own
// when there is one, otherwise the default every roster/`CapturedTemplate`
// spawn (no `MonsterDefinition`) has always used. `GameServer::on_npc_spawned`
// (net/game_server/game_server.h) and `npc_damage` (net/game_server/npc_attacks.inl)
// both need this same fallback to land on the health/stat chain `!event` and
// `!boss` already compute `generated_health` with (monster_commands.inl) --
// one place for it so the two cannot drift apart the way the health recompute
// once did (docs/open-defects.md).
inline std::string stat_scaling_for(const std::shared_ptr<const MonsterDefinition>& definition) {
    return definition ? definition->stat_scaling : std::string("NPC_Elite_Scalar");
}

// Whether an instance of `definition` needs the appearance GUID minted: a
// modular creature's body is assembled from `appearance_record`, a goblin
// that carries its mesh on its own Blueprint has none. One place for the
// rule, for the same reason as `stat_scaling_for` above -- three mint call
// sites (the population load, a reroll and a GM spawn) had it written out
// by hand, and one of them had drifted to always mint with no appearance at
// all (docs/open-defects.md).
inline bool has_appearance_record(const std::shared_ptr<const MonsterDefinition>& definition) {
    return definition && definition->appearance_record != 0;
}

// Whether crowd control leaves an instance of `definition` untouched: a class
// whose actor tags carry `Boss` (`boss_tag`). Retail's server-side rebuild of
// a character's CrowdControlState returns before it builds anything for an
// owner that `ActorHasTag("Boss")` (protocol notes,
// protocol-ref; client_routine.txt), and everything a stun, a
// knockdown, a sleep, a root or a snare does is read off that state:
// IsMovementLocked and AreAbilitiesDisabled test its flags
// (client_routine.txt, client_routine.txt), the speed factor its SnareValue
// (client_routine.txt). So none of them locks or slows a boss, and its state
// is never sent. A creature with no definition -- a roster NPC -- carries no
// tags this server reads, and crowd control takes on it as before.
inline bool ignores_crowd_control(const std::shared_ptr<const MonsterDefinition>& definition) {
    return definition && definition->boss_tag;
}

} // namespace aoc::world
