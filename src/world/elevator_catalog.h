#pragma once
// The lifts (docs/elevators.md "The lifts"): every BP_Dunz_Elevator_Shaft_C
// Verra places, config/world/elevators.json (design generator), the
// switches that open them, config/elevators.json, and the clock that says
// where each platform is.
//
// A shaft is a plain AActor Blueprint whose class default has
// bNetLoadOnClient false: the client throws its own copy away when the level
// cell loads and draws nothing there -- no walls, no platform, no gates --
// until the server opens the actor (net/emitters/elevator_shaft_emitter.h,
// net/game_server/elevators.inl). Its cycle runs only where
// IntrepidHasAuthority passes, the server. Read out of its bytecode
// (ExecuteUbergraph_BP_Dunz_Elevator_Shaft, ReceiveTick and TimelineDown's
// finished event):
//
//   at the bottom   ElevatorPauseTime (5 s): MoveState 0, BottomGateOpen
//                   true, TopGateOpen false, PlatformBottom at z 0;
//   rising          MoveState 1, BottomGateOpen set false, TimelineDown
//                   plays: PlatformBottom's RelativeLocation = the track
//                   (linear 0 -> 1 over 10 s) x ElevatorTop (0, 0, 5450);
//   at the top      the timeline finishes: MoveState 0, MovingDown flips,
//                   PauseTime = now, TopGateOpen true; 5 s;
//   falling         MoveState 2, TopGateOpen set false, TimelineDown
//                   reverses; finished: MoveState 0, MovingDown flips back,
//                   BottomGateOpen true.
//
// A 30 s cycle. Every shaft starts it when the server starts, as retail's
// did at BeginPlay, so twins move together; StartAtTop (no placed shaft sets
// it) starts at the top instead. The cycle's first five seconds after
// BeginPlay, both gates still at their false defaults, are not modelled: the
// clock is the steady cycle from the start.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// The one shaft class whose export has been read (design generator,
/// docs/elevators.md "What they are"): the open's handles 19-21 and its
/// stably named PlatformBottom are inferred from this Blueprint. A row of any
/// other class -- the Honorsworn tower lift's BP_Honorsworn_Tower_Elevator_C
/// -- opens only with its own "class_verified": true, to be written once that
/// class's export has been read: a wrong handle in a reliable actor bunch can
/// make a client drop its connection.
inline constexpr const char* kElevatorShaftClass =
    "/Game/DesignAssets/ElevatorShafts/BP_Dunz_Elevator_Shaft.BP_Dunz_Elevator_Shaft_C";

/// One placed shaft (a row of config/world/elevators.json).
struct ElevatorShaft {
    std::string key;                       // "anvils-2a"
    std::string place;                     // "Anvils stage 2, Borin's Lifts, up to Hammer Rest"
    std::string uaid;                      // what its cell names the actor by, after "_UAID_"
    std::string cell;
    std::string class_path;                // "/Game/<package>.<Class>_C"
    std::array<double, 3> position_cm{};   // the root (DefaultSceneRoot): the platform's floor at the bottom
    double yaw_deg = 0;
    std::array<double, 3> scale{1.0, 1.0, 1.0};
    double top_cm = 5450;                  // ElevatorTop.Z: how far over the root the platform rises
    double pause_s = 5;                    // ElevatorPauseTime, at each end
    double ride_s = 10;                    // TimelineDown's length, each way
    bool start_at_top = false;
    bool enabled = false;                  // opened when config/elevators.json is on (all_shafts: every row it may)
    /// The class's export has been read (kElevatorShaftClass, or the row's
    /// own "class_verified"): no row opens without it, enabled or not.
    bool class_verified = false;

    double cycle_s() const { return 2.0 * (pause_s + ride_s); }
    /// Halfway up the shaft: what the open radius is measured from, so a
    /// player at either landing is as near as one at the other.
    std::array<double, 3> middle_cm() const {
        return {position_cm[0], position_cm[1], position_cm[2] + top_cm * scale[2] / 2.0};
    }
    std::string label() const { return key + " (" + place + ")"; }
};

/// Where in the cycle a shaft is.
enum class ElevatorSegment { AtBottom, Rising, AtTop, Falling };

inline const char* elevator_segment_name(ElevatorSegment segment) {
    switch (segment) {
    case ElevatorSegment::AtBottom: return "at the bottom";
    case ElevatorSegment::Rising: return "rising";
    case ElevatorSegment::AtTop: return "at the top";
    case ElevatorSegment::Falling: return "falling";
    }
    return "?";
}

