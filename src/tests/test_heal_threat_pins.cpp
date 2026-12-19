// Heal threat belongs to the healer, for creatures fighting the healed
// player (docs/game/threat.md section 2). Pin all three player delivery
// paths; GameServer itself needs a live database and connections.
#include "source_pins.h"

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto combat = without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp"));

    // The direct caster/selected-player heal owns the threat once its
    // actual Health restoration is known. NPCs, pets and mounts must not
    // substitute their owner keys for a healed player.
    const auto on_cast = between(combat,
        "if (const auto heal = landing_heal(name, hit, *landing, state, hit.target, whom, true, hit.helped))",
        "land_effects(cs, addr, client_key, state, hit.target, hit.ability_id, landing->hit_id,",
        "direct player healing keeps its heal threat");
    pin(in_order(on_cast, "effect_world_.restore(hit.target, static_cast<float>(heal->amount))",
                 "heal_threat(client_key, helped ? helped->key : client_key, restored, landing->hit);"),
        "direct threat uses actual restoration and the caster or selected player's key");
    pin(has(squash(on_cast), "if (!helped_npc && !helped_pet && !helped_mount) heal_threat(client_key, "
                            "helped ? helped->key : client_key, restored, landing->hit);"),
        "the direct player threat path excludes creature, pet and mount recipients");

    // Bound this pin to the player loop. The next NPC loop is a separate
    // route; a threat call moved there would not cover each party player.
    const auto sharing = between(combat, "void GameServer::share_with_allies(",
        "std::optional<GameServer::LandingHeal> GameServer::landing_heal(",
        "friendly area healing keeps its heal threat");
    const auto party = between(sharing,
        "for (const auto& [player, party] : players_in_area(cs, client_key, targeting, record->targets))",
        "for (const auto& [actor, npc_ptr] : allies_in_area(cs, targeting, record->targets))",
        "each healed party player generates the healer's threat");
    pin(in_order(party, "effect_world_.restore(player.actor, static_cast<float>(heal->amount))",
                 "heal_threat(client_key, player.key, restored, party_heals->hit);"),
        "party threat uses each recipient and that recipient's actual restoration");
    pin(!has(sharing, "class_name") && has(sharing, "for (const auto& [actor, npc_ptr] : allies_in_area"),
        "friendly player and NPC delivery follows masks without a class exclusion");

    // Another player's HoT confirmation returns early, so its threat
    // must already have reached the healed player's attackers.
    const auto periodic = between(combat, "void GameServer::show_effect_heal(",
        "void GameServer::show_effect_move(", "periodic player healing keeps its heal threat");
    pin(in_order(periodic, "heal_threat(owner_key, *healed, amount, heal.hit);", "if (*key != owner_key) {"),
        "periodic threat reaches the healed player's attackers before the other-player return");
    return 0;
}
