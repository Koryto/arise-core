#pragma once
// What the world-event runtime asks of the server (DESIGN.md 2.1, 2.7). The runtime (runtime/event_runtime.h) talks to
// the server through this alone; net/game_server/dynamic_events.inl implements it, and the tests fake it.
#include "features/dynamic_events/data/event_schedule.h"
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/runtime/event_markers.h"
#include "features/dynamic_events/runtime/event_reward.h"
#include "features/dynamic_events/runtime/event_spawn_book.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::dynamic_events {

struct EventRun;
struct QuestRun;
struct WorldLocation;

class IDynamicEventSink {
public:
    virtual ~IDynamicEventSink() = default;

    /// The synchronized clock ClientSetTime sends (D6), and the wall clock (Unix seconds) the state file keeps.
    virtual double synchronized_seconds() = 0;
    virtual double wall_seconds() = 0;
    /// A fresh instance id for a quest or objective run.
    virtual EventGuid new_guid() = 0;

    /// The stand gate (D5): why no event creature may stand now -- the population is not up, the server is not in
    /// native mode, it is a relay -- or nothing.
    virtual std::optional<std::string> stand_refusal() = 0;
    /// Stand one creature (stand_placed_creature, with respawn 0). False when it could not.
    virtual bool stand(const EventStand& stand) = 0;
    /// Retire one (retire_placed_creature): alive or a corpse.
    virtual void retire(const std::string& actor_id) = 0;

    /// GameState field 32, to everyone: the run's item (start), its participants count, its delete (end).
    virtual void run_opened(const EventRun& run) = 0;
    virtual void participants_changed(const EventRun& run) = 0;
    virtual void run_closed(const EventRun& run) = 0;

    /// A participant joined: one bunch of the toast (`toast_key`, `toast_record`, the event title) and fields 2+4.
    /// The ReplicationIDs sent, kept for the deletes.
    virtual std::vector<uint32_t> joined(const std::string& key, const EventRun& run, std::string_view toast_key,
                                         uint64_t toast_record) = 0;
    /// A participant left (walked out, Leave Event, respawned outside, the end): the toast and the deletes of `sent`
    /// in one packet.
    virtual void left(const std::string& key, const EventRun& run, std::string_view toast_key, uint64_t toast_record,
                      const std::vector<uint32_t>& sent) = 0;
    /// A participant's tracker changed (a count, a stage, a timer): fields 2/4 again. `sent` may be updated.
    virtual void progressed(const std::string& key, const EventRun& run, std::vector<uint32_t>& sent) = 0;
    /// A data Toast's text (`record`: the style it goes with, Toast_Basic_Small; INFERRED, DESIGN.md 2.3.11).
    virtual void toast(const std::string& key, const EventRun& run, const std::string& text, uint64_t record) = 0;

    /// One server log line.
    virtual void log(const std::string& line) = 0;

    // ---- M2 (DESIGN.md 3 M2, 2.3.5, 2.3.10). Each has a default, so a sink written for M1 still builds. ----

