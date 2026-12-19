#pragma once
// The calendar's clock (DESIGN.md 2.4, D22, D25; M2): when each watched slot fires. Pure: the runtime
// (runtime/event_runtime.h) says which slots to watch and starts what fires.
//
//  * A slot's cron (data/event_schedule.h) is read on the slot's own clock: the wall clock (UTC; INFERRED, EVENTS.md
//    holds the zone UNKNOWN) or the realm clock (this PC's local time: the user's decision). Game time is not built:
//    no slot of the file uses it.
//  * A fire before the slot's start or after its end does not count. bRepeatable is not read (D25).
//  * R is drawn once a period; every draw made is kept, and `save` holds them, so a restart in the middle of a period
//    fires at the time drawn before it, never at a second one.
//  * The next fire is the first strictly after now. A fire missed while the server was down is not made up; a clock
//    that jumps over several fires fires once.
#include "features/dynamic_events/data/event_schedule.h"
#include "features/dynamic_events/data/world_event_catalog.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

class EventScheduler {
public:
    /// The realm clock's offset from UTC at a wall instant, in seconds.
    using Offset = std::function<double(double wall)>;

    EventScheduler(uint64_t seed, Offset realm_offset);

    /// A slot to watch for `event`. False, and why, when its cron does not read or it has no clock this builds.
    bool add(const WorldSlot& slot, std::string event, std::string* why = nullptr);

    struct Fire {
        std::string slot, event;
        double wall = 0;  // when it was due
    };
    /// Every fire due by `wall`, the earliest first; each slot's next is then the first after `wall`. The first call
    /// only finds each slot's next: a fire is never "due" from before the scheduler was looking.
    std::vector<Fire> due(double wall);
    /// The next fire of a slot, wall seconds, once `due` or `restore` has looked; nothing when it has none.
    std::optional<double> next_fire(std::string_view slot) const;
    /// The R values a slot drew for a period, if it drew.
    std::optional<std::vector<int>> draw_of(std::string_view slot, int64_t period) const;
    /// The civil second of a wall instant on a slot's clock, and its cron.
    int64_t civil_of(std::string_view slot, double wall) const;
    const CronSchedule* cron_of(std::string_view slot) const;

    struct Entry {
        std::string slot, event;
        CronSchedule cron;
        bool realm = false;
        std::optional<int64_t> start_civil, end_civil;
        std::optional<double> next_wall;
        std::map<int64_t, std::vector<int>> draws;  // period -> its R values
        bool looked = false;                        // its next has been found once
    };
    const std::vector<Entry>& entries() const { return entries_; }

    /// The draws and next fires, for the state file.
    nlohmann::json save() const;
    /// Takes back what `save` wrote, at `wall`: a next fire still ahead is kept; one that passed is dropped (missed)
    /// and the next found from `wall`, with the draws kept. A slot the save does not hold is found from `wall`.
    void restore(const nlohmann::json& saved, double wall);
    /// Whether `due` or `restore` changed what `save` writes since the last `saved()`.
    bool changed() const { return changed_; }
    void saved() { changed_ = false; }

private:
    Entry* entry(std::string_view slot);
    const Entry* entry(std::string_view slot) const;
    void find_next(Entry& e, double after_wall);
    double civil_seconds(const Entry& e, double wall) const;
    double wall_of(const Entry& e, int64_t civil) const;
    const std::vector<int>& draw(Entry& e, int64_t period);

    uint64_t seed_;
    Offset realm_offset_;
    std::vector<Entry> entries_;
    bool changed_ = false;
};

}  // namespace aoc::dynamic_events
