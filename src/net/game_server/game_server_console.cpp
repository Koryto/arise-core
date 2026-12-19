// Out-of-line GameServer members split from game_server_console.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/gm_tools/data/command_catalog.h"
#include "features/nodes/data/node_level_names.h"
#include "features/mail/data/mail_texts.h"
#include "net/npc/camp_prop_probe_assets.h"
#include "world/mount_query_resolver.h"
#include "world/within_radius.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <sstream>

#include "world/npc_slay.h"

// Included inside GameServer (net/game_server.h). The chat channel and
// everything reached through it: the server console this project debugs
// itself with.
//
// Chat is the only path the shipping client offers for typing something at
// the server, so it carries two things at once. Ordinary text is echoed back
// to the sender as a ClientReceiveChatMessages batch, and a line of a routed channel
// (SAY, SHOUT, GLOBAL, TRADE, LFG, CITIZEN, GUILD, TELL, ...) also goes to the players route_chat picks
// (features/players/net/chat_routing.h). Text starting with '!' is a command, and the
// table of them is what has made most of the findings in docs/ possible --
// standing an actor up, putting a visual on a character, throwing a
// projectile, granting an item, walking a mob.
//
// The GM tag lives here too: the client shows its tag and command buttons
// from OnRep_ShowGMTag, so the property has to *change* while the HUD is
// alive -- a character that spawns already tagged stays untagged until
// someone toggles it (docs/gm-mode.md). Raising it a second after
// MemberStatus goes out is what makes the buttons appear at all.
//
// A file split, not a class split. The commands reach deep into the server
// on purpose -- that is what a console is for -- and each one is the
// shortest path from a question to an answer in a running game.

// SendChatMessage(FChatData), decoded by ChatMessageCodec
// (docs/chat-commands.md). Ordinary text is answered to the sender as
// a ClientReceiveChatMessages batch so it shows in the chat window; a line of
// a routed channel (SAY, SHOUT, GLOBAL, TRADE, LFG, CITIZEN, GUILD, TELL, ...) also goes to the players
// route_chat picks (features/players/net/chat_routing.h, docs/remote-players.md,
// "Chat"). Text
// starting with '!' is a GM command, answered the same way with "Server"
// as the sender and never fanned out.
void GameServer::handle_chat_message(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    emit::ChatMessage message;
    const auto sender = character_states_.snapshot(client_key);
    try {
        message = emit::ChatMessageCodec::decode(data, pos + static_cast<size_t>(payload_bits), pos,
            sender && sender->identity.game_master ? aoc::gm_tools::kGmChatMessageBytes + 1 : emit::ChatMessageCodec::kMaxStringChars);
    } catch (const std::exception& ex) {
        // The message's own bits are NOT logged: they are what was said (docs/telemetry.md "What is not kept"). The length and the decoder's reason say which shape
        // the codec does not know; a sample of it comes from a capture.
        spdlog::warn("[Chat] Message from {} not decoded ({} bits): {}", client_key, payload_bits, ex.what());
        return;
    }
    // The seated name is the server's own; the client-supplied subject_name is logged only without a seated character.
    const auto seated_chat_name = character_states_.name_of(client_key);
    // The names are the client's text: a newline in them would start a log line of its own (aoc::anticheat::escape_log_text, docs/anticheat.md).
    // What was said is not logged (docs/telemetry.md "What is not kept"): the line says who, in which category and how long. The one exception is a seated game master's
    // "!" line, which is a command and the only record of what staff did, not conversation.
    const bool staff_command = sender && sender->identity.game_master && aoc::net::is_command_line(message.quote);
    spdlog::info("[Chat] {} <{}> cat {}{}: {}", client_key, aoc::anticheat::escape_log_text(seated_chat_name ? *seated_chat_name : message.subject_name, 64),
                 static_cast<unsigned>(message.category),
                 message.category == static_cast<uint8_t>(emit::ChatCategory::Tell) ? " -> " + aoc::anticheat::escape_log_text(message.target_name, 64) : std::string{},
                 staff_command ? aoc::anticheat::escape_log_text(message.quote, 512) : fmt::format("{} bytes", message.quote.size()));
    const auto deliver = [&](const std::vector<emit::ChatLine>& batch) {
        return send_controller_rpc(cs, addr, client_key, kClientReceiveChatMessages, emit::ChatMessageCodec::receive_messages(batch)).has_value();
    };
    // The client's own notices arrive here too, with no sender: at every
    // login, twice, "You have earned N skill points!" in category 61,
    // SKILL -- unreadable until 2026-09-22 and so never answered. They
    // are logged and not echoed: whether the client draws them itself,
    // or waits for the server to hand them back, has not been seen, and
    // echoing would show each one twice if it draws them.
    if (message.subject_name.empty()) return;
    const bool command = aoc::net::is_command_line(message.quote);
    // A connection's chat budget, and GLOBAL's own on top (AOC_ANTICHEAT_TUNING chat.*): a line over it is answered with a status line
    // and goes no further. A seated game master's chat and commands are not counted; a "!" line from anybody else is a line like any
    // other (it would otherwise be a way round the budget that costs a log line and a refusal each time).
    if (!sender || !sender->identity.game_master) {
        const auto& chat = anticheat_tuning_.chat;
        const double now_s = steady_seconds(std::chrono::steady_clock::now());
        const bool global = !command && message.category == static_cast<uint8_t>(emit::ChatCategory::Global);
        if (!cs.anticheat.chat.take(now_s, chat.per_s, chat.burst) ||
            (global && !cs.anticheat.global_chat.take(now_s, 1.0 / chat.global_every_s, 1.0))) {
            aoc::anticheat::report(aoc::anticheat::Kind::flood, client_key,
                                   fmt::format("chat line over the budget ({}/s burst {}, GLOBAL one per {} s), category {}",
                                               chat.per_s, chat.burst, chat.global_every_s, static_cast<unsigned>(message.category)));
            deliver({server_line("You are sending messages too quickly.", emit::ChatCategory::Status)});
            return;
        }
    }
    if (message.quote == "/loot" || message.quote.rfind("/loot ", 0) == 0 ||
        message.quote == "/partyloot" || message.quote.rfind("/partyloot ", 0) == 0) {
        std::vector<std::string> words = {"loot"};
        std::istringstream iss(message.quote);
        std::string word;
        if (iss >> word) {
            while (iss >> word) words.push_back(word);
        }
        party_service_.command(client_key, words);
        return;
    }
    if (message.quote == "/sit" || message.quote == "/rest" || message.quote == "/stand") {
        if (cs.resting_ability != 0) {
            end_rest(cs, addr, client_key, "stood up");
        } else if (message.quote != "/stand") {
            const uint64_t rest =
                catalogs_.emote_commands(config_.design_directory).ability_of("sit").value_or(0x637e37615678ULL);
            cast_.press_now(client_key, rest);
        }
        return;
    }
    if (message.quote == "!wardrobe" || message.quote.rfind("!wardrobe ", 0) == 0) {
        const std::string_view args = message.quote.size() > 9 ? std::string_view(message.quote).substr(10) : std::string_view{};
        std::vector<emit::ChatLine> lines;
        for (const auto& text : handle_wardrobe_chat_command(client_key, args)) {
            lines.push_back(server_line(text, emit::ChatCategory::Status));
        }
        if (!lines.empty()) deliver(lines);
        return;
    }
    if (message.quote == "!supporter" || message.quote.rfind("!supporter ", 0) == 0) {
        const std::string_view args = message.quote.size() > 10 ? std::string_view(message.quote).substr(11) : std::string_view{};
        std::vector<emit::ChatLine> lines;
        for (const auto& text : handle_supporter_chat_command(client_key, args)) {
            lines.push_back(server_line(text, emit::ChatCategory::Status));
        }
        if (!lines.empty()) deliver(lines);
        return;
    }
    if (!command) {
        if (sender && sender->identity.game_master) {
            if (const auto error = aoc::gm_tools::chat_message_error(message.quote, true)) {
                deliver({server_line(*error, emit::ChatCategory::Status)});
                return;
            }
        }
        // The client already spent its ordinary chat budget above. Staff web sends share routing/delivery,
        // but the chat.send power applies only to that console entry point, never to ordinary player chat.
        const auto sent = deliver_player_chat(cs, client_key, message, false);
        if (!sent.echo_sent)
            spdlog::warn("[Chat] Echo to {} could not be sent", client_key);
        return;
    }
    // The command half, shared with a console inbox request for the same
    // character (`ConsoleService::run`, devtools/console/console_service.cpp): `run_gm_line`
    // carries the GM refusal and the ';'-split run, `deliver_gm_replies`
    // the STATUS/SYSBROADCAST batch either one sends its replies as.
    if (!deliver_gm_replies(cs, addr, client_key, run_gm_line(cs, client_key, message.quote)) && !cs.bot)
        spdlog::warn("[Chat] Reply to {} could not be sent", client_key);
}


// The command half of a chat line, and of a console inbox request for the
// same character (`ConsoleService::run`, devtools/console/console_service.cpp): split on ';'
// (net/console/command_line.h), a fresh `gm_commands` table built for
// every part, because a part can change state the next one reads
// ("!god on; chase off" -- gm_commands's own `tag`/`hidden`/`no_clip`
// and `&state` captures go stale otherwise). One reply refusing it when
// the character has no snapshot (a chat line only: `ConsoleService::run`
// checks first) or is not a game master --
// what this chat handler answered inline before the console inbox needed
// to share it.
std::vector<aoc::net::ConsoleReply> GameServer::run_gm_line(ClientState& cs, const std::string& client_key,
                                                 const std::string& line, bool trusted_console) {
    std::vector<aoc::net::ConsoleReply> batch;
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        spdlog::info("[Chat] {} has no character session; command refused", client_key);
        batch.push_back({"No character session; command refused", false});
        return batch;
    }
    if (!state->identity.game_master) {
        spdlog::info("[Chat] {} is no game master; command refused", state->identity.name);
        batch.push_back({"GM commands need a game master character", false});
        return batch;
    }
    const auto reply = [&](std::string text) { batch.push_back({std::move(text), false}); };
    const auto warn = [&](std::string text) { batch.push_back({std::move(text), true}); };
    // `!where`, `!bot` and the rest answer through their sinks; while this
    // line runs, those answers join the batch too.
    const aoc::net::ReplyRoute::Open routed(reply_route_, client_key, reply);
    // Owned here, not inside the lambda: gm_commands hands out `&state`
    // captures (!hurt, !grant, !mark) that outlive make_table's own
    // return, and run_command_line (net/console/command_line.cpp) runs
    // one part's table to completion before the next make_table() call
    // overwrites `current` -- so every part's captures stay valid for
    // exactly as long as that part's table is in use.
    std::optional<aoc::world::CharacterSnapshot> current;
    // The development account on a local dev instance (AOC_DEV_TOOLS=1, AOC_AUTH=allow; development_account_gm,
    // game_server.h) is trusted as the console inbox is: its ticket account "local" can have no policy, and the
    // character's GM flag above decides, as before migration 109. Any other account's powers still decide below.
    if (development_account_gm(cs)) trusted_console = true;
    for (const auto& part : aoc::net::split_command_line(line)) {
        // The ticket's account is the sender, never a character id supplied in a command. Check each part again,
        // so an allowed first command cannot smuggle a denied second one or keep a permission revoked meanwhile.
        // Console calls have already checked their actual operator (or are trusted local machine tools).
        // A name no command carries runs nothing: it is answered "unknown" below rather than refused for every power.
        const auto first = aoc::net::ChatCommandTable::split(part);
        const bool known = !first.empty() && aoc::gm_tools::find_command(first.front());
        if (!trusted_console && known && !gm_permissions_.command_allowed(cs.account, part)) {
            spdlog::warn("[GM] Command '{}' from {} denied: missing permission", aoc::anticheat::escape_log_text(part),
                         aoc::anticheat::escape_log_text(state->identity.name));
            // Name what is missing, so a GM knows which power to ask for (more than three: the command needs them all).
            const auto lacking = gm_permissions_.missing(cs.account, aoc::gm_tools::command_capabilities(part));
            std::string named;
            for (size_t i = 0; i < lacking.size() && i < 3; ++i) named += (named.empty() ? "" : ", ") + lacking[i];
            if (lacking.size() > 3) named += fmt::format(" and {} more", lacking.size() - 3);
            reply(named.empty() ? "Your account does not have permission for that command"
                                : "Your account does not have permission for that command (needs " + named + ")");
            continue;
        }
        aoc::net::run_command_line(part, [this, &cs, &current, client_key]() {
            current = character_states_.snapshot(client_key);
            return current ? gm_commands(cs, *current, client_key) : ChatCommandTable();
        }, reply, warn, [&](const std::string& failed_part, const std::string& what) {
            spdlog::warn("[Chat] Command '{}' from {} failed: {}", aoc::anticheat::escape_log_text(failed_part), client_key, what);
        });
    }
    return batch;
}


// Turns `run_gm_line`'s replies into the batch a chat line and a console
// inbox request both send the same way: STATUS for a plain reply,
// SYSBROADCAST for one it flagged a warning, so a warning does not read
// as just another reply (docs/open-defects.md, "The warning does not
// stand out") -- the same split the hand-built batch this replaces used.
// A no-op, answering true, when there is nothing to send.
bool GameServer::deliver_gm_replies(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const std::vector<aoc::net::ConsoleReply>& replies) {
    if (replies.empty()) return true;
    namespace emit = aoc::protocol::emit;
    std::vector<emit::ChatLine> batch;
    batch.reserve(replies.size());
    for (const auto& item : replies)
        batch.push_back(server_line(item.text, item.warn ? emit::ChatCategory::SysBroadcast : emit::ChatCategory::Status));
    return send_controller_rpc(cs, addr, client_key, kClientReceiveChatMessages,
                               emit::ChatMessageCodec::receive_messages(batch)).has_value();
}


// What a grant into the bags says of a crate it refuses (grant_item_stacks, `!mail send`): a crate goes onto
// the back, never into a bag, and `!givecrate` is the game master's way to put one there.
std::string GameServer::crate_grant_refusal(const std::string& name) {
    return name + " is a crate: it goes onto the back, never into the bags. Use !givecrate <outpost|construction crate kind>.";
}


// A GM grant does not pass through a pickup, so the story-quest recount a
// pickup raises (story_items_changed) would not run. Raised here, for the
// item just stored, the same way.
void GameServer::notify_gm_item_grant(ClientState& cs, uint64_t item) {
    for (auto& [key, client] : clients_) {
        if (&client != &cs) continue;
        story_items_changed(cs, key, "a GM grant", {item});
        return;
    }
}

// `!giveitem`'s grant, and the dev API's player.give_item: `quantity` of the
// item into the character's backpack, as many stacks as its MaxStackSize
// makes it (a TaxVoucher stacks 20), each through the inventory inbox's own
// grant; the containers go out again on the next heartbeat. The last stack's
// grant result (its "slot", and "container" "quest" for a quest item, which
// goes to the Quest Items tab). Throws for an id that names no record (`at`),
// which is the answer an unknown 0x... deserves, and whatever the grant throws.
// A crate (equip slot 53, items::carried_on_back) is refused before anything is
// stored: the grant would put it into the backpack, where the client refuses it
// as an invalid item type (the live log of 2026-10-26), and it would carry no
// CrateGuid or node. `!givecrate` puts one onto the back.
nlohmann::json GameServer::grant_item_stacks(ClientState& cs, const std::string& character_id, uint64_t item, uint32_t quantity,
                          std::optional<uint32_t> quality) {
    const auto& definition = design_catalogs().definitions.at(item);
    if (aoc::items::carried_on_back(design_catalogs().definitions, item))
        throw std::invalid_argument(crate_grant_refusal(definition.display_name));
    const uint32_t per_stack = std::max<uint32_t>(1, definition.max_stack_size);
    nlohmann::json last_result;
    for (uint32_t left = quantity; left > 0;) {
        const uint32_t take = std::min(left, per_stack);
        nlohmann::json request{{"character_id", character_id}, {"operation", "grant_item"},
                               {"item_id", fmt::format("{:#x}", item)}, {"quantity", take},
                               {"operator", character_id}};   // the game master that typed it (both callers give to themselves): the ledger's actor
        if (quality) request["quality"] = *quality;
        last_result = inventory_edits().execute(request).result;
        if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Gm, character_id, "give_item", "", {{item, take, quality.value_or(definition.default_quality), -1}});
        // Per stack, not after the loop: a later stack that throws (backpack full) must not
        // leave the stacks already written unsent, or the GM retries and duplicates them.
        cs.equipment_restore_sent = false; // the containers go out again on the next heartbeat
        notify_gm_item_grant(cs, item);
        left -= take;
    }
    return last_result;
}


// A console inbox request with no character behind it
// (devtools/console/console_command_inbox.h, `{"server": true, "line": ...}`):
// `!bot login|logout|list|swarm` only, straight to `TestPlayer::command` --
// there is no connection for `gm_commands` to reach, so this does not
// run through it, `run_command_line` or the ';' split at all. Replies
// are collected the same way `run_gm_line`'s are, a `ReplyRoute::Open`
// for `client_key` "" so `TestPlayerRelay::reply` needs no case of its
// own for a server request.
std::vector<aoc::net::ConsoleReply> GameServer::run_server_line(const std::string& line) {
    std::vector<aoc::net::ConsoleReply> batch;
    const auto reply = [&](std::string text) { batch.push_back({std::move(text), false}); };
    const aoc::net::ReplyRoute::Open routed(reply_route_, "", reply);
    const auto words = aoc::net::ChatCommandTable::split(line);
    // The operator's notices need no character behind them: the release deploy (deploy/game/release.sh, through the
    // live door, docs/live-dev-api-design.md) schedules its restart as `{"server": true, "line": "!restart 30"}`, and
    // every player in the world hears of it the way a GM's `!restart` says it (announce_restart.inl).
    if (!words.empty() && (aoc::stats::ci_equals(words[0], "!announce") || aoc::stats::ci_equals(words[0], "!restart"))) {
        aoc::net::ChatCommandTable table;
        add_announce_commands(table, "the server");
        table.run(line, reply);
        return batch;
    }
    const bool bot_word = !words.empty() && aoc::stats::ci_equals(words[0], "!bot");
    const bool known = bot_word && words.size() >= 2 &&
        (aoc::stats::ci_equals(words[1], "login") || aoc::stats::ci_equals(words[1], "logout") ||
         aoc::stats::ci_equals(words[1], "list") || aoc::stats::ci_equals(words[1], "swarm"));
    if (!known) {
        spdlog::info("[Console] server line '{}' refused: only !announce, !restart, !bot login, !bot logout, "
                    "!bot list or !bot swarm run with no character behind them", line);
        reply("Server requests only run !announce, !restart, !bot login, !bot logout, !bot list or !bot swarm; address a "
             "character by character_id or character_name for anything else");
        return batch;
    }
    if (!AOC_DEV_TOOLS || !aoc::config::dev_settings::flag("AOC_DEV_TOOLS")) {
        reply("Dev tools are off (start the server with AOC_DEV_TOOLS=1).");
        return batch;
    }
    test_player_.command("", {words.begin() + 1, words.end()});
    return batch;
}