    /// GameState field 32: a stage quest's own item, added (its parent the run's master item) and deleted. A new stage
    /// is added before the old one is deleted (StoneGroove: pkt285, then pkt292 64 ms later).
    virtual void stage_opened(const EventRun& run, const QuestRun& stage) {
        (void)run;
        (void)stage;
    }
    virtual void stage_closed(const EventRun& run, const QuestRun& stage) {
        (void)run;
        (void)stage;
    }
    /// Field 3 for one participant: one objective's marker circles, added or replaced.
    virtual void markers(const std::string& key, const EventRun& run, uint64_t quest, uint64_t objective,
                         const std::vector<MarkerCluster>& circles) {
        (void)key;
        (void)run;
        (void)quest;
        (void)objective;
        (void)circles;
    }
    /// Field 3 for one participant: the deletes of these objectives' circles.
    virtual void markers_removed(const std::string& key, const EventRun& run, const std::vector<uint64_t>& objectives) {
        (void)key;
        (void)run;
        (void)objectives;
    }
    /// A stage change's second half (pkt1327): fields 2 + 4 with the field-3 deletes of `gone` in one bunch. The
    /// default sends them as two.
    virtual void tracker(const std::string& key, const EventRun& run, std::vector<uint32_t>& sent,
                         const std::vector<uint64_t>& gone) {
        progressed(key, run, sent);
        if (!gone.empty()) markers_removed(key, run, gone);
    }
    /// Where a live creature is now, asked when its objective's circles are first drawn (never again: they are kept as
    /// drawn); nothing: its point.
    virtual std::optional<Vec3> actor_position(const std::string& actor_id) {
        (void)actor_id;
        return std::nullopt;
    }
    /// M4b (DESIGN.md 2.3.9): a live creature's health share now, 0..1, for a DefendNPC objective that shows its
    /// tracked members' health; nothing: not known (taken as full).
    virtual std::optional<double> health_share(const std::string& actor_id) {
        (void)actor_id;
        return std::nullopt;
    }
    /// The realm clock's offset from UTC at a wall instant, in seconds: this PC's local time (the user's decision).
    virtual double realm_utc_offset(double wall_seconds) { return local_utc_offset_seconds(wall_seconds); }
    /// #1076: vertical membership bounds `[min_z_cm, max_z_cm]` for an underground cave location so players walking on
    /// the mountain/surface overhead do not join; `std::nullopt` keeps outdoor places flat in X/Y.
    virtual std::optional<std::pair<double, double>> cave_z_bounds(const WorldLocation& location) {
        (void)location;
        return std::nullopt;
    }

    // ---- M3 (M3 SPEC 6 R3, R8). Defaults do nothing, so a sink written for M2 still builds. ----

    /// A reward stage gave a participant `reward` (its stacks are in the runtime's store for them, slots `first_slot`
    /// on): put them in the player's reward storage (the 240 Adds, no toast) and grant its Adventuring XP at once; its
    /// node XP as the server pays it (when: UNKNOWN).
    virtual void reward_given(const std::string& key, const EventRun& run, const EventPlayerReward& reward,
                              size_t first_slot) {
        (void)key;
        (void)run;
        (void)reward;
        (void)first_slot;
    }
    /// The run ended with `stacks` still in a player's reward storage (retail's rule is UNKNOWN, R8): with
    /// `to_backpack` (reward_unclaimed "backpack") give them to the player; else they are dropped -- take them out of
    /// the reward storage the client holds.
    virtual void reward_unclaimed(const std::string& key, const EventRun& run, const std::vector<EventRewardStack>& stacks,
                                  bool to_backpack) {
        (void)key;
        (void)run;
        (void)stacks;
        (void)to_backpack;
    }

    // ---- M4c (DESIGN.md 3 M4c, D21). Defaults do nothing, so a sink written for M3 still builds. ----

    /// ApplyEffect: put effect record `effect` on participant `key`'s character for the run, with no end of its own.
    /// True when the server put it on now; false when it could not, or when the character held it already (then it is
    /// not the run's to take off).
    virtual bool effect_on(const std::string& key, const EventRun& run, uint64_t effect) {
        (void)key;
        (void)run;
        (void)effect;
        return false;
    }
    /// RemoveEffect, a leave, a cleanup or the end: take an effect `effect_on` put on off again.
    virtual void effect_off(const std::string& key, const EventRun& run, uint64_t effect) {
        (void)key;
        (void)run;
        (void)effect;
    }
    /// SetAlignment: give the participant alignment record `alignment` for the run. True when the server carries it
    /// (Combatant: the PvP flag's run hold, D21); false for one it does not.
    virtual bool alignment_on(const std::string& key, const EventRun& run, uint64_t alignment) {
        (void)key;
        (void)run;
        (void)alignment;
        return false;
    }
    virtual void alignment_off(const std::string& key, const EventRun& run, uint64_t alignment) {
        (void)key;
        (void)run;
        (void)alignment;
    }

    // ---- The claimed chest (2026-11-09). The default knows no character, so a sink written before still builds. ----

    /// The character (its id) connection `key` plays, or nothing when none is known: a reward stage gives a quest
    /// instance once per character as well as once per connection, so a relog on a new connection is not given it again.
    virtual std::optional<std::string> character_of(const std::string& key) {
        (void)key;
        return std::nullopt;
    }
};

}  // namespace aoc::dynamic_events
