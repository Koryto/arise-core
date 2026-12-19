#include "world/commission_steps.h"

#include "world/goto_arrival.h"
#include "world/trade_catalog.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

std::array<double, 3> commission_position(const nlohmann::json& value) {
    std::array<double, 3> out{};
    if (!value.is_array() || value.size() != 3) throw std::runtime_error("a position is three numbers");
    for (size_t i = 0; i < 3; ++i) out[i] = value.at(i).get<double>();
    return out;
}

CommissionMarker commission_marker_from_json(const nlohmann::json& entry, const std::string& commission,
                                             const std::string& whose) {
    CommissionMarker m;
    // The display type and the points are read wide and checked before they are narrowed: a uint8_t or
    // uint32_t read of a JSON number wraps, so a display of 258 would load as 2.
    const auto& display = entry.at("display");
    const auto display_type = display.get<int64_t>();
    if (display_type < 0 || display_type > 2)  // 3 is EMarkerDisplayType_MAX, the enum's end marker
        throw std::runtime_error(commission + ": " + whose + " display type is 0, 1 or 2, not " + display.dump());
    m.display = static_cast<uint8_t>(display_type);
    m.center = commission_position(entry.at("center"));
    m.radius = static_cast<float>(entry.at("radius").get<double>());
    const auto points = entry.value("points", int64_t{0});
    if (points < 0 || points > std::numeric_limits<uint32_t>::max())
        throw std::runtime_error(commission + ": " + whose + " points is a count of spawn points, not " +
                                 entry.at("points").dump());
    m.points = static_cast<uint32_t>(points);
    if (!(m.radius > 0) || !std::isfinite(m.radius))
        throw std::runtime_error(commission + ": " + whose + " radius is a positive number of cm");
    for (const auto v : m.center)
        if (!std::isfinite(v) || std::fabs(v) > 1e9)
            throw std::runtime_error(commission + ": " + whose + " center is in the world");
    return m;
}

std::vector<CommissionGoToPoint> commission_steps_from_json(const nlohmann::json& steps, const std::string& commission) {
    if (!steps.is_array() || steps.size() < 2 || steps.size() > kMaxCommissionSteps)
        throw std::runtime_error(commission + ": a multi-step go-to has 2 to " + std::to_string(kMaxCommissionSteps) +
                                 " steps");
    std::vector<CommissionGoToPoint> out;
    std::set<uint64_t> objectives;
    for (const auto& row : steps) {
        const auto what = commission + " step " + std::to_string(out.size() + 1);
        CommissionGoToPoint step;
        step.objective = trade_record_id(row.at("objective").get<std::string>());
        step.objective_name = row.at("objective_name").get<std::string>();
        step.starts = row.at("starts").get<bool>();
        if (!objectives.insert(step.objective).second) throw std::runtime_error(what + ": its objective is listed twice");
        for (const auto& area : row.at("goto")) {
            const auto where = commission_marker_from_json(area, what, "a go-to area's");
            step.goto_areas.push_back({where.center, where.radius});
        }
        for (const auto& marker : row.at("markers"))
            step.markers.push_back(commission_marker_from_json(marker, what, "a marker's"));
        if (row.contains("interact")) step.interact = trade_record_id(row.at("interact").get<std::string>());
        step.hidden = row.value("hidden", false);
        // Exactly one of an area and an actor def: a GoTo point is done by standing in its area, an Interact point by using its actor def.
        if (step.goto_areas.empty() == (step.interact == 0))
            throw std::runtime_error(what + ": a step has its area (goto) or its actor def (interact), one of them");
        if (step.interact == 0 && step.markers.empty()) throw std::runtime_error(what + ": a step needs its map marker");
        if (step.hidden && (step.interact == 0 || !step.starts))
            throw std::runtime_error(what + ": only an Interact point that starts awake is hidden");
        for (const auto& unlock : row.at("unlocks")) {
            // Read wide and checked before it is narrowed, as a display type is (commission_marker_from_json).
            const auto index = unlock.get<int64_t>();
            if (index <= static_cast<int64_t>(out.size()) || index >= static_cast<int64_t>(steps.size()))
                throw std::runtime_error(what + ": a step unlocks later steps only, not " + unlock.dump());
            step.unlocks.push_back(static_cast<uint32_t>(index));
        }
        out.push_back(std::move(step));
    }
    // A point that starts asleep is woken by exactly one other, and one that starts awake by none; one starts awake, or nothing
    // could ever be reached.
    std::vector<uint32_t> woken(out.size(), 0);
    bool any_starts = false;
    for (const auto& step : out) {
        any_starts = any_starts || step.starts;
        std::set<uint32_t> once;
        for (const auto unlock : step.unlocks) {
            if (!once.insert(unlock).second)
                throw std::runtime_error(commission + ": a step unlocks step " + std::to_string(unlock + 1) + " twice");
            ++woken[unlock];
        }
    }
    if (!any_starts) throw std::runtime_error(commission + ": a multi-step go-to needs a step that starts awake");
    for (size_t i = 0; i < out.size(); ++i)
        if (woken[i] != (out[i].starts ? 0u : 1u))
            throw std::runtime_error(commission + " step " + std::to_string(i + 1) +
                                     (out[i].starts ? " starts awake and is unlocked" : " starts asleep and is not unlocked once"));
    return out;
}

bool commission_step_reached(uint32_t steps_done, uint32_t step) {
    return step < kMaxCommissionSteps && ((steps_done >> step) & 1u) != 0;
}

bool commission_step_awake(const std::vector<CommissionGoToPoint>& steps, uint32_t steps_done, uint32_t step) {
    if (step >= steps.size()) return false;
    if (steps[step].starts || commission_step_reached(steps_done, step)) return true;
    for (uint32_t other = 0; other < steps.size(); ++other) {
        if (!commission_step_reached(steps_done, other)) continue;
        for (const auto unlocked : steps[other].unlocks)
            if (unlocked == step) return true;
    }
    return false;
}

bool commission_step_active(const std::vector<CommissionGoToPoint>& steps, uint32_t steps_done, uint32_t step) {
    return commission_step_awake(steps, steps_done, step) && !commission_step_reached(steps_done, step);
}

}  // namespace aoc::world
