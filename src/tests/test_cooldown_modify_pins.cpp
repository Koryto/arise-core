// A hit's `ModifyCooldownsIds` as far as GameServer has a part in it (R3-5, Hex's reset on its detonation and on a kill). GameServer needs a live database, so
// its part is pinned at its call sites by reading the source, as test_login_refresh_pins does for the login's refresh.
//
// The decisions are not GameServer's: `EffectEngine::modify_cooldowns` says which records move which ability by how much (test_effect_engine), and
// `ChargedCooldown::running`/`shift` say whether a window runs and how many charges are back on the moved clock (test_charged_cooldown). What is left is
// glue, and this pins it:
//
//   * the effect relay hands both questions to the server: `GetInitialAbilityCooldown` and the move itself;
//   * the character behind an engine actor is found through the character effects' binding, and nothing else answers for a creature;
//   * `GetInitialAbilityCooldown` is the running entry's own `InitialCooldown` (`seconds`, the item's `secs`) when there is one, and only otherwise the
//     cooldown expression evaluated now -- a reset takes back the window it meets, so Hex Accelerated bought mid-cooldown cannot leave 5 s of a 25 s window;
//   * a move asks `running` before it moves anything, says "not on cooldown" and "no window running" at debug only (every Summoner, Fighter and Ranger
//     finisher names a cooldown that is seldom running), sends a window that still runs again, and refills every charge that is back through
//     `refill_cooldown` -- the path that erases a full pool's entry and sends `cooldown_ended`, retail's removal of Hex's item at each detonation;
//   * a player's blow and tick on a creature carry Lethal when they killed, before the creature's OwnerIsHit reactions are asked.
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert> compiles to nothing. CHECK aborts in every build.
#include <algorithm>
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
    // A Windows checkout's lines end CRLF (core.autocrlf); the pins below read them as LF.
    auto text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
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

