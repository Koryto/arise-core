#pragma once
// One event's spawn data from config/monsters/populations/world-event-sets.json (DESIGN.md 2.1, 2.2; written by
// design generator): its t234 sets with their t230 entries (class choices and weights, level range,
// respawn rule, alignments, tags, rare flag), the placements of each ActivateSpawns per calendar slot with every entry's
// world position, each Kill objective's pool over the event's own sets, and (Harbinger H0b) the population filters its
// sets and entries name, with the places each admits (`EventFilter`), and (Harbinger H1) the Master's three Exterior
// groups (`EventExterior`). Read lazily, the first time the event
// starts (`WorldEventSetsCache`), as the `!event` rows are (`ensure_event_population`): the file holds every event. The
// file is 7.5 MB, about 80 ms a read: the schedule's events are read together in one pass at its first tick (`preload`),
// so a scheduled start never reads it on the game loop (integration review F4).
#include "features/dynamic_events/data/event_types.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// One weighted class choice of an entry: the Blueprint and the records a population row keeps.
struct EventSetClass {
    std::string class_name, class_path, asset_name, display_name;
    uint64_t asset = 0, asset_set = 0;  // asset: the t229 record, a population row's definition_guid
    uint32_t weight = 1;
    bool rare = false, blueprint = false;
    std::vector<std::string> tags;  // the union of the instance's, set's, asset set's and asset's (DESIGN.md D23)
};

/// The t230 respawn rule of an entry.
struct EventRespawn {
    enum class Rule { Refill, NoRespawn, AllDead } rule = Rule::NoRespawn;
    double s = 0, variance_s = 0;
    /// Whether a death of this entry stands it again at all: NoRespawn never; Refill or AllDead with no time and no
    /// variance (the Goblin chest, Refill 0/0) stand once (INFERRED: a 0 s refill would restand a looted chest at once).
    bool respawns() const { return rule != Rule::NoRespawn && (s > 0 || variance_s > 0); }
};

/// What using an entry's actor does (the entry's `interact` block): t155 ICD -> t223 player interaction -> t10
/// responses. The reward chest's (M3 SPEC 2.4, PROVEN): ICD_Event_PX_OpenRewardContainer_Idef, radius 200 +
/// tolerance 30, busy 0.9 s, no channel, not single use, one OpenRewardContainer response (MaxRewardAccessDistance
/// 20000).
struct EventInteract {
    uint64_t component_def = 0, interaction = 0;
    double radius_cm = 0, tolerance_cm = 0, channel_s = 0, busy_s = 0;
    bool single_use = false;
    struct Response {
        std::string type;
        double max_reward_distance_cm = 0;
    };
    std::vector<Response> responses;
    /// The server's reach rule (world/quest_objects.h reach_cm): radius plus tolerance.
    double reach_cm() const { return radius_cm + tolerance_cm; }
    bool opens_reward_container() const;
};

/// Harbinger H0b: a population filter (t124 FilteringOverride) a set or an entry names -- the file's `filters`, written by
/// make_world_events.py. A filter that names zones of influence (t363) admits only the event's places that lie in one
/// of them (`places`: the place's origin inside the zone's extents on its level, INFERRED from retail's
/// ESpawnFilterFailType::ZOI); one that names no zone admits every place. Its other conditions (`unread`: node levels,
/// seasons, time of day, ...) are not judged here. The Harbinger's: EVT_GBL_HARB_Core_JUN | SAN | TUR on each region's
/// lobby sets and commander entry, admitting that region's slot place; EVT_GBL_HARB_Core_TestLevel on the test lobbies
/// and the test commander, whose zone lies on the test level: it admits no place.
struct EventFilter {
    uint64_t id = 0;
    std::string name;
    struct Zone {
        uint64_t id = 0;
        std::string name, display;
        bool verra = false;
    };
    std::vector<Zone> zones;
    std::set<uint64_t> places;
    std::vector<std::string> unread;
    bool admits(uint64_t place) const { return zones.empty() || places.count(place) != 0; }
    /// "EVT_GBL_HARB_Core_JUN (zone Vinebreach)", "... (zone NCS Test Lands, not on Verra)", "... (no zone)".
    std::string text() const;
};

