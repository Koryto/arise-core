#include "net/test_player.h"

#include "net/character/character_position.h"
#include "net/chat_commands.h"
#include "net/test_bots.h"
#include "stats/stat_sheet.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

namespace aoc::net {

namespace {

// bot_character_guid's four words, 32 hex digits: the same string shape
// every other character id on this server is (`CharacterGuidCodec::parse`,
// protocol/emit/character_guid_codec.h) -- little-endian words, lower-case
// hex going out (`parse` reads either case coming in).
std::string bot_character_id(const std::string& name) {
    const auto words = bot_character_guid(name);
    char text[33];
    std::snprintf(text, sizeof(text), "%08x%08x%08x%08x", words[0], words[1], words[2], words[3]);
    return text;
}

/// `words`, space-joined (a place name, free text).
std::string join_words(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& word : words) out += (out.empty() ? "" : " ") + word;
    return out;
}

}  // namespace

std::vector<std::string> TestPlayer::loadout_lines(const std::string& class_name) const {
    std::ifstream in(loadout_file_);
    if (!in) return {};
    try {
        const auto json = nlohmann::json::parse(in);
        if (!json.contains(class_name) || !json.at(class_name).is_array()) return {};
        std::vector<std::string> lines;
        for (const auto& line : json.at(class_name))
            if (line.is_string()) lines.push_back(line.get<std::string>());
        return lines;
    } catch (const std::exception&) {
        return {};
    }
}

const TestPlayerIdentity* TestPlayer::find(const std::string& name) const {
    for (const auto& bot : bots_)
        if (stats::ci_equals(bot.name, name)) return &bot;
    return nullptr;
}

bool TestPlayer::is_bot_key(const std::string& client_key) const {
    for (const auto& bot : bots_)
        if (client_key == test_player_key(bot.name)) return true;
    return false;
}

void TestPlayer::command(const std::string& client_key, const std::vector<std::string>& words) {
    const std::string what = words.empty() ? std::string() : words[0];
    const bool as_bot = is_bot_key(client_key);
    if (as_bot && (stats::ci_equals(what, "login") || stats::ci_equals(what, "logout")))
        return sink_.reply(client_key, "The bot cannot log itself in or out: send !bot " + what +
                                           " from the server or a GM");
    if (stats::ci_equals(what, "login")) return login(client_key, words);
    if (stats::ci_equals(what, "logout")) return logout(client_key, words);
    if (stats::ci_equals(what, "list")) return list(client_key);
    if (stats::ci_equals(what, "swarm")) {
        if (as_bot) return sink_.reply(client_key, "The bot cannot start or stop a swarm");
        if (!bot_sink_) return sink_.reply(client_key, "!bot swarm is not on this server (no bot sink attached)");
        return swarm(client_key, words);
    }
    // The order verbs (net/bot_orders.h), plus `status`: each needs the `IBotSink` the bot inbox's own dispatch runs
    // behind (`order`), as fight, invariants, watch and seen do.
    static const char* kOrderVerbs[] = {"move", "follow", "stop", "face", "teleport", "cast", "say",
                                        "join_party", "leave_party", "role", "status"};
    const bool is_order_verb = std::any_of(std::begin(kOrderVerbs), std::end(kOrderVerbs),
                                           [&](const char* verb) { return stats::ci_equals(what, verb); });
    if (!bot_sink_ && (stats::ci_equals(what, "fight") || stats::ci_equals(what, "invariants") ||
                       stats::ci_equals(what, "watch") || stats::ci_equals(what, "seen") || is_order_verb))
        return sink_.reply(client_key, "!bot " + what + " is not on this server (no bot sink attached)");
    if (stats::ci_equals(what, "help")) return help(client_key);
    if (stats::ci_equals(what, "status")) return status(client_key, words);
    if (is_order_verb) return order(client_key, words);
    if (stats::ci_equals(what, "fight")) return fight(client_key, words);
    if (stats::ci_equals(what, "invariants")) {
        const auto line = bot_sink_->invariants_summary();
        if (line.empty()) return sink_.reply(client_key, "No invariants are checked on this server");
        sink_.log(line);
        return sink_.reply(client_key, line);
    }
    if (stats::ci_equals(what, "watch")) {
        static const char* kWatchUsage = "Usage: !bot watch <name> on|off";
        if (words.size() < 3) return sink_.reply(client_key, kWatchUsage);
        const auto* bot = find(words[1]);
        if (!bot) return sink_.reply(client_key, "No player bot called " + words[1]);
        const bool on = stats::ci_equals(words[2], "on");
        if (!on && !stats::ci_equals(words[2], "off")) return sink_.reply(client_key, kWatchUsage);
        if (!bot_sink_->watch(test_player_key(bot->name), on)) return sink_.reply(client_key, bot->name + " cannot watch on this server");
        sink_.log("[Bot] " + bot->name + " watch " + (on ? "on" : "off"));
        return sink_.reply(client_key, bot->name + (on ? " is shown the characters around it; !bot seen " + bot->name + " reads what it was sent"
                                                       : " is shown nothing from now on"));
    }
    if (stats::ci_equals(what, "seen")) {
        static const char* kSeenUsage = "Usage: !bot seen <name> [how many, 1 to 200; 20 when not given]";
        const auto* bot = words.size() >= 2 ? find(words[1]) : (bots_.size() == 1 ? &bots_.front() : nullptr);
        if (!bot) return sink_.reply(client_key, words.size() >= 2 ? "No player bot called " + words[1] : kSeenUsage);
        size_t last = 20;
        if (words.size() >= 3) {
            const auto asked = parse_decimal(words[2]);
            if (!asked || *asked < 1 || *asked > 200 || *asked != static_cast<int>(*asked)) return sink_.reply(client_key, kSeenUsage);
            last = static_cast<size_t>(*asked);
        }
        const auto lines = bot_sink_->seen(bot->name, last);
        for (const auto& line : lines) sink_.log(line);
        return sink_.reply(client_key, bot->name + ": " + std::to_string(lines.size()) + " sends written to the log as [BotSeen]");
    }
    help(client_key);
}

