#pragma once
// Who is sent a chat line, and what the sender sees (docs/remote-players.md, "Chat"). Pure over the connection table
// and three lookups, so it is tested without a GameServer (test_chat_routing): `snapshot_of(key)` is the seated
// character of a connection (std::optional<CharacterSnapshot>), `name_of(key)` just its name (std::optional<std::string>,
// no snapshot copy: the tell scan asks it per connection), `guild_of(character_id)` the guild it belongs to
// (a pointer to a record with `members[].character_id`, null for none; GuildRegistry::guild_of).
//
// Evidence: every channel is the same two RPCs, SendChatMessage (371) in and ClientReceiveChatMessages (219) out, with
// only the category byte differing (docs/remote-players.md "Chat"). Captures:
//   - whisper, pcaps/wire fixture-main/classes/tank/aoc_tank_everything_20260203_211909.pcap pkt1767/1774/1806: the sender
//     is echoed {"To OTSO: DD", From "", cat 45}, the recipient gets {"DD", "Otso", 45};
//   - guild, pkt262/271 cat 31 (docs/guilds.md:250);
//   - global, tank_caravans pkt10821/10829 cat 50, the sender's own line included;
//   - shout, tank pkt769/787 cat 10;
//   - party, wire fixture social/chat/talking_in_party_chat/aoc_rogue_talking_in_party_cha_20260204_085717.pcap: C>S 371 cat 18 (GROUPSAY) and the
//     sender's echo {"aight ty", "QiyanaSupport", 18}. The members' side is not in the capture; 17 (GROUPLEADERSAY) and 19 (GROUPSHOUT) are routed
//     the same way, UNVERIFIED. Only when the caller passes `party_members_of` (native mode): without it these categories are not routed at all,
//     which is what replay and relay mode do with them.
// The whisper capture is a self-whisper (target 'OTSO' is the sender's own 'Otso'), so a tell to oneself is
// delivered like any other. No captured 219 line has a Decoration. What no capture shows is marked UNVERIFIED below.
//
// A /roll (ROLL_RANDOM, 131) is a chat line too: the client rolls and sends "Rolled: 57 [1 - 100]" in category 131 (SEEN in the
// exe, features/players/net/chat_roll.h). Who retail shows it to is in no capture or dump: here (INFERRED) everyone who would hear
// the roller's SAY plus every member of the roller's party or raid wherever they stand, so a group rolling for loot sees each
// other's rolls. `rolls` (AOC_CHAT_ROLL) turns it off (the plain echo, as before) or keeps the client's own number (relay).
//
// A listener's line is built by say_line: the sender's name is the SEATED character's, never message.subject_name,
// which the client fills in itself and could use to speak as anyone.
#include "features/guilds/net/guild_registry.h"
#include "features/players/net/chat_roll.h"
#include "features/players/net/say_routing.h"
#include "protocol/emit/chat_message_codec.h"
#include "world/character.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

/// What route_chat decided for one chat line.
struct ChatRoute {
    aoc::protocol::emit::ChatLine self;               // what the sender is sent
    std::optional<aoc::protocol::emit::ChatLine> line;  // what every listener in `to` is sent; none = nothing to fan out
    std::vector<std::string> to;                      // the listeners' connection keys
};

/// GLOBAL, TRADE_CHAT and RECRUITING (the Trade and LFG tabs, chat_message_codec.h): every other connection hears them,
/// with no radius and no position (INFERRED for TRADE_CHAT and RECRUITING, #1758: no capture shows who retail sends them to).
inline bool is_server_wide_chat_category(uint8_t category) {
    using aoc::protocol::emit::ChatCategory;
    return category == static_cast<uint8_t>(ChatCategory::Global) || category == static_cast<uint8_t>(ChatCategory::TradeChat) ||
           category == static_cast<uint8_t>(ChatCategory::Recruiting);
}