/// One entry of a set (its key is the set's own entry number).
struct EventSetEntry {
    uint32_t key = 0;
    uint64_t instance = 0;  // the t230 record: a population row's spawn_record
    uint64_t filter = 0;    // Harbinger H0b: its t124 filter (FilteringOverrideId); 0 for none
    std::string instance_name, snapping;
    int32_t level_min = 1, level_max = 1;
    EventRespawn respawn;
    std::vector<uint64_t> alignments;  // AlignmentOverridesIds
    bool alignments_without_guids = false;
    std::optional<double> aggro_radius_cm;
    std::vector<EventSetClass> classes;
    std::vector<std::string> tags;  // the instance's own
    std::vector<EventInteract> interact;  // what using its actor does; empty for a creature
    uint64_t map_registration = 0;        // t190 (the chest's MapRegistration_Event_Rewards)
    /// The reward chest's interaction (M3): the one whose responses open the reward container; nothing for any other
    /// entry. Such an entry stands as an object, not a creature (EventStand::object).
    const EventInteract* reward_container() const;
    bool chest() const { return reward_container() != nullptr; }
    /// Harbinger H8a: a Blood Hoard chest (P3's three lobby chests, EVT_GBL_HARB_Core_BloodHoard_ChestA | B | C): every
    /// class choice is EVT_GLB_0000_BloodHoard_Chest_C and it has an interaction (its 60 s channel, ApplyEffect Blood
    /// Mark and GiveItem; PROVEN, world-event-sets.json). It stands as an object, as the reward chest does; nothing
    /// opens it yet (H8b).
    bool blood_hoard() const;
    /// What an object stand carries: the reward chest's interaction, else a Blood Hoard chest's first (its only one);
    /// nothing for a creature.
    const EventInteract* object_interact() const;
    bool object() const { return object_interact() != nullptr; }
};

/// Harbinger H8a: the Blood Hoard chest's class (its population asset EVT_GBL_HARB_Core_BloodHoard's only choice).
inline constexpr std::string_view kBloodHoardChestClass = "EVT_GLB_0000_BloodHoard_Chest_C";

struct EventSet {
    uint64_t id = 0;
    uint64_t filter = 0;  // Harbinger H0b: its t124 filter (FilterOverrideId); 0 for none
    std::string name;
    std::vector<std::string> tags;
    std::vector<EventSetEntry> entries;
    const EventSetEntry* entry(uint32_t key) const;
};

/// One placed entry: where it stands.
struct EventPlacedEntry {
    uint32_t key = 0;
    Vec3 at_cm;
    double yaw_deg = 0;
    /// Harbinger H7a: a point the generator chose for this entry where the data's own would not do (the placed
    /// entry's `approximation`; `note` says why): "harbinger_absolute_offset", TUR Lobby B's entry 5 at its in-set
    /// offset read as a world position (the plan's D14). Empty for the data's own.
    std::string approximation, note;
};

/// Where one ActivateSpawns entry stands its set for one calendar slot. `entries` is empty when the anchor has no
/// single point (sockets with several candidates, no place): the book refuses such a placement and says why.
struct EventSetPlacement {
    uint64_t quest = 0, objective = 0;  // objective 0: the quest's own list
    std::string list;                   // "on_start", ...
    int action = 0, spawn = 0;          // the action's index in its list, the entry's in the action
    uint64_t set = 0;
    std::string slot;                   // the calendar slot key
    uint64_t location = 0;
    std::string anchor_kind, note;
    /// Harbinger H4: an anchor the generator chose where the data finds none (the anchor's `approximation`; its `note`
    /// says why): "harbinger_pop_socket", Jundark's three P1 waves at its mis-tagged Pop socket. Empty for the data's own.
    std::string approximation;
    std::optional<Vec3> anchor_at;
    uint64_t anchor_socket = 0;         // Harbinger H4: the anchor's `socket` (a socket's, a parent socket's), else 0
    std::string anchor_parent;          // Harbinger H7a: the anchor's spawn parent (LobbyA, VoidGate, ...), else empty
    uint64_t anchor_group = 0;          // the t361 world spawn group of a `world_spawn_group` anchor, else 0
    std::vector<EventPlacedEntry> entries;
};

/// Harbinger H1: one region's Exterior (DESIGN.md D15) -- the t361 world spawn group `<REG>_Harbinger_Exterior` that
/// places Ancients around its core (JUN 63 set placements, 163 entries; SAN 33, 86; TUR 74, 194: PROVEN, the file's
/// `exterior.<region>`). Retail stands it as world population; here the run (or, with exterior_always_on, the runtime)
/// stands it through the spawn book. Each set placement is an EventSetPlacement the book takes as it takes an
/// ActivateSpawns entry's: quest the event's root, objective 0, list "exterior <REG>" (so no two regions' placements
/// share an identity in one book), action its index in the group, spawn its key there, anchor_kind "exterior_group" and
/// anchor_group the group; no location (the Exterior's sets name no filter).
struct EventExterior {
    std::string region;  // JUN, SAN, TUR
    uint64_t group = 0;  // the t361 record
    std::string group_name;
    std::vector<EventSetPlacement> placements;
    /// Its placed entries, every placement's.
    size_t entries() const;
};

