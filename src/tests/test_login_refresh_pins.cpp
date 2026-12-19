// The login's second ability and weapon refresh, as far as GameServer has a part in it. GameServer needs a live database, so its part is pinned at its call
// sites by reading the source, as test_class_pass_pins does for the class passes.
//
// The decision is not GameServer's: `EmberspringService::TeleportMoves::login_hold_over` says that a LOGIN's hold ended with a packet's moves -- and not that a
// GM's teleport did, nor a bot's -- and test_emberspring_service drives that with a clock of its own. What is left is a call and a few lines (docs/abilities.md,
// "A slow login"):
//
//   * the receive path asks the service for the answer to the packet's moves and, when the hold of a login ended with them, arms the refresh again;
//   * the arming is the connection's `LoginWeaponPasses` (net/character/login_weapon_passes.h), the one the first send of a login arms, told that the hold
//     is over, with the line a live round reads;
//   * the passes it arms are still the ones the first send of a login arms: the refresh, which owes the nudge after itself -- seven seconds in the first run;
//     in the run after the hold one second after it and a last one ten seconds after the end of the hold, where that run's one nudge was (R3-2, Discord
//     2026-10-11: "i cant use weapons before i use q/swap"; the delays, the runs and that every nudge of before is still sent are driven on a clock in
//     test_login_weapon_passes) -- and the nudge, which says which one it was;
//   * a login's first swap request is logged against the passes and the client's last ability use (a Bard's client asks on its own after a Story), and
//     ClientState forgets them with the connection;
//   * a new character's first load has a hold too (bug #11, 2026-10-08: a Bard's book out of place on the first load, right after a Q swap): with no checkpoint
//     the pawn opens at a start of its starting area, `saved_character_position` keeps that start in `ClientState::position_login_start`, and the service
//     holds the first move there when there is no restored place. Before, a first load had no hold, so nothing ran the refresh again after its loading
//     screen; that this left the book out of place is a hypothesis (docs/held-items-wire.md, "A first load has no checkpoint").
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert> compiles to nothing. CHECK aborts in every build.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    CHECK(input, "cannot read " + path.string());
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

// The text from the first occurrence of `first` to the next of `last` after it.
std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    CHECK(begin != std::string_view::npos, "the source has no " + std::string(first));
    const auto end = source.find(last, begin);
    CHECK(end != std::string_view::npos, "the source has no " + std::string(last) + " after " + std::string(first));
    return source.substr(begin, end - begin);
}

