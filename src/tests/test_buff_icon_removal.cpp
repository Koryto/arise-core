// Buff and debuff icons are a replicated list. Taking one off has to reach
// the owner and every observer who was shown it: on the clock, on a dispel,
// and when the body dies. A refresh is a delete then an add -- the client
// keeps the Duration of an update, so a second current_effect for the same
// item leaves the bar stuck or draws a second icon.
//
// GameServer cannot be linked into a unit test (it needs the world). These
// pins are the removal contract, the same way test_class_pass_pins.cpp pins
// a pass. A pin that goes stale is the test failing.

#include "source_pins.h"

#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

int main() {
    const auto root = std::filesystem::path(AOC_REPO_ROOT);
    const auto server = source_pins::without_comments(
        source_pins::read_source(root / "src/net/game_server/game_server.cpp"));
    const auto combat = source_pins::without_comments(
        source_pins::read_source(root / "src/features/combat/net/game_server_combat.cpp"));
    const auto header = source_pins::without_comments(
        source_pins::read_source(root / "src/net/game_server/game_server.h"));

    // A character refresh used to send only the add. The old entry has to be
    // ended first, for the owner and for observers, and the following show
    // is an add. A mob's refresh already retired its entry.
    {
        const auto redraw = source_pins::between(server, "void GameServer::EffectRelay::effect_redrawn(", "void GameServer::EffectRelay::effect_shown(",
                                                 "a character refresh retires the standing entry");
        source_pins::pin(source_pins::has(redraw, "retire_character_effect_entry"),
                         "a character refresh retires the standing entry before the add");
        source_pins::pin(source_pins::has(redraw, "retire_npc_effect_entry"),
                         "a mob refresh still retires the standing entry");

        const auto retire = source_pins::between(combat, "void GameServer::retire_character_effect_entry(", "\n}",
                                                 "retire_character_effect_entry exists");
        source_pins::pin(source_pins::has(retire, "end_character_effect_entry("),
                         "a character refresh ends the old entry, for observers and for the owner, through "
                         "end_character_effect_entry");
        source_pins::pin(source_pins::has(retire, "/*redraw=*/true"),
                         "and it is logged as a redraw, not as a removal");
        source_pins::pin(!source_pins::has(retire, "publish_character_crowd_control"),
                         "a refresh is not an end: the crowd-control state stays until the add that follows");
    }

    // The press path (a buff shown straight from an ability, not the effect
    // engine) is the same list. A refresh deletes then adds, and every show
    // and end is replicated, or an observer keeps an icon the owner lost.
    {
        const auto show = source_pins::between(server, "void GameServer::show_effect(",
                                               "std::vector<uint64_t> GameServer::effect_records_of(",
                                               "show_effect exists");
        source_pins::pin(source_pins::has(show, "standing != cs.shown_buffs.end()"),
                         "only a standing press-path entry is deleted; a first show is an add");
        source_pins::pin(source_pins::in_order(show, "end_shown_buff(", "EffectInstanceCodec::current_effect"),
                         "a standing press-path buff is ended before it is redrawn");
        source_pins::pin(source_pins::in_order(show, "EffectInstanceCodec::current_effect",
                                               "remote_players_.effect_shown"),
                         "the add is replicated to observers after it is sent to the owner");

        const auto end = source_pins::between(server, "void GameServer::end_shown_buff(",
                                              "bool GameServer::ability_effect_already_applies(",
                                              "end_shown_buff exists");
        source_pins::pin(source_pins::has(end, "remote_players_.effect_ended"),
                         "ending a press-path buff tells observers, not only the owner");
        source_pins::pin(source_pins::has(end, "EffectInstanceCodec::effect_ended"),
                         "ending a press-path buff tells the owner");
    }

    // The engine's own hide ends the same entry a refresh does, and a second
    // icon of the same record, shown on the press path, has to go with it.
    {
        const auto hide = source_pins::between(combat, "void GameServer::hide_character_effect(", "\n}",
                                               "hide_character_effect exists");
        source_pins::pin(source_pins::has(hide, "end_character_effect_entry("),
                         "an engine removal ends the entry through the function a refresh ends it with");
        source_pins::pin(source_pins::has(hide, "/*redraw=*/false"), "and it is logged as a removal");
        source_pins::pin(source_pins::in_order(hide, "publish_character_crowd_control(", "end_character_effect_entry("),
                         "the crowd-control state is cleared before the entry ends");
    }

    // A fix to how a character's entry is found and ended is made once: show, hide
    // and retire all look the client up through one resolver (show kept a lookup
    // of its own, axis 3 run 2), and hide and retire end the entry in one function
    // (retire used to be a 30-line copy of hide, axis 3 finding 5).
    {
        const auto show = source_pins::between(combat, "void GameServer::show_character_effect(", "\n}",
                                               "show_character_effect exists");
        const auto hide = source_pins::between(combat, "void GameServer::hide_character_effect(", "\n}",
                                               "hide_character_effect exists");
        const auto retire = source_pins::between(combat, "void GameServer::retire_character_effect_entry(", "\n}",
                                                 "retire_character_effect_entry exists");
        const auto resolve = source_pins::between(combat, "ClientState* GameServer::connected_client_of_actor(",
                                                  "\n}", "connected_client_of_actor exists");
        source_pins::pin(source_pins::has(resolve, "client_of_actor(actor)"),
                         "the resolver asks for the client behind an engine actor the way the cooldown moves do");
        source_pins::pin(source_pins::has(resolve, "ClientState::CONNECTED"),
                         "and only a connected one is told anything");
        const std::pair<const char*, std::string_view> callers[] = {{"show_character_effect", show},
                                                                    {"hide_character_effect", hide},
                                                                    {"retire_character_effect_entry", retire}};
        for (const auto& [name, body] : callers) {
            source_pins::pin(source_pins::has(body, "connected_client_of_actor("),
                             std::string(name) + " looks the client up through the one resolver");
            source_pins::pin(!source_pins::has(body, "character_effects_.character_of(") &&
                                 !source_pins::has(body, "caster_of("),
                             std::string(name) + " no longer carries a copy of the actor lookup");
        }
        // The two that take an entry off send its end through the one function; show adds an entry and has no end.
        const std::pair<const char*, std::string_view> enders[] = {{"hide_character_effect", hide},
                                                                   {"retire_character_effect_entry", retire}};
        for (const auto& [name, body] : enders) {
            source_pins::pin(!source_pins::has(body, "send_pawn_blocks") &&
                                 !source_pins::has(body, "EffectInstanceCodec") &&
                                 !source_pins::has(body, "remote_players_.effect_ended") &&
                                 !source_pins::has(body, "shown_buffs"),
                             std::string(name) + " no longer carries a copy of the entry's end");
        }

        const auto end = source_pins::between(combat, "void GameServer::end_character_effect_entry(", "\n}",
                                              "end_character_effect_entry exists");
        source_pins::pin(source_pins::has(end, "remote_players_.effect_ended"),
                         "ending an entry tells observers");
        source_pins::pin(source_pins::has(end, "cs.shown_buffs.erase"),
                         "ending an entry also drops a press-path icon of the same record");
        source_pins::pin(source_pins::has(end, "EffectInstanceCodec::effect_ended"),
                         "ending an entry tells the owner");
        source_pins::pin(source_pins::in_order(end, "remote_players_.effect_ended", "cs.shown_buffs.erase") &&
                             source_pins::in_order(end, "cs.shown_buffs.erase", "EffectInstanceCodec::effect_ended"),
                         "observers first, then the press-path icon, then the owner");

        // The body stands once in the file: a second copy brings these to two.
        source_pins::pin(source_pins::occurrences(combat, "remote_players_.effect_ended(") == 1,
                         "one call tells observers an entry ended");
        source_pins::pin(source_pins::occurrences(combat, "cs.shown_buffs.erase(") == 1,
                         "one place drops a press-path icon");
        source_pins::pin(source_pins::occurrences(combat, "EffectInstanceCodec::effect_ended(") == 1,
                         "one place builds the owner's end");

        // The log lines the bot checks and the live rounds grep for, word for word.
        for (const char* literal : {"[Combat] {} on {} could not be taken off", "[Combat] {} taken off {} (entry key {})",
                                    "[Combat] {} on {} could not be redrawn", "[Combat] {} redrawn on {} (entry key {})",
                                    "[Combat] {} on {} not built: {}"})
            source_pins::pin(source_pins::has(end, literal), "a log line is worded as it was", literal);
    }

    // Death is a removal, not a wait for the clock. Timed icons fall off with
    // the body. An endless one stays until the effect itself is gone, and so
    // does the icon of an effect the death leaves standing.
    {
        const auto death = source_pins::between(server, "void GameServer::drop_buff_icons_on_death(",
                                                "void GameServer::expire_shown_buffs(",
                                                "drop_buff_icons_on_death exists");
        source_pins::pin(source_pins::has(death, "end_shown_buff("),
                         "death ends a timed press-path buff");
        source_pins::pin(source_pins::has(death, "effect.survives_death()"),
                         "an effect a death leaves standing keeps its icon: a granted passive, a persisting record");
        source_pins::pin(source_pins::has(death, "record->persists_through_death"),
                         "a press-path icon whose record persists through death stays on the body");
        source_pins::pin(source_pins::has(death, "hide_character_effect("),
                         "death hides a standing engine effect, so the icon does not wait for the clock");

        const auto die = source_pins::between(server, "void GameServer::settle_player_death(",
                                              "void GameServer::regenerate_character(",
                                              "settle_player_death exists");
        source_pins::pin(source_pins::in_order(die, "case Action::SendDead:", "drop_buff_icons_on_death("),
                         "the icons fall off as the death is sent, not on a later tick");
    }

    std::cout << "buff icon removal: owner and observers, refresh, death\n";
    return 0;
}