void TestPlayer::login(const std::string& client_key, const std::vector<std::string>& words) {
    static const char* kUsage = "Usage: !bot login <Class> <level> [name] [at x y z [yaw] | at me | at arena]";
    if (bots_.size() >= most_bots_)
        return sink_.reply(client_key, "At most " + std::to_string(most_bots_) + " player bots; !bot logout one first");
    if (words.size() >= 2 && stats::ci_equals(words[1], "stored")) return login_stored(client_key, words);
    if (words.size() < 3) return sink_.reply(client_key, kUsage);
    const auto cls = canonical_class(words[1]);
    if (cls.empty())
        return sink_.reply(client_key, "No class \"" + words[1] +
                                           "\": Bard, Cleric, Fighter, Mage, Ranger, Rogue, Summoner, Tank");
    const auto level = parse_decimal(words[2]);
    if (!level || *level < 1 || *level > TestBots::kMostLevel || *level != static_cast<int>(*level))
        return sink_.reply(client_key, "Level 1 to " + std::to_string(TestBots::kMostLevel));

    // [name] is whatever word (if any) comes next and is not "at"; "at" and
    // everything after it is the spot.
    size_t at_word = 3;
    std::string name = cls + "Bot";
    if (at_word < words.size() && !stats::ci_equals(words[at_word], "at")) {
        name = words[at_word];
        ++at_word;
    }
    int slot = -1;
    const auto spot = spot_for(client_key, words, at_word, kUsage, slot);
    if (!spot) return;
    if (find(name))
        return sink_.reply(client_key, "A player bot is already called " + name + " (!bot logout " + name + " first)");

    TestPlayerIdentity identity;
    identity.id = bot_character_id(name);
    identity.name = name;
    identity.class_name = cls;
    identity.level = static_cast<uint32_t>(*level);
    identity.slot = slot;
    sink_.login(identity, *spot);
    bots_.push_back(identity);
    last_upkeep_ = {};

    const auto lines = loadout_lines(cls);
    const auto key = test_player_key(name);
    for (const auto& line : lines) sink_.run_line(key, line);

    char summary[192];
    std::snprintf(summary, sizeof(summary), "Bot %s logged in: %s level %u at (%.0f, %.0f, %.0f); %zu loadout line(s) run",
                 name.c_str(), cls.c_str(), identity.level, spot->x, spot->y, spot->z, lines.size());
    std::string text = summary;
    if (lines.empty()) text += " (no data/test_player.json entry for " + cls + ")";
    // Said only when it is true: a bot wearing what its kit's !equip gave it has a weapon.
    const bool equips = std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
        return line.size() >= 7 && stats::ci_equals(line.substr(0, 7), "!equip ");
    });
    if (!equips) text += ". No weapon is equipped, so its weapon-attack ability is not on the bar.";
    sink_.log("[Bot] " + text);
    sink_.reply(client_key, text);
}

