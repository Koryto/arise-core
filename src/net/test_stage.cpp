#include "net/test_stage.h"
#include "net/chat_commands.h"
#include "net/character/character_position.h"

#include "stats/stat_sheet.h"
#include "util/json_file.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace aoc::net {

namespace {

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
    return out;
}

std::string metres(double m) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", m);
    return text;
}

}  // namespace

std::optional<double> clear_radius_m(const std::vector<std::string>& words, std::string& error) {
    if (words.empty()) return std::nullopt;
    const auto asked = words.size() == 1 ? parse_decimal(words[0]) : std::nullopt;
    if (!asked || !(*asked > 0)) error = "Usage: !clear [radius in metres]";
    return asked;
}

std::string reset_line(const ResetDone& done) {
    std::string line = "[Console] !reset " + done.name + ":";
    std::vector<std::string> parts;
    if (done.revived) parts.push_back("revived");
    parts.push_back(done.pools.empty() ? "pools already full" : "pools " + joined(done.pools));
    parts.push_back(done.cooldowns.empty() ? "no cooldowns"
                                           : std::to_string(done.cooldowns.size()) + " cooldowns reset (" +
                                                 joined(done.cooldowns) + ")");
    parts.push_back(done.effects.empty() ? "no effects removed"
                                         : std::to_string(done.effects.size()) + " effects removed (" +
                                               joined(done.effects) + ")");
    parts.push_back(std::to_string(done.passives_kept) + " passives kept");
    for (size_t i = 0; i < parts.size(); ++i) line += (i ? "; " : " ") + parts[i];
    return line;
}

std::string clear_line(const std::string& name, const std::vector<StageSpawn>& removed, size_t kept, size_t zones,
                       std::optional<double> radius_m) {
    std::vector<std::string> creatures, bots;
    for (const auto& one : removed) (one.bot ? bots : creatures).push_back(one.id + " " + one.what);
    std::string line = "[Console] !clear " + name + (radius_m ? " within " + metres(*radius_m) + " m" : "") + ": ";
    line += std::to_string(creatures.size()) + " creatures" + (creatures.empty() ? "" : " (" + joined(creatures) + ")");
    line += ", " + std::to_string(bots.size()) + " bots" + (bots.empty() ? "" : " (" + joined(bots) + ")");
    line += ", " + std::to_string(zones) + " zones ended";
    if (kept) line += "; " + std::to_string(kept) + " spawns further out left";
    return line;
}

void TestStage::reset(const std::string& client_key, const std::string& name, const std::vector<std::string>& words) {
    (void)name;
    if (!words.empty()) return sink_.reply(client_key, "Usage: !reset (no words after it)");
    auto done = sink_.reset(client_key);
    if (!done) return sink_.reply(client_key, "The server has no character for you yet");
    // Last: an effect taken off can put a cooldown on (a Fighter Form's ExpireCooldown).
    done->cooldowns = sink_.cooldowns_back(client_key);
    sink_.log(reset_line(*done));
    std::string text = done->revived ? "Revived; full" : "Full";
    text += " health, mana and stamina, " + std::to_string(done->cooldowns.size()) + " cooldowns back, " +
            std::to_string(done->effects.size()) + " effects off, " + std::to_string(done->passives_kept) +
            " passives kept";
    sink_.reply(client_key, text);
}

void TestStage::clear(const std::string& client_key, const std::string& name, const std::vector<std::string>& words) {
    std::string error;
    const auto radius_m = clear_radius_m(words, error);
    if (!error.empty()) return sink_.reply(client_key, error);
    std::vector<StageSpawn> removed;
    size_t kept = 0;
    for (const auto& one : sink_.spawned(client_key)) {
        if (radius_m && one.distance_cm > *radius_m * 100.0) {
            ++kept;
            continue;
        }
        if (sink_.remove_spawn(client_key, one)) removed.push_back(one);
    }
    const auto zones = sink_.end_zones(client_key);
    sink_.log(clear_line(name, removed, kept, zones, radius_m));
    size_t bots = 0;
    for (const auto& one : removed) bots += one.bot;
    std::string text = "Cleared " + std::to_string(removed.size() - bots) + " creatures, " + std::to_string(bots) +
                       " bots and " + std::to_string(zones) + " zones";
    if (kept) text += "; " + std::to_string(kept) + " further out than " + metres(*radius_m) + " m left";
    sink_.reply(client_key, text);
}

std::optional<StagePoint> TestStage::arena_point() const {
    std::ifstream in(arena_file_);
    if (!in) return std::nullopt;
    try {
        const auto json = nlohmann::json::parse(in);
        StagePoint point{json.at("x").get<double>(), json.at("y").get<double>(), json.at("z").get<double>(),
                         json.value("yaw", 0.0)};
        if (!valid_character_position({point.x, point.y, point.z})) return std::nullopt;
        return point;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool TestStage::save_arena(const StagePoint& at) const {
    try {
        util::write_json_file(arena_file_, {{"x", at.x}, {"y", at.y}, {"z", at.z}, {"yaw", at.yaw}});
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

void TestStage::arena(const std::string& client_key, const std::string& name, const std::vector<std::string>& words) {
    static const char* kUsage = "Usage: !arena | !arena set [x y z [yaw]]";
    if (!words.empty()) {
        if (!stats::ci_equals(words[0], "set")) return sink_.reply(client_key, kUsage);
        std::optional<StagePoint> at;
        if (words.size() == 1) {
            at = sink_.position(client_key);
            if (!at) return sink_.reply(client_key, "The server does not know where you are standing yet");
        } else if (words.size() == 4 || words.size() == 5) {
            std::vector<double> values;
            for (size_t i = 1; i < words.size(); ++i) {
                const auto value = parse_decimal(words[i]);
                if (!value) return sink_.reply(client_key, "Not a number: " + words[i]);
                if (i <= 3 && !valid_character_position({*value, 0, 0}))
                    return sink_.reply(client_key, "Outside the world: " + words[i]);
                values.push_back(*value);
            }
            at = StagePoint{values[0], values[1], values[2], values.size() == 4 ? values[3] : 0.0};
        } else {
            return sink_.reply(client_key, kUsage);
        }
        if (!valid_character_position({at->x, at->y, at->z}))
            return sink_.reply(client_key, "Outside the world: current position");
        if (!save_arena(*at)) return sink_.reply(client_key, "Could not write " + arena_file_.string());
        char text[160];
        std::snprintf(text, sizeof(text), "!arena %s: set to (%.0f, %.0f, %.0f) yaw %.0f", name.c_str(), at->x,
                      at->y, at->z, at->yaw);
        sink_.log(std::string("[Console] ") + text);
        return sink_.reply(client_key, text);
    }
    const auto at = arena_point();
    if (!at) return sink_.reply(client_key, "No arena yet: stand on a flat spot and say !arena set");
    if (const auto refused = sink_.teleport(client_key, *at)) return sink_.reply(client_key, *refused);
    char text[160];
    std::snprintf(text, sizeof(text), "!arena %s: to (%.0f, %.0f, %.0f) yaw %.0f, then !clear", name.c_str(), at->x,
                  at->y, at->z, at->yaw);
    sink_.log(std::string("[Console] ") + text);
    sink_.reply(client_key, text);
    clear(client_key, name, {});
}

}  // namespace aoc::net