// `!playertrade` (docs/player-trade.md:3517-3599): the verbs a trade window sends, as the player who typed the line or, after `bot`, as the logged-in test bot
// (net/test_player.h). The words -- the grammar, the refusals, the offer a verb builds, the state told -- are features/player_trade/dev/player_trade_command.h's;
// this is the part that knows connections, inventories and purses. Every verb reaches the trade through the TradeService method the RPC dispatch calls for it
// (request, answer, offer, transaction), with the key of the player it acts as, so the service decides and sends as it does for a client. A send to the bot is
// dropped at the socket, so each verb ends with a line of what the service holds now. Runs under client_mu_, as every chat command does.
void GameServer::run_player_trade_command(const ChatCommandInvocation& in, const std::string& issuer_key) {
    namespace pt = aoc::player_trade;
    using Verb = pt::PlayerTradeCommand::Verb;
    using View = pt::TradeService::View;
    const auto parsed = pt::parse_player_trade_command(in.arguments);
    if (!parsed.command) return in.reply(parsed.refusal);
    const pt::PlayerTradeCommand& command = *parsed.command;
    const std::string key = command.as_bot ? first_bot_key() : issuer_key;
    if (key.empty()) return in.reply("No player bot is logged in (!bot login <Class> <level> [name])");
    const auto self = trade_relay_.player_by_key(key);
    if (!self) return in.reply("No seated character with a guid on that connection: it cannot trade");
    std::string typed;
    for (const auto& word : in.arguments) typed += (typed.empty() ? "" : " ") + word;
    const auto issuer = character_states_.name_of(issuer_key);
    spdlog::info("[PlayerTrade] {} ran !playertrade {}", issuer ? *issuer : issuer_key, typed);
    const pt::ItemNamer item_name = [this](uint64_t record) -> std::string {
        try {
            const auto& definition = design_catalogs().definitions.at(record);
            if (!definition.display_name.empty()) return definition.display_name;
            if (!definition.name.empty()) return definition.name;
        } catch (const std::exception&) {
            // The design data is not loaded, or the record is not in it: the record's id stands for it.
        }
        return fmt::format("{:#x}", record);
    };
    if (command.verb == Verb::Info) {
        for (const auto& text : pt::describe_trade(self->name, trade_service_.view_of(key), item_name)) in.reply(text);
        return;
    }
    const auto before = trade_service_.view_of(key);
    if (const auto refusal = pt::refuse_in_state(command.verb, self->name, before); !refusal.empty()) return in.reply(refusal);
    // What the service holds after a verb, in one line: the bot is sent nothing, so whoever typed the line would not see what its side did.
    const auto tell_state = [&] { in.reply(pt::brief_trade(self->name, trade_service_.view_of(key))); };
    // A 1010. The offer counts as taken when the service holds it afterwards: an offer the checks refuse changes nothing (TradeService::offer). One from a side that is LOCKED or
    // CONFIRMED is dropped with a log line and nothing sent (docs/player-trade.md:2726-2736), to a bot as to a client, so the line for an offer that was not taken is followed by the
    // note of an ignored step, which says it; when that note applies is player_trade_command's (ignored_step_note), asked with the command's own verb as after a lock.
    const auto send_offer = [&](const pt::TradeItems& next, const std::string& told) {
        trade_service_.offer(key, before->trade, next);
        const auto after = trade_service_.view_of(key);
        if (!after || after->kind != View::Kind::Trading || after->self_offer != next) {
            in.reply("The offer was not taken (the [PlayerTrade] line of the log says why)");
            if (const auto note = pt::ignored_step_note(command.verb, before, after); !note.empty()) in.reply(note);
            return;
        }
        in.reply(told);
        in.reply(pt::brief_trade(self->name, after));
    };
    switch (command.verb) {
        case Verb::Info: return;   // answered above
        case Verb::Request: {
            // A real player by name, or the logged-in test bot, which `player_by_name` does not know (it is no real player).
            std::string target_key;
            if (const auto player = party_relay_.player_by_name(command.name)) {
                target_key = player->key;
            } else {
                for (const auto& bot : test_player_.logged_in())
                    if (aoc::stats::ci_equals(bot.name, command.name)) target_key = aoc::net::test_player_key(bot.name);
            }
            if (target_key.empty()) return in.reply("No player or bot named \"" + command.name + "\" is online");
            if (target_key == key) return in.reply(self->name + " cannot trade with itself");
            const auto target = trade_relay_.player_by_key(target_key);
            if (!target) return in.reply(command.name + " has no seated character that can trade");
            trade_service_.request(key, target->guid);
            if (!trade_service_.view_of(key))
                return in.reply(target->name + " was not asked: the service refused the request (the [PlayerTrade] line of the log says why)");
            return tell_state();
        }
        case Verb::Accept:
        case Verb::Decline:
            trade_service_.answer(key, before->other.guid,
                                  command.verb == Verb::Accept ? pt::TradeRequestResponse::Accept : pt::TradeRequestResponse::Decline);
            return tell_state();
        case Verb::Offer: {
            const auto carried = inventory_repository().load(self->character_id);
            if (!carried) return in.reply("The store holds no inventory for " + self->name);
            std::string place = fmt::format("backpack slot {}", command.slot);
            const std::map<uint32_t, aoc::items::ItemInstance>* container = &carried->backpack;
            if (command.bag) {
                const auto bag = aoc::items::kResourceBagSlots.at(*command.bag);
                if (!carried->has_resource_bag(bag)) return in.reply(fmt::format("{} wears no resource bag {}", self->name, *command.bag));
                container = &carried->resource_bag(bag);
                place = fmt::format("slot {} of resource bag {}", command.slot, *command.bag);
            }
            const auto held = container->find(command.slot);
            if (held == container->end()) return in.reply("Nothing in " + place);
            aoc::protocol::emit::PlainItemWireState wire;
            try {
                wire = aoc::protocol::emit::ItemInstanceCodec::from_owned(held->second);
            } catch (const std::invalid_argument& ex) {
                // An item with no creation state: no client could hold it this way (as !deconstruct).
                return in.reply(std::string("No client could offer that: ") + ex.what());
            }
            const auto edit = pt::offer_with_item(before->self_offer, wire, command.quantity);
            if (!edit.offer) return in.reply(edit.refusal);
            const std::string item = item_name(held->second.variant.item_id);
            const uint32_t offered = command.quantity.value_or(wire.quantity);
            return send_offer(*edit.offer, offered == 0 ? fmt::format("{} is out of {}'s offer", item, self->name)
                                                          : fmt::format("{} offers {} x{} (from {})", self->name, item, offered, place));
        }
        case Verb::Money: {
            const uint64_t purse = trade_store_.copper(self->character_id);
            if (command.copper > purse) return in.reply(fmt::format("{} holds {} copper, not {}", self->name, purse, command.copper));
            return send_offer(pt::offer_with_copper(before->self_offer, command.copper), fmt::format("{} offers {} copper", self->name, command.copper));
        }
        case Verb::Lock:
        case Verb::Unlock:
        case Verb::Confirm:
        case Verb::Cancel: {
            const pt::TradeTransactionRequest step = command.verb == Verb::Lock      ? pt::TradeTransactionRequest::LockTrade
                                                     : command.verb == Verb::Unlock  ? pt::TradeTransactionRequest::UnlockTrade
                                                     : command.verb == Verb::Confirm ? pt::TradeTransactionRequest::FinalizeTrade
                                                                                     : pt::TradeTransactionRequest::CancelTrade;
            trade_service_.transaction(key, before->other.guid, before->trade, step);
            const auto after = trade_service_.view_of(key);
            in.reply(pt::brief_trade(self->name, after));
            // A refused LOCK is told to the one refused by a callout, an ignored UNLOCK or FINALIZE by a log line only, and a bot is sent none of them: say that the step
            // changed nothing, and name the cooldown for a LOCK from an OPENED side only (TradeService::lock tests the side's state before the cooldown).
            if (const auto note = pt::ignored_step_note(command.verb, before, after); !note.empty()) in.reply(note);
            // The confirm that completes a trade and fails (the last check refuses it, or the store does not take it) ends the trade, and the state line then reads like
            // a cancel's: say that the swap failed.
            if (const auto note = pt::failed_swap_note(command.verb, before, after); !note.empty()) in.reply(note);
            return;
        }
    }
}


GameServer::GmKill GameServer::gm_kill_creature(uint64_t actor) {
#include "features/gm_tools/net/gm_creature_kill.inl"
}

