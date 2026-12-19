#pragma once
// Who may do what to whom, as the design data says (docs/abilities.md, "Whom
// a creature may harm").
//
// Every character carries alignments -- a creature its Blueprint's
// `StartingAlignments` and the `Instigator` the emitter adds to every one
// (net/npc/npc_emitter.cpp), a player `PlayerPawn_C`'s `Player` and
// `NonCombatant` (world/alignment_catalog.h) -- and every alignment record says
// what it is to other alignments, in its `RelationshipsIds`. What it says is a
// relationship record, and a relationship is permissions: `ECombatAction`
// bits, Harm 1, Help 2, Hunt 4, Fish 8 (client type layout).
// `design generator` reads the three tables out of CacheDB
// into `design/character-relationships.json`.
//
// The resolver is the client's own, `protocol-ref` in the shipping binary,
// which `ABaseCharacter::GetCharacterRelationshipInfo` (`protocol-ref`) calls
// with the acting character first:
//
//   1. forward   `protocol-ref`: the source's alignment records, looked up
//                against the alignments the target carries;
//   2. reverse   the same call with the two sides swapped, its answer taken
//                as the source's -- what a Cultist's record says of a Player
//                is what a player is to a Cultist, since the player's own
//                record never names one;
//   3. default   the target's `DefaultOutgoingRelationship` (+0xEB0), which
//                only `Quest_NPC_Master` sets (Friendly);
//   4. otherwise undefined, and the client logs "Relationship between X and
//      Y is undefined".
//
// `GetBaseCombatPermissionsBitmasks` (`protocol-ref`) turns that into
// permissions: `CombatPermissions`, or `AggroCombatPermissions` in its place
// when `bHasAggroCombatPermissions` is set and the target is on the source's
// hate map -- `protocol-ref` is called on the source and `protocol-ref` asks
// what it returns about the target, which is read as the source's hate map
// and has not been caught in the act. A guard is what that is for:
// `Guard_GuardToPlayer` is Help, and Harm once the player has given the guard
// a grudge. With no relationship the permissions are none.
//
// The lookup walks the source's alignment context first
// (`AlignmentContextRecordGuid` on its NPCCombatInfo, `PrioritizedAlignments`
// set by set, only the alignments the source holds), and its own alignments
// in container order after that (`RelationshipSide::context`; the export's
// `contexts` table). Until the guards (docs/creature-ai.md, "Guards") only the
// second half was here. It changes no answer about a creature and a player --
// six node-war guard classes are the only ones whose alignments name the
// player twice with two different answers, and their
// `GuardAlignmentContext_NodeWar` lists the first, `HostileToPvP`
// (test_relationships pins the whole census both ways) -- but it decides a
// guard against a creature: Guard_Soldier carries [HostileToPvP,
// NPC_Guard_Riverlands, ...] and its `GuardAlignmentContext` puts
// NPC_Guard_Riverlands first, so a guard is Hostile to a Sickly Goblin
// through the walk and Agnostic, harming nothing, in container order.
// `set_context_walk(false)` (`guards.context_walk`) is container order again.
//
// Two things the client's lookup does that this does not, and why neither
// changes an answer about a creature and a player:
//
//  * A pair also needs the two alignments' instance guids to meet, unless
//    either record sets `bMatchAllContextGuids` (`protocol-ref`, then
//    `protocol-ref`, read as comparing the two). A class's alignment carries
//    one all-zero guid on every character; `Instigator` carries the actor's
//    own (protocol/emit/alignment_codec.h). So two different characters never
//    meet on `Instigator`, which is the only record that names it -- and this
//    is only ever asked about two different characters.
//  * `bSkipSelf` drops an alignment when a character is asked about itself,
//    which is not a question asked here: a zone's hit reaches its own owner
//    as Self without asking (`hit_is_for`, below), `IsFriendly` of an
//    actor about itself is refused, and `IsEnemy` of one is answered no
//    without the resolver (world/npc_effect_context.cpp, #1335).
//
// Nothing here knows about the wire or the server: it is the rules, so that
// `test_relationships` can run them over the whole export with no server.
#include "world/alignment_catalog.h"
#include "world/monster_definition.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

/// `ECombatAction`: what a relationship permits, as bits.
namespace combat_action {
inline constexpr uint8_t kHarm = 1;
inline constexpr uint8_t kHelp = 2;
inline constexpr uint8_t kHunt = 4;
inline constexpr uint8_t kFish = 8;
}