void TestPlayer::login_stored(const std::string& client_key, const std::vector<std::string>& words) {
    static const char* kUsage = "Usage: !bot login stored <name> [at x y z [yaw] | at me | at arena]";
    if (words.size() < 3) return sink_.reply(client_key, kUsage);
    const std::string& name = words[2];
    int slot = -1;
    const auto spot = spot_for(client_key, words, 3, kUsage, slot);
    if (!spot) return;
    if (find(name))
        return sink_.reply(client_key, "A player bot is already called " + name + " (!bot logout " + name + " first)");
    std::string refusal;
    auto identity = sink_.login_stored(name, *spot, refusal);
    if (!identity) return sink_.reply(client_key, refusal.empty() ? "No stored character " + name : refusal);
    identity->slot = slot;
    bots_.push_back(*identity);
    last_upkeep_ = {};
    char summary[192];
    std::snprintf(summary, sizeof(summary), "Stored character %s logged in as a bot: %s level %u at (%.0f, %.0f, %.0f); no loadout is run",
                 identity->name.c_str(), identity->class_name.c_str(), identity->level, spot->x, spot->y, spot->z);
    sink_.log("[Bot] " + std::string(summary));
    sink_.reply(client_key, summary);
}

std::optional<TestPlayerSpot> TestPlayer::spot_for(const std::string& client_key, const std::vector<std::string>& words,
                                                   size_t at_word, const char* usage, int& slot) {
    const auto refuse = [&](const std::string& text) -> std::optional<TestPlayerSpot> {
        sink_.reply(client_key, text);
        return std::nullopt;
    };
    std::optional<TestPlayerSpot> spot;
    // `at me` -- and no `at` at all from someone standing in the world -- is three metres in front of whoever typed
    // it, turned to face them. The arena is kept in a file across restarts, so it would win over the GM's own spot
    // with no `at`, and a bot would log in far away at an arena set long ago; only `at arena` or a server request, which has no one to stand beside, takes it.
    const bool two_words = words.size() - at_word == 2 && stats::ci_equals(words[at_word], "at");
    const bool at_me = two_words && stats::ci_equals(words[at_word + 1], "me");
    const bool at_arena = two_words && stats::ci_equals(words[at_word + 1], "arena");
    const auto me = at_arena ? std::nullopt : sink_.position_of(client_key);
    if (at_me && !me) return refuse("at me needs you standing in the world (a server request has no me)");
    const bool beside = me && (at_me || at_word == words.size());
    if (at_arena) {
        spot = sink_.arena();
        if (!spot) return refuse("No arena is set (!arena set)");
    } else if (beside) {
        constexpr double kPi = 3.14159265358979323846;
        const double yaw = me->yaw.value_or(0.0);
        spot = TestPlayerSpot{me->x + std::cos(yaw * kPi / 180.0) * kInFrontCm, me->y + std::sin(yaw * kPi / 180.0) * kInFrontCm,
                              me->z, std::fmod(yaw + 540.0, 360.0)};
    } else if (at_word < words.size()) {
        if (!stats::ci_equals(words[at_word], "at") ||
            (words.size() - at_word != 4 && words.size() - at_word != 5))
            return refuse(usage);
        std::vector<double> values;
        for (size_t i = at_word + 1; i < words.size(); ++i) {
            const auto value = parse_decimal(words[i]);
            if (!value) return refuse("Not a number: " + words[i]);
            if (i <= at_word + 3 && !valid_character_position({*value, 0, 0}))
                return refuse("Outside the world: " + words[i]);
            values.push_back(*value);
        }
        spot = TestPlayerSpot{values[0], values[1], values[2],
                              values.size() == 4 ? std::optional<double>(values[3]) : std::nullopt};
    }
    // Precedence: `at x y z`, then beside whoever typed it (above), then the arena -- the only spot a server
    // request has -- and refused with none. A shared spot (beside the GM, the arena) sets the nth bot `kSpacingCm`
    // per bot already there along x from it.
    const bool explicit_spot = spot.has_value() && !beside && !at_arena;
    if (!spot) spot = sink_.arena();
    if (!spot)
        return refuse("No spot to stand it at: give 'at x y z', set the arena (!arena set), "
                      "or stand somewhere yourself first");
    // The lowest free place in the row, so a bot that logged out leaves a gap
    // the next one fills rather than a neighbour to stand inside.
    slot = -1;
    if (!explicit_spot) {
        slot = 0;
        while (std::any_of(bots_.begin(), bots_.end(), [&](const TestPlayerIdentity& bot) { return bot.slot == slot; })) ++slot;
        spot->x += kSpacingCm * static_cast<double>(slot);
    }
    // Beside the GM it keeps the GM's height above the ground (the landscape's rise between the two spots), so a
    // bot stood in front on a slope is on the ground, not in it or over it.
    if (beside) {
        const auto ground_me = sink_.ground(me->x, me->y), ground_spot = sink_.ground(spot->x, spot->y);
        if (ground_me && ground_spot) spot->z += *ground_spot - *ground_me;
    }
    if (!valid_character_position({spot->x, spot->y, spot->z}))
        return refuse("Outside the world: (" + std::to_string(spot->x) + ", " +
                      std::to_string(spot->y) + ", " + std::to_string(spot->z) + ")");

    return spot;
}

