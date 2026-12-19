#pragma once
// world-events-state.json: what the world-event runtime keeps across a restart (DESIGN.md D8, 2.5). No database: the
// file is written with util::write_json_file (a temporary, then a rename) beside the server's other runtime JSON.
//
//  * world variables (the lockouts: Event_Firebrand_Lockout, HarbingerLockout, ...), named without case;
//  * the runs open when it was written: at start-up each is closed and logged "closed by restart", never resumed --
//    its creatures died with the process; one whose only open objectives were spawn-less timers (a cooldown stage)
//    leaves its quest a `not_before` (D8b);
//  * the spawn-less hidden controllers (the Firebrand lockout): their whole run, resumed at start-up (D8a);
//  * Harbinger H0 (`resumed_runs`, an optional key: schema 1 still): the Harbinger's Master, resumed whole although it
//    stands creatures -- its quests as a controller's, its spawn book (EventSpawnBook::save: what stood or waited
//    stands again) and the AreaMapVariables it set -- so a restart does not lose the realm day's one Harbinger;
//  * each quest's `not_before`; for an event that runs once per level zone (Lawless PvP), each (quest, level zone)'s
//    (`zone_not_before`, M4c review issue 2: the run's level zone is in its open-run row);
//  * the next run id, so a restart does not hand out the ids of the runs it closed;
//  * the schedule (M2): the pauses a GM set, and each watched slot's next fire and R draws
//    (runtime/event_scheduler.h), so a draw made before a restart holds after it. An earlier build also kept the slots
//    that waited for their event's previous run (`waiting`, M3 runtime review F1); since 2026-11-23 no slot waits and
//    the key is neither written nor read. Schema 1 still.
//    A GM's schedule mode is not kept: it lasts until a restart.
// Times are wall-clock Unix seconds.
#include "features/dynamic_events/data/event_types.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

struct EventStateRun {
    uint64_t run = 0;
    uint64_t quest = 0;
    std::string event;  // the root quest's name
    std::string stage;  // the objectives counting when written, for the log
    double started_wall = 0;
    std::optional<double> cooldown_until_wall;  // D8b: set when only spawn-less timers were open
    /// M4c review issue 2: its slot's level zone (0: none). For an event that runs once per level zone (Lawless PvP,
    /// D2) its cooldown holds that level zone back only.
    uint64_t level_zone = 0;
    bool operator==(const EventStateRun&) const = default;
};

struct EventStateController {
    uint64_t run = 0;
    std::string event;
    std::string slot;      // the calendar slot it runs on
    nlohmann::json state;  // WorldQuestRun::save
    bool operator==(const EventStateController&) const = default;
};

/// Harbinger H0: a run with stands resumed whole at start-up (the Master).
struct EventStateResumed {
    uint64_t run = 0;
    std::string event;
    std::string slot;      // the calendar slot it runs on (the region's)
    nlohmann::json state;  // WorldQuestRun::save
    nlohmann::json book;   // EventSpawnBook::save
    std::map<std::string, int64_t, CaseLess> area_variables;  // those it set, of its slot's level zone
    /// Harbinger H3a: its actor state (harbinger::save); an optional key, null when the row has none.
    nlohmann::json actors;
    bool operator==(const EventStateResumed&) const = default;
};

struct EventState {
    static constexpr const char* kFile = "world-events-state.json";
    static constexpr int kSchemaVersion = 1;

    std::map<std::string, int64_t, CaseLess> world_variables;
    std::vector<EventStateRun> open_runs;
    std::vector<EventStateController> controllers;
    std::vector<EventStateResumed> resumed_runs;  // Harbinger H0; an optional key
    std::map<uint64_t, double> not_before;  // quest -> wall seconds
    /// M4c review issue 2: (quest, level zone) -> wall seconds, for an event that runs once per level zone. An optional
    /// key ("zone_not_before", "<quest>@<level zone>"): schema 1 still.
    std::map<std::pair<uint64_t, uint64_t>, double> zone_not_before;
    uint64_t next_run = 1;
    nlohmann::json schedule;                // null: none kept (EventRuntime writes it)

    nlohmann::json to_json() const;
    /// Throws on a document of another shape or schema.
    static EventState from_json(const nlohmann::json& document);
    bool operator==(const EventState&) const = default;
};

/// Reads and writes the state file. A missing file is an empty state; a file that does not read is an empty state
/// and an `error` (the server logs it and starts clean: losing a lockout is better than not starting). The runtime then
/// keeps the unreadable file (`set_aside`) before it writes a clean one, so a hand edit with a slip loses nothing.
class EventStateFile {
public:
    explicit EventStateFile(std::filesystem::path path) : path_(std::move(path)) {}
    const std::filesystem::path& path() const { return path_; }

    EventState read(std::string* error = nullptr) const;
    /// Moves the file to `<name>.unreadable-<n>` beside it (the first n from 1 that is free). Where it went; nothing,
    /// and the reason in `error`, when there was no file or it could not be moved.
    std::optional<std::filesystem::path> set_aside(std::string* error = nullptr) const;
    /// Throws std::runtime_error naming the file when it cannot be written (util::write_json_file's rule).
    void write(const EventState& state) const;

private:
    std::filesystem::path path_;
};

}  // namespace aoc::dynamic_events