/// One `FCharacterRelationshipRecord` (+0x40..0x42).
struct Relationship {
    uint64_t id = 0;
    std::string name;
    uint8_t permissions = 0;             // CombatPermissions
    bool has_aggro_permissions = false;  // bHasAggroCombatPermissions
    uint8_t aggro_permissions = 0;       // AggroCombatPermissions

    /// `GetBaseCombatPermissionsBitmasks`: the aggro permissions replace the
    /// others only when the record says they exist and the target is on the
    /// source's hate map. `Guard_NodeWar` writes Harm into
    /// `AggroCombatPermissions` and leaves the flag clear, so it never uses it.
    uint8_t permits(bool on_hate_map) const {
        return has_aggro_permissions && on_hate_map ? aggro_permissions : permissions;
    }
};

/// One `FCharacterAlignmentRecord`: what it is to other alignments. The
/// export's `default_hate` and `skip_self` are left unread: nothing here
/// starts a hate map from `DefaultHate` (docs/open-defects.md), and
/// `bSkipSelf` is for a question this never asks (above).
struct AlignmentRecord {
    uint64_t id = 0;
    std::string name;
    /// `RelationshipsIds`, other alignment -> relationship, in the record's
    /// own order, which is the order the lookup walks them in.
    std::vector<std::pair<uint64_t, uint64_t>> relationships;
    bool match_all_context_guids = false;    // bMatchAllContextGuids
    /// Native alignment-tail masks (+0x200..0x202). Base relationship
    /// resolution stays unchanged; Cleric's effective permission filter
    /// consumes these after it knows the actual actor pair and affiliations.
    uint8_t flagging_actions = 0;
    uint8_t priority_agnostic_flagging_actions = 0;
    uint8_t unaffiliated_flagging_actions = 0;
    /// `RemovalTimer` (+0x204, client type layout): seconds the alignment stays on a character after
    /// the act that put it there; zero is never. Combatant 60, NonCombatant and Corrupted 0, Duel 1200
    /// (design/character-relationships.json). Older exports have no answer; absence must not become a duration.
    std::optional<float> removal_timer;
    // Native CC admission reads the target-side resolved alignment's +0x208.
    // Older exports have no answer; absence must not become false.
    std::optional<bool> grant_noncombatant_crowd_control_immunity;
};

/// One side of the question: the alignments a character carries, in the
/// order its container holds them, and what it is to anyone who finds no
/// other answer (`DefaultOutgoingRelationship`, zero for none).
struct RelationshipSide {
    std::vector<uint64_t> alignments;
    uint64_t default_outgoing = 0;
    /// `AlignmentContextRecordGuid`: the context whose prioritised sets the
    /// lookup walks first when this side is the one asking. Zero for none --
    /// every creature but the guards, the defectors and one friendly goblin,
    /// and the player, whose pawn's context is not exported.
    uint64_t context = 0;
    /// Native protocol-ref -> protocol-ref requires a shared instance GUID
    /// unless either record sets bMatchAllContextGuids. Only actor-aware
    /// Cleric calls supply these; unset preserves class-only resolution.
    using InstanceGuid = std::array<uint32_t, 4>;
    using Instances = std::unordered_map<uint64_t, std::vector<InstanceGuid>>;
    std::optional<Instances> instances;

    bool carries(uint64_t alignment) const {
        return std::find(alignments.begin(), alignments.end(), alignment) != alignments.end();
    }
};

/// What the resolver found, and which step found it.
struct RelationshipAnswer {
    enum class Via : uint8_t { Undefined, Forward, Reverse, DefaultOutgoing };
    const Relationship* relationship = nullptr;
    Via via = Via::Undefined;
    // The pair that matched, the source's alignment first whichever record
    // it came from; zero for a default or for nothing.
    uint64_t source_alignment = 0;
    uint64_t target_alignment = 0;

    bool defined() const { return relationship != nullptr; }
    /// Undefined permits nothing, which is the client's answer too: the
    /// bitmask is cleared before the lookup and left clear.
    uint8_t permits(bool on_hate_map) const { return relationship ? relationship->permits(on_hate_map) : 0; }
};

class RelationshipCatalog {
public:
    /// An empty catalog for a missing file, as the other catalogs do; one
    /// that is there but malformed throws, for the caller to say so.
    static RelationshipCatalog load(const std::filesystem::path& path);

    bool empty() const { return relationships_.empty() || alignments_.empty(); }
    size_t relationships() const { return relationships_.size(); }
    size_t alignments() const { return alignments_.size(); }
    size_t contexts() const { return contexts_.size(); }