void TestPlayer::logout(const std::string& client_key, const std::vector<std::string>& words) {
    if (bots_.empty()) return sink_.reply(client_key, "No player bot is logged in");
    std::vector<std::string> leaving;
    if (words.size() >= 2 && !stats::ci_equals(words[1], "all")) {
        const auto* bot = find(words[1]);
        if (!bot) return sink_.reply(client_key, "No player bot called " + words[1]);
        leaving.push_back(bot->name);
    } else {
        for (const auto& bot : bots_) leaving.push_back(bot.name);
    }
    std::string text;
    for (const auto& name : leaving) {
        sink_.logout(test_player_key(name));
        std::erase_if(bots_, [&](const TestPlayerIdentity& bot) { return bot.name == name; });
        fights_.erase(name);
        sink_.log("[Bot] " + name + " (player bot) logged out");
        text += (text.empty() ? "" : ", ") + name;
    }
    sink_.reply(client_key, text + " logged out");
}

void TestPlayer::fight(const std::string& client_key, const std::vector<std::string>& words) {
    static const char* kUsage = "Usage: !bot fight <name> <nearest|creature> [reach <m>] [ability ...] | !bot fight <name> stop";
    if (words.size() < 3) return sink_.reply(client_key, kUsage);
    const auto* bot = find(words[1]);
    if (!bot) return sink_.reply(client_key, "No player bot called " + words[1]);
    const std::string name = bot->name;
    if (stats::ci_equals(words[2], "stop")) {
        const auto it = fights_.find(name);
        if (it == fights_.end()) return sink_.reply(client_key, name + " is not fighting");
        fight_ended(name, it->second, "stopped");
        fights_.erase(it);
        return sink_.reply(client_key, name + " stopped fighting");
    }
    BotFight plan;
    plan.target = words[2];
    size_t at = 3;
    if (at + 1 < words.size() && stats::ci_equals(words[at], "reach")) {
        const auto metres = parse_decimal(words[at + 1]);
        if (!metres || *metres < 0.5 || *metres > 40) return sink_.reply(client_key, "reach 0.5 to 40 (metres)");
        plan.reach_cm = *metres * 100.0;
        at += 2;
    }
    // A plain word is a rotation entry pressed on the target; `heal:<ability>:<pct>` is pressed on self
    // only once the bot's own HP drops below `<pct>`; `basic:<ability>` is the filler pressed between
    // skills whenever nothing else in the rotation is due.
    for (; at < words.size(); ++at) {
        const auto& word = words[at];
        if (const auto first = word.find(':'), second = word.find(':', word.find(':') + 1);
            first != std::string::npos && stats::ci_equals(word.substr(0, first), "heal") && second != std::string::npos) {
            const auto pct = parse_decimal(word.substr(second + 1));
            if (!pct || *pct < 0 || *pct > 100) return sink_.reply(client_key, "heal:<ability>:<pct> wants 0 to 100");
            plan.rotation.push_back(RotationAbility(word.substr(first + 1, second - first - 1), *pct));
        } else if (first != std::string::npos && stats::ci_equals(word.substr(0, first), "basic")) {
            plan.basic_attack = word.substr(first + 1);
        } else {
            plan.rotation.push_back(word);
        }
    }
    // No abilities named: what the class's loadout grants, in its order.
    if (plan.rotation.empty())
        for (const auto& line : loadout_lines(bot->class_name)) {
            std::istringstream in(line);
            std::string command, ability;
            if (in >> command >> ability && stats::ci_equals(command, "!grant")) plan.rotation.push_back(ability);
        }
    if (plan.rotation.empty())
        return sink_.reply(client_key, name + " has nothing to fight with: name the abilities, or give " + bot->class_name +
                                           " !grant lines in the loadout file");
    std::string with;
    for (const auto& ability : plan.rotation)
        with += (with.empty() ? "" : ", ") + ability.name + (ability.is_heal ? " (heal)" : "");
    if (!plan.basic_attack.empty()) with += ", basic " + plan.basic_attack;
    if (const auto running = fights_.find(name); running != fights_.end()) fight_ended(name, running->second, "replaced");
    sink_.log("[Bot] " + name + " fight started: " + plan.target + " with " + with +
              (plan.reach_cm > 0 ? ", walking to " + std::to_string(static_cast<int>(plan.reach_cm)) + " cm" : ", standing"));
    fights_[name] = std::move(plan);
    sink_.reply(client_key, name + " fights " + words[2] + " with " + with);
}