// The GM commands of one connection (docs/chat-commands.md). Each action
// runs through the same inbox or world-state setter the JSON edit files
// use, so a chat command and a file edit cannot diverge. The client's own
// GM mode (docs/gm-mode.md) drives the same three flags through its RPCs.
// `!help` is added by the caller, which needs the finished table to list.
GameServer::ChatCommandTable GameServer::gm_commands(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                             const std::string& client_key) {
    const std::string id = state.identity.id;
    // This character's own display name -- !mayor's NodeMayor entry and the
    // [GM] log lines of !setmayor and !nodegold (node_commands.inl) read it.
    const std::string name = state.identity.name;
    ChatCommandTable table;
    // One item from a name, "#n" or a record id, the way !giveitem reads
    // it. Answers a miss, a bad id or a numbered short list itself and
    // returns nothing then.
    const auto resolve_item = [this, &cs](const ChatCommandInvocation& in, const std::string& query)
        -> std::optional<uint64_t> {
        // 620 records share a display name with another one and
        // could not be named at all; their record id can.
        uint64_t by_id = 0;
        if (query.rfind("0x", 0) == 0 || query.rfind("0X", 0) == 0) {
            const auto* first = query.data() + 2;
            const auto parsed = std::from_chars(first, query.data() + query.size(), by_id, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != query.data() + query.size()) {
                in.reply("\"" + query + "\" is not a record id");
                return std::nullopt;
            }
        }
        // "#3" picks the third entry of the list the last search
        // offered: the client cannot suggest while typing, so
        // choosing from a short numbered list is what replaces it.
        if (!by_id && ChatCommandTable::is_pick(query)) {
            if (const auto refusal = ChatCommandTable::pick(query, cs.giveitem_choices, "!giveitem", by_id);
                !refusal.empty()) {
                in.reply(refusal);
                return std::nullopt;
            }
        }
        auto matches = by_id ? std::vector<uint64_t>{by_id}
                             : design_catalogs().definitions.find_by_display_name(query);
        // One exact name wins; anything else becomes a numbered
        // short list of the closest names, best first.
        if (!by_id && matches.size() != 1) {
            const auto total = design_catalogs().definitions.count_by_display_name(query);
            if (!total) {
                in.reply("No item named \"" + query + "\" (a display name, not a record name; the record's 0x id works too)");
                return std::nullopt;
            }
            const auto best = design_catalogs().definitions.rank_by_display_name(query);
            cs.giveitem_choices = best;
            in.reply(std::to_string(total) + " items match \"" + query + "\"" +
                     (total > best.size() ? ", closest " + std::to_string(best.size()) : "") +
                     " — pick one with !giveitem #n:");
            // A mount the client refuses without being mayor says
            // so here, because the list is the one place the
            // records of one display name stand side by side:
            // "Eagle Gryphon" is seven of them, five gated.
            for (size_t i = 0; i < best.size(); ++i) {
                const auto& definition = design_catalogs().definitions.at(best[i]);
                in.reply("  #" + std::to_string(i + 1) + "  " + definition.display_name +
                         "  (level " + std::to_string(definition.level) + ", " +
                         fmt::format("{:#x}", best[i]) + ")" +
                         aoc::world::gated_mount_note(mount_catalog().find(best[i])));
            }
            return std::nullopt;
        }
        if (matches.empty()) {
            in.reply("No item named \"" + query + "\"");
            return std::nullopt;
        }
        return matches[0];
    };
    // Development commands run for a GM whose account holds commands.dev: the power check before every line (in game
    // and from the GM console, features/gm_tools/data/command_catalog.h) decides, not the AOC_DEV_TOOLS switch, so they
    // work on a live server for the developers and admins it is granted to (2026-11-10).
    const bool dev_tools_enabled = true;
    table.add({"!giveitem", "<name|#n|0xid> [quality] [xN]", "grants an item by name, by list number or by record id",
               [this, &cs, id, resolve_item](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !giveitem <item name|0xid> [quality 1-1000]");
                   // A trailing number is the quality; an item name never ends in one.
                   // A last word "x100" is the quantity (a stack of TaxVouchers); it comes after the quality.
                   size_t end = in.size();
                   uint32_t quantity = 1;
                   const auto& last = in.arguments[end - 1];
                   if (end > 1 && last.size() > 1 && (last[0] == 'x' || last[0] == 'X')) {
                       uint32_t parsed = 0;
                       const auto result = std::from_chars(last.data() + 1, last.data() + last.size(), parsed);
                       if (result.ec == std::errc{} && result.ptr == last.data() + last.size() && parsed >= 1) {
                           quantity = parsed;
                           --end;
                       }
                   }
                   const auto quality = end > 1 ? in.number(end - 1) : std::nullopt;
                   const auto query = in.join(0, quality ? end - 1 : end);
                   const auto item = resolve_item(in, query);
                   if (!item) return;
                   const auto& definition = design_catalogs().definitions.at(*item);
                   const std::string& label = !definition.display_name.empty() ? definition.display_name : definition.name;
                   // A crate goes onto the back or nowhere (grant_item_stacks refuses it too): told in plain words, not as a failure.
                   if (aoc::items::carried_on_back(design_catalogs().definitions, *item)) return in.reply(crate_grant_refusal(definition.display_name));
                   const auto last_result = grant_item_stacks(cs, id, *item, quantity, quality);
                   // A quest item goes to the Quest Items tab (EquipmentService::grant_item).
                   const bool quest = last_result.value("container", std::string()) == "quest";
                   in.reply(label + (quantity > 1 ? " x" + std::to_string(quantity) : std::string{}) +
                            (quality ? " (quality " + std::to_string(*quality) + ")" : "") +
                            (quest ? " -> quest items slot " : " -> backpack slot ") +
                            std::to_string(last_result.value("slot", 0)));
                   // Granted all the same -- it is a real item, and the
                   // gate may one day pass -- but a right-click on it
                   // does nothing at all, so this is the only place the
                   // player learns why (docs/open-defects.md). A warning,
                   // so it does not read as more of the grant's reply.
                   if (const auto* mount = mount_catalog().find(*item); mount && mount->gated)
                       in.warn(aoc::world::gated_mount_warning(label, *mount));
               }});
    // The owner's custom items (config/items-tuning.json "custom_items", items/items_tuning.h): one copy of the base
    // item carrying {CraftedBy, label}, into the first free backpack slot. No label lists the labels.
    table.add({"!givecustom", "[label]",
               "gives one of the owner's custom items (no label: lists them); it goes to the first free backpack slot",
               [this, &cs, id, class_name = state.identity.class_name](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& definitions = design_catalogs().definitions;   // loads custom_items_ with them
                   if (in.empty()) {
                       std::string labels;
                       for (const auto& custom : custom_items_) labels += (labels.empty() ? "" : ", ") + custom.label;
                       return in.reply(labels.empty() ? std::string("No custom items are configured (native mode, config/items-tuning.json).")
                                                      : "Usage: !givecustom <label>. Custom items: " + labels);
                   }
                   const auto label = in.join(0, in.size());
                   const auto* found = aoc::items::custom_item_named(custom_items_, label);
                   if (!found) return in.reply("No custom item '" + label + "'. Try !givecustom for the list.");
                   try {
                       using Outcome = CustomGiven::Outcome;
                       const auto given = give_custom_item(id, class_name, *found, {aoc::storage::pg::ItemReason::GmGive, id});
                       if (given.outcome == Outcome::NoPolicy) return in.reply(found->label + " has no creation policy.");
                       if (given.outcome == Outcome::Unreadable) return in.reply("Your inventory cannot be read.");
                       if (given.outcome == Outcome::Full) return in.reply("Your backpack is full.");
                       cs.equipment_restore_sent = false;   // the containers go out again on the next heartbeat
                       notify_gm_item_grant(cs, found->base_item_id);
                       in.reply(definitions.at(found->base_item_id).display_name + " (" + found->label + ") -> backpack slot " + std::to_string(given.slot));
                   } catch (const std::exception& ex) {
                       in.reply(std::string("Could not give it: ") + ex.what());
                   }
               }});
    // The item givers (features/item_givers/README.md, docs/inventory-domain.md "Custom items"): the NPC that gives each character one copy of a
    // custom item. Placed where the GM stands, stored, and standing again after a restart; the component answers in words.
    table.add({"!placegiver", "[label]",
               "places an item giver where you stand, facing you (no label: Project Arise); it is stored and stands again after a restart",
               [this, &cs, name](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!item_givers_) return in.reply("Item givers are off on this server (native mode with a population only).");
                   if (!cs.position_current) return in.reply("Your position is not known yet.");
                   const auto label = in.empty() ? std::string("Project Arise") : in.join(0, in.size());
                   const auto& from = *cs.position_current;
                   // On the ground there, the way a GM spawn stands (gm_spawn_height_cm); a person's own standing height, as the giver is one.
                   const std::array<double, 3> point{from[0], from[1], gm_spawn_height_cm(nullptr, from[0], from[1], from)};
                   if (!aoc::net::valid_character_position(point)) return in.reply("Outside the world.");
                   const double yaw = std::fmod(cs.facing_deg + 180.0 + 720.0, 360.0);   // facing the GM
                   in.reply(item_givers_->place(label, point[0], point[1], point[2], yaw, name));
               }});
    table.add({"!givers", "", "lists the item givers: id, kind and how far each is from you",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!item_givers_) return in.reply("Item givers are off on this server (native mode with a population only).");
                   if (!cs.position_current) return in.reply("Your position is not known yet.");
                   in.reply(item_givers_->list((*cs.position_current)[0], (*cs.position_current)[1]));
               }});
    table.add({"!removegiver", "<id|nearest>", "removes an item giver: by its id (!givers), or the nearest within 10 m; the row is deleted",
               [this, &cs, name](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!item_givers_) return in.reply("Item givers are off on this server (native mode with a population only).");
                   if (in.empty()) return in.reply("Usage: !removegiver <id|nearest>");
                   if (!cs.position_current) return in.reply("Your position is not known yet.");
                   in.reply(item_givers_->remove(in.join(0, in.size()), (*cs.position_current)[0], (*cs.position_current)[1], name));
               }});
    // Give and wear, for a test setup: a fresh copy put through the same
    // activation rules a drag in the bags uses (class permission, the
    // item's own slots), so what it leaves worn is what a drag would.
    table.add({"!equip", "<name|#n|0xid> [primary|secondary|ranged|offhand]",
               "gives an item and wears it (in the slot its record names, or the one you say); what it replaces goes to the backpack",
               [this, &cs, id, client_key, resolve_item](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !equip <item name|0xid> [primary|secondary|ranged|offhand]");
                   int requested_slot = -1;
                   size_t words = in.size();
                   if (words >= 2) {
                       using aoc::items::EquipSlot;
                       const std::pair<const char*, EquipSlot> named[] = {
                           {"primary", EquipSlot::Primary}, {"secondary", EquipSlot::Secondary},
                           {"ranged", EquipSlot::Ranged}, {"offhand", EquipSlot::RangedOffHand}};
                       for (const auto& [word, slot] : named)
                           if (aoc::stats::ci_equals(in.arguments.back(), word)) {
                               requested_slot = static_cast<int>(slot);
                               --words;
                               break;
                           }
                   }
                   const auto item = resolve_item(in, in.join(0, words));
                   if (!item) return;
                   const auto& definition = design_catalogs().definitions.at(*item);
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("No character to equip");
                   const auto outcome = inventory_edits().execute(
                       {{"character_id", id}, {"operation", "grant_item"}, {"operator", id},
                        {"item_id", fmt::format("{:#x}", *item)}, {"quantity", 1}});
                   notify_gm_item_grant(cs, *item);
                   const auto instance = outcome.result.value("instance", std::string{});
                   const auto bag_slot = static_cast<uint32_t>(outcome.result.value("slot", 0));
                   if (const auto container = outcome.result.value("container", std::string{}); container != "backpack")
                       // A quest item lives in the Quest Items tab and is never worn (EquipmentService::apply_move).
                       return in.reply(definition.display_name +
                                       (container == "quest" ? " is a quest item: it went to the quest items, and is never worn"
                                                             : " went to a resource bag, it cannot be worn"));
                   const auto result = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::ItemUse}, [&] {
                       return equipment_service().activate_item(
                           id, state->identity.class_name, kBackpackStorage.capacity, false, bag_slot, instance, requested_slot);
                   });
                   if (result.status != aoc::items::EquipmentService::StorageError::Success) {
                       cs.equipment_restore_sent = false;
                       return in.reply(definition.display_name + " is in backpack slot " + std::to_string(bag_slot) +
                                       " but this class cannot wear it there (status " +
                                       std::to_string(static_cast<unsigned>(result.status)) + ")");
                   }
                   aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}
                       .apply(id, result.inventory);
                   cs.equipment_restore_sent = false; // the containers go out again on the next heartbeat
                   std::optional<aoc::items::EquipSlot> worn_slot;
                   for (const auto& [slot, worn] : result.inventory.equipment)
                       if (worn.id == instance) worn_slot = slot;
                   // A weapon goes into the set it belongs to and that set is drawn, so the
                   // next click uses it (else a worn melee weapon would keep the ranged one holstered).
                   using aoc::items::EquipSlot;
                   const bool weapon_slot = worn_slot && (*worn_slot == EquipSlot::Primary || *worn_slot == EquipSlot::Secondary ||
                                                         *worn_slot == EquipSlot::Ranged || *worn_slot == EquipSlot::RangedOffHand);
                   if (weapon_slot)
                       apply_weapon_set(cs, cs.addr, client_key,
                                       *worn_slot == EquipSlot::Ranged || *worn_slot == EquipSlot::RangedOffHand, false);
                   else
                       resend_known_abilities(cs, cs.addr, client_key, result.inventory);
                   const auto worn_in = worn_slot ? std::to_string(static_cast<unsigned>(*worn_slot)) : std::string{"?"};
                   spdlog::info("[Equip] {} wears {} ({:#x}) in equipment slot {}{}", state->identity.name,
                                definition.display_name, *item, worn_in,
                                weapon_slot ? (*worn_slot == EquipSlot::Ranged || *worn_slot == EquipSlot::RangedOffHand
                                                   ? ", ranged set drawn" : ", melee set drawn") : "");
                   in.reply(definition.display_name + " worn in equipment slot " + worn_in +
                            (weapon_slot ? (*worn_slot == EquipSlot::Ranged || *worn_slot == EquipSlot::RangedOffHand
                                                ? " (ranged set drawn)" : " (melee set drawn)") : ""));
               }});
    // A Deconstruction Kit used on gear with no client to ask, for a bot or a test plan (docs/item-deconstruction.md, "This
    // server"): the 462 a client's confirm sends for what the backpack holds in the two slots, written by the codec's own
    // writer and handed to the call a client's 462 reaches, so the checks, the store and the 243 all run. An empty slot goes
    // as no item. The answer is the [Deconstruction] line of the log.
    table.add_dev_command({"!deconstruct", "<kit slot> <gear slot>",
               "takes the gear in one backpack slot apart with the Deconstruction Kit in another, as the client's confirm asks",
               [this, id, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto kit_slot = in.number(0);
                   const auto gear_slot = in.number(1);
                   if (in.size() != 2 || !kit_slot || !gear_slot) return in.reply("Usage: !deconstruct <kit slot> <gear slot>");
                   const auto carried = inventory_repository().load(id);
                   if (!carried) return in.reply("The store holds no inventory for this character");
                   namespace emit = aoc::protocol::emit;
                   const auto held = [&](uint32_t slot) -> std::optional<emit::PlainItemWireState> {
                       const auto found = carried->backpack.find(slot);
                       if (found == carried->backpack.end()) return std::nullopt;
                       return emit::ItemInstanceCodec::from_owned(found->second);
                   };
                   emit::DeconstructRequest asked;
                   asked.kit_slot = static_cast<int32_t>(*kit_slot);
                   asked.target_slot = static_cast<int32_t>(*gear_slot);
                   emit::BunchWriter wire;
                   try {
                       asked.kit = held(*kit_slot);
                       asked.target = held(*gear_slot);
                       wire = emit::DeconstructionCodec::encode_request(asked);
                   } catch (const std::invalid_argument& ex) {
                       // An item with no creation state, or one the codec refuses: no client could hold it this way.
                       return in.reply(std::string("No client could ask for that: ") + ex.what());
                   }
                   deconstruction().request(client_key, wire.data(), wire.bit_pos(), 0);
                   in.reply("Asked as a client asks (462): kit in slot " + std::to_string(*kit_slot) + ", gear in slot " +
                            std::to_string(*gear_slot) + "; the [Deconstruction] line of the log has the answer");
               }}, dev_tools_enabled);
    // The wallet (docs/player-wallet.md): OwnerInfo.Currencies' Copper.
    // One wallet since the develop sync (decision D1): the multi-currency
    // map `!money` (trading.inl) sets as well, stored by `adjust_copper`
    // and sent by `replicate_wallet` -- the only code that talks to the
    // client about currencies. `!gold` is develop's command over it.
    table.add({"!gold", "[<gold>|copper <n>]", "shows, adds (or with a minus, removes) gold, or sets exact copper",
               [this, &cs, id, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   // 1 gold = 100 silver = 10 000 copper: rate inferred (docs/player-wallet.md).
                   constexpr int64_t kCopperPerGold = 10'000;
                   // Money tier MaxBaseQuantity 10 000 000: read from the client's CacheDB (docs/player-trade.md:1657-1670), the cap of a trade LOCK as well.
                   constexpr int64_t kMaxCopper = static_cast<int64_t>(aoc::protocol::emit::VendorCodec::kMoneyMostCopper);
                   const auto show = [&](uint64_t copper) {
                       in.reply(fmt::format("{}g {}s {}c", copper / kCopperPerGold, copper % kCopperPerGold / 100,
                                            copper % 100));
                   };
                   const auto whole = [&](const std::string& word) -> std::optional<int64_t> {
                       int64_t value = 0;
                       const auto parsed = std::from_chars(word.data(), word.data() + word.size(), value);
                       if (word.empty() || parsed.ec != std::errc{} || parsed.ptr != word.data() + word.size())
                           return std::nullopt;
                       return value;
                   };
                   const uint64_t copper = copper_currency();
                   const auto held = character_states_.find(id);
                   if (!held) return in.reply("Character is no longer in the world");
                   const int64_t current = static_cast<int64_t>(
                       held->currencies.contains(copper) ? held->currencies.at(copper) : 0);
                   if (in.empty()) return show(static_cast<uint64_t>(current));
                   int64_t next = 0;
                   if (in.size() == 2 && in.arguments[0] == "copper") {
                       const auto n = whole(in.arguments[1]);
                       if (!n) return in.reply("Usage: !gold copper <n>");
                       next = *n;
                   } else if (in.size() == 1) {
                       const auto n = whole(in.arguments[0]);
                       if (!n || std::abs(*n) > kMaxCopper) return in.reply("Usage: !gold [<gold>|copper <n>]");
                       next = current + *n * kCopperPerGold;
                   } else {
                       return in.reply("Usage: !gold [<gold>|copper <n>]");
                   }
                   next = std::clamp<int64_t>(next, 0, kMaxCopper);
                   // As `!money` does: a wallet this session never read is
                   // not written over.
                   if (!stored_.wallet_restored(id))
                       return in.reply("Your stored wallet was not read this session; it is not written over");
                   // The difference to what the wallet holds, as one economy.adjust; the character takes the
                   // stored balance after the commit.
                   if (!stored_.adjust_copper(id, next - current,
                                              {aoc::storage::pg::MoneyReason::GmSet, aoc::storage::pg::PartyKind::System, {}, id}))
                       return in.reply("Your wallet could not be changed");
                   if (const auto after = character_states_.find(id)) replicate_wallet(cs, cs.addr, client_key, *after);
                   spdlog::info("[Wallet] {} sets copper to {} (was {}) with !gold", held->identity.name, next, current);
                   show(static_cast<uint64_t>(next));
               }});
    // Gold to another online player, as `!gold` moves the caller's own: one economy.adjust delta on their wallet,
    // then their Currencies on the same heartbeat. Registered with table.add: it must exist on prod.
    table.add({"!givegold", "<player> <gold>", "gives another online player gold (a minus takes it); quote a name with spaces",
               [this, id, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   constexpr int64_t kCopperPerGold = 10'000;  // as !gold (docs/player-wallet.md)
                   constexpr int64_t kMaxCopper = static_cast<int64_t>(aoc::protocol::emit::VendorCodec::kMoneyMostCopper);  // as !gold: the Money tier's cap
                   int64_t gold = 0;
                   const std::string word = in.size() == 2 ? in.arguments[1] : std::string{};
                   const auto parsed = std::from_chars(word.data(), word.data() + word.size(), gold);
                   if (word.empty() || parsed.ec != std::errc{} || parsed.ptr != word.data() + word.size() || gold == 0 ||
                       std::abs(gold) > kMaxCopper / kCopperPerGold)
                       return in.reply("Usage: !givegold <player> <gold>, e.g. !givegold Ann 100 or !givegold \"Ann Lee\" -5");
                   const auto target = party_relay_.player_by_name(in.arguments[0]);
                   if (!target) return in.reply(in.arguments[0] + " is not online");
                   const auto before = character_states_.snapshot(target->key);
                   if (!before) return in.reply(target->name + " is not in the world");
                   const std::string character = before->identity.id;
                   if (!stored_.wallet_restored(character))
                       return in.reply(target->name + "'s stored wallet was not read this session; it is not written over");
                   const uint64_t copper = copper_currency();
                   const int64_t current =
                       static_cast<int64_t>(before->currencies.contains(copper) ? before->currencies.at(copper) : 0);
                   const int64_t next = std::clamp<int64_t>(current + gold * kCopperPerGold, 0, kMaxCopper);
                   if (next == current) return in.reply(target->name + "'s wallet stays as it is");
                   if (!stored_.adjust_copper(character, next - current,
                                              {aoc::storage::pg::MoneyReason::GmGive, aoc::storage::pg::PartyKind::System, {}, id}))
                       return in.reply(target->name + "'s wallet could not be changed");
                   if (auto* target_cs = clients_.find(target->key))
                       if (const auto after = character_states_.snapshot(target->key))
                           replicate_wallet(*target_cs, target_cs->addr, target->key, *after);
                   const auto amount = [](int64_t c) {
                       return fmt::format("{}g {}s {}c", c / kCopperPerGold, c % kCopperPerGold / 100, c % 100);
                   };
                   const int64_t moved = std::abs(next - current);
                   const auto caller = character_states_.name_of(client_key);
                   spdlog::info("[GM] {} gives {} {} copper with !givegold ({} -> {})", caller ? *caller : client_key,
                                target->name, next - current, current, next);
                   in.reply(fmt::format("{} {} {}; now {}", target->name, next > current ? "gets" : "loses", amount(moved),
                                        amount(next)));
                   cast_relay_.reply(target->key, fmt::format("A game master {} {}", next > current ? "gave you" : "took",
                                                              amount(moved)));
               }});
    table.add({"!setlevel", "<1-50>", "sets the character level",
               [this, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto level = in.number(0);
                   if (!level) return in.reply("Usage: !setlevel <1-50>");
                   character_edits_.execute({{"character_id", id}, {"operation", "set_level"}, {"value", *level}});
                   in.reply("Level set to " + std::to_string(*level));
               }});
    table.add({"!setenchant", "<backpack slot> <0-20>", "sets a backpack item's enchantment level",
               [this, &cs, id, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto slot = in.number(0);
                   const auto level = in.number(1);
                   if (in.size() != 2 || !slot || !level || *level > aoc::enchanting::EnchantingRules::kMaxLevel)
                       return in.reply("Usage: !setenchant <backpack slot> <0-20>");
                   auto& equipment = equipment_service();
                   const auto state = character_states_.snapshot(client_key);
                   const auto inventory = inventory_repository().load(id);
                   if (!state || !inventory) return in.reply("No character inventory to enchant");
                   const auto held = inventory->backpack.find(*slot);
                   if (held == inventory->backpack.end()) return in.reply("That backpack slot is empty");
                   const auto* record = enchanting_catalog_->item(held->second.variant.item_id);
                   if (!record || !record->enchantable() || held->second.quantity != 1)
                       return in.reply("That item cannot be enchanted");
                   const auto result = equipment.enchant(id, state->identity.class_name, kBackpackStorage.capacity,
                                                         {}, held->second.id, *level, false);
                   aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment}.apply(id, result.inventory);
                   cs.equipment_restore_sent = false;
                   in.reply("Backpack slot " + std::to_string(result.slot) + " enchantment set to " +
                            std::to_string(*level));
               }});
    // Fires one enchanting attempt without the enchanting window. None of the four enchanting RPC layouts is captured
    // (docs/enchanting.md section 2), so when the client's window does not react, this tells a wrong 196 (the window
    // never opens) from a wrong 303/176 (the result never shows). It checks nothing of its own beyond the empty slots:
    // every rule is EnchantingService's. Only the window's 502 also gets the 196 that empties the window's scroll.
    table.add({"!enchant", "<item slot> <scroll slot> [charm slot]",
               "enchants a backpack item with a scroll, as the enchanting window's button does",
               [this, id, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto item_slot = in.number(0);
                   const auto scroll_slot = in.number(1);
                   const auto charm_slot = in.number(2);
                   const bool with_charm = in.size() == 3;
                   if (in.size() < 2 || in.size() > 3 || !item_slot || !scroll_slot || (with_charm && !charm_slot))
                       return in.reply("Usage: !enchant <item slot> <scroll slot> [charm slot]");
                   const auto inventory = inventory_repository().load(id);
                   if (!inventory) return in.reply("No character inventory to enchant");
                   aoc::enchanting::EnchantItemRequest request;
                   bool missing = false;
                   const auto instance_in = [&](uint32_t slot, std::string& instance_id) {
                       const auto held = inventory->backpack.find(slot);
                       if (held == inventory->backpack.end()) {
                           in.reply("Backpack slot " + std::to_string(slot) + " is empty");
                           missing = true;
                       } else {
                           instance_id = held->second.id;
                       }
                   };
                   instance_in(*item_slot, request.item_id);
                   instance_in(*scroll_slot, request.scroll_id);
                   if (with_charm) instance_in(*charm_slot, request.charm_id);
                   if (missing) return;
                   in.reply("Enchant: " + enchanting()->attempt(client_key, request));
               }});
    // Who else may use these commands. A new character cannot grant
    // itself -- it is not a GM yet -- so an existing one does it, and
    // `scripts/windows-native/grant_gm.ps1` does it with nobody logged in.
    table.add({"!setgm", "<character|all> [on|off]", "makes a character a game master (relog to apply)",
               [this](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !setgm <character|all> [on|off]");
                   const bool on = in.toggle(1).value_or(true);
                   const auto [changed, ambiguous] = character_repository_.set_game_master_named(in.arguments[0], on);
                   if (ambiguous > 0)   // no id form exists for this command, so there is nothing to point the GM to: refused
                       return in.reply(std::to_string(ambiguous) + " characters are named " + in.arguments[0] +
                                       " (in different worlds); nothing was changed");
                   if (changed.empty())
                       return in.reply(in.arguments[0] == "all" ? std::string("Every character already is")
                                                                : "No character named " + in.arguments[0]);
                   std::string who;
                   for (const auto& name : changed) who += (who.empty() ? "" : ", ") + name;
                   in.reply(std::string(on ? "Game master: " : "No longer game master: ") + who
                            + " (takes effect at their next login)");
               }});
    // Restricted character names (migration 144, docs/gm-tools.md "Names"): what no new character or rename may be called.
    table.add({"!restrictname", "list | check <name> | add exact|contains <name> <reason...> | remove <id>",
               "lists, checks, adds or removes a restricted character name rule",
               [this, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto verb = in.empty() ? std::string("list") : in.arguments[0];
                   try {
                       aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                       if (verb == "list") {
                           const auto rules = store.list();
                           in.reply(fmt::format("{} restricted name rules (newest first):", rules.size()));
                           for (size_t i = 0; i < rules.size() && i < 15; ++i)
                               in.reply(fmt::format("#{} {} \"{}\": {}", rules[i].value("id", int64_t{0}), rules[i].value("match_kind", ""),
                                                    rules[i].value("pattern", ""), rules[i].value("reason", "")));
                           return;
                       }
                       if (verb == "check" && in.size() >= 2) {
                           const auto name = in.join(1);
                           const auto why = store.restriction(name);
                           return in.reply(why ? name + " is restricted: " + *why : name + " is allowed");
                       }
                       if (verb == "add" && in.size() >= 4) {
                           const auto rule = store.add(in.arguments[2], in.arguments[1], in.join(3), id);
                           spdlog::info("[GM] {} restricted name {} \"{}\"", id, rule.value("match_kind", ""), rule.value("pattern", ""));
                           return in.reply(fmt::format("Rule #{} added: {} \"{}\"", rule.value("id", int64_t{0}),
                                                       rule.value("match_kind", ""), rule.value("pattern", "")));
                       }
                       if (verb == "remove" && in.size() == 2 && in.number(1)) {
                           return in.reply(store.remove(*in.number(1)) ? "Rule removed" : "No such rule");
                       }
                       in.reply("Usage: !restrictname list | check <name> | add exact|contains <name> <reason> | remove <id>");
                   } catch (const std::invalid_argument& error) {
                       in.reply(error.what());
                   } catch (const std::exception&) {
                       in.reply("Restricted names are unavailable right now");
                   }
               }});
    table.add({"!setspeed", "<0.1-10>", "sets movement speed multiplier (1 = normal)",
               [this, id](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto speed = in.decimal(0);
                   if (in.size() != 1 || !speed)
                       return in.reply("Usage: !setspeed <0.1-10> (1 = normal, 4 = 4x)");
                   if (!character_states_.set_gm_speed(id, *speed))
                       return in.reply("Character is no longer in the world");
                   spdlog::info("[GM] {} set movement speed multiplier to {}", id, *speed);
                   in.reply(fmt::format("Movement speed set to {}x (until logout; !setspeed 1 resets)", *speed));
               }});
    // How fast no-clip flight goes: a multiplier on MoveSpeedMult while it is on (world::Character::set_gm_fly_speed),
    // 10 by default so a GM outruns a flying mount; logout resets it. Alone it says the current one.
    table.add({"!flyspeed", "[1-30]", "how fast no-clip flight goes (10 = default, well past a flying mount)",
               [this, id, &state](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty())
                       return in.reply(std::string("!flyspeed <1-30> sets how fast no-clip flight goes (10 = default)") +
                                       (state.gm_no_clip ? "" : "; !noclip on to fly"));
                   const auto speed = in.decimal(0);
                   if (in.size() != 1 || !speed) return in.reply("Usage: !flyspeed <1-30> (10 = default)");
                   try {
                       if (!character_states_.set_gm_fly_speed(id, static_cast<float>(*speed)))
                           return in.reply("Character is no longer in the world");
                   } catch (const std::invalid_argument& error) {
                       return in.reply(error.what());
                   }
                   spdlog::info("[GM] {} set fly speed multiplier to {}", id, *speed);
                   in.reply(fmt::format("Fly speed set to {}x{}", *speed, state.gm_no_clip ? "" : " (it applies while !noclip is on)"));
               }});
    // The three flags the client's GM mode also toggles: the nameplate tag
    // (its ShowGMTag / DEV badge), invisibility and no-clip (its NoClip).
    const bool gm_only = state.show_gm_tag && !state.show_dev_tag;
    const bool dev_tag = state.show_dev_tag, hidden = state.gm_hidden, no_clip = state.gm_no_clip;
    table.add({"!gm", "[on|off]", "shows or hides the GM tag and command buttons",
               [this, id, gm_only](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool on = in.toggle().value_or(!gm_only);
                   character_states_.set_gm_tag_visible(id, on);
                   stored_.save_gm_tag(id, on);
                   in.reply(on ? "GM tag on" : "GM tag off");
               }});
    table.add({"!dev", "[on|off]", "shows or hides the DEV nameplate tag and command buttons",
               [this, id, dev_tag](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool on = in.toggle().value_or(!dev_tag);
                   character_states_.set_dev_tag_visible(id, on);
                   stored_.save_dev_tag(id, on);
                   in.reply(on ? "DEV tag on" : "DEV tag off");
               }});
    table.add({"!hide", "[on|off]", "makes the character invisible",
               [this, id, hidden](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool on = in.toggle().value_or(!hidden);
                   character_states_.set_gm_hidden(id, on);
                   in.reply(on ? "Hidden" : "Visible");
               }});
    table.add({"!noclip", "[on|off]", "walks through the world geometry",
               [this, id, no_clip](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool on = in.toggle().value_or(!no_clip);
                   character_states_.set_gm_no_clip(id, on);
                   in.reply(on ? "No-clip on" : "No-clip off");
               }});
    table.add({"!abilitysync", "[on|off]", "answers a used ability so the client keeps it",
               [&cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   // On by default since it was proven live
                   // (`ClientState::ability_sync`); this turns it off
                   // for a session that wants a use left unanswered.
                   cs.ability_sync = in.toggle().value_or(!cs.ability_sync);
                   in.reply(cs.ability_sync ? "Ability confirmation on" : "Ability confirmation off");
               }});
    table.add({"!mountdrive", "[on|off]", "gets on a summoned mount at once instead of walking up to it (off by default)",
               [&cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cs.mount_handover = in.toggle().value_or(!cs.mount_handover);
                   in.reply(cs.mount_handover ? "Summoning puts you straight on the mount"
                                             : "Summoning puts the mount beside you: walk up and get on");
               }});
    // The road buff (features/roads/net/game_server_roads.cpp, docs/mounts.md "Roads").
    table.add({"!road", "",
               "the road under you or your mount: its preset, node level and tier, how far you are from its centre "
               "line, and what your mount holds",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) { road_command(cs, in); }});
    // Mounts to test with (docs/mounts.md). They are ordinary backpack
    // items in retail, so these only grant them; using one from the
    // Inventory tab or the bar does the summoning.
    const auto mount_kind = [this](uint64_t item_id) -> std::string {
        try {
            for (const auto& tag : design_catalogs().definitions.at(item_id).item_type_tags) {
                if (tag == "Item.Mount.Ground") return "ground";
                if (tag == "Item.Mount.Flying") return "flying";
                if (tag == "Item.Mount.Aquatic") return "aquatic";
            }
        } catch (const std::exception&) {}
        return "mount";
    };
    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    const auto label_of = [](const aoc::world::MountClass& mount) {
        return aoc::world::MountQueryResolver::label_of(mount);
    };
    // The mounts a player can own -- in the client, and not a ship, a test
    // record or a monster coin -- whose kind or name matches.
    const aoc::world::MountQueryResolver mount_resolver(mount_catalog(), mount_kind);
    const auto mounts_matching = [mount_resolver](const std::string& filter) {
        return mount_resolver.match(filter);
    };
    table.add({"!mounts", "[ground|flying|aquatic|name]", "lists the mounts, numbered for !givemount #n",
               [&cs, mounts_matching, mount_kind, lower, label_of](const ChatCommandInvocation& in,
                                                                    const ChatCommandTable&) {
                   const auto found = mounts_matching(lower(in.join()));
                   if (found.empty()) return in.reply("No mount matches \"" + in.join() + "\"");
                   constexpr size_t kShown = 40;
                   cs.giveitem_choices.clear();
                   in.reply(std::to_string(found.size()) + " mounts" +
                            (found.size() > kShown ? ", the first " + std::to_string(kShown) : std::string()) +
                            " -- take one with !givemount #n:");
                   for (size_t i = 0; i < found.size() && i < kShown; ++i) {
                       cs.giveitem_choices.push_back(found[i]->item_id);
                       in.reply("  #" + std::to_string(i + 1) + "  " + label_of(*found[i]) + "  (" +
                                mount_kind(found[i]->item_id) + ", " + found[i]->name + ")");
                   }
               }});
    table.add({"!givemount", "<#n|name|0xid|flying|ground|aquatic|all|set>",
               "puts mounts in the backpack; a kind gives every one of it, set = retail's captures",
               [this, &cs, id, mounts_matching, lower, label_of](const ChatCommandInvocation& in,
                                                                  const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !givemount <#n|name|0xid|set> -- !mounts lists them");
                   const auto query = lower(in.join());
                   std::vector<uint64_t> wanted;
                   if (query == "set") {
                       // What retail's captures show players owning and riding:
                       // the Kaelar starter, the Eagle Gryphon docs/mounts.md was
                       // measured on, the captures' Raptor, Drake of the Canopy
                       // and Terror Bird, an aquatic mount and a crate mule.
                       wanted = {0x5429e91879480013ULL, 0x5429e7cc49380000ULL, 0x5429e894b36c0004ULL,
                                 0x628f502f5678ULL, 0x5429e5df6df20014ULL, 0x5429e894d5ff0006ULL,
                                 0x5429e8e67a000000ULL};
                       if (const auto inventory = inventory_repository().load(id))
                           for (const auto& [slot, item] : inventory->backpack)
                               wanted.erase(std::remove(wanted.begin(), wanted.end(), item.variant.item_id),
                                            wanted.end());
                       if (wanted.empty()) return in.reply("You already have every mount in the set");
                   } else if (query[0] == '#') {
                       uint32_t number = 0;
                       const auto parsed = std::from_chars(query.data() + 1, query.data() + query.size(), number);
                       if (parsed.ec != std::errc{} || !number || number > cs.giveitem_choices.size())
                           return in.reply("Pick a number from the last !mounts list");
                       wanted = {cs.giveitem_choices[number - 1]};
                   } else if (query.rfind("0x", 0) == 0) {
                       uint64_t by_id = 0;
                       const auto parsed = std::from_chars(query.data() + 2, query.data() + query.size(), by_id, 16);
                       if (parsed.ec != std::errc{} || !mount_catalog().find(by_id))
                           return in.reply("\"" + query + "\" is not a mount's record id");
                       wanted = {by_id};
                   } else {
                       // A whole kind, or the lot. `!givemount flying`
                       // means all fourteen flyers rather than a list of
                       // fourteen to pick from one at a time; a name
                       // still disambiguates, because "gryphon" wanting
                       // every gryphon is a guess and "flying" is not.
                       const bool every = query == "all" || query == "flying"
                                       || query == "ground" || query == "aquatic";
                       const auto found = mounts_matching(query == "all" ? std::string() : query);
                       if (found.empty()) return in.reply("No mount matches \"" + in.join() + "\"");
                       if (every) {
                           for (const auto* mount : found) wanted.push_back(mount->item_id);
                           // Not one the player already carries: the
                           // backpack is finite and a second Gryphon in
                           // it helps nobody. `set` has skipped them
                           // this way all along.
                           if (const auto inventory = inventory_repository().load(id))
                               for (const auto& [slot, item] : inventory->backpack)
                                   wanted.erase(std::remove(wanted.begin(), wanted.end(),
                                                            item.variant.item_id),
                                                wanted.end());
                           if (wanted.empty())
                               return in.reply("You already have every " + query + " mount");
                       } else if (found.size() > 1) {
                           cs.giveitem_choices.clear();
                           in.reply(std::to_string(found.size()) + " mounts match -- pick one with !givemount #n:");
                           for (size_t i = 0; i < found.size() && i < 20; ++i) {
                               cs.giveitem_choices.push_back(found[i]->item_id);
                               in.reply("  #" + std::to_string(i + 1) + "  " + label_of(*found[i]) + "  (" +
                                        found[i]->name + ")");
                           }
                           return;
                       } else {
                           wanted = {found.front()->item_id};
                       }
                   }
                   std::string given;
                   for (const auto item_id : wanted) {
                       const auto* mount = mount_catalog().find(item_id);
                       const auto name = mount ? label_of(*mount) : fmt::format("{:#x}", item_id);
                       try {
                           const auto outcome = inventory_edits().execute(
                               {{"character_id", id}, {"operation", "grant_item"}, {"operator", id},
                                {"item_id", fmt::format("{:#x}", item_id)}, {"quantity", 1}});
                           given += (given.empty() ? "" : ", ") + name + " (slot " +
                                    std::to_string(outcome.result.value("slot", 0)) + ")";
                           notify_gm_item_grant(cs, item_id);
                       } catch (const std::exception& ex) {
                           in.reply(name + " not given: " + ex.what());
                           break;
                       }
                   }
                   cs.equipment_restore_sent = false; // the backpack goes out again on the next heartbeat
                   if (!given.empty())
                       in.reply("In your backpack: " + given + ". Use one from the Inventory tab to summon it.");
               }});
    // Server-side GM mount summon (docs/mounts.md "Mayor mounts for GMs"):
    // calls summon_mount directly without waiting for the client's
    // APlayerCharacter::ValidateItemUse gate. Stateless GMs can already
    // right-click mayor mounts via NodeRolesProjection (CheckMayor_OfTestNode);
    // this command also lets a GM who is a non-mayor citizen of a real city
    // summon and ride any mayor mount on demand.
    table.add({"!summonmount", "<#n|name|0xid>",
               "summons a mount directly without the client's item-use gate (works for mayor mounts too)",
               [this, &cs, client_key, mount_resolver](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !summonmount <#n|name|0xid> -- !mounts lists them");
                   if (refused_while_dead(cs, client_key, "summon a mount"))
                       return in.reply("You cannot summon a mount while dead");
                   const auto resolved = mount_resolver.resolve_single(in.join(), cs.giveitem_choices);
                   if (!resolved.matched()) {
                       if (!resolved.ambiguous.empty()) {
                           cs.giveitem_choices.clear();
                           in.reply(std::to_string(resolved.ambiguous.size()) +
                                    " mounts match -- pick one with !summonmount #n:");
                           for (size_t i = 0; i < resolved.ambiguous.size() && i < 20; ++i) {
                               const auto* candidate = resolved.ambiguous[i];
                               cs.giveitem_choices.push_back(candidate->item_id);
                               in.reply("  #" + std::to_string(i + 1) + "  " +
                                        aoc::world::MountQueryResolver::label_of(*candidate) + "  (" +
                                        candidate->name + ")");
                           }
                           return;
                       }
                       return in.reply(resolved.error);
                   }
                   const auto snapshot = character_states_.snapshot(client_key);
                   if (!snapshot) return in.reply("Character is no longer in the world");
                   const auto* mount = resolved.mount;
                   const uint32_t spawned_before = cs.mounts_spawned;
                   summon_mount(cs, client_key, *snapshot, mount->item_id, mount->name, {});
                   const auto label = aoc::world::MountQueryResolver::label_of(*mount);
                   if (cs.mounts_spawned != spawned_before && cs.active_mount) {
                       in.reply("Summoned " + label + " (" + mount->name + ")");
                   } else {
                       in.reply("Could not summon " + label + " (check server log for details)");
                   }
               }});
    table.add({"!clearinv", "[mounts]", "empties the backpack; mounts = only the mounts in it",
               [this, &cs, id, lower](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto inventory = inventory_repository().load(id);
                   if (!inventory || inventory->backpack.empty())
                       return in.reply("Your backpack is already empty");
                   const auto what = lower(in.join());
                   if (!what.empty() && what != "mounts")
                       return in.reply("Usage: !clearinv [mounts]");
                   const bool mounts_only = what == "mounts";
                   // The instance ids first, because removing one
                   // re-slots the rest: the snapshot this walks is stale
                   // the moment the first removal lands.
                   std::vector<std::string> instances;
                   for (const auto& [slot, item] : inventory->backpack) {
                       if (mounts_only && !mount_catalog().find(item.variant.item_id)) continue;
                       instances.push_back(item.id);
                   }
                   if (instances.empty()) return in.reply("No mounts in your backpack");
                   size_t removed = 0;
                   std::string failure;
                   for (const auto& instance : instances) {
                       try {
                           inventory_edits().execute({{"character_id", id}, {"operation", "remove_item"}, {"operator", id},
                                                      {"instance_id", instance}});
                           ++removed;
                       } catch (const std::exception& ex) {
                           if (failure.empty()) failure = ex.what();
                       }
                   }
                   // The backpack goes out again on the next heartbeat.
                   cs.equipment_restore_sent = false;
                   auto line = "Removed " + std::to_string(removed) + " of "
                             + std::to_string(instances.size())
                             + (mounts_only ? " mount(s)" : " item(s)");
                   if (!failure.empty()) line += "; the rest refused: " + failure;
                   in.reply(line);
               }});
    // N1: `bHideNameplate`, handle 15 of BaseCharacterInfo, whose
    // `OnRep_HideNameplate` should show or hide the nameplate there and
    // then -- a RepNotify on an actor this server spawned, with an effect
    // anyone can see. The target is the mount that is out, else the
    // nearest NPC this connection has open; `mount` or `npc` picks one.
    // A villager's class hides its nameplate by default, so `on` over a
    // villager is the clean case: its bar appears or nothing does.
    table.add({"!nameplate", "<on|off> [mount|npc]",
               "shows or hides a nameplate through bHideNameplate: the mount's, else the nearest NPC's",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto show = in.toggle();
                   if (!show) return in.reply("Usage: !nameplate <on|off> [mount|npc]");
                   std::string pick = in.size() > 1 ? in.arguments[1] : "";
                   std::transform(pick.begin(), pick.end(), pick.begin(),
                                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                   if (!pick.empty() && pick != "mount" && pick != "npc")
                       return in.reply("Usage: !nameplate <on|off> [mount|npc]");
                   aoc::protocol::emit::FIntrepidNetworkGUID info{};
                   uint32_t channel = 0;
                   std::string what;
                   if (pick != "npc" && cs.active_mount) {
                       const auto& mount = *cs.active_mount;
                       info = mount_part(mount.actor, kMountCharacterInfo);
                       channel = mount.channel;
                       what = "your " + mount.name;
                   } else if (pick == "mount") {
                       return in.reply("No mount is out");
                   } else {
                       if (!cs.position_current)
                           return in.reply("The server does not know where you are standing yet");
                       const auto& here = *cs.position_current;
                       const aoc::world::NpcCombatant* nearest = nullptr;
                       double best = 0;
                       for (const auto& [actor, npc] : npc_combat().all()) {
                           if (!npc_observed(cs, actor) || !channel_for(cs, actor, npc.channel)) continue;
                           const double dx = npc.x - here[0], dy = npc.y - here[1], dz = npc.z - here[2];
                           const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                           if (!nearest || d < best) { nearest = &npc; best = d; }
                       }
                       if (!nearest) return in.reply("No NPC is open to this connection");
                       // Component 2 is BaseCharacterInfo in every NPC the
                       // emitter builds (NpcEmitter::component_offset).
                       info = {nearest->actor_guid +
                                   aoc::net::NpcEmitter::component_offset(aoc::net::NpcEmitter::kCharacterInfoComponent),
                               nearest->server_id, nearest->randomizer};
                       channel = channel_for(cs, nearest->actor_guid, nearest->channel);
                       what = fmt::format("{} ({}, {:.0f} m away)", nearest->id, nearest->archetype, best / 100.0);
                   }
                   namespace emit = aoc::protocol::emit;
                   const auto block = emit::CharacterInfoCodec::block(info, emit::CharacterInfoCodec::hide_nameplate(!*show));
                   if (!send_reliable_blocks(cs, cs.addr, client_key, channel, block))
                       return in.reply("Could not send it on channel " + std::to_string(channel));
                   spdlog::info("[Nameplate] bHideNameplate={} sent to {} (component {:#x}, channel {})",
                                !*show, what, info.ObjectId, channel);
                   in.reply(fmt::format("bHideNameplate {} sent to {} on channel {}: its nameplate should {}",
                                        *show ? "false" : "true", what, channel, *show ? "show" : "go"));
               }});
    table.add({"!buffui", "[on|off] [seconds]", "shows a used ability's buff under the vitals",
               [&cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cs.buff_ui = in.toggle().value_or(!cs.buff_ui);
                   if (const auto seconds = in.number(1); seconds && *seconds > 0)
                       cs.buff_seconds = static_cast<float>(*seconds);
                   in.reply(cs.buff_ui ? fmt::format("Buff display on, {} seconds", cs.buff_seconds)
                                       : std::string("Buff display off"));
               }});
    // Damage on demand, because nothing else in this world deals any to
    // a player yet: no NPC attacks, so an absorb shield could be built,
    // replicated and shown and still never be asked to absorb anything.
    // It says what it did, which is the whole point -- a shield that
    // works and a shield that is ignored look identical from a health
    // bar alone.
    table.add({"!hurt", "<points>", "damages you (your on-hit reactions answer it), and says what absorbed it",
               [this, &cs, &state, client_key](const ChatCommandInvocation& in,
                                               const ChatCommandTable&) {
                   (void)cs;
                   const auto points = in.number(0);
                   if (!points || !*points) return in.reply("How much? e.g. !hurt 200");
                   const auto before = character_states_.snapshot(client_key);
                   if (!before) return in.reply("No character");
                   if (before->dead) return in.reply("You are already dead; !revive stands you up");
                   const auto shield_before =
                       character_states_.temporary_health(state.identity.id);
                   character_states_.damage(state.identity.id, static_cast<float>(*points),
                                            health_floor(client_key));
                   const auto after = character_states_.snapshot(client_key);
                   const auto shield_after =
                       character_states_.temporary_health(state.identity.id);
                   const auto absorbed = shield_before - shield_after;
                   const auto taken = after ? before->health.current - after->health.current : 0.0f;
                   note_blow(state.identity.name, absorbed, taken, state.identity.name, "!hurt");
                   // What got past the shield reached the last of the health:
                   // it killed, or an unkillable effect held it at one point.
                   const bool would_kill = aoc::abilities::blow_would_kill(static_cast<float>(*points), absorbed,
                                                                           before->health.current);
                   const bool held = would_kill && after && !after->dead;
                   // The player's own reactions to it, as a creature's blow
                   // fires them (`land_npc_attack`): a Health stat mod of the
                   // points, Lethal when they reached the last of the health,
                   // no hit and no striker -- so Defiant Light's save can be
                   // seen without a creature strong enough to kill (bug #15).
                   if (after && !after->dead && *points > 0) {
                       aoc::world::ReactionEvent event;
                       event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(*points)}};
                       event.hit_flags = aoc::abilities::player_blow_flags({}, false, would_kill);
                       effects().owner_is_hit(client_key, character_actor(client_key), event, 0);
                   } else if (after && after->dead) {
                       effects().owner_dies(client_key, character_actor(client_key), 0);
                       if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death(client_key, aoc::telemetry::DeathCause::Gm, {});
                   }
                   const auto settled = character_states_.snapshot(client_key);
                   in.reply(fmt::format(
                       "{} damage: {:.0f} absorbed by a shield, {:.0f} off health "
                       "({:.0f} left), shield now {:.0f}",
                       *points, absorbed, taken, after ? after->health.current : 0.0f,
                       shield_after) + (after && after->dead ? ", and you are dead" : "")
                       + (held && settled ? fmt::format(", held at 1 by an unkillable effect; your reactions "
                                                        "left you at {:.0f}", settled->health.current)
                                          : std::string()));
               }});
    // Up again, now, where you lie -- the same revive the timer and the
    // client's own respawn requests end in (`revive_player`). It needs
    // chat, and chat needs `--restore-equipment`, which is exactly why it
    // is not the only way back (net/character/player_death.h).
    table.add({"!revive", "", "stands you back up where you lie, with full pools",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!revive_player(client_key, "!revive")) return in.reply("You are not dead");
                   settle_player_death(cs, cs.addr, client_key);
                   in.reply("Revived where you are");
               }});
    table.add({"!xpdebt", "[clear|<amount>] [player]",
               "shows or sets your XP debt, or an online player's (0 or clear removes all XP debt)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) {
                       const auto state = character_states_.snapshot(client_key);
                       if (!state) return in.reply("No character session");
                       return in.reply(fmt::format("{} has {} XP debt", state->identity.name, state->experience_debt));
                   }
                   if (in.size() > 2) return in.reply("Usage: !xpdebt [clear|<amount>] [player]");
                   std::string arg0 = in.arguments[0];
                   for (auto& ch : arg0) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                   int64_t target_debt = 0;
                   if (arg0 != "clear") {
                       if (arg0.empty() || !std::all_of(arg0.begin(), arg0.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; }))
                           return in.reply("Usage: !xpdebt [clear|<amount>] [player]");
                       try {
                           target_debt = std::stoll(arg0);
                       } catch (const std::exception&) {
                           return in.reply("XP debt amount is out of range");
                       }
                       if (target_debt < 0) return in.reply("XP debt must be 0 or more");
                   }
                   const auto subject = pvp_command_subject(in, client_key);
                   if (!subject) return;
                   const int64_t before = subject->state.experience_debt;
                   try {
                       if (!character_states_.set_experience_debt(subject->state.identity.id, target_debt))
                           return in.reply("Could not update XP debt for " + subject->state.identity.name);
                   } catch (const std::exception& error) {
                       return in.reply("Refused: " + std::string(error.what()));
                   }
                   if (auto* target_cs = clients_.find(subject->key)) {
                       if (const auto after = character_states_.snapshot(subject->key))
                           replicate_experience_debt(*target_cs, target_cs->addr, subject->key, *after);
                   }
                   spdlog::info("[GM] {} set {}'s XP debt {} -> {}", client_key, subject->state.identity.name, before, target_debt);
                   if (target_debt == 0)
                       in.reply(fmt::format("Cleared {}'s XP debt (was {})", subject->state.identity.name, before));
                   else
                       in.reply(fmt::format("{}'s XP debt is now {} (was {})", subject->state.identity.name, target_debt, before));
               }});
    // A worn item's durability by hand (net/durability_service.h, docs/durability.md):
    // a broken axe without 165 harvests, broken gear without ten deaths, and
    // the same 302 the wear itself sends, so the tooltip follows.
    table.add({"!durability", "<slot | all> [value]",
               "sets a worn item's durability (all: every worn item; no value: back to its max)",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty())
                       return in.reply("Which slot? e.g. !durability 29 0 breaks the axe, !durability all mends all");
                   std::optional<aoc::items::EquipSlot> slot;
                   if (in.arguments[0] != "all") {
                       const auto number = in.number(0);
                       if (!number || *number == 0 || *number > 255)
                           return in.reply("A slot is its number (29 the axe, 26 the pickaxe, 5 the legs) or all");
                       slot = static_cast<aoc::items::EquipSlot>(*number);
                   }
                   std::optional<float> value;
                   if (in.size() > 1) {
                       const auto given = in.decimal(1);
                       if (!given || *given < 0) return in.reply("The value is a number of 0 or more");
                       value = static_cast<float>(*given);
                   }
                   in.reply(durability().gm_set_worn(cs, client_key, slot, value));
               }});
    // Every worn item back to its max, as a vendor's repair, without the vendor.
    table.add({"!repair", "", "repairs every worn item to its max durability",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   in.reply(durability().gm_set_worn(cs, client_key, std::nullopt, std::nullopt));
               }});
    // Where a `!goto`/`!send` line points: a point (three or four numbers) or
    // an Emberspring by part of its name. `refusal` set means nothing was
    // resolved and it is the reply; `where` finishes "To ..." / "moved you to ...".
    struct GotoDestination {
        std::array<double, 3> at{};
        std::optional<double> yaw;
        std::string where, log, refusal;
    };
    const auto goto_destination = [this](const ChatCommandInvocation& in) {
        GotoDestination out;
        // Three or four numbers are a point; anything else names a shrine.
        std::vector<double> numbers;
        for (size_t at = 0; at < in.size(); ++at)
            if (const auto value = in.decimal(at)) numbers.push_back(*value);
        if (numbers.size() == in.size() && (numbers.size() == 3 || numbers.size() == 4)) {
            out.at = player_landing(numbers[0], numbers[1], numbers[2]);   // on the floor there, never under it
            if (numbers.size() == 4) out.yaw = numbers[3];
            out.where = fmt::format("({:.0f}, {:.0f}, {:.0f}){}", numbers[0], numbers[1], numbers[2],
                                    out.yaw ? fmt::format(" facing {:.0f}", *out.yaw) : std::string());
            return out;
        }
        const auto match = goto_shrines().matching(in.join());
        if (!match.shrine) {
            if (match.candidates.empty()) {
                out.refusal = "No Emberspring matches \"" + in.join() + "\"; give part of its name, or x y z [yaw]";
                return out;
            }
            // Refused, as !grant refuses, but with the names to choose from.
            constexpr size_t kShown = 8;
            std::string names;
            for (size_t i = 0; i < std::min(kShown, match.candidates.size()); ++i)
                names += (i ? ", " : "") + match.candidates[i]->display_name;
            if (match.candidates.size() > kShown)
                names += fmt::format(" and {} more", match.candidates.size() - kShown);
            out.refusal = fmt::format("{} Embersprings match \"{}\": {}", match.candidates.size(), in.join(), names);
            return out;
        }
        const auto& shrine = *match.shrine;
        out.at = emberspring_arrival(shrine);
        out.log = fmt::format("the Emberspring {} stands at ({:.1f}, {:.1f}, {:.1f}) yaw {:.1f}{} ({})", shrine.name,
                              shrine.x_cm, shrine.y_cm, shrine.z_cm, shrine.yaw_deg,
                              shrine.yaw_ambiguous ? " or +180" : "", shrine.source);
        out.where = fmt::format("the {} Emberspring: ({:.0f}, {:.0f}, {:.0f}), 2 m in front of it and 3 to 5 m over "
                                "the ground there", shrine.display_name, out.at[0], out.at[1], out.at[2]);
        return out;
    };
    // Somewhere else, now: an Emberspring by name, or a point by its
    // coordinates (docs/moving-a-player.md). The first way this server
    // has of moving a player, and the road a respawn at the Emberspring
    // will take.
    table.add({"!goto", "<shrine | x y z [yaw]>",
               "moves you to an Emberspring, by part of its name, or to a point in centimetres",
               [this, client_key, goto_destination](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty())
                       return in.reply("Where to? e.g. !goto Kal Torhum, or !goto -1269199 -449550 5980");
                   // What happens once there: a living player is held until
                   // the ground has loaded and then let fall; a dead one
                   // stays put until the revive (net/character/player_teleport.h).
                   const auto then = [&] {
                       const auto state = character_states_.snapshot(client_key);
                       return std::string(state && state->dead
                           ? "you lie there until you are revived"
                           : "you are held there until the ground has loaded, then let fall");
                   };
                   const auto dest = goto_destination(in);
                   if (!dest.refusal.empty()) return in.reply(dest.refusal);
                   if (const auto refused = teleport_player(client_key, dest.at[0], dest.at[1], dest.at[2], dest.yaw))
                       return in.reply(*refused);
                   if (!dest.log.empty()) spdlog::info("[Teleport] !goto {}: {}", in.join(), dest.log);
                   in.reply("To " + dest.where + "; " + then());
               }});
    // Another online player somewhere else (docs/moving-a-player.md): the
    // same destinations as !goto, plus `here`, 150 cm beside the caller.
    // Registered with table.add, not add_dev_command: it must exist on prod.
    table.add({"!send", "<player> <shrine | x y z [yaw] | here>",
               "moves another online player to an Emberspring, to a point in centimetres, or to you; quote a name with spaces",
               [this, &cs, client_key, goto_destination](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.size() < 2)
                       return in.reply("Whom and where? e.g. !send Ann Kal Torhum, !send \"Ann Lee\" here, or !send Ann -1269199 -449550 5980");
                   const auto target = party_relay_.player_by_name(in.arguments[0]);
                   if (!target) return in.reply(in.arguments[0] + " is not online");
                   GotoDestination dest;
                   if (in.size() == 2 && in.arguments[1] == "here") {
                       if (!cs.position_current)
                           return in.reply("The server does not know where you stand yet");
                       const auto& here = *cs.position_current;
                       // Beside them, not inside them: the dev API's own 150 cm (to_player).
                       dest.at = player_landing(here[0] + 150.0, here[1], here[2]);
                       dest.where = "beside you";
                   } else {
                       dest = goto_destination({std::vector<std::string>(in.arguments.begin() + 1, in.arguments.end()),
                                                in.reply, in.warn});
                       if (!dest.refusal.empty()) return in.reply(dest.refusal);
                   }
                   if (const auto refused = teleport_player(target->key, dest.at[0], dest.at[1], dest.at[2], dest.yaw))
                       return in.reply(target->name + ": " + *refused);
                   const auto caller = character_states_.name_of(client_key);
                   spdlog::info("[GM] {} sends {} to {}", caller ? *caller : client_key, target->name, dest.where);
                   in.reply(target->name + " is on the way to " + dest.where);
                   cast_relay_.reply(target->key, "A game master moved you to " + dest.where);
               }});
    // Which Embersprings you are attuned to, for testing what a death is
    // offered: one more by part of its name, every one, none, or with
    // nothing after it the list (docs/embersprings.md). Stored and sent
    // like a discovery, without the announcement.
    table.add({"!attune", "[shrine | all | none]",
               "attunes you to an Emberspring, to all of them or to none; alone, lists them",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   in.reply(set_attunement_by_command(cs, client_key, in.join()));
               }});
    // Who is angry at whom. The one window into a hate map there is:
    // `ServerDumpHateMap` is the game's own and this server does not
    // answer it, so without this a creature's target is only visible as
    // which way it happens to swing.
    table.add({"!aggro", "", "shows which creatures are fighting, and whom",
               [this](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   size_t fighting = 0;
                   std::vector<std::string> lines;
                   for (const auto& [actor, fight] : npc_aggro_.all()) {
                       if (fight.hate.empty()) continue;
                       ++fighting;
                       if (lines.size() >= 6) continue;
                       const auto* npc = npc_combat().find(actor);
                       std::string who;
                       for (const auto& [key, entry] : fight.hate) {
                           const auto state = character_states_.snapshot(key);
                           who += fmt::format("{}{} {:.0f}", who.empty() ? "" : ", ",
                                              state ? state->identity.name : key, entry.total());
                           if (key == fight.target) who += "*";
                       }
                       lines.push_back(fmt::format("{}: {}{}", npc ? npc->id : std::to_string(actor),
                                                   who, fight.swinging ? " (swinging)" : ""));
                   }
                   if (!fighting) return in.reply("Nothing in this world is angry at anybody");
                   for (const auto& line : lines) in.reply(line);
                   if (fighting > lines.size())
                       in.reply(fmt::format("...and {} more", fighting - lines.size()));
               }});
    table.add({"!chase", "[on|off]", "whether creatures go after you out of their reach (on by default)",
               [&cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cs.chased = in.toggle().value_or(!cs.chased);
                   in.reply(cs.chased ? "Creatures chase you" : "Creatures wait where they stand");
               }});
    // client_mu_ is held (gm_commands is called from handle_chat_message and the console inbox), the lock every other
    // `npc_aggro_` caller holds: the combat pass, the keepalive's death and General_Unstuck, the logout's teardown.
    table.add({"!unnoticed", "[on|off]", "creatures do not notice you; one you hit fights back (off by default)",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cs.unnoticed = in.toggle().value_or(!cs.unnoticed);
                   if (cs.unnoticed) npc_aggro_.forget_player(client_key);
                   in.reply(cs.unnoticed ? "Creatures do not notice you" : "Creatures notice you");
               }});
    table.add({"!god", "[on|off]", "creatures and zones deal you no damage (off by default)",
               [&cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cs.invulnerable = in.toggle().value_or(!cs.invulnerable);
                   in.reply(cs.invulnerable ? "Nothing hurts you" : "Blows land again");
               }});
    table.add({"!cast", "<ability> [self|selected|nearest|<creature>] [xN]",
               "uses an ability as if its key were pressed: same checks, cost, cooldown and hits",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   cast_.start(client_key, in.arguments);
               }});
    table.add({"!where", "[radius m]",
               "writes a [World] line: you and every creature around, with distance and bearing",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   world_.where(client_key, in.arguments);
               }});
    // A clean stage between test items (net/test_stage.h).
    table.add_dev_command({"!reset", "",
               "full health, mana and stamina, every cooldown back, every effect off but passives, alive",
               [this, &state, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   stage_.reset(client_key, state.identity.name, in.arguments);
               }}, dev_tools_enabled);
    table.add_dev_command({"!clear", "[radius m]",
               "removes the creatures, dummies and bots you spawned (within the radius) and ends your zones",
               [this, &state, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   stage_.clear(client_key, state.identity.name, in.arguments);
               }}, dev_tools_enabled);
    table.add_dev_command({"!arena", "[set [x y z [yaw]]]",
               "to your test arena, then !clear; `set` makes where you stand (or that point) the arena",
               [this, &state, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   stage_.arena(client_key, state.identity.name, in.arguments);
               }}, dev_tools_enabled);
    table.add({"!state", "",
               "writes a [State] line: pools, resources, cooldowns, effects, the use playing -- what the next cast is judged against",
               [this, client_key](const ChatCommandInvocation&, const ChatCommandTable&) {
                   world_.state(client_key);
               }});
    table.add({"!events", "<me|actor> [seconds]",
               "the last [Event] lines of one actor (a character, a bot, gm-3): effects, damage, heals, shields, crowd control, death, revive, casts",
               [this, &state, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   events_.command(client_key, state.identity.name, in.arguments,
                                   aoc::net::EventLog::unix_now());
               }});
    table.add_dev_command({"!worldfeed", "on [hz] | off",
               "the [World] line every second (up to 4 a second) while on",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   world_.feed(client_key, in.arguments, std::chrono::steady_clock::now());
               }}, dev_tools_enabled);
    // What the creatures cost the server, switched live to measure it
    // (abilities/combat_settings.h `set_cost_switch`, docs/monster-ai-cost-results.md).
    table.add_dev_command({"!ai", "[index|thin] [on|off]",
               "shows or flips what the creatures cost: the idle index (on by default) "
               "and thinned fight walks (off by default)",
               [this](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   auto& combat = config_.combat;
                   if (!in.empty()) {
                       if (!combat.set_cost_switch(in.arguments[0], in.toggle(1)))
                           return in.reply("!ai takes index or thin, then on or off");
                       spdlog::info("[Combat] !ai {}: {}", in.arguments[0], combat.cost_switches());
                   }
                   in.reply("Creature cost: " + combat.cost_switches());
               }}, dev_tools_enabled);
    table.add({"!face", "<nearest|0xactor|name> | turn on|off",
               "selects a creature and says how far to turn to face it; with turn on, turns you to it",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   world_.face(client_key, in.arguments, std::chrono::steady_clock::now());
               }});
    table.add({"!skill", "list | buy <skill> | refund <skill> | set <skill> <rank> | clear [all]",
               "your own skill ranks: a passive bought as the skill tree buys it (one of a choice at a time, "
               "never more than the points your levels have handed out); clear refunds every weapon rank (all: every rank)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   skills_.run(client_key, in.arguments);
                   // Logged after the answer, so a buy that changes nothing still leaves a trace.
                   std::string line;
                   for (const auto& word : in.arguments) line += (line.empty() ? "" : " ") + word;
                   spdlog::info("[Skills] {} ran !skill {}", client_key, line);
               }});
    table.add({"!weaponlevel", "<1-25>",
               "sets the level of the drawn weapon (its own experience clock), which hands out its Combat_Weapon points",
               [this, id, client_key, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto level = in.number(0);
                   if (!level || *level < 1) return in.reply("Usage: !weaponlevel <1-25>");
                   const auto* tree = skill_tree_catalog().find(cs.weapon_skill_line);
                   if (!tree || !tree->leveling_type) return in.reply("No weapon drawn (its skill line is not known yet)");
                   const auto experience = leveling_catalog().experience_for_level(tree->leveling_type, static_cast<uint32_t>(*level));
                   character_states_.set_leveling_experience(id, tree->leveling_type, experience);
                   stored_.save_leveling(id, tree->leveling_type, experience);
                   in.reply(cs.weapon_skill_line + " is now level " +
                            std::to_string(level_on(*character_states_.snapshot(client_key), tree->leveling_type)));
               }});
    table.add_dev_command({"!bot", "spawn <class> <level> friend|enemy [front <m>] [name] | list | remove <bot> | removeall | move <bot> front <m> | look player|creature | cast"
                      " | login <Class> <level> [name] [at x y z [yaw] | at me | at arena] | logout [name|all]"
                      " | status <name> | follow|stop|face|teleport|say|join_party|leave_party|role <name> [args] | help",
               "stand-in players, drawn as creatures or (look player) as players: friends you may help, enemies you may harm; "
               "login|logout: more characters with no client (up to 8), addressed by character_name; "
               "the rest steer a player bot the same way a bot_inbox order does (net/bot_orders.h), !bot help lists them",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   // These words are the player bots' own (net/test_player.h); everything else is a body bot's
                   // (net/test_bots.h) -- including "list", which still means the body bots here. "move" and "cast"
                   // are both's: a player bot's name wins, a body bot's name (or neither) goes on as before.
                   static const char* kPlayerBotOnly[] = {"login", "logout", "seen", "watch", "invariants", "fight",
                       "status", "help", "follow", "stop", "face", "teleport", "say", "join_party", "leave_party", "role"};
                   const bool player_bot_only = !in.empty() &&
                       std::any_of(std::begin(kPlayerBotOnly), std::end(kPlayerBotOnly),
                                   [&](const char* word) { return aoc::stats::ci_equals(in.arguments[0], word); });
                   const bool shared_with_body_bots = !in.empty() && (aoc::stats::ci_equals(in.arguments[0], "move") ||
                                                                      aoc::stats::ci_equals(in.arguments[0], "cast"));
                   const bool names_a_player_bot = in.arguments.size() >= 2 && test_player_.is_player_bot(in.arguments[1]);
                   if (player_bot_only || (shared_with_body_bots && names_a_player_bot))
                       return test_player_.command(client_key, in.arguments);
                   bots_.bot(client_key, in.arguments);
                   if (!in.empty() && aoc::stats::ci_equals(in.arguments[0], "list") && !test_player_.logged_in().empty())
                       test_player_.command(client_key, {"list"});
               }}, dev_tools_enabled);
    table.add_dev_command({"!party", "add <bot|player> | remove <bot|player|all> | list | frame on|off | probe-invite [party|raid] [inviter] | info",
               "the server's own party: party hits reach its members; `frame on` shows it in your party frame; "
               "`probe-invite` sends your client a ClientRequestJoinGroup (layout derived, unverified), `info` shows the last one",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!in.arguments.empty() && aoc::stats::ci_equals(in.arguments[0], "frame"))
                       return party_frame_.command(client_key, in.arguments);
                   if (!in.arguments.empty() && (aoc::stats::ci_equals(in.arguments[0], "probe-invite") ||
                                                 aoc::stats::ci_equals(in.arguments[0], "info") ||
                                                 aoc::stats::ci_equals(in.arguments[0], "loot")))
                       return party_service_.command(client_key, in.arguments);
                   bots_.party(client_key, in.arguments);
               }}, dev_tools_enabled);
    // `!playertrade`, not `!trade`, which is the nodes' commodity trade (docs/player-trade.md:3517-3599). Dev tools only, like `!party`.
    table.add_dev_command({"!playertrade", std::string(aoc::player_trade::kPlayerTradeUsage),
               "a player trade by hand: the verbs a trade window sends -- request, accept, offer, money, lock, confirm, cancel -- as you or, with `bot` first, as the "
               "logged-in test bot (!bot login); `info` shows the request or trade as the server holds it",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   run_player_trade_command(in, client_key);
               }}, dev_tools_enabled);
    // Step 1 of #81 only: two explicit, connection-local class-open probes.
    // No camp population, persistent state, interactable or new wire format.
    table.add_dev_command({"!campprop", "tower|tent",
               "ONE camp prop per kind on this connection; diagnostic only, reconnect to clear",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& assets = aoc::net::kCampPropProbeAssets;
                   const auto asset = std::find_if(assets.begin(), assets.end(), [&](const auto& entry) {
                       return in.size() == 1 && in.arguments[0] == entry.name;
                   });
                   if (asset == assets.end()) return in.reply("Usage: !campprop tower|tent");
                   if (!has_client_finished_map_load(client_key) || !cs.position_current)
                       return in.reply("Wait for world load and a reported character position");
                   const auto block = allocate_player_block("camp-prop-probe:" + client_key + ":" + std::string(asset->name));
                   if (!block.is_valid()) return in.reply("Probe refused: NetGUID allocation failed");
                   const auto actor = player_guid(block.base);
                   if (cs.population_channels.channel_of(actor.ObjectId) || !cs.population_channels.may_open(actor.ObjectId))
                       return in.reply(fmt::format("Already sent {} on this login; log out and back in to send it again",
                                                   asset->sight));
                   const auto& from = *cs.position_current;
                   const double x = from[0] + asset->offset_x_cm, y = from[1];
                   const double z = terrain().ground(x, y).value_or(
                       from[2] - aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm);
                   aoc::protocol::emit::BunchWriter payload;
                   size_t split = 0;
                   try {
                       aoc::net::NpcEmitter::build_class_payload(std::string(asset->class_path), actor,
                                                               x, y, z, 0.0, payload, &split);
                   } catch (const std::exception& ex) {
                       return in.reply(std::string("Probe not sent: ") + ex.what());
                   }
                   const auto channel = acquire_channel(cs, actor.ObjectId);
                   if (!channel) return in.reply("Probe refused: no free population channel");
                   // Keep even a failed attempt reserved/stranded: a prefix may
                   // already have reached the client. Never open it a second time.
                   bool reopen = false;
                   const auto sequence = next_open_sequence(cs, channel, reopen);
                   const auto fragments = aoc::net::NpcEmitter::open_fragments(payload, split, channel, sequence);
                   if (!send_kept(cs, cs.addr, client_key, channel, fragments)) {
                       cs.population_channels.abandon(actor.ObjectId);
                       return in.reply("Probe send failed; STOP this client check and reconnect for cleanup");
                   }
                   spdlog::warn("[CampPropProbe] {} {} ch={} actor={:#x} at ({:.1f},{:.1f},{:.1f}), yaw=0; client acceptance UNVERIFIED",
                                client_key, asset->name, channel, actor.ObjectId, x, y, z);
                   // Nothing here learns whether the client drew the prop, so the
                   // reply tells the tester what to look for.
                   in.reply(fmt::format("Sent {}: look on the ground about {:.0f} m away, at ({:.1f},{:.1f},{:.1f}). "
                                        "The server cannot see whether your client draws it; note what you see. "
                                        "One of each kind per login: log out and back in to send it again.",
                                        asset->sight, std::abs(asset->offset_x_cm) / 100.0, x, y, z));
               }}, dev_tools_enabled);
    table.add({"!grant", "<ability|#n> [slot] [bank]",
               "puts an ability on the bar, by name, by part of one or by list number",
               [this, &cs, &state, client_key](const ChatCommandInvocation& in,
                                               const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Which ability? e.g. !grant Mage_Meteor 8");
                   // The numbers are at the end; the name is what is left.
                   size_t words = in.size();
                   std::vector<uint32_t> numbers;
                   while (words > 1) {
                       const auto value = in.number(words - 1);
                       if (!value) break;
                       numbers.insert(numbers.begin(), *value);
                       --words;
                   }
                   const auto name = in.join(0, words);
                   const aoc::abilities::AbilityDefinition* found = nullptr;
                   if (ChatCommandTable::is_pick(name)) {
                       uint64_t picked = 0;
                       if (const auto refusal = ChatCommandTable::pick(name, cs.grant_choices, "!grant", picked);
                           !refusal.empty())
                           return in.reply(refusal);
                       found = ability_catalog().find(picked);
                   } else {
                       const auto candidates = ability_catalog().matching(name);
                       // More than one is a choice, not a miss. "Meteor" is
                       // four records, and answering "No ability matches"
                       // stopped a live test at the name without saying
                       // why (docs/open-defects.md). So it is a numbered
                       // list, ten at most like !giveitem's, and `!grant #n`
                       // takes one, with the slot and bank as before.
                       if (candidates.size() > 1) {
                           const auto shown = std::min<size_t>(candidates.size(), 10);
                           in.reply(std::to_string(candidates.size()) + " abilities match \"" + name + "\"" +
                                    (candidates.size() > shown ? ", closest " + std::to_string(shown) : "") +
                                    " — pick one with !grant #n [slot] [bank]:");
                           cs.grant_choices.clear();
                           for (size_t i = 0; i < shown; ++i) {
                               cs.grant_choices.push_back(candidates[i]->id);
                               in.reply("  #" + std::to_string(i + 1) + "  " + candidates[i]->name +
                                        fmt::format("  ({:#x})", candidates[i]->id));
                           }
                           return;
                       }
                       if (!candidates.empty()) found = candidates.front();
                   }
                   if (!found) return in.reply("No ability matches \"" + name + "\"");
                   // The hotbar the player sees counts from one; the wire
                   // counts from zero, the way a captured drag does.
                   const auto slot = numbers.empty() ? 0
                       : static_cast<int32_t>(std::max<uint32_t>(numbers[0], 1) - 1);
                   const auto bank = numbers.size() > 1
                       ? static_cast<int32_t>(std::max<uint32_t>(numbers[1], 1) - 1) : 0;
                   aoc::protocol::emit::ActionbarSlot placed;
                   placed.use_type = 1;     // EActionbarUseType: an ability
                   placed.ability_id = found->id;
                   placed.bank = bank;
                   placed.slot = slot;
                   // Recorded, not only placed: the tree decides the
                   // loadout now, so an ability it does not grant is one
                   // this server would refuse the trigger for.
                   auto& granted = granted_abilities_[state.identity.id];
                   if (std::find(granted.begin(), granted.end(), found->id) == granted.end())
                       granted.push_back(found->id);
                   // And sent: `refresh_abilities` is the one resend three
                   // seconds after login and does nothing after it, so a
                   // grant diffs and re-sends the arrays itself, the way a
                   // purchase does -- otherwise the client's `HasAbility`
                   // (protocol-ref) refuses what is now on the bar. While
                   // the loadout was every active of the class the arrays
                   // already held `Mage_Meteor`, which hid this.
                   resend_known_abilities(cs, cs.addr, client_key, "a game master's grant");
                   auto& bar = stored_.bar(state.identity.id);
                   // One place, one thing: whatever was there is replaced,
                   // and the same ability is not left lying somewhere else.
                   bar.erase(std::remove_if(bar.begin(), bar.end(), [&](const auto& held) {
                       return (held.bank == placed.bank && held.slot == placed.slot)
                           || held.ability_id == placed.ability_id; }), bar.end());
                   bar.push_back(placed);
                   stored_.save_actionbar(state.identity.id);
                   push_actionbar(cs, cs.addr, client_key, state);
                   spdlog::info("[Actionbar] {} granted {} ({:#x}) to bank {} slot {}",
                                state.identity.name, found->name, found->id, bank, slot);
                   in.reply(found->name + " on slot " + std::to_string(slot + 1)
                            + (bank ? " of bank " + std::to_string(bank + 1) : ""));
               }});
    // A class kit on the bar in one go, for playing it through: every
    // active of the character's class, twenty-four to a page -- the
    // twelve slots of bank 0 and the twelve of bank 1, the two rows the
    // default keys reach. What was on those two rows goes; the pet's own
    // abilities stay off, its bar is its own.
    table.add({"!fillbar", "[page]", "puts the class's abilities on the action bar, 24 a page",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return;
                   const int page = std::max(1, static_cast<int>(in.number(0).value_or(1)));
                   std::vector<const aoc::abilities::AbilityDefinition*> kit;
                   for (const auto ability_id : ability_catalog().of_class(state->identity.class_name)) {
                       const auto* ability = ability_catalog().find(ability_id);
                       if (!ability || ability->name.find("_Pet_") != std::string::npos ||
                           ability->name.find("Debug") != std::string::npos)
                           continue;
                       kit.push_back(ability);
                   }
                   constexpr size_t kPerPage = 24, kPerBank = 12;
                   const size_t pages = (kit.size() + kPerPage - 1) / kPerPage;
                   const size_t from = static_cast<size_t>(page - 1) * kPerPage;
                   if (from >= kit.size())
                       return in.reply(state->identity.class_name + " has " + std::to_string(kit.size()) +
                                       " abilities, " + std::to_string(pages) + " page(s)");
                   auto& bar = stored_.bar(state->identity.id);
                   bar.erase(std::remove_if(bar.begin(), bar.end(),
                                            [](const auto& held) { return held.bank <= 1; }), bar.end());
                   std::string placed_names;
                   // Granted as well as placed. The tree decides the
                   // loadout, so an ability this server has not granted
                   // is one it refuses the trigger for and the client
                   // will not even send -- which is what "all the
                   // abilities do nothing" was: a full bar of a class
                   // kit none of which was owned. `!grant` has recorded
                   // its one ability this way all along.
                   auto& granted = granted_abilities_[state->identity.id];
                   for (size_t i = 0; i < kPerPage && from + i < kit.size(); ++i) {
                       aoc::protocol::emit::ActionbarSlot placed;
                       placed.use_type = 1;     // EActionbarUseType: an ability
                       placed.ability_id = kit[from + i]->id;
                       placed.bank = static_cast<int32_t>(i / kPerBank);
                       placed.slot = static_cast<int32_t>(i % kPerBank);
                       bar.push_back(placed);
                       if (std::find(granted.begin(), granted.end(), placed.ability_id) == granted.end())
                           granted.push_back(placed.ability_id);
                       spdlog::info("[Actionbar] {} bank {} slot {}: {}", state->identity.name,
                                    placed.bank, placed.slot, kit[from + i]->name);
                       placed_names += (placed_names.empty() ? "" : ", ") + kit[from + i]->name;
                   }
                   // Stored the way `!grant` stores its one slot; a store
                   // that fails is logged by the persistence's own guard
                   // ("Cannot store the bar of ...") and the bar still goes out.
                   stored_.save_actionbar(state->identity.id);
                   // The client only offers what its KnownAbilities says
                   // it has, so the grants have to reach it before the
                   // bar means anything. `refresh_abilities` is the one
                   // resend three seconds after login and does nothing
                   // after it, so the arrays are diffed and re-sent the
                   // way `!grant` and a purchase re-send them.
                   resend_known_abilities(cs, cs.addr, client_key, "a game master's !fillbar");
                   push_actionbar(cs, cs.addr, client_key, *state);
                   in.reply("Page " + std::to_string(page) + " of " + std::to_string(pages)
                            + ", granted and placed: " + placed_names);
               }});
    table.add({"!spawn", "[archetype|dummy] [count] [level] [rank] [data|hostile|defensive|passive|stationary] "
                         "[front <m> | at <x> <y> <z>]",
               "spawns fightable NPCs on an arc ahead of where you look, or around a point; any creature class "
               "of !mobs goes through !mob, and only such a class takes hostile or defensive (a roster archetype "
               "is a captured template that never fights); `dummy` is a training dummy that never moves or "
               "swings and logs every hit",
               [this, &cs, &state, client_key](const ChatCommandInvocation& in, const ChatCommandTable& table) {
                   const auto has_template = [this](const std::string& name) {
                       return roster_entry_for(name) != nullptr;
                   };
                   // A name the roster has no captured template for is a
                   // creature class of the catalog (`!mobs`): `!mob` spawns
                   // it on the verified stat route, with its own bounds, its
                   // search and its close-match suggestions for a name it
                   // does not know. Roster names and `dummy` stay below
                   // (world/mob_spawn.cpp, `spawn_names_a_class`). `!mob` is
                   // in this table (monster_commands.inl, included below).
                   if (aoc::world::spawn_names_a_class(in, has_template)) {
                       for (const auto& command : table.commands())
                           if (command.name == "!mob")
                               return command.run(ChatCommandInvocation{in.arguments, in.reply, in.warn}, table);
                   }
                   if (!cs.position_current)
                       return in.reply("The server does not know where you are standing yet");
                   // The words are parsed once, by the tested parser
                   // (world/mob_spawn.cpp, `parse_spawn_words`).
                   const auto words = aoc::world::parse_spawn_words(
                       in, {static_cast<uint32_t>(kGmSpawnLimit), kGmSpawnLevelMax,
                            static_cast<int>(kGmSpawnRankMax), kGmSpawnFrontMaxM});
                   if (!words.error.empty()) return in.reply(words.error);
                   const auto could_not = [&](const std::string& name) {
                       in.reply("Could not spawn " + name + " -- archetypes: " + spawn_archetypes());
                   };
                   // A name still here without a template is a first word
                   // `!mob` reads as an option (`!spawn auto`). The spawn is
                   // queued (`spawn_for_gm`), so it failed in the log only,
                   // under a reply that said "Spawning auto x1" (bot pass,
                   // 2026-10-10): the name is refused before it is queued.
                   if (aoc::world::spawn_lacks_template(words, has_template))
                       return could_not(words.archetype);
                   // `!spawn dummy`: a training dummy, drawn as a goblin the
                   // client can attack (world/npc.h, `NpcPlacement::dummy`).
                   const bool dummy = words.dummy;
                   // The roster names the archetypes that have a captured
                   // template; anything else has no ActorOpen to replay.
                   const auto archetype = dummy ? dummy_archetype()
                                        : words.named ? words.archetype : default_spawn_archetype();
                   if (archetype.empty())
                       return in.reply("No NPC archetype is available to spawn");
                   // Where: `front <m>` on the arc that far ahead of
                   // where the character looks, `at <x> <y> <z>` on the
                   // arc through that point; neither is 5 m ahead
                   // (net/world_view.h).
                   const bool front = words.front_m.has_value();
                   const bool at_point = words.at_point;
                   const auto count = words.count;
                   const auto level = words.level;
                   const auto rank = words.rank;
                   const bool behaviour_given = words.behaviour_given;
                   aoc::world::MobSpawnStyle style;
                   style.behaviour = words.behaviour;
                   // In the world for everyone, as `!mob`'s are (`spawn_for_gm`).
                   style.template_in_world = true;
                   const auto& me = *cs.position_current;
                   const std::array<double, 3>& point = words.at;
                   const auto spots = at_point
                       ? aoc::net::arc_through(me[0], me[1], point[0], point[1], static_cast<int>(count),
                                               kGmSpawnSpread)
                       : aoc::net::arc_ahead(me[0], me[1], cs.facing_deg,
                                             front ? *words.front_m * 100.0 : kGmSpawnDistance,
                                             static_cast<int>(count), kGmSpawnSpread);
                   for (const auto& spot : spots)
                       if (!aoc::net::valid_character_position({spot.x, spot.y, at_point ? point[2] : me[2]}))
                           return in.reply("Outside the world: (" + std::to_string(spot.x) + ", " +
                                           std::to_string(spot.y) + ")");
                   const auto spawned = spawn_for_gm(cs, client_key, archetype,
                                                     static_cast<int>(count), static_cast<int>(level),
                                                     static_cast<int>(rank),
                                                     aoc::net::NpcSpawnMode::CapturedTemplate, 0, {},
                                                     at_point ? &point : nullptr, &spots, {}, dummy, style);
                   if (spawned.empty()) return could_not(archetype);
                   if (dummy)
                       spdlog::info("[Console] !spawn dummy {}: {} training dummies ({}), {} health each",
                                    state.identity.name, count, spawned, aoc::world::kTrainingDummyHealth);
                   in.reply("Spawning " + (dummy ? "training dummy (" + archetype + ")" : archetype) + " x" +
                            std::to_string(count)
                            + (level ? " at level " + std::to_string(level) : "")
                            + (rank ? " rank " + std::to_string(rank) : "")
                            + (behaviour_given ? std::string(" ") + aoc::world::behaviour_name(style.behaviour) : "")
                            + (at_point ? fmt::format(" around ({:.0f}, {:.0f}, {:.0f})", point[0], point[1],
                                                      point[2])
                                        : fmt::format(" {:.0f} m ahead", (front ? *words.front_m * 100.0
                                                                                : kGmSpawnDistance) / 100.0))
                            + " (" + spawned + ")");
               }});
    // The "beside" offset every GM teleport-near-a-point command uses:
    // 3 m to the side, not on top of the target, and its own z + 150 cm
    // so a rise in the terrain does not land the teleport underground
    // (plan: docs/gm-mode.md "Teleport"). Named once, used by both !tp's
    // own archetype branch and !rares' own "tp" sub-command (item 8).
    static constexpr double kTeleportBesideOffsetCm = 300.0;
    static constexpr double kTeleportBesideUpCm = 150.0;
    // Server->client teleport: a ClientAdjustPosition correction steers
    // the client there live, echoing each incoming move's own timestamp
    // instead of acking it until the client's reported position lands
    // within 300 cm of the target (docs/gm-mode.md "Teleport").
    table.add({"!tp", "<x> <y> <z> | <archetype>",
               "teleports to a point in cm, or 3 m beside the nearest live archetype match",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !tp <x> <y> <z> | !tp <archetype>");
                   aoc::net::CharacterPosition target{};
                   std::string beside;
                   // Three words are coordinates only when all three
                   // actually parse as numbers; a three-word archetype
                   // name falls through to the archetype branch instead
                   // of being refused as a bad coordinate triple.
                   double parsed[3] = {0, 0, 0};
                   bool as_coordinates = in.size() == 3;
                   for (size_t axis = 0; axis < 3 && as_coordinates; ++axis) {
                       const auto& word = in.arguments[axis];
                       const auto result = std::from_chars(
                           word.data(), word.data() + word.size(), parsed[axis]);
                       as_coordinates = result.ec == std::errc{} && result.ptr == word.data() + word.size();
                   }
                   if (as_coordinates) {
                       target = player_landing(parsed[0], parsed[1], parsed[2]);   // on the floor there, never under it
                   } else {
                       if (!cs.position_current)
                           return in.reply("The server does not know where you are standing yet");
                       const auto archetype = in.join(0, in.size());
                       const PopulationActor* nearest = nullptr;
                       double nearest_dist2 = 0;
                       for (const auto& [actor, entry] : population_actors_) {
                           if (aoc::world::MonsterCatalog::lower(entry.placement.archetype) !=
                               aoc::world::MonsterCatalog::lower(archetype)) continue;
                           const auto* npc = npc_combat_.find(actor);
                           if (!npc || !npc->alive()) continue;
                           const double dx = entry.placement.x_cm - (*cs.position_current)[0];
                           const double dy = entry.placement.y_cm - (*cs.position_current)[1];
                           const double dz = entry.placement.z_cm - (*cs.position_current)[2];
                           const double dist2 = dx * dx + dy * dy + dz * dz;
                           if (!nearest || dist2 < nearest_dist2) { nearest = &entry; nearest_dist2 = dist2; }
                       }
                       if (!nearest) return in.reply("No live \"" + archetype + "\" in this world");
                       target = {nearest->placement.x_cm + kTeleportBesideOffsetCm, nearest->placement.y_cm,
                                 nearest->placement.z_cm + kTeleportBesideUpCm};
                       beside = " beside " + archetype;
                   }
                   if (const auto refused = teleport_player(client_key, target[0], target[1], target[2]))
                       return in.reply(*refused);
                   in.reply(fmt::format("Teleporting to ({:.0f}, {:.0f}, {:.0f})",
                                        target[0], target[1], target[2]) + beside);
               }});
    // Stage 1 of the actor path (docs/gathering-wire.md "Actor-Pfad
    // (GatherableActor)"): a GM-spawned node, 3 m from the caller --
    // the same beside-offset !tp's own archetype branch uses above.
    // Only spawns a kind with a PlayerInteractDefinition id
    // (GatherableActorPidCatalog, 339 of the export's 454 defs); the
    // rest have no interaction to open on the wire. The command only
    // registers the node
    // (client_mu_ is held here, gm_commands is called from
    // handle_chat_message); the tick delivers it.
    table.add({"!gatherable", "<name|0xdef|list [text]> [rarity 0-6]",
               "spawns a GatherableActor node 3 m from you, or lists the kinds matching a text",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !gatherable <name|0xdef|list> [rarity 0-6]");
                   if (in.arguments[0] == "list") {
                       // 339 kinds since the PID export: filtered, a
                       // screenful at most.
                       constexpr size_t kMaxListed = 15;
                       const auto lower = [](std::string text) {
                           for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                           return text;
                       };
                       const auto filter = lower(in.join(1, in.size()));
                       size_t matched = 0;
                       for (const auto& kind : gatherable_actors().known_kinds()) {
                           if (!filter.empty() && lower(kind.label).find(filter) == std::string::npos &&
                               lower(kind.def_name).find(filter) == std::string::npos)
                               continue;
                           if (++matched <= kMaxListed)
                               in.reply(fmt::format("  {}  ({:#x})", kind.label, kind.def_id));
                       }
                       if (matched == 0)
                           return in.reply("No gatherable kind matches \"" + filter + "\"");
                       if (matched > kMaxListed)
                           return in.reply(fmt::format("{} kinds match, {} shown -- narrow it with "
                                                       "!gatherable list <text>, e.g. copper, oak, ruby",
                                                       matched, kMaxListed));
                       return in.reply(fmt::format("{} kind(s)", matched));
                   }
                   if (!cs.position_current)
                       return in.reply("The server does not know where you are standing yet");
                   const auto rarity_arg = in.number(in.size() - 1);
                   const bool trailing_rarity = rarity_arg.has_value() && *rarity_arg <= 6;
                   const auto name = in.join(0, trailing_rarity ? in.size() - 1 : in.size());
                   const auto def_id = gatherable_actors().resolve_name(name);
                   if (!def_id) return in.reply("Unknown gatherable \"" + name + "\" -- try !gatherable list <text>");
                   const auto rarity = static_cast<uint8_t>(trailing_rarity ? *rarity_arg : 0u);
                   const auto& from = *cs.position_current;
                   const double x = from[0] + 300.0, y = from[1];
                   // A node stands on the ground, and a character's
                   // reported z is the middle of its capsule, 74.7 cm over
                   // its feet (terrain_heights.h, header comment): the
                   // surface nearest the feet (resource_floor_z).
                   const double feet = from[2] - aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm;
                   const double z = resource_floor_z(x, y, feet).value_or(feet);
                   const auto result = gatherable_actors().spawn(*def_id, rarity, x, y, z);
                   if (!result.ok)
                       return in.reply("Could not spawn \"" + name + "\": " + result.error +
                                       " -- see !gatherable list <text>");
                   in.reply(fmt::format("Spawning {} ({:#x}) rarity {} at ({:.0f},{:.0f},{:.0f}), actor {:#x}",
                                        result.def_name, *def_id, static_cast<unsigned>(rarity), x, y, z,
                                        result.actor));
               }});
    // Stage 2 of rare gatherable spawns (docs/gathering-wire.md "Stage
    // 2: the spawn worker"): read-only, answered entirely from
    // GatherableSpawnApplier's own standing set -- never a live round
    // trip into the worker thread. Rarity is shown as the raw number,
    // no name lookup, the same as !gatherable's own spawn reply.
    table.add({"!rares", "[text] | tp <n> | reroll",
               "the 10 nearest standing rare spawns, filtered by text; tp to one from the last list; reroll every row",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!gatherable_spawn_runtime_) return in.reply("The rare spawn worker is not running");
                   auto& applier = gatherable_spawn_runtime_->applier();
                   if (!in.empty() && in.arguments[0] == "reroll") {
                       gatherable_spawn_runtime_->service().request_reroll();
                       return in.reply("Requested a reroll for every rare spawner row");
                   }
                   if (!in.empty() && in.arguments[0] == "tp") {
                       const auto n = in.number(1);
                       if (!n || *n == 0 || *n > cs.rares_choices.size())
                           return in.reply(cs.rares_choices.empty()
                                               ? "Nothing to teleport to yet; run !rares first"
                                               : "The last !rares list had only " +
                                                     std::to_string(cs.rares_choices.size()) + " entries");
                       const auto position = applier.position_of(cs.rares_choices[*n - 1]);
                       if (!position) return in.reply("That entry is no longer standing");
                       // The same beside-offset !tp's own archetype
                       // branch uses (kTeleportBesideOffsetCm/Up, above).
                       const aoc::net::CharacterPosition target{(*position)[0] + kTeleportBesideOffsetCm,
                                                                (*position)[1],
                                                                (*position)[2] + kTeleportBesideUpCm};
                       if (const auto refused = teleport_player(client_key, target[0], target[1], target[2]))
                           return in.reply(*refused);
                       return in.reply(fmt::format("Teleporting to ({:.0f}, {:.0f}, {:.0f}) beside rare spawn #{}",
                                                   target[0], target[1], target[2], *n));
                   }
                   if (!cs.position_current)
                       return in.reply("The server does not know where you are standing yet");
                   const auto filter = in.join(0, in.size());
                   constexpr size_t kMaxListed = 10;
                   const auto nearby = applier.nearest((*cs.position_current)[0], (*cs.position_current)[1],
                                                       kMaxListed, filter);
                   cs.rares_choices.clear();
                   if (nearby.empty())
                       return in.reply(filter.empty() ? "No rare spawns standing right now"
                                                      : "No standing rare spawn matches \"" + filter + "\"");
                   size_t index = 0;
                   for (const auto& n : nearby) {
                       cs.rares_choices.push_back(n.placement_id);
                       // The bearing from here to the entry, in the same
                       // yaw convention aim_walk() already turns into a
                       // heading (world/npc_walk.h, item 8).
                       const double dx = n.x_cm - (*cs.position_current)[0], dy = n.y_cm - (*cs.position_current)[1];
                       const double bearing = aoc::world::heading_deg(dx, dy);
                       in.reply(fmt::format("  #{} {} rarity {}, {:.0f} m, bearing {:.0f}{}", ++index, n.def_name,
                                            static_cast<unsigned>(n.rarity), n.distance_cm / 100.0, bearing,
                                            n.harvested ? ", harvested" : ""));
                   }
                   const auto totals = applier.world_totals();
                   std::string reroll_line;
                   if (totals.next_reroll_at_seconds) {
                       const double minutes = (*totals.next_reroll_at_seconds - synchronized_seconds()) / 60.0;
                       reroll_line = fmt::format(", next re-roll in {:.0f} min", minutes);
                   }
                   in.reply(fmt::format("World: {}/{} standing{}", totals.standing, totals.quota, reroll_line));
               }});
    // GM resource-node controls for a gathering test (net/gathering/
    // resource_controls.h, docs/chat-commands.md "!res"): spawn, respawn,
    // despawn, harvest one node or a circle of them, reset them all. A dev
    // command: refused on a server without dev tools.
    table.add_dev_command({"!res", "kinds|spawn|near|info|respawn|despawn|harvested|set|area|reset ... (!res help)",
               "resource nodes: spawn one at a spot, respawn/despawn/harvest one or a circle, reset them all",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   std::optional<std::array<double, 3>> here;
                   if (cs.position_current)
                       here = std::array<double, 3>{(*cs.position_current)[0], (*cs.position_current)[1],
                                                    (*cs.position_current)[2]};
                   resource_caller_ = client_key;
                   resource_controls_.command(in.arguments, here, in.reply);
                   resource_caller_.clear();
               }}, dev_tools_enabled);
    // The first live move of a creature (docs/open-defects.md, "Creatures
    // do not chase"): one movement update, retail's shape plus handle 67
    // at rest (docs/replicated-movement.md, "Handle 67 is half of
    // `Moving`"), so that whatever the client does with it is about that
    // one update. The server's own position moves with it -- x is what a
    // swing's reach is measured from -- so walking up to the new spot
    // and being hit is the proof that server and client agree. A failed
    // send puts it back. The words switch one thing each, in the order
    // the live test tries them when nothing moves (npc_movement.inl).
    table.add({"!nudge", "[dx_cm=300] [reliable] [h2] [h31]",
               "moves the last !spawnmonster creature along x with one movement update",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   NpcMoveOptions how;
                   std::vector<double> numbers;
                   if (const auto error = parse_move_words(in, how, numbers); !error.empty())
                       return in.reply(error + ". Usage: !nudge [dx_cm=300] [reliable] [h2] [h31]");
                   const double asked = numbers.empty() ? 300.0 : numbers[0];
                   if (numbers.size() > 1 || std::abs(asked) > 5000.0)
                       return in.reply("One distance, at most 5000 cm either way");
                   std::string found;
                   auto* npc = movement_subject(cs, found);
                   if (!npc) return in.reply("Nothing to move: " + found);
                   npc_walkers_.erase(npc->actor_guid);   // a nudge ends a walk
                   const double yaw = npc_facing(*npc);
                   // It keeps the height it stands at above the ground: on
                   // a slope it rises or falls with it (world/terrain_heights.h).
                   // With the structures (`collision.enabled`), over the
                   // floors and never into a rock or a wall: as far along
                   // x as the ground lets it (`aoc::world::step_creature`).
                   double dx = asked, dy = 0.0;
                   double rise = terrain().rise(npc->x, npc->y, npc->x + dx, npc->y).value_or(0.0);
                   if (creature_ai().collision.enabled) {
                       // Off every floor within a step, put on the nearest
                       // first (a node town's creature is not); with none
                       // near, the landscape's rise, never into a solid
                       // (`aoc::world::open_step`).
                       const double standing = aoc::world::standing_height_of(npc->monster_definition);
                       const auto step = aoc::world::step_creature(world_ground(), npc->x, npc->y,
                                                                   npc->z - standing, npc->x + asked, npc->y,
                                                                   npc_agent(*npc), false, !on_node_platform(*npc));
                       if (step.known) {
                           dx = step.x - npc->x;
                           dy = step.y - npc->y;
                           rise = step.feet_z + standing - npc->z;
                           if (step.obstructed)
                               in.reply(fmt::format("The ground stops it after {:+.0f} of {:+.0f} cm", dx, asked));
                       } else {
                           const double from[3] = {npc->x, npc->y, npc->z - standing};
                           const double to[3] = {npc->x + dx, npc->y, npc->z + rise - standing};
                           if (!aoc::world::open_step(world_ground(), from, to, npc_agent(*npc))) {
                               dx = 0.0;
                               rise = 0.0;
                               in.reply("A structure or a solid stands in its way: it stays where it is");
                           }
                       }
                   }
                   npc->x += dx;
                   npc->y += dy;
                   npc->z += rise;
                   npc_combat_.moved(npc->actor_guid);
                   size_t bits = 0;
                   if (!send_npc_movement_with_watchers(cs, client_key, *npc, yaw, 0, 0, how, &bits)) {
                       npc->x -= dx;
                       npc->y -= dy;
                       npc->z -= rise;
                       npc_combat_.moved(npc->actor_guid);
                       return in.reply("The update for " + npc->id + " could not be sent (" +
                                       describe_move(how) + "); it stays where it was");
                   }
                   npc_facing_[npc->actor_guid] = yaw;
                   const auto channel = channel_for(cs, npc->actor_guid, npc->channel);
                   spdlog::info("[Movement] !nudge {} {:+.0f} cm to ({:.2f}, {:.2f}, {:.2f}) on ch {}: one {} "
                                "update, {} bits ({})", npc->id, dx, npc->x, npc->y, npc->z, channel,
                                describe_move(how), bits, found);
                   in.reply(fmt::format("{} ({}) moved {:+.0f} cm along x to ({:.2f}, {:.2f}, {:.2f}) m, "
                                        "yaw {:.0f}. One {} update on ch {}, {} bits.",
                                        npc->id, found, dx, npc->x / 100.0, npc->y / 100.0,
                                        npc->z / 100.0, yaw, describe_move(how), channel, bits));
               }});
    // A walk, not a teleport: the same creature toward where the player
    // stands now, at the height it already has, stepped by measured time
    // from the combat loop with an update every 62.5 ms and one at rest
    // at the end (world/npc_walk.h). It stops two metres short.
    table.add({"!walk", "[seconds=3] [cm_per_s=600] [reliable] [h2] [h31]",
               "walks the last !spawnmonster creature toward you, an update every 62.5 ms",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   NpcMoveOptions how;
                   std::vector<double> numbers;
                   if (const auto error = parse_move_words(in, how, numbers); !error.empty())
                       return in.reply(error + ". Usage: !walk [seconds=3] [cm_per_s=600] [reliable] [h2] [h31]");
                   const double seconds = numbers.size() > 0 ? numbers[0] : 3.0;
                   const double speed = numbers.size() > 1 ? numbers[1] : 600.0;
                   if (numbers.size() > 2 || !(seconds > 0 && seconds <= 30) || !(speed > 0 && speed <= 3000))
                       return in.reply("Seconds up to 30 and a speed up to 3000 cm/s");
                   if (!cs.position_current)
                       return in.reply("The server does not know where you are standing yet");
                   std::string found;
                   auto* npc = movement_subject(cs, found);
                   if (!npc) return in.reply("Nothing to walk: " + found);
                   const auto& to = *cs.position_current;
                   NpcWalker walker;
                   walker.client_key = client_key;
                   walker.how = how;
                   walker.walk = aoc::world::start_walk(npc->x, npc->y, npc->z, to[0], to[1], speed,
                                                        seconds, kWalkStopShortCm, npc_facing(*npc));
                   // One leg, stopping two metres short of the GM
                   // (`aoc::world::step_walk_path`).
                   walker.final_stop_short_cm = kWalkStopShortCm;
                   walker.last_step = std::chrono::steady_clock::now();
                   walker.from_x = npc->x;
                   walker.from_y = npc->y;
                   const double distance = std::hypot(to[0] - npc->x, to[1] - npc->y);
                   npc_walkers_[npc->actor_guid] = walker;
                   spdlog::info("[Movement] !walk {} from ({:.0f}, {:.0f}, {:.0f}) toward ({:.0f}, {:.0f}), "
                                "{:.0f} cm off, {:.1f} s at {:.0f} cm/s, yaw {:.1f} ({}; {})", npc->id, npc->x,
                                npc->y, npc->z, to[0], to[1], distance, seconds, speed, walker.walk.yaw_deg,
                                describe_move(how), found);
                   // Along the ground where the heights file has it
                   // (`settle_height`), else at the height it stands at.
                   const auto height = terrain().ground(npc->x, npc->y)
                       ? fmt::format("from z {:.2f} m along the ground", npc->z / 100.0)
                       : fmt::format("z kept at {:.2f} m", npc->z / 100.0);
                   in.reply(fmt::format("{} ({}) walks toward you: {:.1f} m off, up to {:.1f} s at {:.0f} cm/s, "
                                        "stopping {:.0f} m short. Updates every 62.5 ms ({}), {}.",
                                        npc->id, found, distance / 100.0, seconds, speed,
                                        kWalkStopShortCm / 100.0, describe_move(how), height));
               }});
    // A hit record's effects on the creature `!nudge` moves, landed as an
    // ability's own landing lands them (`land_effects`): what it puts on,
    // with its locks, whatever the GM's class. A Tank cannot Kick, and the
    // live test of #36 could not trip a creature for want of it;
    // `!hit Rogue_Kick` does (Status_Tripped).
    table.add({"!hit", "<hit record>", "lands a hit record's effects on your spawned creature",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.arguments.empty()) return in.reply("Which hit? e.g. !hit Rogue_Kick");
                   const auto* record = effect_records().hit(in.arguments.front());
                   if (!record) return in.reply("No hit record called " + in.arguments.front());
                   std::string found;
                   auto* npc = movement_subject(cs, found);
                   if (!npc) return in.reply(found);
                   land_effects(cs, cs.addr, client_key, character_states_.snapshot(client_key),
                                npc->actor_guid, 0, record->id);
                   in.reply(fmt::format("{} landed on {} ({})", record->name, npc->id, found));
               }});
    // The creature you have SELECTED dies, a world creature (a population boss, Tumok the Wretched) as much as
    // your own spawn: `!npchealth` and `!hit` act on a GM spawn alone (`movement_subject`) and the first never
    // kills, so a boss that regenerates faster than a GM wounds it could not be killed to see what its death
    // does (the totem tree, an attached character, goes when its owner dies: `tick_population_slots`). Which
    // creature may be slain is `choose_slay_target` (world/npc_slay.h); the kill is `gm_kill_creature`, the one
    // the dev API's `creature.kill` runs: the death is journaled for `take_deaths`, every watcher is told, and
    // nobody is credited (no experience, loot, quest or node experience, no killer picked).
    table.add({"!slay", "", "kills the creature you have selected",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool selected = cs.active_target.is_valid();
                   const auto choice = aoc::world::choose_slay_target(
                       npc_combat(), selected ? std::optional<uint64_t>(cs.active_target.ObjectId) : std::nullopt,
                       selected && caravans_.is_wagon(cs.active_target.ObjectId));
                   if (!choice.creature) return in.reply(choice.refusal);
                   const auto actor = choice.creature->actor_guid;
                   const auto id = choice.creature->id;
                   const int32_t before = choice.creature->health;
                   const int32_t maximum = choice.creature->max_health;
                   if (!gm_kill_creature(actor).killed) return in.reply(id + " could not be killed. Nothing changed.");
                   spdlog::info("[GM] !slay: {} killed ({} of {})", id, before, maximum);
                   in.reply(fmt::format("{} killed ({} of {} health)", id, before, maximum));
               }});
    // The same creature's health, set to a share of its maximum: how a GM
    // reaches a boss's health steps -- the Harbinger commanders' 65% and 30%
    // (abilities/commander_kit.h) on 4,048,600 health -- without hours of
    // blows. Lowered by a blow of the difference that cannot kill
    // (`NpcCombatWorld::strike`, at least 1 left), raised by `restore`;
    // every watcher is told, as regeneration tells them
    // (`replicate_npc_health`). Nobody is put on its hate map.
    table.add({"!npchealth", "<percent 1-100>", "sets your spawned creature's health to a share of its maximum",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   double percent = -1;
                   if (!in.arguments.empty()) {
                       try {
                           percent = std::stod(in.arguments.front());
                       } catch (const std::exception&) {
                           percent = -1;
                       }
                   }
                   if (!(percent >= 1 && percent <= 100)) return in.reply("A share from 1 to 100, e.g. !npchealth 60");
                   std::string found;
                   auto* npc = movement_subject(cs, found);
                   if (!npc) return in.reply(found);
                   const auto actor = npc->actor_guid;
                   const auto id = npc->id;
                   const int32_t before = npc->health;
                   const int32_t wanted = std::clamp<int32_t>(
                       static_cast<int32_t>(std::lround(static_cast<double>(npc->max_health) * percent / 100.0)), 1,
                       std::max<int32_t>(1, npc->max_health));
                   if (wanted < before) npc_combat_.strike(actor, before - wanted);
                   else if (wanted > before) npc_combat_.restore(actor, static_cast<float>(wanted - before));
                   const auto* after = npc_combat().find(actor);
                   if (!after) return in.reply(id + " is gone");
                   for (auto& [watcher_key, watcher] : clients_)
                       if (watching(watcher, *after)) replicate_npc_health(watcher, watcher.addr, watcher_key, actor);
                   spdlog::info("[GM] !npchealth: {} health {} -> {} of {}", id, before, after->health,
                                after->max_health);
                   in.reply(fmt::format("{}: health {} -> {} of {} ({:.0f}%) ({})", id, before, after->health,
                                        after->max_health,
                                        100.0 * after->health / std::max<int32_t>(1, after->max_health), found));
               }});
    // The same hit record, landed on the GM's own character instead of
    // the spawned creature: the caster's actor id (`character_actor`),
    // the one a self-cast ability's own landing uses (`strike_self`,
    // `land_on_self`), so the effect sits in the character's
    // `status_effects` and shows under their own vitals
    // (`show_character_effect`) rather than a health bar. The live test
    // of 2026-09-24 asked for Stealth on demand with nothing to swing at:
    // `!hitme Rogue_Stealth_Apply` puts Rogue_Advantage and Rogue_Stealth
    // on the caster (design/effect-records.json, `hits`).
    table.add({"!hitme", "<hit record>", "lands a hit record's effects on yourself",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.arguments.empty()) return in.reply("Which hit? e.g. !hitme Rogue_Stealth_Apply");
                   const auto* record = effect_records().hit(in.arguments.front());
                   if (!record) return in.reply("No hit record called " + in.arguments.front());
                   const auto before = character_states_.snapshot(client_key);
                   if (!before) return in.reply("No character");
                   if (before->dead) return in.reply("You are dead; effects take no hold");
                   land_effects(cs, cs.addr, client_key, before, character_actor(client_key), 0, record->id);
                   // `land` bails out silently on a dead target and on its
                   // own requirement refusing (effect_engine.h, `alive`,
                   // `apply_hit`), so the only proof it put anything on is
                   // `status_effects` itself: the names present after that
                   // were not present before (`StatusEffect::name`),
                   // counting each stack once, the way `!hurt` reads a
                   // before/after snapshot rather than trusting the call.
                   const auto after = character_states_.snapshot(client_key);
                   std::vector<std::string> added;
                   if (after) {
                       auto remaining = before->status_effects;
                       for (const auto& effect : after->status_effects) {
                           const auto it = std::find_if(remaining.begin(), remaining.end(),
                                                        [&](const auto& b) { return b.name == effect.name; });
                           if (it != remaining.end()) remaining.erase(it);
                           else added.push_back(effect.name);
                       }
                   }
                   if (added.empty()) return in.reply(record->name + " did not land on you");
                   std::string on;
                   for (const auto& name : added) on += (on.empty() ? "" : ", ") + name;
                   in.reply(fmt::format("{} landed on you: {}", record->name, on));
               }});
    // The same creature forgets its fight and walks home, as it does when
    // its hate map empties (`walk_home`). Beside it, it notices the GM
    // again on the next look, and the swing stops the walk: a walk home
    // met by a swing, which the live test of #36 could not reach -- the
    // tester could not get ahead of a goblin on its way home.
    table.add({"!calm", "", "your spawned creature forgets its fight and walks home",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   std::string found;
                   auto* npc = movement_subject(cs, found);
                   if (!npc) return in.reply(found);
                   // Mid-swing the combat tick finishes the job
                   // (`NpcAggro::calm`).
                   if (!npc_aggro_.calm(npc->actor_guid))
                       return in.reply(npc->id + " finishes its swing, then forgets its fight and walks home ("
                                       + found + ")");
                   walk_home(*npc);
                   const auto walk = npc_walkers_.find(npc->actor_guid);
                   const bool home_bound = walk != npc_walkers_.end() && walk->second.home;
                   in.reply(fmt::format("{} forgets its fight and {} ({})", npc->id,
                                        home_bound ? "walks home" : "stays where it is: it is home",
                                        found));
               }});
    // !threat, a creature's threat map (docs/game/threat.md 4.2): with no
    // word, the creature you have targeted if it has a map, else the
    // nearest that does; `all`, one line per creature with a map; `me`,
    // where you stand on every map you are on. Read-only.
    table.add({"!threat", "[all|me]", "a creature's threat map: ranks, threat, damage, healing, taunt",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto now = std::chrono::steady_clock::now();
                   const bool legacy = !creature_ai().targeting.soft_claim;
                   const auto name_of = [&](const std::string& key) {
                       const auto state = character_states_.snapshot(key);
                       return state && !state->identity.name.empty() ? state->identity.name : key;
                   };
                   const auto rows_of = [&](const aoc::world::NpcFight& fight) {
                       std::vector<aoc::world::threat::ThreatRow> rows;
                       for (const auto& [key, entry] : fight.hate) {
                           aoc::world::threat::ThreatRow row{name_of(key), entry.threat, entry.damage,
                                                             entry.healing, key == fight.target, 0, {}};
                           if (key == fight.forced && fight.forced_until > now)
                               row.taunt_seconds = std::chrono::duration<double>(fight.forced_until - now).count();
                           if (legacy) row.standing = entry.rank(false);
                           rows.push_back(std::move(row));
                       }
                       return rows;
                   };
                   const auto mapped = [&](uint64_t actor) -> const aoc::world::NpcFight* {
                       const auto* fight = npc_aggro_.find(actor);
                       return fight && !fight->hate.empty() ? fight : nullptr;
                   };
                   auto word = in.empty() ? std::string() : in.arguments.front();
                   for (auto& c : word) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                   if (word == "all" || word == "me") {
                       std::vector<std::string> lines;
                       std::size_t shown = 0, total = 0;
                       for (const auto& [actor, npc] : npc_combat().all()) {
                           const auto* fight = mapped(actor);
                           if (!fight || !npc.alive()) continue;
                           if (word == "me") {
                               const auto line = aoc::world::threat::format_threat_standing(
                                   npc.id, rows_of(*fight), name_of(client_key));
                               if (line.empty()) continue;
                               ++total;
                               if (shown < 20) { lines.push_back(line); ++shown; }
                               continue;
                           }
                           ++total;
                           if (shown >= 20) continue;
                           const auto table_lines = aoc::world::threat::format_threat_table(npc.id, rows_of(*fight));
                           lines.push_back(table_lines.size() > 1 ? npc.id + ": " + table_lines[1] : table_lines.front());
                           ++shown;
                       }
                       if (lines.empty())
                           return in.reply(word == "me" ? "No creature has you on its threat map"
                                                        : "No creature has a threat map");
                       if (total > shown) lines.push_back(fmt::format("... and {} more", total - shown));
                       for (const auto& line : lines) in.reply(line);
                       return;
                   }
                   if (!word.empty()) return in.reply("Usage: !threat [all|me]");
                   const aoc::world::NpcCombatant* chosen = nullptr;
                   std::string how = "your target";
                   if (cs.active_target.is_valid())
                       if (const auto* aimed = npc_combat().find(cs.active_target.ObjectId); aimed && mapped(aimed->actor_guid))
                           chosen = aimed;
                   if (!chosen) {
                       if (!cs.position_current) return in.reply("The server does not know where you are standing yet");
                       const auto& here = *cs.position_current;
                       double best = 0;
                       for (const auto& [actor, npc] : npc_combat().all()) {
                           if (!npc.alive() || !mapped(actor)) continue;
                           const double dx = npc.x - here[0], dy = npc.y - here[1], dz = npc.z - here[2];
                           const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                           if (!chosen || d < best) { chosen = &npc; best = d; }
                       }
                       how = "the nearest creature with a threat map";
                   }
                   if (!chosen) return in.reply("No creature has a threat map");
                   const auto lines = aoc::world::threat::format_threat_table(
                       chosen->id, rows_of(*mapped(chosen->actor_guid)));
                   for (const auto& line : lines) in.reply(line);
                   in.reply("(" + how + (legacy ? "; ranked on threat + damage, the legacy rule)" : ")"));
               }});