/// What a shaft replicates at a moment: its three variables and the
/// platform's height, and where in the cycle that is.
struct ElevatorState {
    ElevatorSegment segment = ElevatorSegment::AtBottom;
    int32_t move_state = 0;           // MoveState: 0 stopped, 1 up, 2 down (OnRep_MoveState's three Hooks animations)
    bool top_gate_open = false;       // TopGateOpen
    bool bottom_gate_open = true;     // BottomGateOpen
    double platform_z_cm = 0;         // PlatformBottom's RelativeLocation.Z
    double phase_s = 0;               // seconds into the cycle (from arriving at the bottom)
    double next_edge_s = 0;           // seconds until the next segment

    /// The three replicated variables alike: nothing for a state change to say.
    bool same_variables(const ElevatorState& other) const {
        return move_state == other.move_state && top_gate_open == other.top_gate_open &&
               bottom_gate_open == other.bottom_gate_open;
    }
};

/// Where `shaft` is `seconds` after the clock started (the server's start).
inline ElevatorState elevator_state_at(const ElevatorShaft& shaft, double seconds) {
    ElevatorState state;
    const double cycle = shaft.cycle_s();
    if (!(cycle > 0) || !std::isfinite(seconds)) return state;
    double t = std::fmod(seconds + (shaft.start_at_top ? shaft.pause_s + shaft.ride_s : 0.0), cycle);
    if (t < 0) t += cycle;
    state.phase_s = t;
    const double up_from = shaft.pause_s, top_from = up_from + shaft.ride_s, down_from = top_from + shaft.pause_s;
    if (t < up_from) {
        state.segment = ElevatorSegment::AtBottom;
        state.bottom_gate_open = true;
        state.next_edge_s = up_from - t;
    } else if (t < top_from) {
        state.segment = ElevatorSegment::Rising;
        state.move_state = 1;
        state.bottom_gate_open = false;
        state.platform_z_cm = shaft.top_cm * (t - up_from) / shaft.ride_s;
        state.next_edge_s = top_from - t;
    } else if (t < down_from) {
        state.segment = ElevatorSegment::AtTop;
        state.bottom_gate_open = false;
        state.top_gate_open = true;
        state.platform_z_cm = shaft.top_cm;
        state.next_edge_s = down_from - t;
    } else {
        state.segment = ElevatorSegment::Falling;
        state.move_state = 2;
        state.bottom_gate_open = false;
        state.platform_z_cm = shaft.top_cm * (1.0 - (t - down_from) / shaft.ride_s);
        state.next_edge_s = cycle - t;
    }
    state.platform_z_cm = std::clamp(state.platform_z_cm, 0.0, shaft.top_cm);
    return state;
}

/// A vector of the shaft's own frame turned into the world's by its yaw (UE's
/// FRotator(0, yaw, 0).RotateVector: X forward, Y right, Z up).
inline std::array<double, 3> elevator_rotate(const ElevatorShaft& shaft, const std::array<double, 3>& v) {
    constexpr double kPi = 3.14159265358979323846;
    const double yaw = shaft.yaw_deg * kPi / 180.0, c = std::cos(yaw), s = std::sin(yaw);
    return {v[0] * c - v[1] * s, v[0] * s + v[1] * c, v[2]};
}

/// The platform's own origin in the world with its relative height at `z_cm`:
/// the root, plus PlatformBottom's RelativeLocation (0, 0, z) under the
/// root's scale and yaw.
inline std::array<double, 3> elevator_platform_world(const ElevatorShaft& shaft, double z_cm) {
    const auto up = elevator_rotate(shaft, {0.0, 0.0, z_cm * shaft.scale[2]});
    return {shaft.position_cm[0] + up[0], shaft.position_cm[1] + up[1], shaft.position_cm[2] + up[2]};
}

/// A move made on the platform (the client's ServerMovePacked naming it as its
/// movement base) in the world: the base's location plus its rotation applied
/// to the move's relative location, MovementBaseUtility::TransformLocationToWorld
/// -- no scale, as UE's has none.
inline std::array<double, 3> elevator_world_point(const ElevatorShaft& shaft, const std::array<double, 3>& relative_cm,
                                                  double platform_z_cm) {
    const auto base = elevator_platform_world(shaft, platform_z_cm);
    const auto turned = elevator_rotate(shaft, relative_cm);
    return {base[0] + turned[0], base[1] + turned[1], base[2] + turned[2]};
}