void TestPlayer::fight_ended(const std::string& name, const BotFight& fight, const std::string& reason) {
    char seconds[32];
    std::snprintf(seconds, sizeof(seconds), "%.1f", fight.elapsed_s);
    sink_.log("[Bot] " + name + " fight ended: " + reason + " (" + (fight.locked.empty() ? fight.target : fight.locked) +
              ") after " + seconds + " s, " + std::to_string(fight.presses) + " presses");
}

void TestPlayer::order(const std::string& client_key, const std::vector<std::string>& words) {
    const std::string verb = words[0];
    nlohmann::json asked = {{"who", words.size() >= 2 ? words[1] : std::string()}, {"by", "chat"}};
    const std::vector<std::string> rest(words.begin() + std::min<size_t>(2, words.size()), words.end());
    if (stats::ci_equals(verb, "move") || stats::ci_equals(verb, "teleport")) {
        asked["verb"] = stats::ci_equals(verb, "move") ? "move" : "teleport";
        // A character's name (or "me") alone, three numbers (x y z, world cm), or a place ("<Town>:vendor", ...):
        // whichever shape the words make. A place always has a colon and a character's name never does.
        const auto x = rest.size() == 3 ? parse_decimal(rest[0]) : std::nullopt;
        const auto y = rest.size() == 3 ? parse_decimal(rest[1]) : std::nullopt;
        const auto z = rest.size() == 3 ? parse_decimal(rest[2]) : std::nullopt;
        if (x && y && z) asked["to"] = nlohmann::json::array({*x, *y, *z});
        else if (rest.size() == 1 && rest[0].find(':') == std::string::npos) asked["target"] = rest[0];
        else if (!rest.empty()) asked["place"] = join_words(rest);
    } else if (stats::ci_equals(verb, "follow")) {
        asked["verb"] = "follow";
        if (!rest.empty()) asked["target"] = rest[0];
    } else if (stats::ci_equals(verb, "stop")) {
        asked["verb"] = "stop";
    } else if (stats::ci_equals(verb, "face")) {
        asked["verb"] = "face";
        if (!rest.empty()) {
            if (const auto yaw = parse_decimal(rest[0])) asked["yaw"] = *yaw;
            else asked["target"] = rest[0];
        }
    } else if (stats::ci_equals(verb, "cast")) {
        asked["verb"] = "cast";
        if (!rest.empty()) asked["ability"] = rest[0];
        if (rest.size() >= 2) asked["target"] = rest[1];
    } else if (stats::ci_equals(verb, "say")) {
        asked["verb"] = "say";
        asked["text"] = join_words(rest);
    } else if (stats::ci_equals(verb, "join_party")) {
        asked["verb"] = "join_party";
        if (!rest.empty()) asked["target"] = rest[0];
    } else if (stats::ci_equals(verb, "leave_party")) {
        asked["verb"] = "leave_party";
    } else {
        asked["verb"] = "set_role";
        if (!rest.empty()) asked["role"] = rest[0];
    }
    if (const auto issuer = sink_.name_of(client_key)) asked["gm"] = *issuer;
    const auto result = bot_sink_->order(asked);
    if (result.value("accepted", false)) {
        const auto summary = result.value("summary", std::string());
        if (!summary.empty()) sink_.log("[Bot] " + summary);
        return sink_.reply(client_key, summary.empty() ? "done" : summary);
    }
    sink_.reply(client_key, result.value("reason", std::string("refused")));
}

