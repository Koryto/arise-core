#include "features/dynamic_events/runtime/event_state_file.h"

#include "util/json_file.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace aoc::dynamic_events {

using Json = nlohmann::json;

Json EventState::to_json() const {
    Json out;
    out["schema_version"] = kSchemaVersion;
    out["_comment"] = "The world-event runtime's state across a restart (features/dynamic_events/runtime/"
                      "event_state_file.h). Written by the server; times are Unix seconds.";
    Json vars = Json::object();
    for (const auto& [name, value] : world_variables) vars[name] = value;
    out["world_variables"] = vars;
    Json runs = Json::array();
    for (const auto& r : open_runs) {
        Json row{{"run", r.run},
                 {"quest", id_text(r.quest)},
                 {"event", r.event},
                 {"stage", r.stage},
                 {"started_wall", r.started_wall}};
        if (r.cooldown_until_wall) row["cooldown_until_wall"] = *r.cooldown_until_wall;
        if (r.level_zone) row["level_zone"] = id_text(r.level_zone);
        runs.push_back(row);
    }
    out["open_runs"] = runs;
    Json controllers = Json::array();
    for (const auto& c : this->controllers)
        controllers.push_back({{"run", c.run}, {"event", c.event}, {"slot", c.slot}, {"state", c.state}});
    out["controllers"] = controllers;
    if (!resumed_runs.empty()) {
        Json resumed = Json::array();
        for (const auto& r : resumed_runs) {
            Json area = Json::object();
            for (const auto& [name, value] : r.area_variables) area[name] = value;
            Json row = {{"run", r.run},     {"event", r.event}, {"slot", r.slot},
                        {"state", r.state}, {"book", r.book},   {"area_variables", area}};
            if (!r.actors.is_null()) row["actors"] = r.actors;  // Harbinger H3a: an optional key
            resumed.push_back(std::move(row));
        }
        out["resumed_runs"] = resumed;
    }
    Json nb = Json::object();
    for (const auto& [quest, wall] : not_before) nb[id_text(quest)] = wall;
    out["not_before"] = nb;
    if (!zone_not_before.empty()) {
        Json zoned = Json::object();
        for (const auto& [key, wall] : zone_not_before) zoned[id_text(key.first) + "@" + id_text(key.second)] = wall;
        out["zone_not_before"] = zoned;
    }
    out["next_run"] = next_run;
    if (!schedule.is_null()) out["schedule"] = schedule;
    return out;
}

EventState EventState::from_json(const Json& document) {
    if (!document.is_object() || document.value("schema_version", 0) != kSchemaVersion)
        throw std::runtime_error("not a world-event state of schema " + std::to_string(kSchemaVersion));
    EventState out;
    // Named copies: a loop over value(...).items() walks a temporary already destroyed.
    const auto variables = document.value("world_variables", Json::object());
    for (const auto& [name, value] : variables.items())
        out.world_variables[name] = value.get<int64_t>();
    for (const auto& row : document.value("open_runs", Json::array())) {
        EventStateRun r;
        r.run = row.at("run").get<uint64_t>();
        r.quest = record_id(row.at("quest"));
        r.event = row.value("event", std::string{});
        r.stage = row.value("stage", std::string{});
        r.started_wall = row.value("started_wall", 0.0);
        if (const auto it = row.find("cooldown_until_wall"); it != row.end() && it->is_number())
            r.cooldown_until_wall = it->get<double>();
        if (const auto it = row.find("level_zone"); it != row.end() && !it->is_null()) r.level_zone = record_id(*it);
        out.open_runs.push_back(std::move(r));
    }
    for (const auto& row : document.value("controllers", Json::array()))
        out.controllers.push_back({row.at("run").get<uint64_t>(), row.value("event", std::string{}),
                                   row.value("slot", std::string{}), row.at("state")});
    for (const auto& row : document.value("resumed_runs", Json::array())) {
        EventStateResumed r;
        r.run = row.at("run").get<uint64_t>();
        r.event = row.value("event", std::string{});
        r.slot = row.value("slot", std::string{});
        r.state = row.at("state");
        if (const auto it = row.find("book"); it != row.end()) r.book = *it;
        const auto area = row.value("area_variables", Json::object());
        for (const auto& [name, value] : area.items()) r.area_variables[name] = value.get<int64_t>();
        if (const auto it = row.find("actors"); it != row.end() && it->is_object()) r.actors = *it;
        out.resumed_runs.push_back(std::move(r));
    }
    const auto not_before = document.value("not_before", Json::object());
    for (const auto& [quest, wall] : not_before.items())
        out.not_before[record_id_text(quest)] = wall.get<double>();
    const auto zone_not_before = document.value("zone_not_before", Json::object());
    for (const auto& [key, wall] : zone_not_before.items()) {
        const auto at = key.find('@');
        if (at == std::string::npos) throw std::runtime_error("zone_not_before key " + key + " is not <quest>@<zone>");
        out.zone_not_before[{record_id_text(std::string_view(key).substr(0, at)),
                             record_id_text(std::string_view(key).substr(at + 1))}] = wall.get<double>();
    }
    out.next_run = std::max<uint64_t>(1, document.value("next_run", uint64_t{1}));
    if (const auto it = document.find("schedule"); it != document.end() && it->is_object()) out.schedule = *it;
    return out;
}

EventState EventStateFile::read(std::string* error) const {
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) return {};
    try {
        std::ifstream file(path_, std::ios::binary);
        if (!file) throw std::runtime_error("cannot open it");
        return EventState::from_json(Json::parse(file));
    } catch (const std::exception& e) {
        if (error) *error = path_.string() + ": " + e.what();
        return {};
    }
}

std::optional<std::filesystem::path> EventStateFile::set_aside(std::string* error) const {
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) {
        if (error) *error = path_.string() + ": no file to keep";
        return std::nullopt;
    }
    for (int n = 1; n < 1000; ++n) {
        auto kept = path_;
        kept += ".unreadable-" + std::to_string(n);
        if (std::filesystem::exists(kept, ec)) continue;
        std::filesystem::rename(path_, kept, ec);
        if (ec) {
            if (error) *error = path_.string() + " could not be moved to " + kept.string() + ": " + ec.message();
            return std::nullopt;
        }
        return kept;
    }
    if (error) *error = path_.string() + ": 999 unreadable copies are kept already";
    return std::nullopt;
}

void EventStateFile::write(const EventState& state) const {
    if (path_.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(), ec);
    }
    util::write_json_file(path_, state.to_json());
}

}  // namespace aoc::dynamic_events
