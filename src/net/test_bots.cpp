#include "net/test_bots.h"
#include "net/chat_commands.h"

#include "stats/stat_sheet.h"
#include "world/relationships.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>

namespace aoc::net {

namespace {

// The eight classes, as the design records spell them.
constexpr const char* kClasses[] = {"Bard", "Cleric", "Fighter", "Mage", "Ranger", "Rogue", "Summoner", "Tank"};

const char* side_word(BotSide side) { return side == BotSide::Friend ? "friend" : "enemy"; }

}  // namespace

std::string canonical_class(const std::string& word) {
    for (const char* one : kClasses)
        if (stats::ci_equals(word, one)) return one;
    return {};
}

Bot* TestBots::named(const std::string& word) {
    for (auto& bot : bots_)
        if (stats::ci_equals(bot.name, word) || stats::ci_equals(bot.body, word)) return &bot;
    return nullptr;
}

const Bot* TestBots::by_body(const std::string& body) const {
    for (const auto& bot : bots_)
        if (bot.body == body) return &bot;
    return nullptr;
}

std::optional<uint8_t> TestBots::permissions_of(const std::string& body) const {
    const auto* bot = by_body(body);
    if (!bot) return std::nullopt;
    return bot->side == BotSide::Friend ? world::combat_action::kHelp : world::combat_action::kHarm;
}

bool TestBots::in_party(const std::string& body_or_player) const {
    if (const auto* bot = by_body(body_or_player)) return party_.count(bot->name) != 0;
    return party_.count(body_or_player) != 0;
}

bool TestBots::party_viewer(const std::string& client_key, const std::string& player_name) const {
    return !party_.empty() && (client_key == party_owner_ || in_party(player_name));
}

std::string TestBots::bots_line(double t) {
    using json = nlohmann::ordered_json;
    json list = json::array();
    for (const auto& bot : bots_) {
        json one;
        one["name"] = bot.name;
        one["id"] = bot.body;
        one["class"] = bot.cls;
        one["level"] = bot.level;
        one["side"] = side_word(bot.side);
        one["party"] = party_.count(bot.name) != 0;
        one["look"] = bot.as_player ? "player" : "creature";
        const auto state = sink_.body_state(bot.body);
        one["x"] = state ? json(std::round(state->x)) : json(nullptr);
        one["y"] = state ? json(std::round(state->y)) : json(nullptr);
        one["z"] = state ? json(std::round(state->z)) : json(nullptr);
        one["hp"] = state ? json(state->hp) : json(nullptr);
        one["hp_max"] = state ? json(state->hp_max) : json(nullptr);
        one["alive"] = state ? json(state->alive) : json(nullptr);
        one["effects"] = state ? json(state->effects) : json::array();
        list.push_back(std::move(one));
    }
    json line;
    line["t"] = std::round(t * 1000.0) / 1000.0;
    line["bots"] = std::move(list);
    line["party"] = json(std::vector<std::string>(party_.begin(), party_.end()));
    return "[Bots] " + line.dump();
}

std::array<uint32_t, 4> bot_character_guid(const std::string& name) {
    return {0x00544f42u, 0, 0, static_cast<uint32_t>(std::hash<std::string>{}(name))};
}

void TestBots::look(const std::string& client_key, const std::vector<std::string>& words) {
    const auto now = [&] { return std::string(look_player_ ? "player" : "creature"); };
    if (words.size() < 2)
        return sink_.reply(client_key, "Bots are drawn as a " + now() + " (!bot look player|creature)");
    bool player;
    if (stats::ci_equals(words[1], "player")) player = true;
    else if (stats::ci_equals(words[1], "creature")) player = false;
    else return sink_.reply(client_key, "Usage: !bot look player|creature");
    look_player_ = player;
    // Every bot re-stood in the new look: its body goes and comes back where
    // its owner stands, under the same name, class, level, side and party.
    int restood = 0;
    for (auto& bot : bots_) {
        if (bot.as_player == player) continue;
        sink_.remove_body(bot.owner, bot.body);
        Bot again = bot;
        again.as_player = player;
        const auto body = sink_.spawn_body(bot.owner, again, kDefaultAheadM * 100.0);
        if (!body) {
            sink_.log("[Bots] " + bot.name + " could not be re-stood as a " + now());
            continue;
        }
        bot.as_player = player;
        bot.body = *body;
        ++restood;
    }
    sink_.log("[Bots] look " + now() + ": " + std::to_string(restood) + " bot(s) re-stood");
    report();
    sink_.reply(client_key, "Bots are drawn as a " + now() + " now (" + std::to_string(restood) + " re-stood)");
}

void TestBots::report() {
    const double t = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    sink_.log(bots_line(t));
}

void TestBots::remove(const Bot& bot, bool take_body) {
    const auto name = bot.name, body = bot.body, owner = bot.owner;
    if (take_body) sink_.remove_body(owner, body);
    party_.erase(name);
    sink_.log("[Bot] " + name + " (" + body + ") removed");
    std::erase_if(bots_, [&](const Bot& one) { return one.body == body; });
}

void TestBots::bot(const std::string& client_key, const std::vector<std::string>& words) {
    const std::string what = words.empty() ? std::string() : words[0];
    if (stats::ci_equals(what, "spawn")) {
        // spawn <class> <level> friend|enemy [front <m>] [name]
        if (words.size() < 4)
            return sink_.reply(client_key, "Usage: !bot spawn <class> <level> friend|enemy [front <m>] [name]");
        const std::string cls = canonical_class(words[1]);
        if (cls.empty())
            return sink_.reply(client_key, "No class \"" + words[1] +
                                               "\": Bard, Cleric, Fighter, Mage, Ranger, Rogue, Summoner, Tank");
        const auto level = parse_decimal(words[2]);
        if (!level || *level < 1 || *level > kMostLevel || *level != static_cast<int>(*level))
            return sink_.reply(client_key, "Level 1 to " + std::to_string(kMostLevel));
        BotSide side;
        if (stats::ci_equals(words[3], "friend")) side = BotSide::Friend;
        else if (stats::ci_equals(words[3], "enemy")) side = BotSide::Enemy;
        else return sink_.reply(client_key, "friend or enemy, not \"" + words[3] + "\"");
        size_t at = 4;
        double ahead_m = kDefaultAheadM;
        if (at < words.size() && stats::ci_equals(words[at], "front")) {
            const auto asked = at + 1 < words.size() ? parse_decimal(words[at + 1]) : std::nullopt;
            if (!asked || *asked <= 0 || *asked > kMostAheadM)
                return sink_.reply(client_key, "front: 0 to " + std::to_string(static_cast<int>(kMostAheadM)) +
                                                   " metres: " + (at + 1 < words.size() ? words[at + 1] : "missing"));
            ahead_m = *asked;
            at += 2;
        }
        if (static_cast<int>(bots_.size()) >= kMostBots)
            return sink_.reply(client_key, "At most " + std::to_string(kMostBots) + " bots; !bot removeall first");
        Bot bot;
        bot.cls = cls;
        bot.level = static_cast<int>(*level);
        bot.side = side;
        bot.owner = client_key;
        bot.as_player = look_player_;
        bot.name = at < words.size() ? words[at] : cls + "Bot" + std::to_string(spawned_ + 1);
        if (named(bot.name)) return sink_.reply(client_key, "A bot is already called " + bot.name);
        const auto body = sink_.spawn_body(client_key, bot, ahead_m * 100.0);
        if (!body) return;
        ++spawned_;
        bot.body = *body;
        bots_.push_back(bot);
        sink_.log("[Bot] " + bot.name + " (" + bot.body + ") spawned: " + cls + " " + std::to_string(bot.level) + " " +
                  side_word(side) + (bot.as_player ? " as a player" : ""));
        report();
        return sink_.reply(client_key, "Bot " + bot.name + " (" + bot.body + "): " + cls + " level " +
                                           std::to_string(bot.level) + ", " + side_word(side) +
                                           ". Drawn as a " + (bot.as_player ? "player" : "creature") +
                                           "; !party add " + bot.name + " to group it");
    }
    if (stats::ci_equals(what, "list")) {
        report();
        if (bots_.empty()) return sink_.reply(client_key, "No bots");
        std::string text;
        for (const auto& bot : bots_)
            text += (text.empty() ? "" : "; ") + bot.name + " (" + bot.body + ") " + bot.cls + " " +
                    std::to_string(bot.level) + " " + side_word(bot.side) + (party_.count(bot.name) ? " party" : "");
        return sink_.reply(client_key, text);
    }
    if (stats::ci_equals(what, "remove")) {
        if (words.size() < 2) return sink_.reply(client_key, "Usage: !bot remove <name|gm-id>");
        const auto* bot = named(words[1]);
        if (!bot) return sink_.reply(client_key, "No bot \"" + words[1] + "\"");
        const auto name = bot->name;
        remove(*bot, true);
        report();
        return sink_.reply(client_key, "Removed " + name);
    }
    if (stats::ci_equals(what, "removeall")) {
        const auto count = bots_.size();
        while (!bots_.empty()) remove(bots_.front(), true);
        report();
        return sink_.reply(client_key, "Removed " + std::to_string(count) + " bot(s)");
    }
    if (stats::ci_equals(what, "move")) {
        const auto asked = words.size() >= 4 && stats::ci_equals(words[2], "front") ? parse_decimal(words[3]) : std::nullopt;
        if (!asked || *asked <= 0 || *asked > kMostAheadM)
            return sink_.reply(client_key, "Usage: !bot move <name|gm-id> front <metres, up to 30>: " +
                                           (words.size() > 3 ? words[3] : "missing"));
        const auto* bot = named(words[1]);
        if (!bot) return sink_.reply(client_key, "No bot \"" + words[1] + "\"");
        if (!sink_.move_body(bot->owner, bot->body, *asked * 100.0))
            return sink_.reply(client_key, "Could not move " + bot->name);
        sink_.log("[Bot] " + bot->name + " (" + bot->body + ") moved " + words[3] + " m ahead");
        report();
        return sink_.reply(client_key, "Moved " + bot->name);
    }
    if (stats::ci_equals(what, "look")) return look(client_key, words);
    if (stats::ci_equals(what, "cast")) {
        sink_.log("[Bot] cast refused: a body bot has no connection, and the use path answers one");
        return sink_.reply(client_key, "A body bot cannot cast yet: the use path answers a connection, and it has "
                                       "none. Address a player bot instead (!bot login <Class> <level> [name]), "
                                       "then send its own !cast to its character_name");
    }
    sink_.reply(client_key, "Usage: !bot spawn|list|remove|removeall|move|look|cast");
}

void TestBots::party(const std::string& client_key, const std::vector<std::string>& words) {
    const std::string what = words.empty() ? std::string() : words[0];
    if (stats::ci_equals(what, "list") || what.empty()) {
        report();
        if (party_.empty()) return sink_.reply(client_key, "The party is you alone");
        std::string text;
        for (const auto& member : party_) text += (text.empty() ? "" : ", ") + member;
        return sink_.reply(client_key, "Party: you, " + text);
    }
    if (words.size() < 2) return sink_.reply(client_key, "Usage: !party add|remove <bot|player> | !party list");
    if (stats::ci_equals(what, "add")) {
        std::string member;
        if (const auto* bot = named(words[1])) member = bot->name;
        else if (sink_.player_named(words[1])) member = words[1];
        else return sink_.reply(client_key, "No bot or player \"" + words[1] + "\"");
        if (party_.empty()) party_owner_ = client_key;
        party_.insert(member);
        sink_.log("[Party] " + member + " joins");
        report();
        return sink_.reply(client_key, member + " is in the party (!party frame on shows it in your party frame)");
    }
    if (stats::ci_equals(what, "remove")) {
        if (stats::ci_equals(words[1], "all")) {
            party_.clear();
            sink_.log("[Party] disbanded");
            report();
            return sink_.reply(client_key, "The party is you alone");
        }
        std::string member = words[1];
        if (const auto* bot = named(words[1])) member = bot->name;
        if (!party_.erase(member)) return sink_.reply(client_key, member + " is not in the party");
        sink_.log("[Party] " + member + " leaves");
        report();
        return sink_.reply(client_key, member + " left the party");
    }
    sink_.reply(client_key, "Usage: !party add|remove <bot|player> | !party list");
}

void TestBots::forget(const std::string& client_key) {
    std::vector<Bot> leaving;
    for (const auto& bot : bots_)
        if (bot.owner == client_key) leaving.push_back(bot);
    // The connection is gone, and its bodies' channels with it: nothing to close.
    for (const auto& bot : leaving) remove(bot, false);
    // The party is its creator's: with them gone it has no leader, and a player left in it would go on getting a frame of it.
    const bool disbanded = client_key == party_owner_ && !party_.empty();
    if (client_key == party_owner_) {
        party_.clear();
        party_owner_.clear();
    }
    if (!leaving.empty() || disbanded) report();
}

void TestBots::body_gone(const std::string& body) {
    if (const auto* bot = by_body(body)) {
        remove(*bot, false);
        report();
    }
}

}  // namespace aoc::net