    /// One `FCharacterAlignmentContextRecord`'s `PrioritizedAlignments`: its
    /// sets in order, each set's alignments in order; null for an id the
    /// export does not have.
    const std::vector<std::vector<uint64_t>>* context(uint64_t id) const;
    /// A context's id by its name, for the log and the tests; zero for none.
    uint64_t context_named(std::string_view name) const;

    /// Whether the lookup walks the source's context first (the client's
    /// `protocol-ref`; `guards.context_walk`, on by default). Off is
    /// container order alone, the resolver before the guards.
    void set_context_walk(bool walk) { walk_contexts_ = walk; }
    bool context_walk() const { return walk_contexts_; }

    const Relationship* relationship(uint64_t id) const;
    const AlignmentRecord* alignment(uint64_t id) const;
    /// By name, for the log and the tests; the game itself only ever asks by id.
    const Relationship* relationship(std::string_view name) const { return by_name(relationships_, name); }
    const AlignmentRecord* alignment(std::string_view name) const { return by_name(alignments_, name); }

    /// `protocol-ref`: forward, then reverse, then the target's default.
    RelationshipAnswer resolve(const RelationshipSide& source, const RelationshipSide& target) const;

    /// What `source` may do to `target`, as `ECombatAction` bits: none when
    /// the relationship is undefined, the aggro set when the relationship
    /// has one and `target` is on `source`'s hate map.
    uint8_t permissions(const RelationshipSide& source, const RelationshipSide& target, bool on_hate_map) const {
        return resolve(source, target).permits(on_hate_map);
    }

private:
    /// `protocol-ref`: the first of `from`'s alignments whose record names an
    /// alignment `of` carries, the record's entries in the record's order --
    /// `from`'s alignments taken in its context's order first (`walk_order`),
    /// then the rest in container order. False at once when `of` carries
    /// none, as the client's returns before it looks at anything.
    bool lookup(const RelationshipSide& from, const RelationshipSide& of, uint64_t& from_alignment,
                uint64_t& of_alignment, const Relationship*& found) const;

public:
    /// The order `lookup` walks `from`'s alignments in: each of its
    /// context's sets in turn, only the alignments it holds, then whatever
    /// it holds that no set named, in container order. Container order alone
    /// with no context or with the walk off.
    std::vector<uint64_t> walk_order(const RelationshipSide& from) const;

private:

    /// Whether two characters' alignments are in the same instance: always
    /// for two class alignments, never across `Instigator` -- whose instance
    /// is the actor itself -- unless a record says instances do not matter.
    bool meets(const AlignmentRecord& mine, uint64_t mine_id, uint64_t theirs,
               const RelationshipSide& from, const RelationshipSide& of) const;

    template <typename Map>
    static const typename Map::mapped_type* by_name(const Map& map, std::string_view name) {
        for (const auto& [id, value] : map)
            if (value.name == name) return &value;
        return nullptr;
    }

    std::unordered_map<uint64_t, Relationship> relationships_;
    std::unordered_map<uint64_t, AlignmentRecord> alignments_;
    struct ContextRecord {
        std::string name;
        std::vector<std::vector<uint64_t>> sets;
    };
    std::unordered_map<uint64_t, ContextRecord> contexts_;
    bool walk_contexts_ = true;
};

/// The player, as `send_alignments` replicates them: `PlayerPawn_C`'s starting
/// alignments, `Player` and `NonCombatant`. No default: the pawn's
/// `DefaultOutgoingRelationship` is not in any export, and only
/// `Quest_NPC_Master` sets one among the classes that are.
RelationshipSide player_side(const AlignmentCatalog& catalog);

/// A creature, as `NpcEmitter` replicates it: its Blueprint's alignments in
/// their order, then `Instigator`, its Blueprint's
/// `DefaultOutgoingRelationship` and its NPCCombatInfo's
/// `AlignmentContextRecordGuid`.
RelationshipSide creature_side(const MonsterDefinition& definition);

/// A placed creature: the alignments its spawn adds (`NpcPlacement::spawn_alignments`, its instance record's
/// AlignmentOverridesIds, world/population_alignments.h) and then its class's (`creature_side`). Retail's spawn path
/// (client protocol-ref) adds the overrides to the actor's container before the class's `StartingAlignments`, so they
/// come first and replace nothing. With no overrides it is `creature_side`.
RelationshipSide spawn_side(const MonsterDefinition& definition, const std::vector<uint64_t>& spawn_alignments);

/// What tells two creatures of a class apart for a cache of their answers: the class path alone for one with no spawn
/// alignments, else the class path and the overrides' ids. Two spawns with the same key resolve alike.
std::string spawn_side_key(const MonsterDefinition& definition, const std::vector<uint64_t>& spawn_alignments);