void TestPlayer::status(const std::string& client_key, const std::vector<std::string>& words) const {
    if (words.size() < 2) return sink_.reply(client_key, "Usage: !bot status <name>");
    const auto* bot = find(words[1]);
    if (!bot) return sink_.reply(client_key, "No player bot called " + words[1]);
    const auto row = bot_sink_->status(bot->name);
    if (row.empty()) return sink_.reply(client_key, bot->name + " has no mind on this server");
    std::string text = bot->name + ": mind=" + row.value("mind", std::string("-")) +
                       " order=" + row.value("verb", std::string("-")) +
                       " target=" + row.value("target", row.value("engaged", std::string("-")));
    if (row.contains("hp") && row.at("hp").is_array() && row.at("hp").size() == 2)
        text += " hp=" + std::to_string(row.at("hp")[0].get<long>()) + "/" + std::to_string(row.at("hp")[1].get<long>());
    sink_.reply(client_key, text);
}

void TestPlayer::swarm(const std::string& client_key, const std::vector<std::string>& words) {
    static const char* kUsage = "Usage: !bot swarm <count> <Class> <level> [radius <m>] [at x y z] | !bot swarm stop";
    const auto swarm_bot = [](const TestPlayerIdentity& bot) { return bot.name.rfind(kSwarmPrefix, 0) == 0; };
    if (words.size() >= 2 && stats::ci_equals(words[1], "stop")) {
        size_t gone = 0;
        for (auto it = bots_.begin(); it != bots_.end();) {
            if (!swarm_bot(*it)) { ++it; continue; }
            sink_.logout(test_player_key(it->name));
            fights_.erase(it->name);
            it = bots_.erase(it);
            ++gone;
        }
        sink_.log("[Bot] swarm stopped: " + std::to_string(gone) + " bot(s) logged out");
        return sink_.reply(client_key, std::to_string(gone) + " swarm bot(s) logged out");
    }
    if (words.size() < 4) return sink_.reply(client_key, kUsage);
    const auto count = parse_decimal(words[1]);
    if (!count || *count < 1 || *count != static_cast<int>(*count)) return sink_.reply(client_key, kUsage);
    const auto cls = canonical_class(words[2]);
    if (cls.empty())
        return sink_.reply(client_key, "No class \"" + words[2] + "\": Bard, Cleric, Fighter, Mage, Ranger, Rogue, Summoner, Tank");
    const auto level = parse_decimal(words[3]);
    if (!level || *level < 1 || *level > TestBots::kMostLevel || *level != static_cast<int>(*level))
        return sink_.reply(client_key, "Level 1 to " + std::to_string(TestBots::kMostLevel));
    double radius_cm = 5000.0;
    std::optional<TestPlayerSpot> centre;   // `at x y z`: where a server request (no issuer standing anywhere) gathers it
    for (size_t i = 4; i < words.size();) {
        if (stats::ci_equals(words[i], "radius") && i + 1 < words.size()) {
            const auto metres = parse_decimal(words[i + 1]);
            if (!metres || *metres < 5 || *metres > 2000) return sink_.reply(client_key, "radius 5 to 2000 m");
            radius_cm = *metres * 100.0;
            i += 2;
        } else if (stats::ci_equals(words[i], "at") && i + 3 < words.size()) {
            const auto x = parse_decimal(words[i + 1]), y = parse_decimal(words[i + 2]), z = parse_decimal(words[i + 3]);
            if (!x || !y || !z || !valid_character_position({*x, *y, *z})) return sink_.reply(client_key, "at x y z: three world numbers");
            centre = TestPlayerSpot{*x, *y, *z, std::nullopt};
            i += 4;
        } else {
            return sink_.reply(client_key, kUsage);
        }
    }
    const size_t wanted = static_cast<size_t>(*count);
    if (bots_.size() + wanted > most_bots_)
        return sink_.reply(client_key, "At most " + std::to_string(most_bots_) + " player bots (AOC_TEST_BOTS_MAX), " +
                                           std::to_string(bots_.size()) + " logged in now");
    auto base = centre ? centre : sink_.position_of(client_key);
    if (!base) base = sink_.arena();
    if (!base) return sink_.reply(client_key, "Stand in the world, give at x y z, or set !arena, for the swarm to gather round");
    // Each spot keeps the issuer's own height over the landscape (a pawn's, not its feet's), off the heights file where
    // it reaches; elsewhere the issuer's height itself.
    const auto base_ground = sink_.ground(base->x, base->y);
    const double over_ground = base_ground ? base->z - *base_ground : 0.0;
    std::mt19937 dice(0x53574152u + static_cast<uint32_t>(bots_.size()));   // "SWAR": the same swarm for the same start
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    const auto spot_near = [&](double x, double y, double radius) {
        const double angle = 2.0 * 3.14159265358979323846 * unit(dice), reach = radius * std::sqrt(unit(dice));
        TestPlayerSpot spot{x + reach * std::cos(angle), y + reach * std::sin(angle), base->z, unit(dice) * 360.0};
        if (const auto ground = sink_.ground(spot.x, spot.y); ground && base_ground) spot.z = *ground + over_ground;
        return spot;
    };
    const auto lines = loadout_lines(cls);
    size_t serial = 1, patrolling = 0;
    for (size_t made = 0; made < wanted; ++made) {
        std::string name;
        do {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%s%04zu", kSwarmPrefix, serial++);
            name = buffer;
        } while (find(name));
        TestPlayerIdentity identity;
        identity.id = bot_character_id(name);
        identity.name = name;
        identity.class_name = cls;
        identity.level = static_cast<uint32_t>(*level);
        const auto spot = spot_near(base->x, base->y, radius_cm);
        sink_.login(identity, spot);
        bots_.push_back(identity);
        const auto key = test_player_key(name);
        for (const auto& line : lines) sink_.run_line(key, line);
        bot_sink_->stream(key);
        nlohmann::json route = nlohmann::json::array();
        for (int k = 0; k < 4; ++k) {
            const auto point = spot_near(spot.x, spot.y, kSwarmPatrolCm);
            route.push_back({point.x, point.y, point.z});
        }
        const auto answer = bot_sink_->order({{"who", name}, {"verb", "set_behaviour"}, {"behaviour", "patrol"},
                                              {"route", route}, {"loop", true}, {"by", "swarm"}});
        if (answer.value("accepted", false)) ++patrolling;
    }
    last_upkeep_ = {};
    char summary[192];
    std::snprintf(summary, sizeof(summary), "Swarm: %zu %s bot(s) level %u within %.0f m of (%.0f, %.0f, %.0f), %zu patrolling; "
                  "%zu player bots in all", wanted, cls.c_str(), static_cast<unsigned>(*level), radius_cm / 100.0, base->x,
                  base->y, base->z, patrolling, bots_.size());
    sink_.log(std::string("[Bot] ") + summary);
    sink_.reply(client_key, summary);
}