#include "net/game_server/monster_commands.inl"
// !worldevent, the world events (dynamic_events.inl, features/dynamic_events/README.md).
#include "net/game_server/dynamic_event_commands.inl"
#include "net/game_server/node_commands.inl"
// !market, the settlement player marketplace (marketplace.inl, docs/marketplace.md).
#include "net/game_server/marketplace_commands.inl"
// !mail, in-game mail (mail.inl, docs/mail.md).
#include "net/game_server/mail_commands.inl"
// !freehold, the freehold estates (docs/freeholds.md).
#include "net/game_server/freehold_commands.inl"
// !time, the time of day (world_time.inl, docs/time-of-day.md).
#include "net/game_server/time_commands.inl"
#include "net/game_server/mesh_commands.inl"
    // !money and !givecrate, the crate trade's (trading.inl).
    add_trade_commands(table, cs, client_key, id);
    // !announce and !restart (features/operations/net/announce_restart.inl).
    add_announce_commands(table, name);
    add_boat_commands(table, cs, client_key, id);   // !harbor, !ship, !rowboat (boats.inl)
    // !dropcrate, crates on the ground (crate_drop.inl).
    add_crate_drop_commands(table, cs, client_key, id);
    // !caravan, the trade wagons (caravans.inl).
    add_caravan_commands(table, cs, client_key);
    // !npcs and !pickups, the starting areas' characters and the weapons
    // lying there (starter_npcs.inl, world_pickups.inl).
    add_starter_npc_commands(table, cs, client_key, id);
    // !harbours, !harbour (harbours.inl, docs/harbours.md).
    add_harbour_commands(table, cs, client_key);
    // !fishing, AFK fishing where you stand, retail's spots, a kit (fishing.inl, docs/fishing.md).
    add_fishing_commands(table, cs, client_key);
    add_pickup_commands(table, cs, client_key, id);
    // !quest, the story quests (story_quests.inl).
    add_story_quest_commands(table, cs, client_key);
    // !qobjects, the quest objects (quest_objects.inl).
    add_quest_object_commands(table, cs, client_key);
    // !elevators, the lift shafts (elevators.inl, docs/elevators.md).
    add_elevator_commands(table, cs, client_key);
    // !guild, dev-only (guild.inl).
    add_guild_commands(table, client_key);
    // !pvp and !corruption, the PvP flag and Corruption (pvp.inl).
    add_pvp_commands(table, client_key);
    // Account-wide in-game chat bans (migration 219, features/gm_tools/data/chat_ban.h):
    // blocks all player chat channels immediately across every character on the target account.
    table.add({"!chatban", "<player> <duration|perm> [reason...]",
               "chat-bans a player's account across all chat channels (e.g. 30m, 2h, 7d, perm), or shows status with one argument",
               [this, &cs, id, &state](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !chatban <player> <duration|perm> [reason...] (e.g. !chatban Ann 60m Spam)");
                   const auto now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch()).count();
                   const std::string& target = in.arguments[0];
                   if (in.size() == 1) {
                       // Status lookup against the live active list (refreshed from DB when permitted).
                       try {
                           aoc::gm_tools::GmChatBanStore store(config_.require_database());
                           if (store.permitted()) gm_chat_bans_.replace_all(store.list_active());
                       } catch (const std::exception&) {}
                       const auto active = gm_chat_bans_.list_active(now_epoch);
                       const auto folded = aoc::guilds::GuildRegistry::fold(target);
                       for (const auto& b : active) {
                           if (aoc::guilds::GuildRegistry::fold(b.username) == folded ||
                               aoc::gm_tools::same_chat_account(b.account_id, target) ||
                               aoc::guilds::GuildRegistry::fold(b.characters).find(folded) != std::string::npos) {
                               const auto who = !b.characters.empty() ? b.characters : (!b.username.empty() ? b.username : b.account_id);
                               return in.reply(fmt::format("Chat ban active for {}: {} remaining; reason: {} (by {})",
                                                           who, aoc::gm_tools::format_chatban_remaining(b.until_epoch, now_epoch),
                                                           b.reason, b.actor));
                           }
                       }
                       return in.reply("No active chat ban matches " + target);
                   }
                   const auto minutes = aoc::gm_tools::parse_chatban_duration_minutes(in.arguments[1]);
                   if (!minutes)
                       return in.reply("Invalid duration '" + in.arguments[1] + "'. Use e.g. 15m, 2h, 7d, 30, or perm (max 365d).");
                   std::string reason = in.size() >= 3 ? in.join(2) : std::string("Chat ban");
                   if (reason.size() > 200 ||
                       std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                       return in.reply("Reason must be one line of at most 200 bytes.");
                   const bool use_char = development_account_gm(cs);
                   const auto actor_account = aoc::gm_tools::chat_account_id(cs.account);
                   aoc::gm_tools::ChatBanMutationResult res;
                   try {
                       aoc::gm_tools::GmChatBanStore store(config_.require_database());
                       res = (!use_char && !actor_account.empty())
                           ? store.set_by_account(actor_account, target, *minutes, reason)
                           : store.set_by_character(id, target, *minutes, reason);
                   } catch (const aoc::storage::pg::DatabaseError& error) {
                       spdlog::warn("[ChatBan] !chatban failed (SQLSTATE {})", error.sqlstate());
                       return in.reply("Chat ban could not be saved; check migration 219 and tools/db/roles.sql.");
                   }
                   if (res.outcome != "ok") {
                       if (res.outcome == "none") return in.reply("No character named " + target);
                       if (res.outcome == "protected") return in.reply("You cannot chat-ban yourself or a staff account.");
                       return in.reply("Your account does not have permission to chat-ban.");
                   }
                   aoc::gm_tools::ChatBanEntry entry;
                   entry.account_id = res.account_id;
                   entry.characters = res.character_name;
                   entry.reason = res.reason.empty() ? reason : res.reason;
                   entry.actor = "gm:" + state.identity.name;
                   entry.created_epoch = now_epoch;
                   entry.until_epoch = res.until_epoch;
                   gm_chat_bans_.set(entry);
                   const auto dur_label = aoc::gm_tools::format_chatban_duration_minutes(*minutes);
                   const auto notice = *minutes == 0
                       ? ("You have been permanently chat-banned. Reason: " + entry.reason)
                       : ("You have been chat-banned for " + dur_label + ". Reason: " + entry.reason);
                   const size_t notified = notify_account_chat_status(res.account_id, notice);
                   spdlog::info("[ChatBan] GM {} chat-banned {} (account {}, {}) reason: {}",
                                state.identity.name, res.character_name, res.account_id, dur_label,
                                aoc::anticheat::escape_log_text(entry.reason));
                   in.reply(fmt::format("Chat-banned {} ({}) across their account. Reason: {}{}",
                                        res.character_name.empty() ? target : res.character_name, dur_label, entry.reason,
                                        notified > 0 ? fmt::format(" ({} online connection(s) notified)", notified) : std::string{}));
               }});
    table.add({"!unchatban", "<player> [reason...]", "lifts an account-wide chat ban",
               [this, &cs, id, &state](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (in.empty()) return in.reply("Usage: !unchatban <player> [reason...]");
                   const std::string& target = in.arguments[0];
                   std::string reason = in.size() >= 2 ? in.join(1) : std::string("Chat ban lifted");
                   if (reason.size() > 200 ||
                       std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                       return in.reply("Reason must be one line of at most 200 bytes.");
                   const bool use_char = development_account_gm(cs);
                   const auto actor_account = aoc::gm_tools::chat_account_id(cs.account);
                   aoc::gm_tools::ChatBanMutationResult res;
                   try {
                       aoc::gm_tools::GmChatBanStore store(config_.require_database());
                       res = (!use_char && !actor_account.empty())
                           ? store.clear_by_account(actor_account, target, reason)
                           : store.clear_by_character(id, target, reason);
                   } catch (const aoc::storage::pg::DatabaseError& error) {
                       spdlog::warn("[ChatBan] !unchatban failed (SQLSTATE {})", error.sqlstate());
                       return in.reply("Chat ban could not be lifted; check migration 219 and tools/db/roles.sql.");
                   }
                   if (res.outcome != "ok") {
                       if (res.outcome == "none") return in.reply("No character or account matching " + target);
                       if (res.outcome == "not_banned") {
                           gm_chat_bans_.clear(res.account_id);
                           return in.reply((res.character_name.empty() ? target : res.character_name) + " is not currently chat-banned.");
                       }
                       return in.reply("Your account does not have permission to lift chat bans.");
                   }
                   gm_chat_bans_.clear(res.account_id);
                   const size_t notified = notify_account_chat_status(res.account_id, "Your chat ban has been lifted.");
                   spdlog::info("[ChatBan] GM {} lifted chat ban for {} (account {}) reason: {}",
                                state.identity.name, res.character_name, res.account_id,
                                aoc::anticheat::escape_log_text(reason));
                   in.reply(fmt::format("Chat ban lifted for {}{}",
                                        res.character_name.empty() ? target : res.character_name,
                                        notified > 0 ? fmt::format(" ({} online connection(s) notified)", notified) : std::string{}));
               }});
    table.add({"!chatbans", "", "lists active account-wide chat bans",
               [this](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch()).count();
                   try {
                       aoc::gm_tools::GmChatBanStore store(config_.require_database());
                       if (store.permitted()) gm_chat_bans_.replace_all(store.list_active());
                   } catch (const std::exception& error) {
                       spdlog::warn("[ChatBan] !chatbans DB refresh failed ({}); using cached list", error.what());
                   }
                   const auto active = gm_chat_bans_.list_active(now_epoch);
                   if (active.empty()) return in.reply("No active chat bans.");
                   in.reply(fmt::format("Active chat bans ({}):", active.size()));
                   const size_t shown = std::min<size_t>(active.size(), 25);
                   for (size_t i = 0; i < shown; ++i) {
                       const auto& b = active[i];
                       const auto who = !b.characters.empty() ? b.characters : (!b.username.empty() ? b.username : b.account_id);
                       in.reply(fmt::format("  {} -- {} -- {} (by {})",
                                            who, aoc::gm_tools::format_chatban_remaining(b.until_epoch, now_epoch),
                                            b.reason, b.actor));
                   }
                   if (active.size() > shown)
                       in.reply(fmt::format("  ... and {} more", active.size() - shown));
               }});
    // A named point in a running log, for reading it back next to a live
    // test later: the label is the rest of the line, "(no label)" when
    // there is none, with the local wall-clock time
    // (`spdlog::details::os::localtime`, not `std::chrono::current_zone`,
    // which is unsafe on GCC 13).
    table.add({"!mark", "[label]", "logs a marker with the time, for reading the log back later",
               [&state](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto label = in.join();
                   const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
                   const auto local = spdlog::details::os::localtime(now);
                   spdlog::info("[Mark] {}: {}", state.identity.name, label.empty() ? "(no label)" : label);
                   in.reply(aoc::net::mark_reply(label, local.tm_hour, local.tm_min, local.tm_sec));
               }});
    // Only what this GM's account may use (features/gm_tools/data/command_catalog.h); the development account on a
    // local dev instance sees everything, as it may run everything. `!help <command>` says what one takes and needs.
    const bool sees_all = development_account_gm(cs);
    const std::string account = cs.account;
    table.add({"!help", "[command]", "lists the commands you may use, or what one takes and needs",
               [this, sees_all, account](const ChatCommandInvocation& in, const ChatCommandTable& all) {
                   if (!in.empty()) {
                       auto name = in.arguments[0];
                       if (!name.starts_with('!')) name = "!" + name;
                       const auto& commands = all.commands();
                       const auto found = std::find_if(commands.begin(), commands.end(),
                                                       [&](const auto& c) { return c.name == name; });
                       if (found == commands.end()) return in.reply("No command " + name + " (!help lists yours)");
                       const auto* info = aoc::gm_tools::find_command(name);
                       std::string needs;
                       for (const auto& cap : aoc::gm_tools::command_base_capabilities(name))
                           needs += (needs.empty() ? "" : ", ") + cap;
                       in.reply(found->name + (found->usage.empty() ? "" : " " + found->usage) + " -- " + found->summary);
                       in.reply(fmt::format("{}; needs {}{}", info ? info->category : std::string("Other"),
                                            needs.empty() ? std::string("no power") : needs,
                                            info && info->rule ? " (more for some forms)" : ""));
                       return;
                   }
                   const auto effective = sees_all ? std::vector<std::string>{} : gm_permissions_.effective(account);
                   std::string out;
                   size_t shown = 0;
                   for (const auto& command : all.commands()) {
                       if (!sees_all && !aoc::gm_tools::holds_all(effective, aoc::gm_tools::command_base_capabilities(command.name)))
                           continue;
                       out += (out.empty() ? "" : ", ") + command.name + (command.usage.empty() ? "" : " " + command.usage);
                       ++shown;
                   }
                   if (!shown) return in.reply("Your account may use no GM command");
                   in.reply("Commands (" + std::to_string(shown) + "): " + out);
               }});
    return table;
}