/// The categories route_chat fans out (or answers with a notice): a line of one of them with no seated character on
/// the sender's connection is worth a warning, any other category has no routing at all.
inline bool is_routed_chat_category(uint8_t category) {
    using aoc::protocol::emit::ChatCategory;
    return category == static_cast<uint8_t>(ChatCategory::Say) || category == static_cast<uint8_t>(ChatCategory::Shout) ||
           category == static_cast<uint8_t>(ChatCategory::GuildSay) || category == static_cast<uint8_t>(ChatCategory::Tell) ||
           is_server_wide_chat_category(category);
}

/// CITIZENSHIP (the Citizen tab): routed to the online citizens of the sender's node when route_chat is given `citizen_node_of`.
inline bool is_citizen_chat_category(uint8_t category) {
    return category == static_cast<uint8_t>(aoc::protocol::emit::ChatCategory::Citizenship);
}

/// GROUPLEADERSAY, GROUPSAY, GROUPSHOUT (chat_message_codec.h): routed to the sender's party when route_chat is given `party_members_of`.
inline bool is_party_chat_category(uint8_t category) {
    using aoc::protocol::emit::ChatCategory;
    return category == static_cast<uint8_t>(ChatCategory::GroupLeaderSay) || category == static_cast<uint8_t>(ChatCategory::GroupSay) ||
           category == static_cast<uint8_t>(ChatCategory::GroupShout);
}

/// RAIDLEADERSAY, RAIDSAY, RAIDSHOUT (chat_message_codec.h): routed to the sender's whole group, like party chat (INFERRED, #527).
inline bool is_raid_chat_category(uint8_t category) {
    using aoc::protocol::emit::ChatCategory;
    return category == static_cast<uint8_t>(ChatCategory::RaidLeaderSay) || category == static_cast<uint8_t>(ChatCategory::RaidSay) ||
           category == static_cast<uint8_t>(ChatCategory::RaidShout);
}

/// SQUADLEADERSAY, SQUADSAY, SQUADSHOUT: routed to the sender's squad when route_chat is given `squad_members_of` (INFERRED, #527).
inline bool is_squad_chat_category(uint8_t category) {
    using aoc::protocol::emit::ChatCategory;
    return category == static_cast<uint8_t>(ChatCategory::SquadLeaderSay) || category == static_cast<uint8_t>(ChatCategory::SquadSay) ||
           category == static_cast<uint8_t>(ChatCategory::SquadShout);
}

/// The character ids of the party a character is in (itself included); nullopt for none (features/party PartyService::member_ids).
/// Also the shape of the squad lookup (PartyService::squad_member_ids).
using PartyMembersOf = std::function<std::optional<std::vector<std::string>>(const std::string& character_id)>;
/// Native group-chat authority; absent in replay/relay. A refusal or failed
/// authority read suppresses both the original echo and recipient fan-out.
using GroupChatAllows = std::function<bool(const std::string& character_id, uint8_t category)>;

/// What happens to a /roll line (ROLL_RANDOM, 131; AOC_CHAT_ROLL): Off echoes it to the roller only (as before), Relay sends the
/// client's line to its hearers as it came, Server draws the number on the server (1..the range the client named) and sends
/// that, to the roller too. A Server line that is not a roll ("[1 - M]" at its end, chat_roll.h) is echoed only.
enum class RollRouting { Off, Relay, Server };
/// A uniform draw in 1..max, for RollRouting::Server.
using RollDice = std::function<uint64_t(uint64_t max)>;
/// AOC_CHAT_ROLL's value as a mode: "off", "relay", anything else the server's own draw.
inline RollRouting roll_routing_named(const std::string& mode) {
    return mode == "off" ? RollRouting::Off : mode == "relay" ? RollRouting::Relay : RollRouting::Server;
}

inline bool is_roll_chat_category(uint8_t category) {
    return category == static_cast<uint8_t>(aoc::protocol::emit::ChatCategory::RollRandom);
}

/// The node a character is a citizen of (NodeRoles::citizen, CharacterPersistence::node_roles' cache), 0 for none.
using CitizenNodeOf = std::function<int64_t(const std::string& character_id)>;

