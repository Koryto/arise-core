// A player's strike asks whom it may harm by the player's side as it stands now, its PvP tier included
// (`player_may_harm(cs, npc)`, npc_attacks.inl), in every walk that picks whom an area or a capped hit strikes:
// `strike_volume`, `strike_active_target` and `land_sweep`. The catalog side alone (`player_may_harm(npc)`) answers
// for an unflagged player. A hit record's MaxTargets list built with it left every town guard out of a Combatant's
// capped sweep, though the strike loop after it would have landed on them (board MR 8, where the guard filter met
// the capped area hits). GameServer needs a live database, so the call sites are pinned by reading the source, the
// way test_class_pass_pins.cpp pins its guards.
//
// The same three walks read the caps of the hit they strike off a record, and which record is `capping_hit_record`'s
// (`GameServer::capping_hit_record`, abilities/notify_hits.h): the one the key lands under (`landing_hit_record`) where
// it names a MaxTargets or a MaxHitsGlobally, else the one `HitsIds` names (`hit_record_id_for`). Not `hit_record_id_for`
// alone, which names nothing for a key `HitsIds` leaves out: Summoner_SoulFlare lands under key 0, its cap of five was
// read nowhere, and a bot pass caught seven creatures and landed on all seven. Not the landing record alone either:
// Ranger_BearTrap's key 4 lands as TripHit, which names no cap, and its one sits on the ImpactHit_Base that `HitsIds`
// names, so a Bear Trap caught every enemy in its volume (board MR 8; test_notify_hits.cpp holds the data). The three
// walks turn the record's two caps into one through the same `hit_target_cap`, not a copy each.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/source_pins.h"

#include <cstdio>
#include <filesystem>
#include <string>

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto combat = without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp"));
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto harm = squash(between(attacks,
        "bool GameServer::player_may_harm(const ClientState& cs, const aoc::world::NpcCombatant& npc) {", "\n}\n",
        "a connected player's NPC harm follows the current actor pair"));
    pin(has(harm, "return pair_permissions(cs.char_id, npc.actor_guid, false, {}, true).value_or(0) & aoc::world::combat_action::kHarm;")
            && !has(harm, "class_name") && !has(harm, "player_side_now") && !has(harm, "if ("),
        "current NPC alignment and inherited owner/group permissions apply to every class");
    struct Walk {
        const char* opens;
        const char* rule;
    };
    const Walk walks[] = {
        {"bool GameServer::strike_volume(", "strike_volume asks the player's own side"},
        {"bool GameServer::strike_active_target(", "strike_active_target asks the player's own side"},
        {"void GameServer::land_sweep(", "land_sweep asks the player's own side"},
    };
    for (const auto& walk : walks) {
        const auto body = between(combat, walk.opens, "\n}\n", walk.rule);
        const auto asked = occurrences(body, "player_may_harm(");
        pin(asked > 0, walk.rule, "it asks player_may_harm nowhere");
        pin(occurrences(body, "player_may_harm(cs, ") == asked, walk.rule,
            std::to_string(asked - occurrences(body, "player_may_harm(cs, ")) + " of its " + std::to_string(asked) +
                " player_may_harm calls leave out cs");
    }
    // The stretch of each walk that reads its caps, and the record it reads them from. `reads_landing` is whether the
    // stretch also reads something else off the record the key lands under: strike_active_target asks whom that record
    // is for and whether it teleports the caster, which are the landing's to answer and not the caps' record's.
    struct CapBlock {
        const char* opens;
        const char* from;
        const char* to;
        const char* rule;
        bool reads_landing;
    };
    const CapBlock cap_blocks[] = {
        {"bool GameServer::strike_volume(", "struct KeyCap {", "\n    const auto key_allows",
         "strike_volume reads its caps from the record that caps the key", false},
        {"bool GameServer::strike_active_target(", "int splashed = 0;", "\n    return queued > 0 || splashed > 0;",
         "strike_active_target reads its caps from the record that caps the key", true},
        {"void GameServer::land_sweep(", "int sweep_cap = 0;", "\n    const auto allowed = ",
         "land_sweep reads its caps from the record that caps the key", false},
    };
    for (const auto& block : cap_blocks) {
        const auto body = between(combat, block.opens, "\n}\n", block.rule);
        const auto caps = between(body, block.from, block.to, block.rule);
        pin(has(caps, "capping_hit_record("), block.rule, "it does not ask capping_hit_record");
        pin(!has(caps, "hit_record_id_for("), block.rule,
            "it asks hit_record_id_for, which names no record for a key HitsIds leaves out");
        pin(!has(caps, "record->caps"), block.rule, "it reads a cap off the record the key lands under");
        pin(has(caps, "own_hit_record(") == block.reads_landing, block.rule,
            block.reads_landing ? "it does not ask own_hit_record for whom the key is for and its teleport"
                                : "it asks own_hit_record, the record the key lands under, for a cap");
        // And turns the record's two caps into one through `hit_target_cap` (abilities/volume_sweep.h, the cases
        // are in test_volume_sweep.cpp), keeping no copy of its rounding or of how two caps combine, and tells it
        // whom the cap is for from the record whose caps it hands over.
        pin(has(caps, "hit_target_cap("), block.rule, "it does not read its caps through hit_target_cap");
        pin(has(squash(caps), "capping->caps.max_targets, capping->caps.max_global, (capping->targets &"),
            block.rule, "it hands hit_target_cap the caps of one record and the targets of another");
        pin(!has(caps, "lround("), block.rule, "it still rounds a cap itself");
        pin(!has(caps, "std::min("), block.rule, "it still combines two caps itself");
    }
    pin(!has(squash(combat), "cap == 0 ? *max_global : std::min(cap, *max_global)"), "the combine of two caps",
        "a copy of it is still in game_server_combat.cpp");
    std::puts("test_player_harm_side_pins: OK");
    return 0;
}