// A GM command the client issued by itself: with MemberStatus = GM its GM
// panels and console commands fire the same Server* RPCs the retail server
// receives (docs/gm-mode.md). The three flags this server replicates are
// applied; anything else is logged and answered, so the player sees in the
// chat window which command is not modeled yet.
void GameServer::handle_gm_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field,
                   const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    const auto name = aoc::net::rpc::NetFunctionTable::describe(field);
    const auto state = character_states_.snapshot(client_key);
    if (!state || !state->identity.game_master) {
        spdlog::warn("[GM] {} from {} refused: not a game master", name, client_key);
        return;
    }
    // The development account on a local dev instance passes on the GM flag above (development_account_gm, game_server.h).
    if (!development_account_gm(cs) && !gm_permissions_.rpc_allowed(cs.account, field)) {
        spdlog::warn("[GM] {} from {} denied: missing permission", name, aoc::anticheat::escape_log_text(state->identity.name));
        send_chat_line(cs, addr, client_key, "Your account does not have permission for that GM command");
        return;
    }
    const auto& id = state->identity.id;
    std::string line;
    // This one carries parameters rather than a flag bit, so it is decoded
    // before the bit the others read.
    if (field == kServerGiveItemToPlayer) {
        std::string gate;
        line = give_item_to_player(cs, *state, data, data_len, pos, payload_bits, gate);
        spdlog::info("[GM] {} from {}: {}", name, client_key, line);
        send_chat_line(cs, addr, client_key, line);
        // The mayor-mount warning stands out here as it does after !giveitem.
        if (!gate.empty()) send_chat_line(cs, addr, client_key, gate, aoc::protocol::emit::ChatCategory::SysBroadcast);
        return;
    }
    // ServerSetSpeed(float SpeedMultiplier): the client's GM SetSpeed. It sets how fast no-clip flight goes, the same as
    // !flyspeed (1..30; nothing or 0 is the default 10). The client may also apply its own GMSpeedMult locally, which is
    // why it moves flight only and not walking: flying faster is what it is for (docs/gm-mode.md "Fly speed").
    if (field == kServerSetSpeed) {
        std::optional<float> asked;
        try {
            aoc::protocol::emit::RpcParameterReader in(data, pos + static_cast<size_t>(payload_bits), pos);
            asked = in.float32();
        } catch (const std::exception&) {}
        float speed = asked && std::isfinite(*asked) && *asked > 0.0f ? *asked : aoc::world::Character::kDefaultGmFlyMultiplier;
        speed = std::clamp(speed, 1.0f, 30.0f);
        try {
            character_states_.set_gm_fly_speed(id, speed);
            line = fmt::format("Fly speed set to {}x", speed);
        } catch (const std::invalid_argument& error) {
            line = error.what();
        }
        spdlog::info("[GM] {} from {}: {}", name, client_key, line);
        send_chat_line(cs, addr, client_key, line);
        return;
    }
    // Every one of the four takes either nothing or a single bool bit.
    const bool enabled = payload_bits >= 1 && ue5::read_bits(data, data_len, pos, 1) != 0;
    if (field == kServerShowGMTag) {
        character_states_.set_gm_tag_visible(id, enabled);
        stored_.save_gm_tag(id, enabled);
        line = enabled ? "GM tag on" : "GM tag off";
    } else if (field == kServerNoClip) {
        character_states_.set_gm_no_clip(id, enabled);
        line = enabled ? "No-clip on" : "No-clip off";
    } else if (field == kServerSetCanFly) {
        line = "Flying is not modeled yet; use !noclip";
    } else if (field == kServerToggleGMChat) {
        line = "GM chat has no server side yet";
    } else {
        line = name + " is not implemented yet";
    }
    spdlog::info("[GM] {} from {}: {}", name, client_key, line);
    send_chat_line(cs, addr, client_key, line);
}