template <class SnapshotOf, class NameOf, class GuildOf>
ChatRoute route_chat(::ClientTable& clients, SnapshotOf snapshot_of, NameOf name_of, GuildOf guild_of, const std::string& sender_key,
                     const aoc::protocol::emit::ChatMessage& message, double say_radius_cm, double shout_radius_cm,
                     const PartyMembersOf& party_members_of = {}, const PartyMembersOf& squad_members_of = {},
                     const GroupChatAllows& group_chat_allows = {}, RollRouting rolls = RollRouting::Off,
                     const RollDice& roll_dice = {}, const CitizenNodeOf& citizen_node_of = {}) {
    namespace emit = aoc::protocol::emit;
    using emit::ChatCategory;
    const auto notice = [](std::string text) {
        return emit::ChatLine{std::move(text), "", static_cast<uint8_t>(ChatCategory::Status), "", false};
    };
    // Today's plain echo: the line as typed, under the name the client gave itself.
    ChatRoute route{{message.quote, message.subject_name, message.category, "", false}, std::nullopt, {}};
    const bool squad_chat = squad_members_of && is_squad_chat_category(message.category);
    const bool party_chat = (party_members_of && (is_party_chat_category(message.category) || is_raid_chat_category(message.category))) || squad_chat;
    const bool roll = rolls != RollRouting::Off && is_roll_chat_category(message.category);
    const bool citizen_chat = citizen_node_of && is_citizen_chat_category(message.category);
    if (!is_routed_chat_category(message.category) && !party_chat && !roll && !citizen_chat) return route;

    const auto sender_snapshot = snapshot_of(sender_key);
    const bool gm_tag = chat_gm_tag_active(sender_snapshot);
    route.self.gm = gm_tag;
    route.line = say_line(sender_snapshot, message);
    const auto* sender = clients.find(sender_key);
    const std::string sender_char = sender ? sender->char_id : std::string{};
    const auto cat = static_cast<ChatCategory>(message.category);

    if (roll) {
        auto rolled = message;
        if (rolls == RollRouting::Server) {
            const auto quote = parse_roll_quote(message.quote);
            if (!quote || !roll_dice) {
                // Not a roll the server can redraw: the sender's plain echo, nobody else.
                route.line.reset();
                return route;
            }
            rolled.quote = quote->with(std::clamp<uint64_t>(roll_dice(quote->max), 1, quote->max));
            route.self.message = rolled.quote;
        }
        route.line = say_line(sender_snapshot, rolled);
        if (route.line) {
            route.to = say_listeners(clients, sender_key, say_radius_cm);
            const auto members = party_members_of && sender_snapshot ? party_members_of(sender_snapshot->identity.id) : std::nullopt;
            if (members) {
                const std::set<std::string> ids(members->begin(), members->end());
                for (auto& [key, cs] : clients)
                    if (key != sender_key && ids.count(cs.char_id) && can_hear_chat(cs, sender_char) &&
                        std::find(route.to.begin(), route.to.end(), key) == route.to.end())
                        route.to.push_back(key);
            }
        }
        return route;
    }
    if (cat == ChatCategory::Say || cat == ChatCategory::Shout) {
        if (route.line)
            route.to = say_listeners(clients, sender_key, cat == ChatCategory::Say ? say_radius_cm : shout_radius_cm);
    } else if (is_server_wide_chat_category(message.category)) {
        // GLOBAL, TRADE_CHAT, RECRUITING: every real connection, no radius, no position needed.
        if (route.line)
            for (auto& [key, cs] : clients)
                if (key != sender_key && can_hear_chat(cs, sender_char)) route.to.push_back(key);
    } else if (citizen_chat) {
        // INFERRED (#1758, no capture): the online citizens of the sender's node, the node CitizenNodeGuid names.
        const int64_t node = sender_snapshot ? citizen_node_of(sender_snapshot->identity.id) : 0;
        if (!node) {
            // UNVERIFIED: no capture of retail's reply
            route.self = notice("You are not a citizen of a node.");
            route.line.reset();
        } else if (route.line) {
            for (auto& [key, cs] : clients)
                if (key != sender_key && !cs.char_id.empty() && can_hear_chat(cs, sender_char) && citizen_node_of(cs.char_id) == node)
                    route.to.push_back(key);
        }
    } else if (cat == ChatCategory::GuildSay) {
        const auto* guild = sender_snapshot ? guild_of(sender_snapshot->identity.id) : nullptr;
        if (!guild) {
            // UNVERIFIED: no capture of retail's reply
            route.self = notice("You are not in a guild.");
        } else if (route.line) {
            // FGuildPermissionsSettings: bWriteGuildChat (30) gates speaking, bReadGuildChat (29) gates receiving
            // (client type layout).
            if (!aoc::guilds::rank_permits(*guild, sender_snapshot->identity.id, aoc::guilds::kPermissionWriteGuildChat)) {
                route.self = notice("You may not use this chat channel.");
                route.line.reset();
                return route;
            }
            std::set<std::string> members;
            for (const auto& member : guild->members)
                if (aoc::guilds::rank_permits(*guild, member.character_id, aoc::guilds::kPermissionReadGuildChat))
                    members.insert(member.character_id);
            for (auto& [key, cs] : clients)
                if (key != sender_key && members.count(cs.char_id) && can_hear_chat(cs, sender_char)) route.to.push_back(key);
        }
    } else if (party_chat) {
        const auto members = sender_snapshot ? (squad_chat ? squad_members_of : party_members_of)(sender_snapshot->identity.id) : std::nullopt;
        if (!members) {
            // UNVERIFIED: no capture of retail's reply (the raid and squad wording is INFERRED from the party's)
            route.self = notice(squad_chat || is_raid_chat_category(message.category) ? "You are not in a raid." : "You are not in a party.");
        } else if (route.line) {
            bool allowed = !group_chat_allows;
            if (group_chat_allows) {
                try { allowed = group_chat_allows(sender_snapshot->identity.id, message.category); }
                catch (...) { allowed = false; }
            }
            if (!allowed) {
                // Server wording; no captured retail denial text for these channels.
                route.self = notice("You may not use this chat channel.");
                route.line.reset();
                return route;
            }
            const std::set<std::string> ids(members->begin(), members->end());
            for (auto& [key, cs] : clients)
                if (key != sender_key && ids.count(cs.char_id) && can_hear_chat(cs, sender_char)) route.to.push_back(key);
        }
    } else if (cat == ChatCategory::Tell && route.line) {
        // ponytail: linear scan over the connections (each name_of is itself a scan of the seated characters), add a name
        // index in WorldState if tells get frequent
        // A tell to oneself is delivered like any other (pkt1767/1774/1806: target 'OTSO' = the sender's own 'Otso',
        // echo and received line both came), so the sender's own connection counts: same eligibility as
        // can_hear_chat minus the "not the sender's character" rule. If two connections match, the sender's own key
        // wins, else the first found.
        const auto wanted = aoc::guilds::GuildRegistry::fold(message.target_name);
        for (auto& [key, cs] : clients) {
            const bool eligible = key == sender_key ? (cs.phase >= ClientState::CONNECTED && !cs.bot && cs.world_bootstrap_complete)
                                                    : can_hear_chat(cs, sender_char);
            if (!eligible) continue;
            const auto seated = name_of(key);
            if (!seated || seated->empty() || aoc::guilds::GuildRegistry::fold(*seated) != wanted) continue;
            if (key == sender_key) {
                route.to = {key};
                break;
            }
            if (route.to.empty()) route.to.push_back(key);
        }
        if (message.target_name.empty()) {
            // UNVERIFIED: no capture of retail's reply to a tell with no name; a fixed text, not " is not online"
            route.self = notice("No whisper target given.");
        } else if (route.to.empty()) {
            // UNVERIFIED: no capture of retail's reply to an unknown name
            route.self = notice(message.target_name + " is not online");
        } else {
            // pkt1767/1774: the sender's echo is "To <name as typed>: <text>" with an empty From.
            route.self = {"To " + message.target_name + ": " + message.quote, "", message.category, "", gm_tag};
        }
    }
    return route;
}

}  // namespace aoc::net