// Where `what` is in `where`, failing when it is not there at all.
size_t at(std::string_view where, std::string_view what) {
    const auto found = where.find(what);
    CHECK(found != std::string_view::npos, "expected " + std::string(what));
    return found;
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto header = read_source(root / "src/net/game_server/game_server.h");
    const auto abilities = read_source(root / "src/net/game_server/game_server_abilities.cpp");
    const auto combat = read_source(root / "src/features/combat/net/game_server_combat.cpp");

    // The relay: both questions reach the server.
    const auto relay = between(header, "std::optional<double> initial_cooldown(uint64_t actor, uint64_t ability) override",
                               "EffectRelay effect_relay_{*this};");
    CHECK(has(relay, "return server.initial_cooldown_of(actor, ability);"), "the relay asks the server for GetInitialAbilityCooldown");
    CHECK(has(relay, "server.modify_cooldown(actor, ability, delta_seconds, record);"), "and hands it every move");

    // The character behind an engine actor.
    const auto client_of = between(abilities, "std::optional<std::string> GameServer::client_of_actor(uint64_t actor) {", "\n}");
    CHECK(has(client_of, "character_effects_.character_of(actor)"), "an actor is a character through the character effects' binding");
    CHECK(has(client_of, "caster_of(*character)"), "and its client is the caster's");

    // GetInitialAbilityCooldown: the running entry first, the expression only without one.
    const auto initial = between(abilities, "std::optional<double> GameServer::initial_cooldown_of(uint64_t actor, uint64_t ability_id) {", "\n}");
    const auto entry = at(initial, "client->cooldowns.find(cooldown_key(*client, ability_id))");
    const auto entry_seconds = at(initial, "return static_cast<double>(owed->second.seconds);");
    const auto evaluated = at(initial, "character_states_.evaluate_expression(");
    CHECK(entry < entry_seconds && entry_seconds < evaluated,
          "GetInitialAbilityCooldown answers the running entry's own InitialCooldown before it evaluates the cooldown expression");

    // The move.
    const auto modify = between(abilities, "void GameServer::modify_cooldown(uint64_t actor, uint64_t ability_id, double delta, const std::string& record) {",
                                "\n}");
    const auto found = at(modify, "const auto owed = cs.cooldowns.find(ability_id);");
    const auto asked = at(modify, "if (!owed->second.running()) {");
    const auto shifted = at(modify, "const auto back = owed->second.shift(delta, now);");
    CHECK(found < asked && asked < shifted, "a move asks whether a window runs before it moves the clock");

    // Perfect Timing (#126): a cut for the ability whose own Consume asked for
    // it comes before that ability's cooldown starts, so it is held and applied
    // once `replicate_cooldown` has started it -- not dropped as "not on cooldown".
    const auto held = at(modify, "if (delta < 0 && ability_id == cs.consuming_ability");
    CHECK(held < at(modify, "if (owed == cs.cooldowns.end()) {"), "the hold is asked before the not-on-cooldown answer");
    CHECK(has(modify, "cs.held_cooldown_cuts.emplace_back(record, delta);"), "and keeps the record and the cut");
    {
        const auto server_cpp = read_source(root / "src/net/game_server/game_server.cpp");
        const auto run = between(server_cpp, "void GameServer::run_admitted_trigger(", "void GameServer::retry_parked_trigger(");
        const auto marked = at(run, "cs.consuming_ability = trigger->ability_id;");
        const auto consumed = at(run, "effects().ability_consumed(client_key, character_actor(client_key), trigger->ability_id,");
        const auto unmarked = at(run, "cs.consuming_ability = 0;");
        CHECK(run.find("const auto charges = defers_effect_consumption(definition) ? 0") != std::string_view::npos,
              "only a deferred-consumption use defers the ordinary press cooldown");
        const auto started = at(run, "replicate_cooldown(cs, addr, client_key, *state, trigger->ability_id);");
        const auto applied = at(run, "apply_held_cooldown_cuts(cs, client_key, trigger->ability_id);");
        CHECK(marked < consumed && consumed < unmarked && unmarked < started && started < applied,
              "the press marks its ability around its Consume and applies what was held after its cooldown starts");
    }
    CHECK(has(modify, "spdlog::debug(\"[Combat] {} takes {:.1f}s off {}: it is not on cooldown\""),
          "nothing on cooldown is said at debug: the finisher passives name a cooldown on every finisher");
    CHECK(has(modify, "spdlog::debug(\"[Combat] {} takes {:.1f}s off {}: no window of it is running yet\""),
          "and so is a window not running yet");
    CHECK(has(modify, "spdlog::info(\"[Combat] {} takes {:.1f}s off {}: next charge at {:.3f} (was {:.3f}), {} back now\""),
          "a real move is said at info, the line the in-game check reads");
    CHECK(has(between(modify, "if (back == 0) {", "return;"), "send_cooldown(cs, cs.addr, *key, ability_id, name);"),
          "a window that moved and still runs is sent again with its new end");
    CHECK(has(modify, "for (int32_t i = 0; i < back && cs.cooldowns.count(ability_id); ++i)\n        refill_cooldown(cs, cs.addr, *key, ability_id, name);"),
          "every charge that is back is refilled as any refill is, and no more once the entry is gone");

    // The refill that empties a full pool's entry, and the removal it sends.
    const auto refill = between(abilities, "void GameServer::refill_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,", "\n}");
    const auto full = between(refill, "if (owed.remaining >= owed.maximum) {", "return;");
    const auto ended = at(full, "end_cooldown(cs, addr, client_key, ability_id, name);");
    const auto erased = at(full, "cs.cooldowns.erase(ability_id);");
    CHECK(ended < erased, "a full pool's entry is ended on the wire before it is erased");
    const auto end = between(abilities, "void GameServer::end_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,", "\n}");
    CHECK(has(end, "emit::CooldownCodec::cooldown_ended("), "and the end is the item's removal, cooldown_ended");

    // Lethal on the blow and the tick that killed, before the creature's OwnerIsHit reactions run.
    for (const std::string_view path : {std::string_view("void GameServer::land_hit("), std::string_view("void GameServer::land_effect_damage(")}) {
        const auto body = between(combat, path, "\n}");
        const auto flags = at(body, "event.hit_flags = static_cast<uint8_t>(");
        const auto lethal = at(body.substr(flags), "aoc::abilities::creature_blow_flags(strike.killed");
        CHECK(lethal < body.find(';', flags) - flags, "the assigned flag expression includes the lethal result");
        const auto reacts = body.find("effects().owner_is_hit_npc(", flags);
        CHECK(reacts != std::string_view::npos, std::string(path) + " sets Lethal before it asks the creature's OwnerIsHit reactions");
    }

    // A relog is not a reset (anti-cheat wave 2): a departing connection parks its running windows, the next login of the character takes them
    // back and tells the client; both in native mode only. The Unstuck's 300 s record cooldown was the one a relog skipped.
    {
        const auto server = read_source(root / "src/net/game_server/game_server.cpp");
        const auto departure = between(server, "aoc::net::Departure GameServer::forget_connection_locked(", "party_service_.forget(key);");
        const auto parked = at(departure, "parked_cooldowns_.park(leaving_cs->char_id, leaving_cs->cooldowns, synchronized_seconds());");
        CHECK(has(departure, "config_.native_mode") && parked < at(departure, "abandon_gathering_on_departure("),
              "the cooldowns are parked in native mode, while the connection's record still exists");
        const auto known = between(server, "void GameServer::send_known_abilities(", "std::vector<uint64_t> GameServer::granted_for(");
        const auto taken = at(known, "parked_cooldowns_.take(cs.char_id, synchronized_seconds())");
        CHECK(has(known, "config_.native_mode") && at(known, "cs.known_abilities_sent = true;\n    cs.known_abilities = loadout.known;") < taken &&
                  has(known, "cs.cooldowns[ability] = owed;") && has(known, "send_cooldown(cs, addr, client_key, ability,"),
              "a login takes the parked windows back once the abilities are known and tells the client each");

        // The same connection teardown on a second login of the character (F), ahead of its record.
        const auto receive = read_source(root / "src/net/game_server/game_server_receive.cpp");
        const auto redeemed = between(receive, "void GameServer::on_character_redeemed(", "void GameServer::on_connection_established(");
        CHECK(has(redeemed, "forget_connection_locked(other, true)") && has(redeemed, "client.char_id == character_id") &&
                  has(redeemed, "other != key") && has(redeemed, "write_departing_position(leaving)"),
              "a redeemed ticket takes every other connection of its character out of the world, writing their positions");
        const auto handshake = read_source(root / "src/net/connection/handshake_service.h");
        CHECK(at(handshake, "host_.on_character_redeemed(key_string, ticket_char_id);") < at(handshake, "auto& cs = clients_.open(key_string);"),
              "and the host hears of it before the new record opens");

        // General_Unstuck: the kill is the hit's, not the press's, and a cancelled use never lands it.
        const auto unstuck = between(server, "bool GameServer::handle_unstuck_use(", "void GameServer::settle_player_death(");
        const auto press = between(unstuck, "bool GameServer::handle_unstuck_use(", "void GameServer::settle_unstuck(");
        CHECK(has(press, "cs.unstuck_due = ") && !has(press, "settle_player_death(") && !has(press, "Vital::Health, 0.0f"),
              "the press starts a timer and kills nobody");
        CHECK(has(unstuck, "kUnstuckHitSeconds") && has(server, "static constexpr double kUnstuckHitSeconds = 5.7667;") &&
                  has(unstuck, "settle_player_death(cs, addr, client_key);"),
              "the hit, 5.7667 s on, is what brings the character to dead");
        CHECK(has(server, "step(\"settle_unstuck\""), "the heartbeat settles a due Unstuck");
        const auto death = between(server, "void GameServer::settle_player_death(", "// A crate on the back comes off");
        CHECK(has(death, "if (state->dead) cs.unstuck_due.reset();"), "a pending Unstuck dies with the character");
        CHECK(has(abilities, "receipt.ability == aoc::abilities::kGeneralUnstuckAbility && cs.unstuck_due") && has(abilities, "cs.unstuck_due.reset();"),
              "cancelling the use takes the timer back");
        CHECK(has(abilities, "receipt.ability == aoc::world::kDropCrateAbility && cs.crate_drop.drop_due") && has(abilities, "cs.crate_drop.drop_due.reset();"),
              "cancelling General_DropCrate before its notify leaves the crate on the back");
    }

    // GetRemainingAbilityCooldown reads the window the ability is actually on: a shared cooldown
    // (test_shared_cooldown) runs under its holder's key, so a lookup by the ability's own id
    // would answer 0 s while the shared window still runs.
    {
        const auto server_cpp = read_source(root / "src/net/game_server/game_server.cpp");
        const auto remaining = between(server_cpp, "std::optional<double> GameServer::EffectRelay::remaining_cooldown(",
                                       "std::vector<uint64_t> GameServer::EffectRelay::also_reached(");
        CHECK(has(remaining, "client->cooldowns.find(server.cooldown_key(*client, ability))"),
              "the effect engine's remaining cooldown reads the shared cooldown's key");
    }

    // bUseAbilityCost (native protocol-ref): relay reaches apply_cooldown_ability_cost,
    // which restarts the target cooldown window, deducts the first enabled ChargeCost, and sends it.
    {
        CHECK(has(relay, "server.apply_cooldown_ability_cost(actor, ability, record);"),
              "the relay forwards bUseAbilityCost to apply_cooldown_ability_cost");
        const auto cost_fn = between(abilities, "void GameServer::apply_cooldown_ability_cost(uint64_t actor, uint64_t ability_id, const std::string& record) {",
                                     "\n}");
        CHECK(has(cost_fn, "owed.window_start = now;") && has(cost_fn, "owed.refill_at = now + duration;")
                  && has(cost_fn, "owed.remaining = std::max<int32_t>(0, owed.remaining - charge_cost);")
                  && has(cost_fn, "send_cooldown(cs, cs.addr, *key, holder, name);"),
              "apply_cooldown_ability_cost starts/restarts the window, deducts ChargeCost, and sends the cooldown");
    }

    // PendingSweep carries its own trigger instance so overlapping queued uses never rewrite
    // an earlier sweep's use id in [Ability] traces or cs.hit_tallies.
    {
        const auto land = between(combat, "void GameServer::land_sweep(", "void GameServer::drain_pending_sweeps(");
        CHECK(!has(land, "cs.last_trigger_instance"),
              "land_sweep reads tick.instance directly and never falls back to cs.last_trigger_instance");
        CHECK(has(land, "landing.instance = tick.instance;"),
              "land_sweep copies tick.instance onto every PendingHit it lands");
        const auto strike = between(combat, "bool GameServer::strike_volume(", "bool GameServer::lands_as_projectile_splash(");
        CHECK(has(strike, "tick.animation = cs.last_trigger_animation;\n            tick.instance = cs.last_trigger_instance;"),
              "strike_volume captures cs.last_trigger_instance onto queued PendingSweep ticks");
        const auto branch = between(abilities, "bool GameServer::take_branch(", "\n}");
        CHECK(has(branch, "tick.animation = step;\n        tick.instance = cs.last_trigger_instance;"),
              "take_branch captures cs.last_trigger_instance onto branched PendingSweep ticks");
    }

    // ChName hardcoded index=102 fires on every reliable actor bunch; keep it at trace level.
    {
        const auto inbound = read_source(root / "src/net/game_server/game_server_inbound.cpp");
        CHECK(has(inbound, "spdlog::trace(\"[GameServer]   ChName: hardcoded index={}\", name_idx);"),
              "hardcoded ChName index log stays at trace level");
    }

    std::puts("test_cooldown_modify_pins: all checks passed");
    return 0;
}