/// A Kill objective's pool: the (set, entry key) pairs whose deaths it counts.
struct EventKillPool {
    std::string by;  // sets, instances, tags, quest_context or none
    /// M4a: how the generator filled a pool the data's own filter leaves empty (DESIGN.md 2.3.6): "any_creature" (no
    /// filter: every creature of the event's sets), "stage_sets" (tags no class of the event holds: the stage's own
    /// sets' creatures); empty for the data's own pool. `note` says it in words.
    std::string approximation, note;
    std::set<std::pair<uint64_t, uint32_t>> pool;
    bool holds(uint64_t set, uint32_t key) const { return pool.count({set, key}) != 0; }
};

class WorldEventSets {
public:
    static constexpr const char* kFile = "world-event-sets.json";

    /// The named event's part of `populations_dir / kFile`; nothing when the file lacks the event. Throws when the
    /// file cannot be read.
    static std::optional<WorldEventSets> load(const std::filesystem::path& populations_dir, std::string_view event);
    /// Several events' parts in one read of the file, by their names in it; those it lacks are not there. Throws when
    /// the file cannot be read.
    static std::map<std::string, WorldEventSets, CaseLess> load_many(const std::filesystem::path& populations_dir,
                                                                      const std::vector<std::string>& events);
    static WorldEventSets from_json(std::string_view event, const nlohmann::json& event_json);

    const std::string& event() const { return event_; }
    uint64_t quest() const { return quest_; }
    const EventSet* set(uint64_t id) const;
    const std::map<uint64_t, EventSet>& sets() const { return sets_; }
    const std::vector<EventSetPlacement>& placements() const { return placements_; }
    /// The placement of one ActivateSpawns entry for a slot.
    const EventSetPlacement* placement(uint64_t quest, uint64_t objective, std::string_view list, int action, int spawn,
                                       std::string_view slot) const;
    const EventKillPool* kills(uint64_t objective) const;
    /// Harbinger H0b: the filters its sets and entries name.
    const std::map<uint64_t, EventFilter>& filters() const { return filters_; }
    const EventFilter* filter(uint64_t id) const;
    /// Whether a set or entry with filter `filter` (0: none) stands at a placement whose place is `place`. A filter the
    /// file names but does not define (a file written before H0b) is not judged: it admits, as before.
    bool admits(uint64_t filter, uint64_t place) const;
    /// Harbinger H1: the Master's Exterior groups, by region code (JUN, SAN, TUR); none for any other event.
    const std::map<std::string, EventExterior, CaseLess>& exteriors() const { return exteriors_; }
    /// One region's (its code, any case), or nothing.
    const EventExterior* exterior(std::string_view region) const;

private:
    std::string event_;
    uint64_t quest_ = 0;
    std::map<uint64_t, EventSet> sets_;
    std::vector<EventSetPlacement> placements_;
    std::map<uint64_t, EventKillPool> kills_;
    std::map<uint64_t, EventFilter> filters_;
    std::map<std::string, EventExterior, CaseLess> exteriors_;
};

/// Each event's sets, read the first time they are asked for and kept.
class WorldEventSetsCache {
public:
    explicit WorldEventSetsCache(std::filesystem::path populations_dir) : dir_(std::move(populations_dir)) {}
    /// Nothing when the file holds no such event; the reason is in `error`.
    std::shared_ptr<const WorldEventSets> get(std::string_view event, std::string* error = nullptr);
    /// Reads the file once for all of `events` not read yet. One the file lacks is left out (its `get` says why);
    /// a file that does not read is said in `error`.
    void preload(const std::vector<std::string>& events, std::string* error = nullptr);
    /// Put one in by hand (tests).
    void put(std::shared_ptr<const WorldEventSets> sets);
    /// How many times the file was read.
    size_t reads() const { return reads_; }

private:
    std::filesystem::path dir_;
    std::map<std::string, std::shared_ptr<const WorldEventSets>, CaseLess> loaded_;
    size_t reads_ = 0;
};

}  // namespace aoc::dynamic_events
