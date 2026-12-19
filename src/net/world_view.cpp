#include "net/world_view.h"
#include "net/chat_commands.h"
#include "net/character/character_position.h"

#include "stats/stat_sheet.h"
#include "world/npc_walk.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace aoc::net {

namespace {

constexpr double kPi = 3.14159265358979323846;

double tenths(double value) { return std::round(value * 10.0) / 10.0; }

std::string hex(uint64_t actor) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(actor));
    return buf;
}

struct Seen {
    const WorldCreature* creature;
    double distance_cm;
    double bearing;
};

std::vector<Seen> around_of(const WorldCharacter& character, const std::vector<WorldCreature>& creatures,
                            double radius_cm) {
    std::vector<Seen> out;
    for (const auto& creature : creatures) {
        const double dx = creature.x - character.x, dy = creature.y - character.y;
        const double distance = std::hypot(dx, dy);
        if (distance <= radius_cm) out.push_back({&creature, distance, bearing_deg(character.yaw, dx, dy)});
    }
    std::sort(out.begin(), out.end(), [](const Seen& a, const Seen& b) { return a.distance_cm < b.distance_cm; });
    return out;
}

std::string turn_words(double bearing) {
    char buf[48];
    if (std::abs(bearing) < 1.0) return "straight ahead";
    std::snprintf(buf, sizeof(buf), "%.0f deg to your %s", std::abs(bearing), bearing > 0 ? "right" : "left");
    return buf;
}

}  // namespace

double bearing_deg(double facing_deg, double dx, double dy) {
    double relative = std::fmod(world::heading_deg(dx, dy) - facing_deg, 360.0);
    if (relative <= -180.0) relative += 360.0;
    else if (relative > 180.0) relative -= 360.0;
    return relative;
}

// This server chooses 45 degrees either side for GM reports and selection;
// the angle is not from the client.
bool in_front(double bearing) { return std::abs(bearing) <= 45.0; }

std::vector<Spot> arc_ahead(double x, double y, double facing_deg, double distance_cm, int count,
                            double spacing_cm) {
    std::vector<Spot> out;
    if (count < 1 || distance_cm <= 0) return out;
    // Arc length over radius: the angle between two neighbours.
    const double step = spacing_cm / distance_cm * 180.0 / kPi;
    for (int i = 0; i < count; ++i) {
        const double yaw = facing_deg + (i - (count - 1) / 2.0) * step;
        const double radians = yaw * kPi / 180.0;
        Spot spot;
        spot.x = x + distance_cm * std::cos(radians);
        spot.y = y + distance_cm * std::sin(radians);
        spot.yaw_deg = std::fmod(yaw + 180.0 + 360.0, 360.0);
        out.push_back(spot);
    }
    return out;
}

std::vector<Spot> arc_through(double x, double y, double px, double py, int count, double spacing_cm) {
    const double distance = std::hypot(px - x, py - y);
    if (distance < 1.0) return std::vector<Spot>(static_cast<size_t>(std::max(count, 0)), Spot{px, py, 0.0});
    return arc_ahead(x, y, world::heading_deg(px - x, py - y), distance, count, spacing_cm);
}

namespace {

nlohmann::ordered_json state_body(const WorldState& state) {
    using json = nlohmann::ordered_json;
    json out;
    out["char"] = state.name;
    out["hp"] = std::round(state.hp.current);
    out["hp_max"] = std::round(state.hp.maximum);
    out["mana"] = std::round(state.mana.current);
    out["mana_max"] = std::round(state.mana.maximum);
    out["stamina"] = std::round(state.stamina.current);
    out["stamina_max"] = std::round(state.stamina.maximum);
    json resources = json::object();
    for (const auto& [name, value] : state.resources) resources[name] = tenths(value);
    out["resources"] = std::move(resources);
    json cooldowns = json::array();
    for (const auto& one : state.cooldowns)
        cooldowns.push_back({{"ability", one.ability}, {"remaining_s", tenths(one.remaining_s)},
                             {"charges", one.charges}, {"max_charges", one.max_charges}});
    out["cooldowns"] = std::move(cooldowns);
    json effects = json::array();
    for (const auto& one : state.effects)
        effects.push_back({{"name", one.name}, {"stacks", one.stacks},
                           {"remaining_s", one.remaining_s ? json(tenths(*one.remaining_s)) : json(nullptr)},
                           {"source", one.source}});
    out["effects"] = std::move(effects);
    out["casting"] = state.casting ? json({{"ability", state.casting->ability}, {"use", state.casting->use},
                                          {"elapsed_s", tenths(state.casting->elapsed_s)}})
                                   : json(nullptr);
    out["dead"] = state.dead;
    out["god"] = state.god;
    return out;
}

}  // namespace

