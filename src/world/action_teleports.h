#pragma once
// The action responses that move the player (EActionResponse::Teleport) and
// where each goes, and the PlayerInteractionDefs whose use ends in one:
// design/action-teleports.json, written from the client's CacheDB by
// design generator (docs/elevators.md).
//
// A response is reached two ways, and both look it up here by its id:
//   * a dialogue choice's ActionResponse (net/game_server/dialogue.inl):
//     the BOTTOM Elevator Attendant's "Ok." after "The elevators aren't
//     working...", ANV_Hammerrest_elevator_1, up the first lift to the Hand
//     of the Just's level;
//   * F on an ICD input whose PlayerInteractionDef completes with one
//     (net/game_server/starter_npcs.inl): the TOP attendant's
//     ANV_FTUE_Dunir_ElevatorAttendant_teleporter_2, ANV_Hammerrest_elevator_2,
//     up the second lift to Hammer Rest.
// The server moves the player the way it moves one for `!goto`
// (EmberspringService::teleport_player, docs/moving-a-player.md);
// `ActionTeleport::arrival` is where to.
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// One Teleport action response (t10) and the place it names (t322
/// FTeleportationDestinationDataRecord).
struct ActionTeleport {
    uint64_t response = 0;
    std::string name;                       // ANV_Hammerrest_elevator_1
    uint64_t destination = 0;
    std::string destination_name;           // ANV_Hammerrest_elevator_level_1_to_2
    std::string description;                // "Backup teleporter"
    std::array<double, 3> position_cm{};    // DestinationCoordinates
    double yaw_deg = 0;                     // LandingForwardDirection's yaw
    bool snap_to_ground = false;
    std::array<double, 3> landing_extent_cm{};   // LandingRegionBoundaries
    double min_spacing_cm = 0;              // MinimumActorSpacing

    /// How far over the point the player is put. Retail traces a
    /// SnapToGround landing down to the floor, and moves a capsule out of a
    /// floor it would land in otherwise; this server has neither, so it puts
    /// the capsule's middle -- 98 cm over the feet -- half a metre more over
    /// the point and lets the client fall onto what is there
    /// (docs/moving-a-player.md: a player put into the ground cannot fall out
    /// of it). The points are on their floors: the server's own collision
    /// (collision_probe --floors) has the floor under the Anvils' two 5 cm
    /// over ANV_Hammerrest_elevator_level_1_to_2's z and 19 cm under
    /// level_2_to_3's, with 9.3 m and 7.9 m to the roof.
    static constexpr double kArrivalAboveCm = 150;
    std::array<double, 3> arrival() const {
        return {position_cm[0], position_cm[1], position_cm[2] + kArrivalAboveCm};
    }
};

/// A PlayerInteractionDef (t223) whose CompletionResponsesIds teleport: F on
/// an input naming it moves the player.
struct ActionTeleportPid {
    uint64_t id = 0;
    std::string name;                // ANV_FTUE_Dunir_ElevatorAttendant_teleporter_2
    std::vector<uint64_t> responses; // the completion responses that teleport, in its order
    double channel_s = 0;            // ChannelDuration: 0, done at once
};

class ActionTeleportCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
        return id;
    }

    static ActionTeleportCatalog from_json(const nlohmann::json& document) {
        ActionTeleportCatalog catalog;
        const auto triple = [](const nlohmann::json& row, const char* key, const std::string& who) {
            const auto& at = row.at(key);
            if (!at.is_array() || at.size() != 3) throw std::runtime_error(who + ": " + key + " is not three numbers");
            std::array<double, 3> out{at.at(0).get<double>(), at.at(1).get<double>(), at.at(2).get<double>()};
            for (const double v : out)
                if (!std::isfinite(v)) throw std::runtime_error(who + ": " + key + " is no number");
            return out;
        };
        for (const auto& row : document.at("responses")) {
            ActionTeleport teleport;
            teleport.response = record_id(row.at("id"));
            teleport.name = row.value("name", std::string{});
            const std::string who = teleport.name.empty() ? row.at("id").get<std::string>() : teleport.name;
            teleport.destination = record_id(row.at("destination"));
            teleport.destination_name = row.value("destination_name", std::string{});
            teleport.description = row.value("description", std::string{});
            teleport.position_cm = triple(row, "position_cm", who);
            teleport.yaw_deg = row.value("yaw_deg", 0.0);
            if (!std::isfinite(teleport.yaw_deg)) throw std::runtime_error(who + ": a yaw that is no number");
            teleport.snap_to_ground = row.value("snap_to_ground", false);
            if (row.contains("landing_extent_cm")) teleport.landing_extent_cm = triple(row, "landing_extent_cm", who);
            teleport.min_spacing_cm = row.value("min_spacing_cm", 0.0);
            if (!catalog.responses_.emplace(teleport.response, std::move(teleport)).second)
                throw std::runtime_error(who + ": listed twice");
        }
        for (const auto& row : document.value("pids", nlohmann::json::array())) {
            ActionTeleportPid pid;
            pid.id = record_id(row.at("id"));
            pid.name = row.value("name", std::string{});
            const std::string who = pid.name.empty() ? row.at("id").get<std::string>() : pid.name;
            for (const auto& response : row.at("responses")) {
                const uint64_t id = record_id(response);
                if (!catalog.responses_.count(id))
                    throw std::runtime_error(who + ": completes with " + response.get<std::string>() +
                                             ", which is no teleport listed here");
                pid.responses.push_back(id);
            }
            if (pid.responses.empty()) throw std::runtime_error(who + ": a teleporter that teleports nowhere");
            pid.channel_s = row.value("channel_s", 0.0);
            if (!catalog.pids_.emplace(pid.id, std::move(pid)).second) throw std::runtime_error(who + ": listed twice");
        }
        return catalog;
    }

    /// An absent file is an empty catalog: no dialogue choice and no F
    /// moves anyone, and the server says so.
    static ActionTeleportCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return responses_.empty(); }
    size_t size() const { return responses_.size(); }
    size_t pid_count() const { return pids_.size(); }

    /// The teleport action response `id` is, if it is one.
    const ActionTeleport* response(uint64_t id) const {
        const auto it = responses_.find(id);
        return it == responses_.end() ? nullptr : &it->second;
    }

    /// The teleporter PlayerInteractionDef `id` is, if it is one.
    const ActionTeleportPid* pid(uint64_t id) const {
        const auto it = pids_.find(id);
        return it == pids_.end() ? nullptr : &it->second;
    }

    /// Where F on an input naming PlayerInteractionDef `id` sends the player:
    /// its first completion response that teleports. Nothing for a PID that
    /// does not teleport.
    const ActionTeleport* for_pid(uint64_t id) const {
        const auto* found = pid(id);
        return found ? response(found->responses.front()) : nullptr;
    }

private:
    std::map<uint64_t, ActionTeleport> responses_;
    std::map<uint64_t, ActionTeleportPid> pids_;
};

}  // namespace aoc::world