// ServerGiveItemToPlayer(PlayerName, ItemName, StackCount, DefaultQuality,
// VariationName): what the client's GM item database sends when a game
// master picks an item, a quality and a quantity in its own window. The
// grant goes through the same inventory inbox as !giveitem, so one set of
// rules covers both. Returns the line the player sees; `gate` receives the
// second one a mayor mount earns, as !giveitem gives it.
std::string GameServer::give_item_to_player(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits,
                                std::string& gate) {
    if (payload_bits < 32) return "ServerGiveItemToPlayer arrived without parameters";
    // The payload ends at an absolute bit, the way ChatMessageCodec is
    // also given its limit.
    (void)data_len;
    aoc::protocol::emit::GiveItemRequest request;
    try {
        request = aoc::protocol::emit::GmGiveItemCodec::decode(
            data, pos + static_cast<size_t>(payload_bits), pos);
    } catch (const std::exception& ex) {
        return std::string("Could not read the give-item request: ") + ex.what();
    }
    const auto& player = request.player_name;
    const auto& item = request.item_name;
    const auto& variation = request.variation_name;
    const auto stack = request.stack_count;
    const auto quality = request.quality;
    // Only the sender's own character is in this server's world; a name
    // that is not theirs is refused rather than silently redirected.
    if (!player.empty() && player != state.identity.name)
        return "Only your own character can be given items here, not " + player;
    if (!variation.empty()) return "Item variations are not modeled yet (" + variation + ")";
    const auto found = design_catalogs().definitions.find_by_any_name(item);
    if (!found) return "No item named \"" + item + "\"";
    const auto& definition = design_catalogs().definitions.at(*found);
    nlohmann::json grant{{"character_id", state.identity.id}, {"operation", "grant_item"}, {"operator", state.identity.id},
                         {"item_id", fmt::format("{:#x}", *found)},
                         {"quantity", std::max<uint32_t>(1, stack)}};
    if (quality) grant["quality"] = quality;
    // grant_item throws std::invalid_argument for an ordinary refusal
    // (backpack full, stack limit, quantity/quality out of range, no worn
    // resource bag, no creation policy). The refusal is caught here, as
    // !giveitem's is, so the GM's item window reads why. Left to
    // dispatch_client_rpcs, the throw would only be counted and logged as a
    // failed handler (net/rpc/rpc_handler_failure.h) and the GM told nothing.
    aoc::net::world_state::InventoryEditInbox::Outcome outcome;
    try {
        outcome = inventory_edits().execute(grant);
    } catch (const std::exception& ex) {
        return "Could not grant " + definition.display_name + ": " + ex.what();
    }
    cs.equipment_restore_sent = false; // the containers go out again on the next heartbeat
    notify_gm_item_grant(cs, *found);
    if (const auto* mount = mount_catalog().find(*found); mount && mount->gated)
        gate = aoc::world::gated_mount_warning(definition.display_name, *mount);
    return definition.display_name + (quality ? " (quality " + std::to_string(quality) + ")" : "") +
           (stack > 1 ? " x" + std::to_string(stack) : "") + " -> backpack slot " +
           std::to_string(outcome.result.value("slot", 0));
}



