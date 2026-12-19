// Holds the bodies moved out of crowd_control_record_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/crowd_control_record_catalog.h"

#include <fstream>

#include <nlohmann/json.hpp>
#include <utility>

namespace aoc::abilities {

CrowdControlAnimationRequest CrowdControlRecord::request() const {
    if (animation_request == "Stunned") return CrowdControlAnimationRequest::kStunned;
    if (animation_request == "Tripped") return CrowdControlAnimationRequest::kTripped;
    if (animation_request == "Sleep") return CrowdControlAnimationRequest::kSleep;
    if (animation_request == "Custom") return CrowdControlAnimationRequest::kCustom;
    return CrowdControlAnimationRequest::kNone;
}

CrowdControlRecordCatalog CrowdControlRecordCatalog::load(const std::filesystem::path& path) {
    CrowdControlRecordCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    for (const auto& entry : document.value("records", nlohmann::json::array())) {
        const auto id_text = entry.value("crowd_control_id", std::string{});
        if (id_text.empty()) continue;
        CrowdControlRecord record;
        record.id = std::stoull(id_text, nullptr, 0);
        record.name = entry.value("name", std::string{});
        record.applied_status = static_cast<uint8_t>(entry.value("applied_status", 0));
        record.animation_request = entry.value("animation_request", std::string{});
        record.snare_strength = entry.value("snare_strength", std::string{});
        record.priority = entry.value("priority", 0);
        if (const auto id = entry.value("ability_disable_id", std::string{}); !id.empty())
            record.ability_disable_id = std::stoull(id, nullptr, 0);
        record.ability_disable_filter = entry.value("ability_disable_filter", std::string{});
        if (const auto ignore = entry.find("ignore_noncombatant_immunity"); ignore != entry.end())
            record.ignore_noncombatant_immunity = ignore->get<bool>();
        record.override_client_auth_movement = entry.value("override_client_auth_movement", false);
        record.origin_location = entry.value("origin_location", std::string{});
        record.origin_orientation = entry.value("origin_orientation", std::string{});
        record.push_parameterization = entry.value("push_parameterization", std::string{});
        record.push_magnitude = entry.value("push_magnitude", std::string{});
        if (const auto direction = entry.find("push_direction"); direction != entry.end() && direction->size() == 3)
            for (size_t axis = 0; axis < 3; ++axis) record.push_direction[axis] = (*direction)[axis].get<double>();
        record.push_arrival_distance = entry.value("push_arrival_distance", 0.0);
        record.end_push_at_arrival = entry.value("end_push_at_arrival", false);
        catalog.records_[record.id] = std::move(record);
    }
    return catalog;
}

const CrowdControlRecord* CrowdControlRecordCatalog::find(uint64_t id) const {
    if (!id) return nullptr;
    const auto it = records_.find(id);
    return it == records_.end() ? nullptr : &it->second;
}

}  // namespace aoc::abilities
