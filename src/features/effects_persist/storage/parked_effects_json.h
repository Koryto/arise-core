#pragma once
// One character's parked effects (world/parked_effects.h) as JSON, for player.parked_effects (migration 191), and back.
//
// steady_clock means nothing in another process, so every time of an entry is written as signed milliseconds from the moment
// of writing (`now`): an `expires` of 90000 is 90 seconds left. Reading it back, the server's own
// clock stands in for `now`, and what the database says the server was down (`away_ms`, its clock: written_at to now) is
// taken off every time when the clock `Runs`; a `Paused` row keeps what it had left. A row that has run out is dropped.
// The entry's own fields are the ones EffectEngine::put_back and the buff bar read (record, stacks, moved stat amounts,
// clocks, tick state, instigator); not kept: `item` and `source_zone` (take() clears them), `source_node` (keeps() refuses
// any entry with one), `cached_tick_damage`, `origin_reaction` and `fragility_damage_taken` (damage state a buff has none of).
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "world/parked_effects.h"

namespace aoc::effects_persist {

class ParkedEffectsJson {
public:
    using Clock = aoc::world::ParkedEffects::Clock;
    using Waiting = aoc::world::ParkedEffects::Waiting;
    using Json = nlohmann::json;

    /// `waiting` as written at `now`; `parked` supplies each entry as it stands then (`ParkedEffects::as_at`).
    static Json write(const aoc::world::ParkedEffects& parked, const Waiting& waiting, Clock::time_point now) {
        Json out = Json::object();
        out["paused"] = parked.offline_clock() == aoc::world::OfflineClock::Paused;
        Json effects = Json::array();
        for (const auto& held : waiting.effects) {
            const auto on = parked.as_at(held, now);
            Json entry = {{"key", held.leaving_key},
                          {"name", on.name},
                          {"record", on.record},
                          {"instigator", on.instigator},
                          {"source_ability", on.source_ability},
                          {"charge", on.charge},
                          {"tags", on.tags},
                          {"tick_seconds", on.tick_seconds},
                          {"ticks", on.ticks},
                          {"taunts", on.taunts},
                          {"persists_through_death", on.persists_through_death},
                          {"stacks", on.stacks},
                          {"per_stack", on.per_stack},
                          {"per_application", on.per_application},
                          {"category", on.category},
                          {"pvp_force", on.pvp_force ? Json(*on.pvp_force) : Json(nullptr)},
                          {"applied", ms(on.applied, now)},
                          {"expires", ms(on.expires, now)},
                          {"next_tick", on.next_tick.time_since_epoch().count() ? Json(ms(on.next_tick, now)) : Json(nullptr)},
                          {"last_tick", on.last_tick.time_since_epoch().count() ? Json(ms(on.last_tick, now)) : Json(nullptr)},
                          {"progress_since", on.progress_since ? Json(ms(*on.progress_since, now)) : Json(nullptr)}};
            Json moved = Json::array();
            for (const auto& [stat, amount] : on.moved) moved.push_back({stat, amount});
            entry["moved"] = std::move(moved);
            effects.push_back(std::move(entry));
        }
        out["effects"] = std::move(effects);
        if (waiting.custom)
            out["custom"] = {{"ability", waiting.custom->ability_id}, {"item", waiting.custom->item_id}};
        return out;
    }

    /// What `row` parks, read at `now` after the server was down `away_ms` (the database's clock). Entries parked on a
    /// `Runs` clock lose `away_ms` of what they had left, and those that have none are dropped; a `Paused` row keeps it.
    /// Every entry's `parked_at` is `now`, where `ParkedEffects::take` counts a paused clock from.
    static Waiting read(const Json& row, Clock::time_point now, int64_t away_ms) {
        Waiting out;
        const bool paused = row.value("paused", false);
        const auto gone = paused ? std::chrono::milliseconds(0) : std::chrono::milliseconds(std::max<int64_t>(away_ms, 0));
        const auto at = [&](const Json& value) { return now + std::chrono::milliseconds(value.get<int64_t>()) - gone; };
        for (const auto& entry : row.value("effects", Json::array())) {
            aoc::world::StatusEffect on;
            on.name = entry.value("name", std::string());
            on.record = entry.at("record").get<uint64_t>();
            on.instigator = entry.value("instigator", std::string());
            on.source_ability = entry.value("source_ability", uint64_t{0});
            on.charge = entry.value("charge", 1.0f);
            on.tags = entry.value("tags", std::vector<std::string>());
            on.tick_seconds = entry.value("tick_seconds", 0.0);
            on.ticks = entry.value("ticks", 0);
            on.taunts = entry.value("taunts", false);
            on.persists_through_death = entry.value("persists_through_death", false);
            on.stacks = entry.value("stacks", 1);
            on.per_stack = entry.value("per_stack", std::vector<std::string>());
            on.per_application = entry.value("per_application", std::vector<std::string>());
            on.category = entry.value("category", std::string());
            if (const auto& force = entry.at("pvp_force"); !force.is_null()) on.pvp_force = force.get<bool>();
            on.applied = at(entry.at("applied"));
            on.expires = at(entry.at("expires"));
            if (const auto& tick = entry.at("next_tick"); !tick.is_null()) on.next_tick = at(tick);
            if (const auto& tick = entry.at("last_tick"); !tick.is_null()) on.last_tick = at(tick);
            if (const auto& progress = entry.at("progress_since"); !progress.is_null()) on.progress_since = at(progress);
            for (const auto& stat : entry.value("moved", Json::array())) on.moved.emplace_back(stat.at(0).get<std::string>(), stat.at(1).get<float>());
            if (!(on.expires > now)) continue;
            out.effects.push_back({std::move(on), entry.value("key", std::string()), now});
        }
        if (const auto custom = row.find("custom"); custom != row.end())
            out.custom = aoc::world::ParkedEffects::CustomXp{custom->at("ability").get<uint64_t>(), custom->at("item").get<uint64_t>()};
        return out;
    }

private:
    static int64_t ms(Clock::time_point when, Clock::time_point now) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(when - now).count();
    }
};

}  // namespace aoc::effects_persist
