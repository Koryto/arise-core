#pragma once
// The world-event spawn book (DESIGN.md D5, 2.3.7): per run, the slots each ActivateSpawns stood, which actor stands in
// each, the respawn queue and the corpses. Pure: it hands out stand requests (`EventStand`) and the ids to retire; the
// server stands them through `stand_placed_creature` and retires them with `retire_placed_creature`
// (net/game_server/dynamic_events.inl).
//
//  * A slot is one placed entry of one activation: actor ids are `wevt-<run>-<slot>#<n>`, n counting its stands.
//  * Stands go out through the gate (the population is up, native mode, not a relay: `set_gate`), at most the budget
//    in one tick, the earliest due first. A refusal is said once per run and the stand waits.
//  * Every stand carries respawn 0/0/0 (D5, [critique 6]): `due_to_respawn` never stands an event creature again in
//    place; only this book does. Each carries its entry's alignments, its class choice's rare flag and tags (D23).
//  * A death starts the corpse clock (`corpse_s`, then the actor is retired) and, while the owning objective runs and
//    the run is open, queues the respawn: Refill one slot at now + max(s +/- variance, corpse_s); AllDead every slot
//    of the activation once the last is dead; NoRespawn never (#1798: never respawn over a still-lying corpse). A
//    Refill or AllDead of 0 s and no variance stands once.
//  * `close(run)` returns every live actor and refuses every later stand of that run; pending respawns go. Corpses
//    keep their clock, so a last kill can still be looted.
//  * `retire_one(actor)` is `!worldevent despawn`: the actor goes, its slot never stands again.
//  * An activation that comes again (a GM stage jump back, an objective activated anew) stands every slot of it that
//    has no creature up and none on the way -- dead, or taken down with its owner -- but not a despawned one.
//  * M3: a reward chest entry (EventSetEntry::chest: its interaction opens the reward container) is a slot like the
//    rest, but its stand is an object (`EventStand::object`, with its interaction and MapRegistration). Nothing kills
//    it, and a death the server reports anyway queues no respawn: it stands once per activation (Refill 0/0) and goes
//    with its quest's exit or the run's close (M3 SPEC 6 R7, A6).
//  * Harbinger H8a: a Blood Hoard chest (EventSetEntry::blood_hoard) stands as an object too, with its own interaction
//    (`EventStand::blood_hoard`); like the reward chest it never stands again after a death.
//  * Harbinger H0b: a set or entry with a population filter (t124, `EventFilter`) stands only where its placement's place
//    is one the filter admits: a set that is not admitted stands nothing, an entry that is not gets no slot, and an
//    activation that comes again stands no more of it. Every Harbinger region's lobby sets and commander entries are
//    placed in every slot; the filter leaves each slot its own region's.
//  * Harbinger H0 (a restart mid-run): `save` writes one run's slots, owners and activations; `restore` puts them back
//    in a new process. A slot whose creature stood, or whose stand or respawn waited, stands again (the creature went
//    with the old process): one that stood at once, one that waited at its time. A dead one (no respawn queued), one
//    taken down and one a GM despawned stay as they were; an activation that comes again stands its dead and down
//    slots as before.
//  * Harbinger H5b2: a live actor of the book may summon (`summon`: a commander's Void Wardens) -- slots of no set
//    entry, each standing a class the caller names, due now in its summoner's run and owned by its summoner's owner, so
//    they go as its slots go (the run's close, its owner's exit or retire, its set's deactivation). They go with their
//    summoner too (`retire_summoned`; and whenever a retire takes it), never stand again, are not saved (a restart
//    stands the summoner afresh), and are in no census, objective target or owner's count (`owned`).
#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_sets.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// One creature to stand, with everything a population placement keeps.
struct EventStand {
    std::string actor_id;  // wevt-<run>-<slot>#<n>
    uint64_t run = 0;
    uint32_t slot = 0, stand = 0;
    uint64_t set = 0;
    uint32_t entry_key = 0;
    uint64_t spawn_record = 0;     // the t230 instance
    uint64_t definition_guid = 0;  // the t229 asset of the class choice
    std::string class_name, class_path, display_name, snapping;
    bool blueprint = false;
    int32_t level = 1, level_min = 1, level_max = 1;
    Vec3 at_cm;
    /// M4a: its placement stands at its place's origin (anchor place_origin), whose height is no ground's: the relay
    /// stands it from the landscape under `at_cm`, or from the cave floor at `place_origin_cm` (`#1076`), not from
    /// `at_cm.z` (event_chest_ground.h `event_stand_from_z_cm`).
    bool on_landscape = false;
    std::optional<Vec3> place_origin_cm;
    double yaw_deg = 0;
    std::vector<uint64_t> alignments;
    bool alignments_without_guids = false;
    std::optional<double> aggro_radius_cm;
    bool rare_spawn = false;
    std::vector<std::string> tags;
    /// Always 0: only the book stands an event creature again (DESIGN.md D5).
    int32_t respawn_seconds = 0, respawn_seconds_min = 0, respawn_seconds_max = 0;
    /// M3: a reward chest -- an object, not a creature: `interact` is what pressing it does (its OpenRewardContainer
    /// interaction), `map_registration` its t190 MapRegistration (the reward icon). False, empty and 0 for a creature.
    bool object = false;
    EventInteract interact;
    uint64_t map_registration = 0;
    /// Harbinger H8a: a Blood Hoard chest (EventSetEntry::blood_hoard), an object whose `interact` is its own (the 60 s
    /// channel nothing opens yet). `open_class_path` is the class the server opens it as, which the runtime sets from
    /// config/world-events.json harbinger_chests; empty: the M3 reward chest's, Event_RewardCache_KaelarRVR_C.
    bool blood_hoard = false;
    std::string open_class_path;
};