void TestPlayer::help(const std::string& client_key) const {
    sink_.reply(client_key,
                "Usage: !bot login <Class> <level> [name] [at x y z [yaw] | at me | at arena] | login stored <name> [at ...] | "
                "logout [name|all] | list | swarm <count> <Class> <level> [radius <m>] [at x y z] | swarm stop | seen <name> [n] | watch <name> on|off | invariants | "
                "fight <name> <nearest|creature> [reach <m>] [ability ...] | fight <name> stop | status <name> | "
                "move <name> <me|character|x y z|place> | follow <name> <character|me> | stop <name> | "
                "face <name> <character|me|yaw> | teleport <name> <me|character|x y z|place> | "
                "cast <name> <ability> [target] | say <name> <text> | join_party <name> [leader] | "
                "leave_party <name> | role <name> <tank|healer|support|damage|auto> | help");
    sink_.reply(client_key,
                "Quests and the item store need login stored <name>: a made-up bot (login <Class> <level>) has no character row.");
}

void TestPlayer::list(const std::string& client_key) const {
    if (bots_.empty()) return sink_.reply(client_key, "No player bot is logged in");
    std::string text;
    for (const auto& bot : bots_)
        text += (text.empty() ? "" : "; ") + bot.name + ": " + bot.class_name + " level " + std::to_string(bot.level);
    sink_.reply(client_key, text);
}