std::string state_line(double t, const WorldState& state) {
    nlohmann::ordered_json line;
    line["t"] = std::round(t * 1000.0) / 1000.0;
    const auto body = state_body(state);   // named: `.items()` of a temporary dangles
    for (const auto& [key, value] : body.items()) line[key] = value;
    return "[State] " + line.dump();
}

void add_effect(std::vector<WorldState::Effect>& effects, WorldState::Effect entry) {
    const auto same = std::find_if(effects.begin(), effects.end(),
                                   [&](const auto& one) { return one.name == entry.name; });
    if (same == effects.end()) {
        effects.push_back(std::move(entry));
        return;
    }
    same->stacks += entry.stacks;
    if (entry.remaining_s && (!same->remaining_s || *entry.remaining_s > *same->remaining_s))
        same->remaining_s = entry.remaining_s;
}

std::string world_line(double t, const WorldCharacter& character, const std::vector<WorldCreature>& around,
                       double radius_cm, const WorldState* state) {
    using json = nlohmann::ordered_json;
    json me;
    me["name"] = character.name;
    me["x"] = std::round(character.x);
    me["y"] = std::round(character.y);
    me["z"] = std::round(character.z);
    me["yaw"] = tenths(character.yaw);
    me["pitch"] = character.pitch ? json(tenths(*character.pitch)) : json(nullptr);
    me["yaw_age_s"] = character.yaw_age_s ? json(tenths(*character.yaw_age_s)) : json(nullptr);
    me["hp"] = character.hp ? json(*character.hp) : json(nullptr);
    me["target"] = character.target ? json(*character.target) : json(nullptr);
    json near = json::array();
    for (const auto& seen : around_of(character, around, radius_cm)) {
        const auto& creature = *seen.creature;
        json one;
        one["id"] = hex(creature.actor);
        one["name"] = creature.name;
        one["class"] = creature.cls;
        one["x"] = std::round(creature.x);
        one["y"] = std::round(creature.y);
        one["z"] = std::round(creature.z);
        one["dist"] = tenths(seen.distance_cm / 100.0);
        one["bearing"] = tenths(seen.bearing);
        one["in_front"] = in_front(seen.bearing);
        one["hp"] = creature.hp;
        one["state"] = creature.state;
        one["hp_max"] = creature.hp_max;
        one["side"] = creature.side.empty() ? json(nullptr) : json(creature.side);
        one["bot"] = creature.bot.empty() ? json(nullptr) : json(creature.bot);
        one["party"] = creature.party;
        one["effects"] = creature.effects;
        near.push_back(std::move(one));
    }
    json line;
    line["t"] = std::round(t * 1000.0) / 1000.0;
    line["radius"] = tenths(radius_cm / 100.0);
    line["char"] = std::move(me);
    line["near"] = std::move(near);
    line["state"] = state ? state_body(*state) : json(nullptr);
    return "[World] " + line.dump();
}

std::optional<std::string> WorldView::line_for(const std::string& client_key, double radius_cm) {
    const auto character = sink_.character(client_key);
    if (!character) return std::nullopt;
    const double t = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto state = sink_.state(client_key);
    return world_line(t, *character, sink_.creatures(client_key), radius_cm, state ? &*state : nullptr);
}