/// What the book knows of one of its actors.
struct EventActor {
    std::string actor_id;
    uint64_t run = 0;
    uint32_t slot = 0;
    uint64_t set = 0;
    uint32_t entry_key = 0;
    uint64_t spawn_record = 0, definition_guid = 0;
    uint64_t owner_quest = 0, owner_objective = 0;
    std::vector<std::string> tags;
    /// M3: a reward chest, where it stood and its interaction (EventStand::object).
    bool chest = false;
    Vec3 at_cm;
    EventInteract interact;
    /// Harbinger H8a: an object (a reward chest or a Blood Hoard chest, whose `interact` is set), and of them a Blood
    /// Hoard chest (EventStand::blood_hoard). `chest` stays the reward chest's alone.
    bool object = false, blood_hoard = false;
    /// Harbinger H5b2: the actor that summoned it (EventSpawnBook::summon), or empty.
    std::string summoner;
};

/// Harbinger H5b2: what a summon stands -- a class no set entry names (a commander's Warden class), at the summoner's
/// level. Its alignments are the summoner's entry's: it fights on its summoner's side.
struct EventSummon {
    std::string class_name, class_path, display_name;
    bool blueprint = false;
    uint64_t definition_guid = 0;  // its t229 asset, where known; 0 for a class that has none here
    int32_t level = 1;
};
/// Where one summoned creature stands, and the way it faces.
struct EventSpot {
    Vec3 at_cm;
    double yaw_deg = 0;
};

class EventSpawnBook {
public:
    explicit EventSpawnBook(uint64_t seed = 0x5eed, double corpse_s = 15);

    /// The stand gate: a reason to refuse, or nothing to allow (DESIGN.md D5, [critique 4]).
    void set_gate(std::function<std::optional<std::string>()> gate) { gate_ = std::move(gate); }
    std::optional<std::string> refusal() const { return gate_ ? gate_() : std::nullopt; }
    void set_corpse_seconds(double s) { corpse_s_ = s; }

    /// A run's sets. A closed run cannot be opened again.
    void open(uint64_t run, std::shared_ptr<const WorldEventSets> sets);
    /// An ActivateSpawns entry: its placed entries become slots due now, owned by (quest, objective); `shift` moves
    /// them (`!worldevent start ... here`). The number of slots queued; 0 and a reason when nothing can be.
    /// Harbinger H0b: a set whose filter does not admit the placement's place stands nothing (0, the reason, and every
    /// placed entry in `filtered`); an entry whose own filter does not admit it gets no slot (counted in `filtered`,
    /// with a note in `why` though others queue). WorldEventSets::admits.
    size_t activate(uint64_t run, const EventSetPlacement& placement, uint64_t owner_quest, uint64_t owner_objective,
                    double now, const Vec3& shift = {}, std::string* why = nullptr, size_t* filtered = nullptr,
                    std::optional<Vec3> place_origin_cm = std::nullopt);
    /// DeactivateSpawns of a set: its live actors (to retire); its pending stands go.
    std::vector<std::string> deactivate(uint64_t run, uint64_t set);
    /// The owner stopped: no slot it stood stands again (live ones stay). Pending stands go.
    void owner_ended(uint64_t run, uint64_t quest, uint64_t objective);
    /// What a quest (or one objective of it) stood goes: live actors to retire, pending stands dropped.
    std::vector<std::string> retire_owner(uint64_t run, uint64_t quest, uint64_t objective);
    /// Harbinger H1 review: retire_owner for the slots of `sets` only; the owner's other slots and its running stay.
    std::vector<std::string> retire_owner_sets(uint64_t run, uint64_t quest, uint64_t objective,
                                               const std::set<uint64_t>& sets);
    std::vector<std::string> quest_exited(uint64_t run, uint64_t quest);