void TestPlayer::tick(std::chrono::steady_clock::time_point now) {
    if (bots_.empty()) return;
    // More bots than a test of one player on another (a swarm): their upkeep goes round a slice a pass, each bot once a
    // period, the way real connections' own phases spread theirs (connection_upkeep_locked). Every bot in one pass
    // would be a spike no server with that many real players sees.
    const bool sliced = bots_.size() > kMostBots;
    if (sliced) {
        const double period = std::chrono::duration<double>(kUpkeepPeriod).count();
        const double since = last_slice_ == std::chrono::steady_clock::time_point{}
                                 ? period
                                 : std::min(period, std::chrono::duration<double>(now - last_slice_).count());
        last_slice_ = now;
        // What a whole number of bots does not cover this pass is carried to the next, so a period is each bot once.
        slice_carry_ += static_cast<double>(bots_.size()) * since / period;
        const auto due = std::min(bots_.size(), static_cast<size_t>(slice_carry_));
        slice_carry_ = std::min(slice_carry_ - static_cast<double>(due), 1.0);
        for (size_t i = 0; i < due; ++i) {
            upkeep_cursor_ %= bots_.size();
            sink_.upkeep(test_player_key(bots_[upkeep_cursor_++].name));
        }
    }
    if (last_upkeep_ != std::chrono::steady_clock::time_point{} && now - last_upkeep_ < kUpkeepPeriod) return;
    const double dt_s = last_upkeep_ == std::chrono::steady_clock::time_point{}
                            ? std::chrono::duration<double>(kUpkeepPeriod).count()
                            : std::min(0.5, std::chrono::duration<double>(now - last_upkeep_).count());
    last_upkeep_ = now;
    if (!sliced)
        for (const auto& bot : bots_) sink_.upkeep(test_player_key(bot.name));
    if (!bot_sink_) return;
    // Every connection's state copied and checked: a test of a few bots wants it, a swarm's load test would only measure
    // it (every 200 ms over all 600, which no real player costs).
    if (!sliced) bot_sink_->check_invariants();
    // The fights (net/bot_fight.h): one step each. Actions are carried out after the step, on the bot's own key.
    for (auto it = fights_.begin(); it != fights_.end();) {
        const auto key = test_player_key(it->first);
        auto& fight = it->second;
        const auto action = fight_step(fight, bot_sink_->sense(key, fight_target_word(fight)), dt_s);
        if (action.kind == BotFightAction::Kind::End) {
            fight_ended(it->first, fight, action.reason);
            it = fights_.erase(it);
            continue;
        }
        if (action.kind == BotFightAction::Kind::Walk) bot_sink_->step_toward(key, action.x, action.y, action.step_cm);
        // The `!cast` turns the bot to its target first (`CastRelay::select`).
        if (action.kind == BotFightAction::Kind::Press) sink_.run_line(key, "!cast " + action.ability + " " + action.target);
        ++it;
    }
}

}  // namespace aoc::net

