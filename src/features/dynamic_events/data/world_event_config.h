#pragma once
// config/world-events.json, the world-event runtime's operator file (DESIGN.md 2.2), edited by hand. Its defaults are
// written by design generator: the runtime on, the schedule retail (the owner's decision), a stand
// budget of 16 a tick, and a mode per event. A file without `enabled` is off, one without `schedule` manual. The design
// file of the same name is under design (data/world_event_catalog.h).
#include <cstddef>
#include <filesystem>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

struct WorldEventConfig {
    static constexpr const char* kFile = "world-events.json";

    /// The runtime as a whole: false, no event starts, not even by GM command.
    bool enabled = false;
    /// off (no retail start, GM starts refused; housekeeping goes on), manual (GM start only), retail (the calendar
    /// too). The shipped file says retail; a file that does not say is manual.
    std::string schedule = "manual";
    size_t stand_budget_per_tick = 16;
    /// Whether a quest's own Timeout ends it (DESIGN.md D10; default false). `events.<name>.enforce_stage_timeout`
    /// overrides it for one event (`stage_timeouts`; DESIGN.md R13's "a switch per event").
    bool enforce_stage_timeout = false;
    /// A participant's quest (field 2) carries its zone marker as RadiusArea (display 1) in place of retail's 0, for a
    /// client that does not draw the display-0 one (DESIGN.md D4, R2; wire/event_quest_wire.h `Viewer::zone_display`).
    bool zone_fallback_display1 = false;
    bool harbinger_lockout = true;
    /// How long a dead event creature lies before it is retired (the gm- rule, DESIGN.md 2.4).
    double corpse_s = 15;
    /// Harbinger H1 (DESIGN.md D15): false (the owner's Q1), a Harbinger run stands its region's Exterior at its start
    /// and it goes with the run; true, all three regions' stand from the first tick and a run counts their kills.
    bool exterior_always_on = false;
    /// Harbinger H1's load switch: how much of the Exterior stands -- all (every placement, the whole run), half (every
    /// second placement), p0 (all, retired when the run passes P0) or off (none). A file that does not say: all.
    std::string harbinger_exterior = "all";
    /// Harbinger H8a: what P3's three Blood Hoard chests stand as (harbinger/harbinger_rules.h `ChestMode`): stand_in
    /// (the shipped file: Event_RewardCache_KaelarRVR_C in M3's reward-chest open, whose blocks are retail's pkt345 but
    /// the Blood Hoard's own ICD and PID), own (their own class EVT_GLB_0000_BloodHoard_Chest_C in the same open: its
    /// class checksum the stand-in's is INFERRED, and its Blueprint brings an InteractableComponent of its own beside
    /// the open's, so which one F presses is UNKNOWN) or off (none stands, as before H8a). Either standing mode sends
    /// yaw 0, not the socket's. Nothing opens them yet (H8b): a press is refused and logged. A file that does not say:
    /// off. Any other word throws, and the server's start then runs no world event at all (dynamic_events_start), as a
    /// bad harbinger_exterior does.
    std::string harbinger_chests = "off";
    /// Harbinger H8a: a plain circle on the map at each Blood Hoard chest's point (5000 cm, its objective's least
    /// radius), though the chest's objective is hidden; drawn as P3 starts, before the chest stands, and kept while the
    /// objective counts. Retail marks it with the reward icon (marker_override, H2, not built), INFERRED at radius 0.
    /// false (a file that does not say): none. The shipped file says true.
    bool harbinger_chest_markers = false;
    /// Harbinger H5b1: the three Ancient Commanders fight by their own kits (config/monsters/npc-attacks.json
    /// `commander_kits`, abilities/commander_kit.h) -- their own Tank Buster, AOE, Ultimate and Whispers, the tree's
    /// phases at 65% and 30% health. false (the default, and the shipped file): all three keep the tree's shared
    /// stand-in rotation. Read at start-up only.
    bool harbinger_commander_kits = false;
    /// Harbinger H5b2: a commander's health steps stand its Void Wardens through its run's spawn book
    /// (`EventRuntime::summon`), and it keeps its Warden phase while one stands. Needs harbinger_commander_kits: no
    /// other plan takes a health step. false (the default, and the shipped file): no Warden stands, as with H5b1 alone.
    /// Read at start-up only.
    bool harbinger_wardens = false;
    /// M3: a ContainerReward stage stands its chest and fills each participant's reward storage. false (a file that
    /// does not say): the stage is a plain timer, as in M1 and M2. The shipped file says true.
    bool reward_chests = false;
    /// The success tick: show a stage's "Success" / "Failed" title row as succeeded / failed in the tracker
    /// EventRuntime::kOutcomeRowDelayS (1.5 s) after the stage opens (WorldQuest::outcome). Nothing in the data moves
    /// these rows. false (a file that does not say): the data's empty box. The shipped file says true.
    bool outcome_title_rows = false;
    /// M3: the node XP a reward table's NodeActivity line pays, by the line's value ("-1", "0", "1"). A value with no
    /// amount (null, or not named) pays none, and the roll says so. Retail's: the lines' context, CacheDB t121
    /// 0x5429e47e031a0001 NodeGrowth_Activity_Quest, has a linear ExperienceRewardCurve -2 81, -1 135, 0 270, 1 405,
    /// 2 540; the captures show -1 135 (Goblin, story 1113) and 0 270 (Grem), PROVEN; 1 (Base_Event_Hard) is the curve's.
    std::map<std::string, std::optional<int32_t>> reward_node_xp{{"-1", 135}, {"0", 270}, {"1", 405}};
    /// M3: what becomes of a participant's untaken reward when the run ends: "drop" (logged and gone) or "backpack"
    /// (handed to the server). Retail's rule is UNKNOWN (M3 SPEC R8).
    std::string reward_unclaimed = "drop";
    /// What the reward chest does for a viewer who has taken everything a run gave them: "hide" (the default, and the
    /// shipped file: it goes for them -- closed on their connection, not opened again for the rest of the run, a relog
    /// included, unless a later reward stage gives them more -- and stays for everyone else, another character on their
    /// connection included) or "stay" (retail's captured behaviour: it stands until its stage ends, and F opens an
    /// empty window). Hiding it is this server's rule: retail's claim capture shows no close and no map
    /// change for the 5.1 s after the player took both stacks (PROVEN); what retail did later is UNKNOWN.
    std::string reward_chest_claimed = "hide";
    /// events.<quest name>.mode: retail, manual, housekeeping or off. An event the file does not name is manual.
    std::map<std::string, std::string> modes;
    /// events.<quest name>.enforce_stage_timeout, where the file says it: that event's own switch.
    std::map<std::string, bool> stage_timeouts;

    std::string mode(std::string_view event) const;
    /// The event's own enforce_stage_timeout, else the file's.
    bool enforces_stage_timeout(std::string_view event) const;

    /// `config_dir / kFile`. Throws when the file cannot be read or holds a value of the wrong kind.
    static WorldEventConfig load(const std::filesystem::path& config_dir);
    static WorldEventConfig from_json(const nlohmann::json& document);
};

}  // namespace aoc::dynamic_events
