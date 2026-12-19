// The PvP force flag a player toggles (ServerSetPvpFlag, CombatInfo+0x144 bit 2) is echoed back to the client as
// CombatInfo property 14 (CombatInfoCodec::pvp_force_properties, the player block's base + 22) for every class, not
// only for a Cleric. bPvPForceFlag is declared once, on the class-neutral UCharacterCombatInfo
// (client type layout, client type layout). It was gated on
// `class_name == "Cleric"`, so the other classes' clients never heard their own flag and showed it off while the
// server held it on. GameServer needs a live database, so the call site is pinned by reading the source, the way
// test_class_pass_pins.cpp pins its guards.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/source_pins.h"

#include <filesystem>
#include <string>

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto replicate = between(server, "bool GameServer::replicate_character_state(", "\n}\n",
                                   "replicate_character_state echoes the force flag");

    pin(has(replicate, "replicate_pvp_force_flag(cs, addr, client_key)"), "replicate_character_state echoes the force flag",
        "it does not call replicate_pvp_force_flag");
    pin(!has(replicate, "replicate_cleric_force_flag"), "replicate_character_state echoes the force flag",
        "it still calls the Cleric-named echo");

    // The statement that guards the call: the last `if (` before it, up to its end. Native mode only, no class.
    const auto call = replicate.find("replicate_pvp_force_flag(cs, addr, client_key)");
    const auto guard_start = replicate.rfind("\n    if (", call);
    pin(guard_start != std::string_view::npos, "the force flag echo stands under a guard", "no `if (` before the call");
    const auto guard = squash(replicate.substr(guard_start, call - guard_start));
    pin(guard == "if (config_.native_mode) failed |= !", "the force flag echo is for every class",
        "the guard reads `" + guard + "`, not native mode alone");
    pin(!has(guard, "class_name") && !has(guard, "\"Cleric\""), "the force flag echo is for every class",
        "the call is gated on the class");

    // The echo's own file: moved out of the Cleric's folder, named for the pair rule it serves.
    const auto pair = read_source(root / "src/features/pvp/net/game_server_pair_permissions.cpp");
    pin(has(pair, "bool GameServer::replicate_pvp_force_flag("), "the echo lives in features/pvp/net",
        "game_server_pair_permissions.cpp does not define replicate_pvp_force_flag");
    pin(has(pair, "std::optional<uint8_t> GameServer::pair_permissions("), "the resolver lives in features/pvp/net",
        "game_server_pair_permissions.cpp does not define pair_permissions");
    pin(!std::filesystem::exists(root / "src/features/combat/net/game_server_cleric_permissions.cpp"),
        "the resolver lives in features/pvp/net", "the Cleric-named file is back");

    // Who hears a toggle. Retail's records carry no toggle cooldown (scanned every design-data key matching `PvP|Cooldown`;
    // none for flagging). Here `ServerSetPvpFlag` records the flag and marks it unsent (after capture_pvp_force freezes
    // the old one onto in-flight Cleric effects, which sends nothing), and the echo goes to the toggling connection's
    // pawn channel, once per change. Nearby players get nothing, so a toggle spammed between two passes reaches its
    // owner once and observers never -- the bound the patch line asks for, without a rate limit retail's records do
    // not carry. The tier observers see changes only through pvp_changed.
    const auto handler = squash(between(server, "field == kServerSetPvpFlag) {", "}\n",
                                        "ServerSetPvpFlag records the flag"));
    pin(has(handler, "cs.pvp_force_flag = parameters.boolean();") && has(handler, "cs.pvp_force_sent = false;"),
        "ServerSetPvpFlag records the flag", "the handler does not set pvp_force_flag and clear pvp_force_sent");
    pin(!has(handler, "send_") && !has(handler, "clients_") && !has(handler, "pvp_changed") &&
            !has(handler, "broadcast"),
        "ServerSetPvpFlag sends nothing itself", "the handler sends, or walks the other clients");
    const auto echo = squash(between(without_comments(pair), "bool GameServer::replicate_pvp_force_flag(", "\n}\n",
                                     "the echo reaches its owner only"));
    pin(has(echo, "if (cs.pvp_force_sent) return true;"), "the echo is sent once per change",
        "replicate_pvp_force_flag does not return early once sent");
    pin(has(echo, "send_pawn_blocks(cs, addr, client_key, block)") && occurrences(echo, "send_") == 1,
        "the echo reaches its owner only", "replicate_pvp_force_flag sends other than to its own connection");
    pin(!has(echo, "clients_") && !has(echo, "for ("), "the echo reaches its owner only",
        "replicate_pvp_force_flag walks the other clients");

    std::puts("test_pvp_force_echo_pins: ok");
    return 0;
}
