#pragma once
// Who hears a SAY line (docs/remote-players.md, "Chat"): the real, bootstrapped connections other than the
// speaker (and not another key of the speaker's own character) whose character stands within `radius_cm` of the speaker. Pure over the connection table, so it is
// tested without a GameServer (test_say_routing).
//
// Retail's own say range is not known; the radius is the server's choice (AOC_SAY_RADIUS_CM,
// config/dev_settings.h). The distance is three-dimensional, as world/within_radius.h's, and a listener
// exactly at the radius hears (inclusive).
#include "net/connection/client_state.h"
#include "protocol/emit/chat_message_codec.h"
#include "world/character.h"
#include "world/within_radius.h"

#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// Whether `speaker`'s chat lines carry the GM icon (`FClientSendChatData::bGM`): only a real game master whose
/// `!gm` tag is currently active (`show_gm_tag`).
inline bool chat_gm_tag_active(const std::optional<aoc::world::CharacterSnapshot>& speaker) {
    return speaker && speaker->identity.game_master && speaker->show_gm_tag;
}

/// The line a listener is sent for `message`: the text and category as typed, but the sender's name from the
/// character the SERVER seated on that connection, never from `message.subject_name`, which the client fills in
/// itself (chat_message_codec.h) and could use to speak as anyone. Nothing when the connection has no character
/// session or its name is empty: such a line is not fanned out.
inline std::optional<aoc::protocol::emit::ChatLine> say_line(
    const std::optional<aoc::world::CharacterSnapshot>& speaker, const aoc::protocol::emit::ChatMessage& message) {
    if (!speaker || speaker->identity.name.empty()) return std::nullopt;
    // FClientSendChatData::bGM is the client chat tag (client type layout).
    // The badge follows the seated character's !gm tag, never FChatData::bSentFromGM supplied by a client.
    return aoc::protocol::emit::ChatLine{message.quote, speaker->identity.name, message.category, "", chat_gm_tag_active(speaker)};
}

/// Whether a connection can be sent a chat line from the character `sender_char_id`: a real, bootstrapped connection
/// that is not the sender's own character. A bot has no client to send to; a connection still in its world entry cannot
/// take a chat bunch yet; and a stale key of the speaker's own character (a reconnect the idle reaper has not taken yet)
/// is no listener. Shared by say_listeners and route_chat (chat_routing.h), so the rule exists once.
inline bool can_hear_chat(const ClientState& cs, const std::string& sender_char_id) {
    return cs.char_id != sender_char_id && cs.phase >= ClientState::CONNECTED && !cs.bot && cs.world_bootstrap_complete;
}

inline std::vector<std::string> say_listeners(::ClientTable& clients, const std::string& sender_key,
                                              double radius_cm) {
    std::vector<std::string> heard;
    const auto* speaker = clients.find(sender_key);
    if (!speaker || !speaker->position_current) return heard;
    for (auto& [client_key, cs] : clients) {
        if (client_key == sender_key || !can_hear_chat(cs, speaker->char_id) || !cs.position_current) continue;
        const struct { double x_cm, y_cm, z_cm; } there{(*cs.position_current)[0], (*cs.position_current)[1],
                                                         (*cs.position_current)[2]};
        if (aoc::world::within_radius(there, *speaker->position_current, radius_cm)) heard.push_back(client_key);
    }
    return heard;
}

}  // namespace aoc::net