/// The shafts of config/world/elevators.json.
class ElevatorCatalog {
public:
    static ElevatorCatalog from_json(const nlohmann::json& document) {
        ElevatorCatalog catalog;
        const auto& defaults = document.value("class_defaults", nlohmann::json::object());
        const auto number = [](const nlohmann::json& row, const char* key, double fallback, const std::string& who) {
            const auto it = row.find(key);
            if (it == row.end()) return fallback;
            if (!it->is_number() || !std::isfinite(it->get<double>()))
                throw std::runtime_error(who + ": " + key + " is no number");
            return it->get<double>();
        };
        const auto triple = [](const nlohmann::json& row, const char* key, const std::string& who) {
            const auto& at = row.at(key);
            if (!at.is_array() || at.size() != 3) throw std::runtime_error(who + ": " + key + " is not three numbers");
            std::array<double, 3> out{};
            for (size_t i = 0; i < 3; ++i) {
                if (!at.at(i).is_number() || !std::isfinite(at.at(i).get<double>()))
                    throw std::runtime_error(who + ": " + key + " is not three numbers");
                out[i] = at.at(i).get<double>();
            }
            return out;
        };
        const double default_top = number(defaults, "elevator_top_cm", 5450, "class_defaults");
        const double default_pause = number(defaults, "pause_s", 5, "class_defaults");
        const double default_ride = number(defaults, "ride_s", 10, "class_defaults");
        const std::string default_class = defaults.value("class_path", std::string{});
        for (const auto& row : document.at("shafts")) {
            ElevatorShaft shaft;
            shaft.key = row.at("key").get<std::string>();
            const std::string who = shaft.key.empty() ? std::string("a shaft") : shaft.key;
            if (shaft.key.empty()) throw std::runtime_error("a shaft without a key");
            shaft.place = row.value("place", std::string{});
            shaft.uaid = row.value("uaid", std::string{});
            shaft.cell = row.value("cell", std::string{});
            shaft.class_path = row.value("class_path", default_class);
            const auto dot = shaft.class_path.rfind('.');
            if (shaft.class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos ||
                shaft.class_path.size() < dot + 3 || shaft.class_path.substr(shaft.class_path.size() - 2) != "_C")
                throw std::runtime_error(who + ": the class is not /Game/<package>.<Class>_C");
            shaft.position_cm = triple(row, "position_cm", who);
            for (const double v : shaft.position_cm)
                if (std::abs(v) > 10000000.0) throw std::runtime_error(who + ": outside the world");
            shaft.yaw_deg = number(row, "yaw_deg", 0, who);
            if (row.contains("scale")) shaft.scale = triple(row, "scale", who);
            for (const double v : shaft.scale)
                if (!(v > 0) || v > 100) throw std::runtime_error(who + ": a scale that is no size");
            shaft.top_cm = number(row, "elevator_top_cm", default_top, who);
            shaft.pause_s = number(row, "pause_s", default_pause, who);
            shaft.ride_s = number(row, "ride_s", default_ride, who);
            if (!(shaft.top_cm > 0) || shaft.top_cm > 100000) throw std::runtime_error(who + ": a top that is no height");
            if (shaft.pause_s < 0 || shaft.pause_s > 3600 || !(shaft.ride_s > 0) || shaft.ride_s > 3600)
                throw std::runtime_error(who + ": a pause or a ride that is no time");
            shaft.start_at_top = row.value("start_at_top", false);
            shaft.enabled = row.value("enabled", false);
            shaft.class_verified = row.value("class_verified", shaft.class_path == kElevatorShaftClass);
            for (const auto& other : catalog.shafts_)
                if (other.key == shaft.key || (!shaft.uaid.empty() && other.uaid == shaft.uaid))
                    throw std::runtime_error(who + ": listed twice");
            catalog.shafts_.push_back(std::move(shaft));
        }
        return catalog;
    }

    /// An absent file is an empty catalog: no lift is opened, and the server
    /// says so.
    static ElevatorCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    const std::vector<ElevatorShaft>& shafts() const { return shafts_; }
    bool empty() const { return shafts_.empty(); }
    size_t size() const { return shafts_.size(); }
    size_t enabled_count() const {
        return static_cast<size_t>(std::count_if(shafts_.begin(), shafts_.end(), [](const auto& s) { return s.enabled; }));
    }
    /// A shaft by its key or its UAID.
    const ElevatorShaft* find(const std::string& name) const {
        for (const auto& shaft : shafts_)
            if (shaft.key == name || shaft.uaid == name) return &shaft;
        return nullptr;
    }

private:
    std::vector<ElevatorShaft> shafts_;
};

