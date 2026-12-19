// A creature's blow on the Summoner's pet draws a number over the pet on the
// owner's screen (Keith 2026-10-11 09:01, "include this and the damage
// received"). Off-retail and cosmetic: the client draws a confirmation only
// when the local character is its Instigator or the struck actor
// (ShowFloatingText, protocol notes), and a creature's blow
// on a pet is neither, so retail draws nothing there. The owner alone gets one
// more confirmation naming the owner, marked as predicted so the client
// applies no stat and plays no impact for it; nothing on the server moves.
// `CombatSettings::cosmetic_pet_hit_numbers` (config/combat.json
// "cosmetic": {"pet_hit_numbers"}) turns it off, and off is retail.
//
// GameServer needs a database to construct, so its part is checked in its
// source, as test_pet_struck and test_pet_reconstruct_heal check theirs. The
// repository root is argv[1], so the checks can be run against an older tree.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "abilities/combat_settings.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

std::string root;

std::string read_source(const std::string& relative) {
    std::ifstream file(root + "/" + relative, std::ios::binary);
    assert(file.good());
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

// The text from `begin` up to the first `end` after it; both must be there.
std::string_view between(std::string_view source, std::string_view begin, std::string_view end) {
    const auto from = source.find(begin);
    assert(from != std::string_view::npos);
    const auto to = source.find(end, from + begin.size());
    assert(to != std::string_view::npos);
    return source.substr(from, to - from);
}

bool has(std::string_view text, std::string_view what) { return text.find(what) != std::string_view::npos; }

size_t count(std::string_view text, std::string_view what) {
    size_t n = 0;
    for (auto at = text.find(what); at != std::string_view::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

aoc::abilities::CombatSettings load_text(const std::string& json) {
    const auto path = std::filesystem::temp_directory_path() / "test_pet_blow_numbers.json";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << json;
    }
    auto settings = aoc::abilities::CombatSettings::load(path);
    std::filesystem::remove(path);
    return settings;
}

}  // namespace

int main(int argc, char** argv) {
    using aoc::abilities::CombatSettings;
    root = argc > 1 ? argv[1] : AOC_REPO_ROOT;

    // ---- The switch: on unless a settings file turns it off --------------
    {
        assert(CombatSettings{}.cosmetic_pet_hit_numbers);
        assert(CombatSettings::load(root + "/config/combat.json").cosmetic_pet_hit_numbers);
        assert(load_text(R"({"cosmetic": {"pet_hit_numbers": false}})").cosmetic_pet_hit_numbers == false);
        assert(load_text(R"({"cosmetic": {"pet_hit_numbers": true}})").cosmetic_pet_hit_numbers);
        assert(load_text(R"({"melee_reach_scale": 1.0})").cosmetic_pet_hit_numbers);
        assert(load_text(R"({"cosmetic": {}})").cosmetic_pet_hit_numbers);
        // A flat key of that name is not the switch: it lives under "cosmetic".
        assert(load_text(R"({"pet_hit_numbers": false})").cosmetic_pet_hit_numbers);
        // Cosmetic is not a ruleset change: the server still says retail combat.
        assert(load_text(R"({"cosmetic": {"pet_hit_numbers": true}})").is_retail());
        std::printf("  [ok] cosmetic.pet_hit_numbers is on by default and a settings file turns it off\n");
    }

    const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");

    // ---- One confirmation per blow that lands on the pet, after its pools ----
    {
        const auto on_pet = between(attacks, "void GameServer::land_npc_attack_on_pet(", "land_blow_on_pet(ClientState&");
        assert(count(on_pet, "land_blow_on_pet(") == 1 && !has(on_pet, "confirm_pet_blow("));
        const auto blow = between(attacks, "land_blow_on_pet(ClientState&", "\nvoid GameServer::land_npc_effects(");
        assert(count(blow, "confirm_pet_blow(") == 1);
        // The pools are taken in strike_pet_pools, which land_blow_on_pet calls
        // after the guarded amount and before the pools are sent.
        const auto pools = between(attacks, "strike_pet_pools(ClientState&", "\nvoid GameServer::pet_fights_back(");
        const auto guarded = blow.find("const auto amount = static_cast<int32_t>(std::lround(pet_incoming_damage(");
        const auto struck = blow.find("strike_pet_pools(cs, static_cast<float>(amount), npc.actor_guid, event);");
        const auto absorbed = pools.find("const auto health_damage = pet_effects_.absorb(actor, amount);");
        const auto took = pools.find("living.pools.health = std::max(0.0f, living.pools.health - health_damage);");
        const auto sent = blow.find("send_pet_pools(cs, owner_key);");
        // Keep the original guarded amount on this cosmetic confirmation,
        // even when a shield absorbs part or all of the Health damage.
        const auto number = blow.find("confirm_pet_blow(cs, owner_key, living, npc, records, amount);");
        assert(guarded != std::string_view::npos && absorbed != std::string_view::npos && took != std::string_view::npos);
        const auto defended = pools.find("aoc::net::apply_pet_effect_defenses(");
        assert(has(blow, "aoc::world::guarded_blow(dealt, mitigation), records, native_damage)"));
        assert(has(blow, "if (!native_damage) for"));
        assert(has(pools, "if (!defended) {") && defended < absorbed);
        assert(struck != std::string_view::npos && sent != std::string_view::npos && number != std::string_view::npos);
        assert(guarded < struck && struck < sent && sent < number && absorbed < took);
        // A missing pet or nonpositive input returns before any of it.
        const auto refused = blow.find("if (!cs.active_pet || !(dealt > 0))");
        assert(refused != std::string_view::npos && refused < guarded);
        // The creature's records, as its blow on a player names them.
        assert(has(on_pet, "swing.ability_id, landing.hit_id,") && has(on_pet, "landing.damage_id, false},"));
        // A blow on a player keeps its own retail confirmation and gets no second.
        const auto on_player = between(attacks, "void GameServer::land_npc_attack(", "\nvoid GameServer::land_npc_attack_on_pet(");
        assert(!has(on_player, "confirm_pet_blow("));
        // One per blow: a miss is confirmed and returns there, a blow that lands after it.
        assert(count(on_player, "confirm_npc_hit(") == 2);
        std::printf("  [ok] each blow that lands on the pet sends one number, after the pet's pools\n");
    }

    // ---- To the owner alone, and it moves nothing ------------------------
    {
        const auto body = between(inventory, "void GameServer::confirm_pet_blow(", "\nbool GameServer::handle_pet_ability_use(");
        // Off is the old behaviour: the switch is asked before anything else.
        const auto open = body.find('{');
        const auto gate = body.find("if (!config_.combat.cosmetic_pet_hit_numbers || amount <= 0) return;");
        assert(open != std::string_view::npos && gate != std::string_view::npos);
        assert(body.find(';', open) > gate);
        // Exactly one send, on the owner's own connection; no other client is looked at.
        assert(count(body, "send_hit_confirmation(") == 1);
        assert(has(body, "send_hit_confirmation(cs, cs.addr, owner_key, records, pet_part(pet.actor, kPetCapsule),"));
        assert(!has(body, "clients_") && !has(body, "for (") && !has(body, "observers") && !has(body, "watching("));
        // The client applies no stat and plays no impact for a hit it predicted.
        assert(has(body, "records.predicted = true;"));
        // No hate, combat log, meter, evidence or PvP flag is touched.
        for (const auto* moved : {"npc_aggro_", "hate", "note_blow", "combat_log", "event_log", "damage_meter",
                                  "evidence", "pvp", "flag", "character_states_.damage", "pools"})
            assert(!has(body, moved));
        assert(has(body, "[Pet] cosmetic number to {}: {} hits {} for {}"));
        // The pet keeps one controller RPC to its owner's connection. The source is
        // held: `between` views it, and a view of a temporary was read after the text was freed (a segfault).
        const auto combat = read_source("src/features/combat/net/game_server_combat.cpp");
        const auto send = between(combat, "void GameServer::send_hit_confirmation(", "\nsize_t GameServer::tell_hit_watchers(");
        const auto primary = between(send, "void GameServer::send_hit_confirmation(",
                                     "    const auto tell_instigator = [&] {");
        const auto striker = between(send, "    const auto tell_instigator = [&] {",
                                     "\n    tell_instigator();");
        const auto observers = send.substr(send.find("\n    tell_instigator();"));
        assert(count(primary, "send_controller_rpc(") == 1
               && has(primary, "send_controller_rpc(cs, addr, client_key,"));
        assert(count(striker, "send_controller_rpc(") == 1 && !has(observers, "send_controller_rpc("));
        // The separate PvP receipt returns before looking up another player for
        // the creature records used above, which have no actor instigator.
        assert(!has(body, "records.actor_instigator"));
        const auto no_instigator = striker.find("|| !records.actor_instigator");
        const auto refused = striker.find("return;", no_instigator);
        const auto lookup = striker.find("clients_.find(");
        const auto mirrored = striker.find("send_controller_rpc(");
        assert(no_instigator != std::string_view::npos && refused != std::string_view::npos
               && lookup != std::string_view::npos && mirrored != std::string_view::npos);
        assert(no_instigator < refused && refused < lookup && lookup < mirrored);
        // Others are told only of a hit seen on a creature (`seen_on`), which the pet's number never names.
        assert(has(send, "if (seen_on && !launched_from && !records.actor_source && !records.actor_instigator && !records.null_source)"));
        for (const auto* moved : {"npc_aggro_", "note_blow", "combat_log"})
            assert(!has(send, moved));
        for (const auto* looked_up : {"character_states_", "clients_"})
            assert(!has(primary, looked_up) && !has(observers, looked_up));
        assert(!has(striker, "character_states_"));
        assert(count(striker, "clients_") == 1);
        std::printf("  [ok] the number goes to the owner alone and moves no hate, log or meter\n");
    }

    std::printf("test_pet_blow_numbers: all checks passed\n");
    return 0;
}
