// Holds the bodies moved out of lingering_zone_catalog.h.
// The header's own file comment explains the thing.

#include "abilities/lingering_zone_catalog.h"

#include <algorithm>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

bool LingeringZone::puts_on_owner(uint64_t effect_id) const {
    if (!effect_id) return false;
    for (const auto* list : {&hits, &initial, &ending, &on_enter, &on_leave})
        for (const auto& hit : *list) {
            if (!hit.whom_read || !(hit.targets & kSelfTarget)) continue;
            for (const auto& effect : hit.effects)
                if (effect.id == effect_id) return true;
        }
    return false;
}

bool LingeringZone::complete() const {
    if (!(lifetime > 0 && has_area())) return false;
    // A tick is required only by something that ticks. The records
    // really do write 0 there for a zone with no recurring hits --
    // `Mage_ConeOfCold_Lingering2` is five seconds, radius 75, and one
    // explosion when it goes out -- and reading that as incomplete
    // refuses a mine for not being a field. The scan this replaced
    // never showed it, because it could not return a tick of 0 at all:
    // it took the first plausible float after the record's expression
    // and gave the mine a 2.0 that is not in the record.
    if (!hits.empty() && !(tick > 0)) return false;
    // Doing something at any of its moments, not only on the recurring
    // one. A mine that lasts five seconds and explodes once when it goes
    // out acts exactly as much as a pool of lava does.
    const auto acts = [](const std::vector<LingeringHit>& list) {
        return std::any_of(list.begin(), list.end(),
                           [](const LingeringHit& hit) { return hit.acts(); });
    };
    return acts(hits) || acts(initial) || acts(ending) || acts(on_enter) || acts(on_leave);
}

int LingeringZone::ticks() const {
    if (!(lifetime > 0)) return 0;
    // A zone that does not tick still lands. Without this a mine's
    // `InitialHits` would never be applied, because the landing is the
    // first pass of the tick loop.
    if (!(tick > 0)) return initial.empty() ? 0 : 1;
    const auto fit = lifetime / tick;
    const auto whole = static_cast<int>(fit);
    return fit > static_cast<double>(whole) ? whole + 1 : whole;
}