/// config/elevators.json: the lifts' switches. An absent file is the
/// defaults, and the defaults are off -- nothing of the open is held against a
/// protocol observations (docs/elevators.md "What is inferred"), and a wrong field in
/// a reliable actor bunch can make a client drop its connection. A value of
/// the wrong kind keeps its default and is said once (`warnings`).
struct ElevatorSettings {
    /// Open the shafts at all. Off: none opens, and those open are closed.
    bool enabled = false;
    /// Every row of config/world/elevators.json whose class has been read
    /// (`ElevatorShaft::class_verified`: the 22 BP_Dunz_Elevator_Shaft_C, not
    /// the Honorsworn lift), not only those it enables (the Anvils' four).
    bool all_shafts = false;
    /// TopGateOpen, BottomGateOpen and MoveState (handles 19-21, INFERRED)
    /// in the open and at every change. Off: the actor carries its roles
    /// only, and the gates stand as the Blueprint leaves them.
    bool gates = true;
    /// PlatformBottom's RelativeLocation (USceneComponent handle 6) in the
    /// open and while it moves. Off: the platform stands where the class
    /// puts it, at the bottom, and nothing rides.
    bool platform = true;
    /// The platform's height sent this many times a second while it moves:
    /// retail's NetUpdateFrequency, 20 (MinNetUpdateFrequency is 10). Nothing
    /// interpolates a component's RelativeLocation, so a rider is carried in
    /// steps of 545 / rate cm -- 27 at 20 -- and a larger step overlaps the
    /// platform with the rider's capsule further at each one.
    double update_hz = 20;
    /// A move made on a platform this server opened is put in the world
    /// (where the player is: relevancy, the open radius, the players who see
    /// them) and answered with ClientAckGoodMove like a move on the ground.
    bool ride = true;
    /// Open within this distance of a shaft's middle, closed beyond it and a
    /// quarter more; 0 is the world objects' radius (the population's).
    double radius_cm = 0;
    /// The experiment (docs/elevators.md): open the shafts with RemoteRole
    /// Authority and send nothing more, so the client's own Blueprint may run
    /// the cycle itself if IntrepidHasAuthority lets it -- unsynchronised
    /// between players, each from when the shaft opened for them. Takes
    /// effect at the next open (`!elevators reopen`).
    bool client_cycle = false;

    static ElevatorSettings from_json(const nlohmann::json& d, std::vector<std::string>* warnings = nullptr) {
        ElevatorSettings s;
        const auto warn = [&](const std::string& key, const char* kind) {
            if (warnings) warnings->push_back(key + " is not " + kind + "; its default stays");
        };
        const auto flag = [&](const char* key, bool& into) {
            const auto it = d.find(key);
            if (it == d.end()) return;
            if (it->is_boolean()) into = it->get<bool>(); else warn(key, "true or false");
        };
        const auto number = [&](const char* key, double& into, double low, double high, const char* kind) {
            const auto it = d.find(key);
            if (it == d.end()) return;
            if (it->is_number() && it->get<double>() >= low && it->get<double>() <= high) into = it->get<double>();
            else warn(key, kind);
        };
        if (!d.is_object()) {
            if (warnings) warnings->push_back("the file is not a JSON object; every default stays");
            return s;
        }
        flag("enabled", s.enabled);
        flag("all_shafts", s.all_shafts);
        flag("gates", s.gates);
        flag("platform", s.platform);
        number("update_hz", s.update_hz, 1.0, 60.0, "a rate from 1 to 60 a second");
        flag("ride", s.ride);
        number("radius_cm", s.radius_cm, 0.0, 1000000.0, "a distance from 0 to 1000000 cm");
        flag("client_cycle", s.client_cycle);
        return s;
    }

    static ElevatorSettings load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                                 bool* missing = nullptr) {
        std::ifstream input(path);
        if (missing) *missing = !input;
        if (!input) return {};
        return from_json(nlohmann::json::parse(input), warnings);
    }

    /// Whether `shaft` is one these switches pick, the lifts on or not (`!elevators on` overrides `enabled`): a
    /// row of a class whose export has been read, enabled or under `all_shafts`.
    bool selects(const ElevatorShaft& shaft) const { return shaft.class_verified && (all_shafts || shaft.enabled); }
    /// Whether `shaft` is one to open under these switches.
    bool opens(const ElevatorShaft& shaft) const { return enabled && selects(shaft); }
};

}  // namespace aoc::world