void WorldView::where(const std::string& client_key, const std::vector<std::string>& words) {
    double radius_m = kDefaultRadiusM;
    if (!words.empty()) {
        const auto asked = parse_decimal(words[0]);
        if (!asked || *asked <= 0 || !valid_character_position({*asked, 0, 0}))
            return sink_.reply(client_key, "Usage: !where [radius in metres]: " + words[0]);
        radius_m = std::min(*asked, kMostRadiusM);
    }
    const auto character = sink_.character(client_key);
    if (!character) return sink_.reply(client_key, "The server does not know where you are standing yet");
    const auto creatures = sink_.creatures(client_key);
    const double t = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto now_state = sink_.state(client_key);
    sink_.log(world_line(t, *character, creatures, radius_m * 100.0, now_state ? &*now_state : nullptr));
    const auto seen = around_of(*character, creatures, radius_m * 100.0);
    char head[96];
    std::snprintf(head, sizeof(head), "You: yaw %.0f. %zu within %.0f m", character->yaw, seen.size(), radius_m);
    std::string text = head;
    // The nearest three in chat; the log line has them all.
    for (size_t i = 0; i < seen.size() && i < 3; ++i) {
        char one[128];
        std::snprintf(one, sizeof(one), "%s %s %.1f m, %s", i ? ";" : ":", seen[i].creature->name.c_str(),
                      seen[i].distance_cm / 100.0, turn_words(seen[i].bearing).c_str());
        text += one;
    }
    sink_.reply(client_key, text);
}

void WorldView::feed(const std::string& client_key, const std::vector<std::string>& words, Clock::time_point now) {
    const bool off = !words.empty() && stats::ci_equals(words[0], "off");
    const bool on = !words.empty() && stats::ci_equals(words[0], "on");
    if (!on && !off) return sink_.reply(client_key, "Usage: !worldfeed on [hz] | off");
    if (off) {
        feeds_.erase(client_key);
        return sink_.reply(client_key, "World feed off");
    }
    double hz = 1.0;
    if (words.size() > 1) {
        const auto asked = parse_decimal(words[1]);
        if (!asked || *asked <= 0 || !valid_character_position({*asked, 0, 0}))
            return sink_.reply(client_key, "Usage: !worldfeed on [hz] | off: " + words[1]);
        hz = std::clamp(*asked, kLeastHz, kMostHz);
    }
    feeds_[client_key] = {std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz)), now};
    char text[64];
    std::snprintf(text, sizeof(text), "World feed on: a [World] line %.2g times a second", hz);
    sink_.reply(client_key, text);
}

void WorldView::state(const std::string& client_key) {
    const auto now = sink_.state(client_key);
    if (!now) return sink_.reply(client_key, "The server has no character for you yet");
    const double t = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    sink_.log(state_line(t, *now));
    char text[160];
    std::snprintf(text, sizeof(text), "HP %.0f/%.0f, Mana %.0f/%.0f, Stamina %.0f/%.0f; %zu on cooldown, %zu effect(s)%s%s",
                  now->hp.current, now->hp.maximum, now->mana.current, now->mana.maximum, now->stamina.current,
                  now->stamina.maximum, now->cooldowns.size(), now->effects.size(), now->casting ? "; casting" : "",
                  now->dead ? "; dead" : "");
    sink_.reply(client_key, text);
}

