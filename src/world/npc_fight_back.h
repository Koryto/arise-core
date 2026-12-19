#pragma once
// Whether a creature fights a player, and, when it does not, why
// (docs/creatures-fight-back.md; kanban t_5ca5f8ef).
//
// The questions the swing pass asks of a creature a player hit
// (net/game_server/npc_attacks.inl, `may_swing`), the ones
// `npc_could_fight` asks before it lets one swing, the ones a taunt asks
// (`taunt_npc`) and the ones a GM's `!mob` spawn reply answers
// (monster_commands.inl), in one place, so the server, the coverage audit
// (src/tools/audit_creature_fight_back.cpp) and the tests cannot disagree.

#include <cstdint>
#include <optional>

#include "world/npc_aggro.h"

namespace aoc::world {

class RelationshipCatalog;
struct Relationship;
struct RelationshipAnswer;
struct RelationshipSide;

/// What one creature class is to a player who hit it, in the order the
/// server asks: the first answer that stops it is the one given.
enum class FightBack : uint8_t {
    Untouchable,   // bIsUntouchable: nothing harms it, and it harms nothing
    NoAi,          // no AoCNpcIntelligenceComponent: the server never runs it
    NeverHarms,    // its relationship to a player never permits Harm, provoked or not
    Friendly,      // it protects players (Help without Harm): a guard
    Undefined,     // the design data leaves its relationship to a player undefined
    NotAnEnemy,    // Harm only provoked, and neither NPC_PlayerEnemy nor one that may Harm a stranger
    NoSwing,       // it may fight, and nothing it has resolves to a swing
    Fights,        // it swings at a player who hit it
};

const char* to_string(FightBack verdict);

/// What a creature is to a plain player, from the design data's answer for
/// the pair (`RelationshipCatalog::resolve(creature_side, player_side)`),
/// when that answer is defined.
struct PlayerStance {
    bool friendly = false;   // IsFriendly, unprovoked: a guard (npc_guards.h)
    Hostility hostility;     // IsEnemy, Harm with a grudge, Harm unprovoked
};
PlayerStance player_stance(const RelationshipAnswer& to_player);

/// A creature and a player, both ways round, as the design data has them (world/relationships.h): whom the creature may
/// fight, and what a player may do to it. The first is what the creature's swing pass asks, the second what a player's
/// zone asks. Moved here from GameServer::player_relationship (npc_attacks.inl) so that one derivation answers for a
/// creature class, which that function asks once and keeps, and for a creature whose alignments a dialogue has changed
/// (world/creature_alignments.h), which the server asks again each time: Hostility comes from this function whichever
/// alignments the creature stands on.
///
/// Undefined keeps what this server did before it could ask -- the creature starts fights and finishes them, and every
/// hit of a zone lands on it -- which is the state a default `PlayerRelationship` is in.
struct PlayerRelationship {
    Hostility hostility;                   // the creature's toward a player; undefined fights, as before
    std::optional<uint8_t> from_player;    // a player's permissions toward it, without a hate map
    bool defined = false;                  // whether the design data said `hostility` at all
    // IsFriendly (protocol-ref) to a plain player, unprovoked: Help and not Harm -- a guard's Guard_GuardToPlayer --
    // whom it protects (bProtectFriendlyPlayers, npc_guards.inl).
    bool friendly = false;
    /// The relationship the creature has to a player when `defined`, for the log. Points into the catalog, which
    /// outlives every server that asks.
    const Relationship* to_player = nullptr;
};

/// What `creature` (whatever alignments it stands on now) is to `player`, and the other way round.
PlayerRelationship player_relationship_of(const RelationshipCatalog& relationships, const RelationshipSide& creature,
                                          const RelationshipSide& player);

/// What the answer is made of: the class's own data, and what the server
/// resolved it to swing.
struct FightBackInputs {
    bool untouchable = false;
    bool has_intelligence = true;       // NpcIntelligence::read
    bool player_enemy = false;          // MonsterDefinition::player_enemy (NPC_PlayerEnemy)
    bool relationship_defined = false;  // the design data says what it is to a player
    Hostility hostility;                // what that says; every one of the three when undefined
    bool friendly = false;              // IsFriendly to a plain player (a guard)
    bool has_rotation = false;          // a legacy rotation that lands a blow
    bool has_plan = false;              // a StateTree plan it fights by
};

/// Whether it may act against a player at all -- swing, chase -- once its
/// relationship lets it Harm one (`Hostility::finishes`).
bool may_act_against_player(const FightBackInputs& in);

/// Whether it may swing at a player on its hate map.
bool may_swing_at_player(const FightBackInputs& in);

FightBack fight_back(const FightBackInputs& in);

}  // namespace aoc::world