/// The record type an alignment reference carries in an expression:
/// `$#6221802054776738159:<id>$`, the alignment table's type id
/// (design generator, 0x5658480119c3516f).
inline constexpr uint64_t kAlignmentRecordType = 0x5658480119c3516fULL;

/// `ECombatRelationship`: None 0, Hostile 1, Neutral 2, Friendly 3
/// (client type layout).
enum class CombatRelationship : uint8_t { None = 0, Hostile = 1, Neutral = 2, Friendly = 3 };

/// What `IsFriendly` and `IsEnemy` read a relationship's permissions as:
/// Harm and not Help is Hostile, Help and not Harm Friendly, both Neutral,
/// neither None.
///
/// That mapping is inferred, not read: the functions behind `IsFriendly`,
/// `IsEnemy` and `GetCombatRelationship` were not protocol analysis. It is what
/// the relationship records are named for -- Hostile is Harm, Friendly is
/// Help, Neutral and Neutral_Player are both (design/character-relationships.json)
/// -- and it puts the two that carry Hunt or Fish alone, Hunting_Prey and
/// SportFishing, with the ones that permit nothing, as neither friend nor foe.
CombatRelationship combat_relationship(uint8_t permissions);

// ---------------------------------------------------------------------------
// Whom a hit is for.
//
// A hit record says so itself, in three bytes beside its fallback target type
// (`FAbilityHitRecordBase` +0x51..0x53, read out of CacheDB by
// design generator for every hit a lingering zone names, and
// held there to the running client's own reading of 544 hits):
//
//   ApplicableTargets     EAffectedTarget         Self 1, Enemy 2, Ally 4, Party 8,
//                                                 Raid 16, EventParticipant 32,
//                                                 Prey 64, SportFish 128
//   ApplicableTypes       EApplicableTargetType   PC 1, NPC 2, Vehicle 4; 0 is all
//   ApplicableLifeStates  EApplicableLifeState    Alive 1, Dead 2
//
// Targeting records carry no friend-or-foe filter of their own
// (`FAbilityTargetingRecordBase` is Sorting, ContextualTargets, HurtBoxInfo
// and LockOnInfo), so this mask, read against what the hit's source may do to
// the candidate, is the whole of the question. `Tank_AbsorptionField_EnterHit`
// is Self and Ally, Magma Field's hits Enemy alone.

/// `EAffectedTarget` bits.
namespace affected_target {
inline constexpr uint8_t kSelf = 1;
inline constexpr uint8_t kEnemy = 2;
inline constexpr uint8_t kAlly = 4;
inline constexpr uint8_t kParty = 8;
inline constexpr uint8_t kRaid = 16;
inline constexpr uint8_t kEventParticipant = 32;
inline constexpr uint8_t kPrey = 64;
inline constexpr uint8_t kSportFish = 128;

/// An `EAffectedTarget` as an expression spells it --
/// `EAffectedTarget::TARGET_Enemy`, as every activation requirement that
/// asks does; stat equations spell Self, Ally and Party the same way -- as
/// its bit (client type layout); nothing for anything else.
std::optional<uint8_t> named(std::string_view spelled);
}

/// `EApplicableTargetType` bits; zero is every kind.
namespace applicable_type {
inline constexpr uint8_t kPlayer = 1;
inline constexpr uint8_t kNpc = 2;
inline constexpr uint8_t kVehicle = 4;
}

/// `EApplicableLifeState` bits.
namespace applicable_life_state {
inline constexpr uint8_t kAlive = 1;
inline constexpr uint8_t kDead = 2;
}

/// One character a hit is asked about.
struct HitCandidate {
    /// The hit's own source: a zone's owner. Self, and nothing else.
    bool is_source = false;
    /// A player (`PC`), or a creature (`NPC`).
    bool player = false;
    bool alive = true;
    /// What the source may do to it: for a player, `GameServer::pair_permissions`
    /// (retail's rule, the flags included); for a creature,
    /// `RelationshipCatalog::permissions`.
    uint8_t permissions = 0;
    /// In the source's party. Kept by the server: a creature by
    /// `TestBots::in_party` (net/test_bots.h), a player by `PartyService`
    /// (features/party/net/party_service.h, `member_ids`), or for an
    /// instant area key by the test bots' party when both stand in it
    /// (`GameServer::players_in_area`). The client is
    /// told of a party only for its frame (docs/party-frame.md); it is not
    /// asked here.
    bool party = false;
};