void WorldView::face(const std::string& client_key, const std::vector<std::string>& words, Clock::time_point now) {
    if (words.empty()) return sink_.reply(client_key, "Usage: !face <nearest|0xactor|name> | turn on|off");
    if (stats::ci_equals(words[0], "turn")) {
        const bool on = words.size() > 1 && stats::ci_equals(words[1], "on");
        if (!on && !(words.size() > 1 && stats::ci_equals(words[1], "off")))
            return sink_.reply(client_key, std::string("Usage: !face turn on|off (now ")
                                               + (turning(client_key) ? "on)" : "off)"));
        if (on) turn_on_.insert(client_key);
        else turn_on_.erase(client_key);
        return sink_.reply(client_key, on ? "!face now turns your character and camera to the target"
                                          : "!face now only selects; it does not turn you");
    }
    const auto character = sink_.character(client_key);
    if (!character) return sink_.reply(client_key, "The server does not know where you are standing yet");
    const auto creatures = sink_.creatures(client_key);
    const auto seen = around_of(*character, creatures, kMostRadiusM * 100.0);
    const Seen* pick = nullptr;
    const auto& wanted = words[0];
    for (const auto& one : seen) {
        const auto& creature = *one.creature;
        if (stats::ci_equals(wanted, "nearest") ? creature.state == "alive"
                                                : (stats::ci_equals(wanted, hex(creature.actor))
                                                   || stats::ci_equals(wanted, creature.name)
                                                   || (!creature.bot.empty() && stats::ci_equals(wanted, creature.bot))
                                                   || stats::ci_equals(wanted, creature.cls))) {
            pick = &one;   // nearest first, so the first match is the nearest
            break;
        }
    }
    if (!pick) {
        sink_.log("[Face] " + character->name + " -> nothing called \"" + wanted + "\" within 200 m");
        return sink_.reply(client_key, "Nothing called \"" + wanted + "\" within 200 m");
    }
    sink_.select(client_key, pick->creature->actor);
    char line[160];
    std::snprintf(line, sizeof(line), "[Face] %s -> %s %s dist=%.1fm bearing=%.1f in_front=%s", character->name.c_str(),
                  pick->creature->name.c_str(), hex(pick->creature->actor).c_str(), pick->distance_cm / 100.0,
                  pick->bearing, in_front(pick->bearing) ? "true" : "false");
    sink_.log(line);
    char text[200];
    if (!turning(client_key)) {
        // Off: `AController::ClientSetRotation` has no index that has been
        // seen to work (docs/moving-a-player.md, "Why not
        // `ClientSetLocation`"), so this selects and says which way to turn.
        std::snprintf(text, sizeof(text), "%s (%s) %.1f m, %s: selected. Turn yourself (!face turn on lets the server try)",
                      pick->creature->name.c_str(), pick->creature->cls.c_str(), pick->distance_cm / 100.0,
                      turn_words(pick->bearing).c_str());
        return sink_.reply(client_key, text);
    }
    // The yaw the target lies at is the character's own plus the bearing.
    const double yaw = tenths(std::fmod(character->yaw + pick->bearing + 360.0, 360.0));
    if (!sink_.turn(client_key, yaw)) {
        std::snprintf(line, sizeof(line), "[Face] %s turn to yaw=%.1f not sent: no pawn to send it on",
                      character->name.c_str(), yaw);
        sink_.log(line);
        return sink_.reply(client_key, "Selected, but the turn could not be sent: you have no pawn yet");
    }
    std::snprintf(line, sizeof(line), "[Face] %s turn sent: yaw=%.1f (was %.1f) SetPlayerAndCameraRotation",
                  character->name.c_str(), yaw, character->yaw);
    sink_.log(line);
    turns_[client_key] = {character->name, yaw, now};
    std::snprintf(text, sizeof(text), "%s (%s) %.1f m: selected, turning you %s (yaw %.0f)",
                  pick->creature->name.c_str(), pick->creature->cls.c_str(), pick->distance_cm / 100.0,
                  turn_words(pick->bearing).c_str(), yaw);
    sink_.reply(client_key, text);
}

bool WorldView::check_turn(const std::string& client_key, const Turn& turn, Clock::time_point now) {
    const double since_s = std::chrono::duration<double>(now - turn.sent).count();
    const auto character = sink_.character(client_key);
    // A yaw younger than the send came from a move made after it.
    const bool fresh = character && character->yaw_age_s && *character->yaw_age_s < since_s;
    char line[200];
    if (fresh) {
        double off = std::fmod(std::abs(character->yaw - turn.wanted_deg), 360.0);
        if (off > 180.0) off = 360.0 - off;
        std::snprintf(line, sizeof(line), "[Face] %s turned: yaw=%.1f wanted=%.1f off=%.1f ok=%s", turn.name.c_str(),
                      character->yaw, turn.wanted_deg, off, off <= kTurnToleranceDeg ? "true" : "false");
    } else if (now - turn.sent >= kTurnWait) {
        std::snprintf(line, sizeof(line), "[Face] %s turn not seen: yaw=%.1f wanted=%.1f after %.1fs ok=false",
                      turn.name.c_str(), character ? character->yaw : 0.0, turn.wanted_deg, since_s);
    } else {
        return false;
    }
    sink_.log(line);
    return true;
}

void WorldView::tick(Clock::time_point now) {
    for (auto& [client_key, feed] : feeds_) {
        if (now < feed.next) continue;
        feed.next = now + feed.every;
        if (const auto line = line_for(client_key, kDefaultRadiusM * 100.0)) sink_.log(*line);
    }
    for (auto it = turns_.begin(); it != turns_.end();) {
        if (check_turn(it->first, it->second, now)) it = turns_.erase(it);
        else ++it;
    }
}

void WorldView::forget(const std::string& client_key) {
    feeds_.erase(client_key);
    turn_on_.erase(client_key);
    turns_.erase(client_key);
}

}  // namespace aoc::net