    /// Harbinger H5b2: `summoner`, a live actor of an open run, calls up `what` at each of `spots`: slots due `now`
    /// (the header's last point). The number queued; 0 and why when the summoner is not a live actor of an open run.
    size_t summon(const std::string& summoner, const EventSummon& what, const std::vector<EventSpot>& spots, double now,
                  std::string* why = nullptr);
    /// What `summoner` called up that is up or still to stand.
    size_t summoned(const std::string& summoner) const;
    /// What `summoner` called up goes: live actors to retire, pending stands dropped; none stands again.
    std::vector<std::string> retire_summoned(const std::string& summoner);

    struct TickOut {
        std::vector<EventStand> stands;
        std::vector<std::string> retire;  // corpses whose time is up
        std::vector<std::string> said;
    };
    /// Up to `budget` stands that are due, earliest first; the corpses due.
    TickOut tick(double now, size_t budget);
    /// The server could not stand it: its slot is down for good.
    void stand_failed(const std::string& actor_id);

    /// A death. Nothing when the actor is not the book's. The corpse clock starts.
    std::optional<EventActor> died(const std::string& actor_id, double now);
    /// Queue its respawn by its rule, if its owner runs and its run is open. Delays never fall below `corpse_s_`
    /// (when positive) so a creature does not respawn on top of its own corpse (#1798). Whether one was queued.
    bool schedule_respawn(const std::string& actor_id, double now);
    /// #1916: counts slots of `run` matching `matches(set, entry_key)` that are currently Alive or Pending.
    size_t available_for(uint64_t run, const std::function<bool(uint64_t set, uint32_t entry_key)>& matches) const;
    /// #1916: safety refill for a `Dead` non-object `NoRespawn` slot whose uncredited death would leave a Kill objective
    /// mathematically short of mobs. Transitions the slot to `Pending` at `due` if its owner is still running.
    bool schedule_uncredited_refill(const std::string& actor_id, double due);

    /// The run ends: every live actor (to retire); no stand of it is accepted after.
    std::vector<std::string> close(uint64_t run);
    /// `!worldevent despawn`: the live actor goes and its slot never stands again. False when it is not a live actor
    /// of the book.
    bool retire_one(const std::string& actor_id);
    std::vector<std::string> retire_all(uint64_t run);
    /// Every pending stand and corpse of the run comes `seconds` sooner.
    void fast_forward(uint64_t run, double seconds);

    std::optional<EventActor> actor(const std::string& actor_id) const;
    /// #1352: whether the slot of an actor id (`wevt-<run>-<slot>`, with or without its `#<n>`; the actor itself may be
    /// gone) has a creature up or will stand one again: up, waiting to stand, or dead under AllDead with a respawn.
    /// False once it is down (a despawn, a Deactivate, its stage's end, the run's close), dead for good, or unknown.
    bool stands_again(const std::string& actor_id) const;
    size_t alive(uint64_t run) const;
    size_t pending(uint64_t run) const;
    size_t corpses(uint64_t run) const;
    bool closed(uint64_t run) const { return closed_.count(run) != 0; }
    std::vector<std::string> live_actors(uint64_t run) const;
    /// Harbinger H1: the run's slots (quest, objective) owns that are not down -- up, waiting to stand, or dead.
    size_t owned(uint64_t run, uint64_t quest, uint64_t objective) const;
    /// Harbinger H1 review: the sets of those slots (owned's), each once.
    std::set<uint64_t> owned_sets(uint64_t run, uint64_t quest, uint64_t objective) const;

