// The fight-back verdict (world/npc_fight_back.h), with no server and no
// design data: the order the gates are asked in, so that the first one that
// stops a creature is the one the audit reports (tools/audit_creature_fight_back,
// docs/creatures-fight-back/coverage.md); and, read from the server's source,
// that the combat tick and the swing check ask the same gate rather than a
// copy of it that could drift from what the audit says, and that a taunt's
// turn reads its taunter and its swing the way the tick does.
#undef NDEBUG
#include "world/npc_fight_back.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

using aoc::world::FightBack;
using aoc::world::FightBackInputs;
using aoc::world::Hostility;

namespace {

// A plain NPC_PlayerEnemy creature with a swing: it fights.
FightBackInputs enemy() {
    FightBackInputs in;
    in.player_enemy = true;
    in.relationship_defined = true;
    in.hostility = {true, true};
    in.has_rotation = true;
    return in;
}

std::string read_source(const std::string& relative) {
    std::ifstream file(std::string(AOC_TEST_SOURCE_ROOT) + "/" + relative, std::ios::binary);
    assert(file.good());
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

}  // namespace

int main() {
    using aoc::world::fight_back;
    using aoc::world::may_act_against_player;
    using aoc::world::may_swing_at_player;

    // The baseline: an enemy that can swing fights.
    assert(fight_back(enemy()) == FightBack::Fights);
    assert(may_act_against_player(enemy()) && may_swing_at_player(enemy()));

    {
        // Untouchable wins over everything else, then a missing brain.
        auto in = enemy();
        in.untouchable = true;
        in.has_intelligence = false;
        assert(fight_back(in) == FightBack::Untouchable);
        in.untouchable = false;
        assert(fight_back(in) == FightBack::NoAi);
    }
    {
        // A relationship that never permits Harm, provoked or not: the
        // hunting wildlife and the quest givers. Even NPC_PlayerEnemy cannot
        // swing past it.
        auto in = enemy();
        in.hostility = {false, false};
        assert(fight_back(in) == FightBack::NeverHarms);
        assert(!may_swing_at_player(in));
        // Harm unprovoked but not provoked is still never_harms: the server
        // swings only at a player on the hate map (`finishes`).
        in.hostility = {true, false};
        assert(fight_back(in) == FightBack::NeverHarms);
        assert(!may_swing_at_player(in));
    }
    {
        // Timid wildlife: in retail, timid creatures (Rabid_Timid, Raven_Timid)
        // have no flee state and fight back once hit.
        auto in = enemy();
        in.has_rotation = false;
        in.has_plan = true;
        assert(fight_back(in) == FightBack::Fights);
        assert(may_act_against_player(in));
        assert(may_swing_at_player(in));
    }
    {
        // Harm only when provoked and not an enemy: friendly (a guard),
        // undefined (the design data is silent), or simply not an enemy.
        FightBackInputs in;
        in.hostility = {false, true, false};   // starts nothing, finishes, may not Harm a stranger: Guard_GuardToPlayer
        in.has_rotation = true;
        in.relationship_defined = true;
        assert(fight_back(in) == FightBack::NotAnEnemy);
        in.friendly = true;
        assert(fight_back(in) == FightBack::Friendly);
        in.relationship_defined = false;
        // Undefined is asked before friendly: nothing said it protects anyone.
        assert(fight_back(in) == FightBack::Undefined);
        assert(!may_act_against_player(in) && !may_swing_at_player(in));
    }
    {
        // A Neutral creature -- Harm and Help toward a player (3): a chicken, a pig, a farmhand, Elder Zinjala before
        // her talk -- starts nothing, because retail's proximity hate-add asks IsEnemy, Harm without Help (protocol-ref,
        // client_routine.txt:1256-1258), and still fights the player who hit it: Harm is among what it may do to
        // anybody, which is what this gate asks, and its grudge stays on the map (the prune drops only IsFriendly,
        // protocol-ref). Asking `starts` here would silence every Neutral creature that has a swing.
        FightBackInputs in;
        in.relationship_defined = true;
        in.hostility = Hostility::from_permissions(3, 3);
        in.has_rotation = true;
        assert(!in.hostility.starts && in.hostility.finishes && in.hostility.harms_strangers);
        assert(fight_back(in) == FightBack::Fights);
        assert(may_act_against_player(in) && may_swing_at_player(in));
        // A missing swing stops it as it stops any creature.
        in.has_rotation = false;
        assert(fight_back(in) == FightBack::NoSwing);
        // A guard is the same starts and finishes and is let swing at no player: it may not Harm a stranger, and
        // it protects them (IsFriendly).
        in = {};
        in.relationship_defined = true;
        in.hostility = Hostility::from_permissions(2, 1);
        in.friendly = true;
        in.has_rotation = true;
        assert(!in.hostility.starts && in.hostility.finishes && !in.hostility.harms_strangers);
        assert(fight_back(in) == FightBack::Friendly && !may_swing_at_player(in));
    }
    {
        // Undefined but NPC_PlayerEnemy: the enemy flag alone lets it act,
        // the way the server has always treated an undefined class.
        FightBackInputs in;
        in.player_enemy = true;
        in.has_plan = true;
        assert(fight_back(in) == FightBack::Fights);
        // A defined relationship that starts fights does too, without the flag.
        in.player_enemy = false;
        in.relationship_defined = true;
        assert(fight_back(in) == FightBack::Fights);
    }
    {
        // It may fight, and has nothing to swing: no_swing. A StateTree plan
        // alone, or a legacy rotation alone, is enough to fight.
        auto in = enemy();
        in.has_rotation = false;
        assert(fight_back(in) == FightBack::NoSwing);
        assert(may_swing_at_player(in));  // the gate opens; there is just nothing to swing
        in.has_plan = true;
        assert(fight_back(in) == FightBack::Fights);
    }
    {
        // Every verdict has its own name in the coverage table.
        const FightBack all[] = {FightBack::Untouchable, FightBack::NoAi,     FightBack::NeverHarms,
                                 FightBack::Friendly,    FightBack::Undefined, FightBack::NotAnEnemy,
                                 FightBack::NoSwing,     FightBack::Fights};
        for (size_t i = 0; i < std::size(all); ++i)
            for (size_t j = i + 1; j < std::size(all); ++j)
                assert(std::string(aoc::world::to_string(all[i])) != aoc::world::to_string(all[j]));
        assert(std::string(aoc::world::to_string(FightBack::NeverHarms)) == "never_harms");
        assert(std::string(aoc::world::to_string(FightBack::NoSwing)) == "no_swing");
    }
    {
        // The server asks the same gate (net/game_server/npc_attacks.inl):
        // the combat tick, the swing check and the taunt go through
        // `fight_back_gate`, and none spells the gate out again.
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        assert(attacks.find("aoc::world::FightBackInputs GameServer::fight_back_gate(") != std::string::npos);
        const std::string ask = "aoc::world::may_swing_at_player(fight_back_gate(";
        size_t asks = 0;
        for (size_t at = attacks.find(ask); at != std::string::npos; at = attacks.find(ask, at + 1)) ++asks;
        assert(asks == 3);
        assert(attacks.find("definition->player_enemy() || (relationship.defined") == std::string::npos);
        assert(attacks.find("definition->timid()") == std::string::npos);
        assert(attacks.find("definition.timid()") == std::string::npos);
        assert(attacks.find("gate.timid =") == std::string::npos);
        // And the GM's `!mob` spawn reply (net/game_server/monster_commands.inl)
        // says what the tick will do, not a gate of its own.
        const auto commands = read_source("src/net/game_server/monster_commands.inl");
        assert(commands.find(ask) != std::string::npos);
        assert(commands.find("!player_relationship(*definition).hostility.finishes") == std::string::npos);
    }
    {
        // A taunt's turn (`turn_to_taunter`) reads its taunter as the combat
        // tick reads everyone (`contender_of`), and measures reach by the
        // swing the tick throws next (`next_swing`), not the plain cycle's
        // first: one that measured another swing started a chase the tick
        // then stopped, or stood where the tick would chase.
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        const auto start = attacks.find("void GameServer::turn_to_taunter(");
        const auto end = attacks.find("npc_rotation(const aoc::world::MonsterDefinition& definition) {", start);
        assert(start != std::string::npos && end != std::string::npos);
        const auto turn = attacks.substr(start, end - start);
        assert(turn.find("contender_of(*cs, key, now)") != std::string::npos);
        assert(turn.find("aoc::abilities::next_swing(asked, *rotation, now)") != std::string::npos);
        assert(turn.find("rotation->swings.front()") == std::string::npos);
        assert(attacks.find("everyone.push_back(contender_of(cs, client_key, now));") != std::string::npos);
        // Player contenders share one builder. Pets have a separate builder
        // because their position, Health and footing belong to the pet.
        const auto contender_start = attacks.find("aoc::world::Contender GameServer::contender_of(");
        const auto contender_end = attacks.find("\n}", contender_start);
        assert(contender_start != std::string::npos && contender_end != std::string::npos);
        const auto contender = attacks.substr(contender_start, contender_end - contender_start);
        const std::string built = "aoc::world::Contender one{";
        size_t builds = 0;
        for (size_t at = contender.find(built); at != std::string::npos; at = contender.find(built, at + 1)) ++builds;
        assert(builds == 1);
    }

    std::puts("test_npc_fight_back: ok");
    return 0;
}