LingeringZoneCatalog LingeringZoneCatalog::load(const std::filesystem::path& path) {
    LingeringZoneCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    for (const auto& entry : document.value("zones", nlohmann::json::array())) {
        LingeringZone zone;
        zone.name = entry.value("name", std::string{});
        if (zone.name.empty()) continue;
        const auto id = entry.value("zone_id", std::string{});
        if (!id.empty()) zone.id = std::stoull(id, nullptr, 0);
        zone.lifetime = entry.value("lifetime", 0.0);
        zone.delay_time = entry.value("delay_time", 0.0);
        zone.expire_after_hits = entry.value("expire_after_hits", 0);
        zone.no_hit_on_first_tick = entry.value("no_hit_on_first_tick", false);
        zone.expire_if = entry.value("expire_if", std::string{});
        if (const auto offset = entry.find("attachment_offset"); offset != entry.end())
            zone.attachment_offset = offset->get<std::array<double, 3>>();
        if (const auto offset = entry.find("spawn_offset"); offset != entry.end())
            zone.spawn_offset = offset->get<std::array<double, 3>>();
        zone.tick = entry.value("tick", 0.0);
        zone.radius = entry.value("radius", 0.0);
        for (const auto& box_json : entry.value("boxes", nlohmann::json::array())) {
            const auto ext = box_json.value("extent", std::vector<double>{});
            if (ext.size() != 3 || !(ext[0] > 0.0 && ext[1] > 0.0)) continue;
            const auto off = box_json.value("offset", std::vector<double>{0.0, 0.0, 0.0});
            LingeringZone::Box box;
            box.extent_x = ext[0];
            box.extent_y = ext[1];
            box.extent_z = ext[2];
            if (off.size() == 3) {
                box.offset_x = off[0];
                box.offset_y = off[1];
                box.offset_z = off[2];
            }
            box.yaw_deg = box_json.value("yaw", 0.0);
            zone.boxes.push_back(box);
        }
        zone.actor = entry.value("actor", std::string{});
        if (const auto activation = entry.find("delayed_tracking_activation_fx"); activation != entry.end())
            zone.delayed_tracking_activation_fx = std::stoull(activation->get<std::string>(), nullptr, 0);
        zone.origin = entry.value("origin", std::string{});
        zone.orientation = entry.value("orientation", std::string{});
        zone.attach = entry.value("attach", std::string{});
        zone.targeting = entry.value("targeting", std::string{});
        const auto identifier = [](const nlohmann::json& object, const char* key) -> uint64_t {
            const auto text = object.value(key, std::string{});
            return text.empty() ? 0 : std::stoull(text, nullptr, 0);
        };
        const auto read = [&](const char* key, std::vector<LingeringHit>& into) {
            for (const auto& hit : entry.value(key, nlohmann::json::array())) {
                LingeringHit applied{hit.value("hit", std::string{}),
                                     hit.value("damage", std::string{}),
                                     identifier(hit, "hit_id"), identifier(hit, "damage_id"), {}};
                for (const auto& effect : hit.value("effects", nlohmann::json::array()))
                    applied.effects.push_back({effect.value("effect", std::string{}),
                                               identifier(effect, "effect_id"),
                                               effect.value("stacks", std::string{}),
                                               effect.value("requirement", std::string{}),
                                               effect.value("duration", std::string{})});
                // The mask only when the export read it: the exporter
                // writes the three together or not at all.
                if (hit.contains("applicable_targets")) {
                    applied.whom_read = true;
                    applied.targets = hit.value("applicable_targets", uint8_t{0});
                    applied.types = hit.value("applicable_types", uint8_t{0});
                    applied.life_states = hit.value("applicable_life_states", uint8_t{0});
                }
                into.push_back(std::move(applied));
            }
        };
        // `lingering` when the export tells the record's lists apart, and
        // the old combined `hits` only when it does not.
        //
        // "Told apart" is any of the five lists being present, not just
        // the recurring one. A zone whose recurring list is *empty* --
        // a mine that only explodes when it goes out -- has no
        // `lingering` key at all, and falling back to the combined list
        // there made it fire its explosion on every tick instead of once
        // at the end.
        const bool split = entry.contains("initial") || entry.contains("lingering")
                        || entry.contains("end") || entry.contains("on_begin_overlap")
                        || entry.contains("on_end_overlap");
        read(split ? "lingering" : "hits", zone.hits);
        read("initial", zone.initial);
        read("end", zone.ending);
        read("on_begin_overlap", zone.on_enter);
        read("on_end_overlap", zone.on_leave);
        if (const auto cone = entry.find("cone"); cone != entry.end() && cone->is_object()) {
            zone.cone = LingeringZone::Cone{
                cone->value("angle", 0.0),
                cone->value("min_reach", 0.0),
                cone->value("max_reach", 0.0),
                cone->value("apex_behind", 0.0),
            };
        }
        if (const auto first_hit = entry.find("first_hit"); first_hit != entry.end() && first_hit->is_object()) {
            zone.first_hit = LingeringZone::FirstHit{
                first_hit->value("row", std::string{}),
                first_hit->value("stat", std::string{}),
                first_hit->value("hit", std::string{}),
                first_hit->value("magnitude", std::string{}),
            };
        }
        zone.last_tick_only = entry.value("last_tick_only", false);
        catalog.zones_[zone.name] = std::move(zone);
    }
    for (const auto& entry : document.value("spawned_by", nlohmann::json::array())) {
        const auto hit = entry.value("hit", std::string{});
        if (hit.empty()) continue;
        for (const auto& named : entry.value("zones", nlohmann::json::array()))
            catalog.by_hit_[hit].push_back(named.get<std::string>());
    }
    for (const auto& entry : document.value("abilities", nlohmann::json::array())) {
        const auto ability = entry.value("ability", std::string{});
        if (ability.empty()) continue;
        for (const auto& named : entry.value("zones", nlohmann::json::array()))
            catalog.by_ability_[ability].push_back(named.get<std::string>());
    }
    return catalog;
}

std::vector<const LingeringZone*> LingeringZoneCatalog::spawned_by(std::string_view hit) const {
    std::vector<const LingeringZone*> out;
    const auto it = by_hit_.find(std::string(hit));
    if (it == by_hit_.end()) return out;
    for (const auto& name : it->second)
        if (const auto* zone = find(name); zone && zone->placeable()) out.push_back(zone);
    return out;
}

std::vector<const LingeringZone*> LingeringZoneCatalog::left_by(std::string_view ability) const {
    std::vector<const LingeringZone*> out;
    const auto it = by_ability_.find(std::string(ability));
    if (it == by_ability_.end()) return out;
    for (const auto& name : it->second)
        if (const auto* zone = find(name); zone && zone->placeable()) out.push_back(zone);
    return out;
}

size_t LingeringZoneCatalog::complete() const {
    return static_cast<size_t>(std::count_if(zones_.begin(), zones_.end(),
        [](const auto& entry) { return entry.second.placeable(); }));
}

}  // namespace aoc::abilities