// Turns the GM nameplate tag on once, shortly after the character
// reached the world. The client shows tag and GM command buttons from
// OnRep_ShowGMTag, so the property has to *change* while the HUD is alive:
// a character that spawns with the tag already set stays untagged until
// someone toggles it (docs/gm-mode.md).
void GameServer::raise_gm_tag(ClientState& cs, const std::string& client_key) {
    if (!cs.gm_tag_due || std::chrono::steady_clock::now() < *cs.gm_tag_due) return;
    cs.gm_tag_due.reset();
    const auto state = character_states_.snapshot(client_key);
    if (!state || !state->identity.game_master || state->show_gm_tag) return;
    // Developer accounts (`commands.dev` / local development account) always log in with their <DEV>
    // badge off (and observer disguise on) until explicitly toggled on with `!dev`.
    if (development_account_gm(cs) || gm_permissions_.allows(cs.account, "commands.dev")) {
        spdlog::info("[GM] {} is a dev account; DEV nameplate tag defaults off on login until !dev",
                     state->identity.name);
        return;
    }
    if (!state->gm_tag_wanted) {
        spdlog::info("[GM] {} left the nameplate tag off; not raised", state->identity.name);
        return;
    }
    character_states_.set_gm_tag_visible(state->identity.id, true);
    spdlog::info("[GM] Nameplate tag raised for {}", state->identity.name);
}

