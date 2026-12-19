#include "world/npc_fight_back.h"

#include "world/npc_guards.h"
#include "world/relationships.h"

namespace aoc::world {

const char* to_string(FightBack verdict) {
    switch (verdict) {
        case FightBack::Untouchable: return "untouchable";
        case FightBack::NoAi: return "no_ai";
        case FightBack::NeverHarms: return "never_harms";
        case FightBack::Friendly: return "friendly";
        case FightBack::Undefined: return "undefined";
        case FightBack::NotAnEnemy: return "not_an_enemy";
        case FightBack::NoSwing: return "no_swing";
        case FightBack::Fights: return "fights";
    }
    return "?";
}

PlayerStance player_stance(const RelationshipAnswer& to_player) {
    PlayerStance stance;
    stance.friendly = is_friendly(to_player.permits(false));
    stance.hostility = Hostility::from_permissions(to_player.permits(false), to_player.permits(true));
    return stance;
}

PlayerRelationship player_relationship_of(const RelationshipCatalog& relationships, const RelationshipSide& creature,
                                          const RelationshipSide& player) {
    PlayerRelationship found;   // undefined both ways: as before
    const auto to_player = relationships.resolve(creature, player);
    if (const auto from_player = relationships.resolve(player, creature); from_player.defined())
        found.from_player = from_player.permits(false);
    if (to_player.defined()) {
        found.defined = true;
        found.to_player = to_player.relationship;
        const auto stance = player_stance(to_player);
        found.friendly = stance.friendly;
        found.hostility = stance.hostility;
    }
    return found;
}

bool may_act_against_player(const FightBackInputs& in) {
    // `harms_strangers`, not `starts`: a Neutral creature puts nobody on its hate map for walking up (IsEnemy is
    // Harm without Help, Hostility::starts), and still fights the player who hit it.
    return in.player_enemy || (in.relationship_defined && in.hostility.harms_strangers);
}

bool may_swing_at_player(const FightBackInputs& in) {
    return in.hostility.finishes && may_act_against_player(in);
}

FightBack fight_back(const FightBackInputs& in) {
    if (in.untouchable) return FightBack::Untouchable;
    if (!in.has_intelligence) return FightBack::NoAi;
    if (!in.hostility.finishes) return FightBack::NeverHarms;
    if (!may_act_against_player(in)) {
        if (!in.relationship_defined) return FightBack::Undefined;
        return in.friendly ? FightBack::Friendly : FightBack::NotAnEnemy;
    }
    if (!in.has_rotation && !in.has_plan) return FightBack::NoSwing;
    return FightBack::Fights;
}

}  // namespace aoc::world