/// Whether a hit with this mask is for this candidate.
///
/// Self is the hit's own source and only the source: its relationship to
/// itself is never asked, so it is neither its own enemy nor its own ally.
/// Everyone else is asked of the relationship (world/relationships.h), and
/// the pairing is the one the client's `IsApplicableTarget` reads its mask
/// with, through `ABaseCharacter::MayHarm`, `MayHelp`, `MayHunt` and
/// `MayFish` (docs/abilities.md, "Whom an ability may be aimed at", which
/// carries the addresses and the listing). Whether a hit's own mask goes
/// through that function is not read:
///
///   Enemy      the source may Harm it
///   Ally       the source may Help it
///   Prey       the source may Hunt it
///   SportFish  the source may Fish it
///   Party      the candidate is in the source's party (`HitCandidate::party`)
///   Raid, EventParticipant   never: this server has no raids and no events.
///              Eleven zone hits are Self and Party -- the Bard's songs, Iron
///              Aura -- and reached their caster alone until the server had a
///              party (2026-09-27, `!party`); real party members (PartyService)
///              count since 2026-10-11 (docs/party-system.md, "Party-targeted
///              hits").
///
/// A type of zero is every kind, which is the enum's own `All`. A life state
/// of zero asks nothing either: no hit a zone names carries one, and ten
/// others in the whole table do.
bool hit_is_for(uint8_t targets, uint8_t types, uint8_t life_states, const HitCandidate& candidate);

/// A creature a player has selected, as an activation requirement's
/// `IsApplicableTarget` asks about it: what a player may do to its class
/// (`RelationshipCatalog::resolve`'s `permits(false)`), or -- a class whose
/// relationship to a player is undefined, a captured template with no class
/// to read -- Harm, the way every creature was struck before there were
/// relationships. Aggro is not assumed, as the client's own test does not
/// assume it: it asks `MayHarm` and `MayHelp` with `bAssumeAggro` false
/// (docs/abilities.md, "Whom an ability may be aimed at"). So a guard a
/// player may harm only under aggro is no enemy here.
HitCandidate selected_creature(std::optional<uint8_t> from_player);

/// What the data says one player may do to another, less Harm: Help.
///
/// Player to player is `Neutral` in the data, Harm and Help both. Who may in
/// fact harm whom is not this: it is retail's flagging rule, asked of the two
/// actors (`GameServer::pair_permissions`, the rule itself in
/// features/pvp/data/combat_permissions.h). This is the answer for two players
/// of whom nothing more is known.
inline uint8_t between_players(uint8_t permissions) {
    return static_cast<uint8_t>(permissions & ~combat_action::kHarm);
}

/// Whether a player another player has selected is that player's enemy, for
/// a choice made on the selection (a Cleric's Judgment picks its enemy step by
/// it, an aimed harm lands on it): `permissions` (`GameServer::pair_permissions`)
/// holds Harm, and the selected player is not in the selecting one's party. A
/// party member stays the friendly selection: a Judgment on one is the Friend
/// step, the heal. What retail does for a party member is not established.
inline bool selection_is_hostile(uint8_t permissions, bool same_party) {
    return (permissions & combat_action::kHarm) != 0 && !same_party;
}

/// Whether a player's attack may harm a creature, from the two records'
/// answers with aggro not assumed (`MayHarm`, `bAssumeAggro` false).
///
/// `from_player` is `resolve(player, creature).permits(false)`, nullopt when
/// that direction is undefined. `from_creature` is the reverse: the
/// creature's permissions toward this player's side, nullopt when undefined.
///
/// A defined player answer with Harm is an enemy, as `selected_creature`
/// already says. An undefined player answer is treated as Harm, so a class
/// the player's record never names can still be struck.
///
/// The creature's own answer is what the records flip for a guard. A town
/// guard's `GuardAlignmentContext` walks `HatesCorrupted` and
/// `HatesCombatants` before the class alignment, so a Corrupted or Combatant
/// player is Hostile to the guard (Harm) even though the player's own record
/// (`Guard_PlayerToGuard`) never grants Harm. A plain player is
/// `Guard_GuardToPlayer` (Help only). Aggro is not in either answer: a
/// grudge does not make a guard an enemy of a player who has not flagged.
inline bool player_attack_may_harm(std::optional<uint8_t> from_player,
                                   std::optional<uint8_t> from_creature) {
    if (hit_is_for(affected_target::kEnemy, 0, 0, selected_creature(from_player))) return true;
    return from_creature && (*from_creature & combat_action::kHarm) != 0;
}

}  // namespace aoc::world