    /// What an objective marker can draw (DESIGN.md 2.3.10): each live actor (`actor`, where it stood) and each first
    /// stand not up yet (no actor, where it will stand). A slot waiting to stand again is not in the world: not here.
    struct Target {
        std::string actor;
        uint64_t set = 0;
        uint32_t entry_key = 0;
        Vec3 at_cm;
        /// Harbinger H8a: the (quest, objective) that stood it (a Blood Hoard chest's circle is its own objective's).
        uint64_t owner_quest = 0, owner_objective = 0;
    };
    std::vector<Target> targets(uint64_t run) const;
    /// M4b, DESIGN.md 2.3.9: what a DefendNPC objective tracks -- the run's slots of `sets`, or with `owner_quest` only
    /// those that quest stood (bUseQuestContext). A slot whose only stand the server refused (a class with no
    /// Blueprint) never stood: it is in none of the counts.
    struct Census {
        size_t stood = 0;    // slots whose creature stood at least once
        size_t alive = 0;    // up now
        size_t waiting = 0;  // a first stand not up yet
        size_t gone = 0;     // stood, and now dead, retired, or waiting to stand again
        /// Harbinger H1 finish: two parts of `gone` -- `again`, waiting to stand again (its respawn queued), and
        /// `removed`, down for good (a GM's despawn, or a later stand the server refused): it never stands again.
        size_t again = 0, removed = 0;
        /// Harbinger H5a review: the part of `removed` whose last stand the server refused (not a GM's despawn).
        size_t refused = 0;
        /// Harbinger H7a: every slot counted (whatever its state: one whose first stand the server refused, a class
        /// with no Blueprint, is in no count above), and the live ones whose class choice is a rare spawn, by its name
        /// (the choice's display name, else its class), in slot order.
        size_t slots = 0;
        std::vector<std::string> rares;
        std::vector<std::string> actors;  // the live ones
    };
    Census census(uint64_t run, const std::vector<uint64_t>& sets, uint64_t owner_quest = 0) const;

    /// One respawn time drawn by the rule: s +/- variance, uniform, never below 0.
    double draw_respawn(const EventRespawn& respawn);

    /// Harbinger H0 (a restart mid-run): the run's slots, the owners that run and the activations, times as wall seconds
    /// (`offset`: wall minus synchronized). Null for a run the book does not hold.
    nlohmann::json save(uint64_t run, double offset) const;
    /// Puts a saved run back into this book, which has it open (`open`) and holds no slot of it yet. A slot whose
    /// creature stood is due `now`; one that waited keeps its time; the rest stay as they were (no corpse: it went with
    /// the old process). The number of slots that will stand; 0 and why when nothing could be put back. Throws on a
    /// document of another shape.
    size_t restore(uint64_t run, const nlohmann::json& saved, double offset, double now, std::string* why = nullptr);

private:
    struct Slot {
        uint64_t run = 0;
        uint32_t number = 0;
        uint64_t activation = 0;  // the activation it belongs to (AllDead's group)
        uint64_t set = 0;
        uint32_t key = 0;
        Vec3 at_cm;
        bool on_landscape = false;  // EventStand::on_landscape
        std::optional<Vec3> place_origin_cm;
        double yaw_deg = 0;
        uint64_t owner_quest = 0, owner_objective = 0;
        enum class State { Pending, Alive, Dead, Down } state = State::Pending;
        double due = 0;     // Pending: when it stands
        uint32_t stands = 0;
        std::string actor;  // Alive or Dead: the actor in it
        bool removed = false;  // a GM despawn, or a stand the server refused: down for good, even when activated again
        bool refused = false;  // its last stand was refused by the server (that stand did not take)
        /// Harbinger H7a: its last stand's class choice -- a rare spawn, and its name (display name, else class). Not
        /// saved: a restored slot draws its class again as it stands.
        bool rare = false;
        std::string chosen;
        /// Harbinger H5b2: a summoned slot -- its summoner's actor id and what it stands (set 0, key 0: no entry), with
        /// the summoner's entry's alignments, taken as it was summoned. Not saved.
        std::string summoner;
        std::optional<EventSummon> summon;
        std::vector<uint64_t> alignments;
        bool alignments_without_guids = false;
    };
    struct Run {
        std::shared_ptr<const WorldEventSets> sets;
        std::set<std::pair<uint64_t, uint64_t>> running_owners;
        std::map<std::string, uint64_t> activations;  // placement identity -> activation id
        bool refusal_said = false;
    };

    const EventSetEntry* entry_of(const Slot& slot) const;
    Slot* slot_of_actor(const std::string& actor_id);
    std::vector<std::string> retire_where(uint64_t run, const std::function<bool(const Slot&)>& which);

    std::mt19937_64 random_;
    double corpse_s_;
    std::function<std::optional<std::string>()> gate_;
    std::map<uint64_t, Run> runs_;
    std::set<uint64_t> closed_;
    std::map<uint64_t, Slot> slots_;           // by (run << 20 | slot number)
    std::map<std::string, uint64_t> actors_;  // actor id -> its slot, while the actor exists (alive or a corpse)
    struct Corpse {
        uint64_t run = 0;
        double retire_at = 0;
    };
    std::map<std::string, Corpse> corpses_;
    uint64_t next_activation_ = 1;
};

}  // namespace aoc::dynamic_events
