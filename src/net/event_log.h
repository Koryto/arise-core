#pragma once

// What happened to each actor, from that actor's side: the `[Event]` line
// and `!events` (docs/self-testing.md, "Events").
//
// One line per thing that happens to a player, a bot or a creature: an
// effect going on or off, damage or a heal taken, a shield soaking a blow,
// crowd control on or off, a death, a revive, and its own casts. The
// console's per-actor timeline (admin_events.py) reads these instead of
// piecing the story together from `[Combat]` and `[Ability]` wording, which
// names the hit record rather than who was hit and was never written for a
// machine.
//
// The server tells this component at the moment a thing happens; the
// component writes the line and keeps the last few thousand, so `!events
// <actor> [seconds]` can answer through the chat or the command inbox reply
// without reading the log back.

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// One thing that happened to `actor`. Empty strings and empty optionals are
/// written as `null`: a heal from nobody the server can name is `"from":null`,
/// not `"from":""`.
struct ActorEvent {
    double t = 0;             // unix seconds
    std::string actor;        // a character's name, a bot's name, or a creature's placement id (`gm-3`)
    std::string kind;         // effect_on effect_off damage heal shield cc_on cc_off death revive cast
    std::string from;         // who did it: a character, a bot, a placement id
    std::string ability;      // the ability or hit record it came with
    std::string effect;       // the effect record, for effect_* and cc_*
    std::optional<double> value;    // damage, heal or absorbed amount; health after a revive
    std::optional<int> stacks;      // effect_on: the entry's stacks
    std::optional<double> seconds;  // effect_on / cc_on: its length; 0 = no end
    std::optional<long long> use;   // cast: the use instance
    std::optional<double> extended_by, remaining_before;  // effect_on on a standing ExtendDuration entry; combat jsonl only
    // Other names the actor answers to in `!events` (a bot's placement id,
    // a creature's archetype). Not written.
    std::vector<std::string> aliases;
};

/// The `[Event]` body: one JSON object, keys always present and always in
/// this order: t, actor, kind, from, ability, effect, value, stacks,
/// seconds, use.
std::string event_json(const ActorEvent& event);

class IEventSink {
public:
    virtual ~IEventSink() = default;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    /// One whole log line, tag included.
    virtual void log(const std::string& line) = 0;
};

class EventLog {
public:
    static constexpr size_t kKept = 4000;
    static constexpr double kDefaultSeconds = 60.0;
    static constexpr size_t kMostReplied = 40;

    explicit EventLog(IEventSink& sink, size_t kept = kKept) : sink_(sink), kept_(kept) {}

    /// The wall clock, in the unix seconds `t` is written in.
    static double unix_now();

    /// Writes the `[Event]` line and keeps the event for `!events`. A `t`
    /// of zero is stamped now.
    void record(ActorEvent event);

    /// `actor`'s events of the last `seconds` before `now`, oldest first,
    /// the newest `most` of them. `actor` matches the name or an alias,
    /// case-insensitively.
    std::vector<ActorEvent> recent(const std::string& actor, double seconds, double now,
                                   size_t most = kMostReplied) const;

    /// `!events <actor> [seconds]`: the last events of one actor, one reply
    /// line each (the `[Event]` body), newest last. `me` is the asker's
    /// own name.
    void command(const std::string& client_key, const std::string& me, const std::vector<std::string>& words,
                 double now);

private:
    IEventSink& sink_;
    size_t kept_;
    std::deque<ActorEvent> events_;
};

}  // namespace aoc::net