bool has(std::string_view where, std::string_view what) { return where.find(what) != std::string_view::npos; }

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto receive = read_source(root / "src/net/game_server/game_server_receive.cpp");
    const auto server = read_source(root / "src/net/game_server/game_server.h") + read_source(root / "src/net/game_server/game_server.cpp");

    // Only accepted movement can finish a login's hold and arm the refresh again. Not the first move of a login: the client in the live round of
    // 2026-10-02 sent it 57 s after its spawn and froze for a minute more. Stale native packets must leave the hold alone; replay keeps its handling.
    CHECK(has(receive, "const bool accept_movement = !config_.native_mode || position_in_order;"),
          "native movement must be in order before it can advance the login hold; replay is still accepted");
    const auto answered = between(receive, "const auto teleport = accept_movement ? answer_teleport_moves(cs, key, position_moves)", "if (teleport.trusted");
    CHECK(has(answered, ": aoc::net::EmberspringService::TeleportMoves{};"),
          "rejected movement produces no teleport answer and cannot finish the login hold");
    CHECK(has(answered, "if (teleport.login_hold_over) rearm_ability_refresh(cs, key);"),
          "the receive path arms the refresh again when a login's hold ended with the packet's moves");

    // The arming: the connection's passes, the ones the first send of a login arms, told that the hold is over -- once a connection, which they decide
    // (test_login_weapon_passes) -- and the line a live round reads it by.
    const auto rearm = between(server, "void GameServer::rearm_ability_refresh(", "void GameServer::refresh_abilities(");
    CHECK(has(rearm, "if (!cs.login_weapon_passes.hold_over(std::chrono::steady_clock::now())) {"),
          "the arming tells the connection's passes that the hold is over, now");
    CHECK(has(rearm, "[Abilities] {}'s login hold is over: the ability and weapon refresh runs again from now (its client has finished loading)"),
          "and says so in the log, once per hold");
    const auto first = between(server, "void GameServer::send_known_abilities(", "std::vector<uint64_t> GameServer::granted_for(");
    CHECK(has(first, "cs.login_weapon_passes.first_sent(std::chrono::steady_clock::now());"),
          "the first send of a login still arms the first run: the fixed pass stays, fast clients are served by it");
    // One clock for both runs: the timers each run used to keep on its own are gone, and with them the seven seconds the run after the hold kept.
    CHECK(!has(server, "kAbilityRefreshDelay"), "no delay of the passes is kept outside LoginWeaponPasses");
    CHECK(!has(server, "abilities_refresh_due") && !has(server, "weapon_nudge_due"), "nor a timer of its own");

    // The passes it arms: the refresh runs when it is due and, once it has sent, owes the nudge after itself, by its run's delay.
    const auto refresh = between(server, "void GameServer::refresh_abilities(", "void GameServer::nudge_weapon_slot(");
    const auto taken = refresh.find("const auto run = cs.login_weapon_passes.take_refresh(std::chrono::steady_clock::now());");
    const auto skill_line = refresh.find("send_weapon_skill_line(cs, addr, client_key, *state, equipped_weapons_of(state->identity.id));");
    const auto owed = refresh.find("cs.login_weapon_passes.refreshed(*run, std::chrono::steady_clock::now());");
    CHECK(taken != std::string_view::npos && has(refresh, "if (!run) return;"), "the refresh runs when the passes say it is due");
    CHECK(skill_line != std::string_view::npos,
          "and sends the weapon's skill line again, the value `InvalidWeapon` reads (handles 63-65 of OwnerInfo)");
    CHECK(owed != std::string_view::npos && taken < skill_line && skill_line < owed,
          "and only then owes the nudge, of the same run: the order refresh, then nudge is kept, and no refresh goes without its nudge");

    // The nudge: when the passes say it is due, the flip and back and the skill line, and which nudge it was in the log -- "ten seconds in" for the first
    // run, as a live round has always read it, "at the end of its login hold" and "ten seconds after its login hold" for the run after the hold (the names
    // are LoginWeaponPasses::name's, checked in test_login_weapon_passes).
    const auto nudge = between(server, "void GameServer::nudge_weapon_slot(", "void GameServer::resend_weapon_set(");
    CHECK(has(nudge, "const auto nudge = cs.login_weapon_passes.take_nudge(std::chrono::steady_clock::now());") && has(nudge, "if (!nudge) return;"),
          "the nudge runs when the passes say it is due");
    CHECK(has(nudge, "resend_weapon_set(cs, addr, client_key, *state, /*with_abilities=*/false);"), "and is the flip and back and the skill line, as before");
    CHECK(has(nudge, "\"[WeaponSet] {} shown its {} set {}: hand and weapon slot\"") && has(nudge, "aoc::net::LoginWeaponPasses::name(*nudge)"),
          "and says which nudge it was");
    // Both run every tick, the refresh first: a refresh due at once is sent before the nudge it owes can be.
    const auto refresh_step = server.find("step(\"refresh_abilities\", [&] { refresh_abilities(cs, addr, client_key); });");
    const auto nudge_step = server.find("step(\"nudge_weapon_slot\", [&] { nudge_weapon_slot(cs, addr, client_key); });");
    CHECK(refresh_step != std::string::npos && nudge_step != std::string::npos && refresh_step < nudge_step,
          "the tick runs the refresh, then the nudge");

    // A login's first swap request, measured against the passes: the next report then says whether the hand was empty until the nudge. And against the
    // client's last ability use, the trigger's own slot: a request right after a Story is a Bard's client asking on its own, not a Q (docs/open-defects.md).
    const auto inventory = read_source(root / "src/features/inventory/net/game_server_inventory.cpp");
    const auto toggle = between(inventory, "void GameServer::handle_ranged_weapon_toggle(", "void GameServer::apply_weapon_set(");
    const auto measured = toggle.find("if (const auto first = cs.login_weapon_passes.take_first_swap(now, last_use)) {");
    CHECK(measured != std::string_view::npos && measured < toggle.find("switch (WeaponSetPolicy::answer("),
          "the client's own swap request measures the login's first one before it is answered");
    CHECK(has(toggle, "? std::optional<std::chrono::steady_clock::time_point>(cs.last_trigger_at)") && has(toggle, "const auto last_use = cs.last_trigger_ability"),
          "with the time of the client's last ability trigger, when it has one");
    CHECK(has(toggle, "ability_catalog().find(cs.last_trigger_ability)") && has(toggle, "aoc::net::LoginWeaponPasses::describe(*first, used ?"),
          "and logs what it measured, the ability by its name");

    // A first load's hold. The position the pawn opens at is decided once, in `saved_character_position`: a checkpoint clears the start, and the start of the
    // starting area is kept when it is what the pawn opens at. The configured spawn keeps nothing, as before.
    const auto saved = between(server, "std::optional<aoc::net::CharacterPosition> GameServer::saved_character_position(",
                               "bool GameServer::emit_client_initialize_character(");
    const auto reset = saved.find("cs.position_login_start.reset();");
    const auto kept = saved.find("cs.position_login_start = start;");
    const auto returned = saved.find("return start;");
    CHECK(reset != std::string_view::npos && saved.find("cs.position_last_saved = saved;") < reset,
          "the start of an earlier character is forgotten where the checkpoint is read");
    CHECK(kept != std::string_view::npos && returned != std::string_view::npos && reset < kept && kept < returned,
          "and a start of the starting area is kept before it is returned as where the pawn opens");
    CHECK(has(between(saved, "else if (const auto start = starting_zone_spawn(cs.char_id))", "return start;"), "cs.position_login_start = start;"),
          "kept only when no checkpoint was found");
    // The service holds the first move at the restored place, or, with none, at the start, under the same guards.
    const auto service = read_source(root / "src/net/emberspring_service.cpp");
    const auto teleport_moves = between(service, "EmberspringService::TeleportMoves EmberspringService::answer_teleport_moves(",
                                        "if (!cs.teleport) {");
    CHECK(has(teleport_moves, "const auto& login_at = restored ? cs.position_last_saved : cs.position_login_start;"),
          "the hold starts at the restored place, else at the start");
    CHECK(has(teleport_moves, "if (!cs.teleport && !cs.position_current && login_at && !cs.bot"),
          "on the first move only, with no teleport under way and never for a bot");
    CHECK(has(teleport_moves, "cs.teleport.emplace(aoc::net::PlayerTeleport::login(*login_at, now));"), "and it is a login's hold, which says when it is over");
    // ...and ClientState forgets the start with the connection, as it does the checkpoint.
    const auto state = read_source(root / "src/net/connection/client_state.h");
    CHECK(has(state, "std::optional<aoc::net::CharacterPosition> position_login_start;"), "ClientState has the start");
    CHECK(has(between(state, "position_last_saved.reset();", "ground_trail = {};"), "position_login_start.reset();"),
          "and resets it where it resets the checkpoint");
    // ...and the passes with the connection too: a new handshake on the same record owes nothing, and its hold runs its own pass after it.
    CHECK(has(state, "aoc::net::LoginWeaponPasses login_weapon_passes;"), "ClientState has the login's passes");
    CHECK(has(between(state, "void init_sequences(int16_t server_seq, int16_t client_seq) {", "ground_trail = {};"), "login_weapon_passes.reset();"),
          "and resets them with the rest of the connection");
    CHECK(!has(state, "abilities_refresh_due") && !has(state, "weapon_nudge_due"), "and keeps no timer of the passes beside them");

    // A bot's weapon levels and automatic skills are refreshed too (t_aaf877da). `stored_skills_sent` is the client's: only
    // send_stored_skills, in a client's login, sets it. Guarded by it alone, a bot never refreshed either one when it levelled.
    // Bots pass the guard the way sync_granted_passives lets them through (passives_can_move).
    CHECK(has(between(server, "void GameServer::refresh_weapon_levels(", "void GameServer::refresh_automatic_skills("),
              "if (!cs.bot && !cs.stored_skills_sent) return;"),
          "refresh_weapon_levels lets a bot through its stored-skills guard");
    CHECK(has(between(server, "void GameServer::refresh_automatic_skills(", "void GameServer::sync_granted_passives("),
              "if (!cs.bot && !cs.stored_skills_sent) return;"),
          "refresh_automatic_skills lets a bot through its stored-skills guard");
    // ...and a bot never gets the stored skills, which seed what both compare against, so each seeds it on its first
    // look before comparing, and plays nothing for it (MR 14 review: unseeded, a level-25 bot was compared against 0
    // and played "Adventuring level 25 (from 0)" and every weapon level on every join). The state: test_leveling_baseline.
    const auto weapons = between(server, "void GameServer::refresh_weapon_levels(", "void GameServer::refresh_automatic_skills(");
    const auto weapons_seed = weapons.find("if (cs.seed_leveling_baseline(state->identity.level, state->leveling_experience)) return;");
    CHECK(weapons_seed != std::string_view::npos && weapons_seed < weapons.find("if (state->leveling_experience == cs.leveling_seen) return;"),
          "refresh_weapon_levels seeds the baseline before it compares the leveling experience");
    const auto automatic = between(server, "void GameServer::refresh_automatic_skills(", "void GameServer::sync_granted_passives(");
    const auto automatic_seed = automatic.find("if (cs.seed_leveling_baseline(state->identity.level, state->leveling_experience)) return;");
    CHECK(automatic_seed != std::string_view::npos && automatic_seed < automatic.find("if (state->identity.level == cs.skills_granted_at_level) return;"),
          "refresh_automatic_skills seeds the baseline before it compares the level");
    CHECK(has(between(server, "void GameServer::send_stored_skills(", "apply_automatic_bar_changes(snapshot"),
              "cs.seed_leveling_baseline(snapshot.identity.level, snapshot.leveling_experience);"),
          "a login seeds it through the same member");
    CHECK(!has(server, "cs.skills_granted_at_level = snapshot") && !has(server, "cs.leveling_seen = snapshot"),
          "and the login seeds it nowhere else");

    std::puts("test_login_refresh_pins: all checks passed");
    return 0;
}
