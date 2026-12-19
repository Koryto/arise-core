// design/boats.json (world/boats/boat_catalog.h, docs/boats.md 3).
#include "world/boats/boat_catalog.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace aoc::world::boats {
namespace {

using nlohmann::json;

uint64_t hex_id(const json& value, const char* what) {
    if (value.is_number_unsigned()) return value.get<uint64_t>();
    if (!value.is_string()) throw std::runtime_error(std::string(what) + " is a \"0x...\" id");
    const auto text = value.get<std::string>();
    if (text.empty()) throw std::runtime_error(std::string(what) + " is empty");
    size_t used = 0;
    const auto parsed = std::stoull(text, &used, 16);
    if (used != text.size()) throw std::runtime_error(std::string(what) + " is not a hex id: " + text);
    return parsed;
}
uint64_t hex_or_zero(const json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return 0;
    return hex_id(*it, key);
}
double number(const json& value, const char* what) {
    if (value.is_number()) return value.get<double>();
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const double parsed = std::stod(text, &used);
        if (used != text.size()) throw std::runtime_error(std::string(what) + " is not a number: " + text);
        return parsed;
    }
    throw std::runtime_error(std::string(what) + " is a number");
}
double number_or(const json& object, const char* key, double fallback) {
    const auto it = object.find(key);
    if (it == object.end() || it->is_null()) return fallback;
    return number(*it, key);
}
std::string text_or(const json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    return it->get<std::string>();
}
std::array<double, 3> vector3(const json& value, const char* what) {
    if (!value.is_array() || value.size() != 3) throw std::runtime_error(std::string(what) + " is [x, y, z]");
    return {number(value[0], what), number(value[1], what), number(value[2], what)};
}
std::vector<uint64_t> id_list(const json& object, const char* key) {
    std::vector<uint64_t> out;
    if (const auto it = object.find(key); it != object.end() && it->is_array())
        for (const auto& each : *it) out.push_back(hex_id(each, key));
    return out;
}
std::vector<std::pair<int32_t, uint64_t>> bar(const json& object) {
    std::vector<std::pair<int32_t, uint64_t>> out;
    if (const auto it = object.find("vehicle_bar"); it != object.end() && it->is_array())
        for (const auto& slot : *it) {
            if (!slot.is_array() || slot.size() != 2) throw std::runtime_error("vehicle_bar entries are [slot, ability]");
            out.emplace_back(slot[0].get<int32_t>(), hex_id(slot[1], "vehicle_bar ability"));
        }
    return out;
}
std::vector<std::pair<std::string, uint64_t>> exports_of(const json& object) {
    std::vector<std::pair<std::string, uint64_t>> out;
    if (const auto it = object.find("exports"); it != object.end() && it->is_array())
        for (const auto& entry : *it) {
            if (!entry.is_array() || entry.size() != 2) throw std::runtime_error("exports entries are [name, offset]");
            out.emplace_back(entry[0].get<std::string>(), entry[1].get<uint64_t>());
        }
    return out;
}
std::map<std::string, double> stats_of(const json& object) {
    std::map<std::string, double> out;
    if (const auto it = object.find("stats"); it != object.end() && it->is_object())
        for (const auto& [name, value] : it->items()) out[name] = number(value, name.c_str());
    return out;
}
std::optional<BoatRider> rider_of(const json& object) {
    const auto it = object.find("rider");
    if (it == object.end() || !it->is_object()) return std::nullopt;
    BoatRider rider;
    rider.interaction_definition = hex_or_zero(*it, "interaction_definition");
    rider.socket = text_or(*it, "socket");
    rider.detach_socket = text_or(*it, "detach_socket");
    rider.rotation_leaf = static_cast<uint32_t>(number_or(*it, "rotation_leaf", 0));
    rider.rotation_yaw = number_or(*it, "rotation_yaw", 0);
    if (const auto off = it->find("dismount_offset_cm"); off != it->end() && !off->is_null())
        rider.dismount_offset_cm = vector3(*off, "dismount_offset_cm");
    rider.animation_class = text_or(*it, "animation_class");
    return rider;
}
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
double distance(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    const double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

constexpr std::pair<std::string_view, uint8_t> kShipSlots[] = {
    {"CargoHold", 53}, {"Ballista", 54}, {"Hull", 55}, {"Helm", 56}, {"Radar", 57}, {"Rudder", 58}, {"Sail", 59},
    {"Mast", 60}, {"FigureHead", 61}, {"Auxiliary_1", 62}, {"Auxiliary_2", 63}, {"Auxiliary_3", 64},
    {"Auxiliary_4", 65}, {"Auxiliary_5", 66}, {"Auxiliary_6", 67}, {"Auxiliary_7", 68}, {"Auxiliary_8", 69},
    {"Harpoon", 36}, {"BoatCosmetic", 81}};

}  // namespace

std::optional<uint8_t> equip_slot_named(std::string_view name) {
    for (const auto& [slot_name, value] : kShipSlots)
        if (slot_name == name) return value;
    return std::nullopt;
}

std::string_view equip_slot_name(uint8_t slot) {
    for (const auto& [slot_name, value] : kShipSlots)
        if (value == slot) return slot_name;
    return "an unnamed slot";
}

bool Vessel::has_slot(uint8_t slot) const { return std::find(slots.begin(), slots.end(), slot) != slots.end(); }

bool Harbor::takes_boats() const { return std::find(accepts.begin(), accepts.end(), "Boat") != accepts.end(); }

uint64_t BoatIds::stat(std::string_view name) const {
    const auto it = stats.find(std::string(name));
    return it == stats.end() ? 0 : it->second;
}

BoatCatalog BoatCatalog::from_json(const json& document) {
    if (!document.is_object()) throw std::runtime_error("design/boats.json is a JSON object");
    BoatCatalog catalog;
    // The ids.
    if (const auto it = document.find("abilities"); it != document.end()) {
        const auto& a = *it;
        catalog.ids_.deploy_vehicle = hex_or_zero(a, "deploy_vehicle");
        catalog.ids_.desummon_vehicle = hex_or_zero(a, "desummon_vehicle");
        catalog.ids_.dock = hex_or_zero(a, "dock");
        catalog.ids_.drop_anchor = hex_or_zero(a, "drop_anchor");
        catalog.ids_.raise_anchor = hex_or_zero(a, "raise_anchor");
        catalog.ids_.turn_in = hex_or_zero(a, "turn_in");
        catalog.ids_.recovery = hex_or_zero(a, "recovery");
        catalog.ids_.dismount_grounded = hex_or_zero(a, "dismount_grounded");
    }
    if (const auto it = document.find("cast_seconds"); it != document.end()) {
        catalog.ids_.deploy_cast_seconds = number_or(*it, "deploy_vehicle", 3.0);
        catalog.ids_.desummon_cast_seconds = number_or(*it, "desummon_vehicle", 3.0);
    }
    if (const auto it = document.find("effects"); it != document.end())
        catalog.ids_.anchored_effect = hex_or_zero(*it, "anchored");
    if (const auto it = document.find("action_responses"); it != document.end()) {
        catalog.ids_.harbor_master_window = hex_or_zero(*it, "harbor_master_window");
        catalog.ids_.reset_ships = hex_or_zero(*it, "reset_ships");
        catalog.ids_.dock_response = hex_or_zero(*it, "dock");
        catalog.ids_.turn_in_response = hex_or_zero(*it, "turn_in");
        catalog.ids_.recovery_response = hex_or_zero(*it, "recovery");
    }
    if (const auto it = document.find("stats"); it != document.end() && it->is_object())
        for (const auto& [name, value] : it->items()) catalog.ids_.stats[name] = hex_id(value, name.c_str());

    // The vessels.
    if (const auto it = document.find("vessels"); it != document.end() && it->is_array())
        for (const auto& v : *it) {
            Vessel vessel;
            vessel.template_id = hex_id(v.at("template_id"), "template_id");
            vessel.name = text_or(v, "name");
            vessel.display_name = text_or(v, "display_name");
            vessel.class_path = text_or(v, "class_path");
            vessel.deed_item_id = hex_or_zero(v, "deed_item_id");
            vessel.deployable_id = hex_or_zero(v, "deployable_id");
            vessel.deployable_class_path = text_or(v, "deployable_class_path");
            vessel.recovery_deployable_id = hex_or_zero(v, "recovery_deployable_id");
            if (const auto p = v.find("purchase"); p != v.end() && p->is_object()) {
                vessel.purchase.value_record = hex_or_zero(*p, "value_record");
                vessel.purchase.hull_item_id = hex_or_zero(*p, "hull_item_id");
                vessel.purchase.hull_count = static_cast<uint32_t>(number_or(*p, "hull_count", 1));
                vessel.purchase.copper = static_cast<uint64_t>(number_or(*p, "copper", 0));
            }
            vessel.launch_fee_copper = static_cast<uint64_t>(number_or(v, "launch_fee_copper", 0));
            if (const auto s = v.find("slots"); s != v.end() && s->is_array())
                for (const auto& slot : *s) vessel.slots.push_back(static_cast<uint8_t>(slot.at("value").get<int>()));
            if (const auto b = v.find("blocked_component_tags"); b != v.end() && b->is_array())
                for (const auto& tag : *b) vessel.blocked_component_tags.push_back(tag.get<std::string>());
            if (const auto b = v.find("base_components"); b != v.end() && b->is_array())
                for (const auto& part : *b)
                    vessel.base_components.push_back({hex_id(part.at("item_id"), "base component"),
                                                      text_or(part, "name"),
                                                      static_cast<uint8_t>(part.at("slot_value").get<int>())});
            vessel.stats = stats_of(v);
            vessel.fade_start_ms = static_cast<uint32_t>(number_or(v, "fade_start_ms", 0));
            vessel.fade_ms = static_cast<uint32_t>(number_or(v, "fade_ms", 0));
            vessel.wreck_ms = static_cast<uint32_t>(number_or(v, "wreck_ms", 0));
            vessel.seen_in_retail = v.value("seen_in_retail", false);
            vessel.records_to_load = id_list(v, "records_to_load");
            vessel.vehicle_bar = bar(v);
            vessel.spawn_delay_ms = static_cast<uint32_t>(number_or(v, "spawn_delay_ms", 10000));
            vessel.spawn_z_offset_cm = number_or(v, "spawn_z_offset_cm", 96);
            vessel.rider = rider_of(v);
            vessel.ride_input_state = text_or(v, "ride_input_state");
            vessel.has_climb_splines = v.value("has_climb_splines", false);
            vessel.water_shape_half_height_cm = number_or(v, "water_shape_half_height_cm", 0);
            vessel.max_docking_depth_cm = number_or(v, "max_docking_depth_cm", 0);
            if (const auto a = v.find("attachments"); a != v.end() && a->is_array())
                for (const auto& each : *a) {
                    BoatAttachment attachment;
                    const auto kind = text_or(each, "kind");
                    if (kind == "fish_tank") attachment.kind = BoatAttachment::Kind::FishTank;
                    else if (kind == "radar") attachment.kind = BoatAttachment::Kind::Radar;
                    else if (kind == "potion_launcher") attachment.kind = BoatAttachment::Kind::PotionLauncher;
                    else throw std::runtime_error("an attachment is a fish_tank, a radar or a potion_launcher, not " + kind);
                    const auto slot = equip_slot_named(text_or(each, "slot"));
                    if (!slot) throw std::runtime_error("an attachment names no ship slot");
                    attachment.slot = *slot;
                    attachment.class_path = text_or(each, "class_path");
                    attachment.socket = text_or(each, "socket");
                    attachment.offset_cm = vector3(each.at("offset_cm"), "offset_cm");
                    attachment.yaw = number_or(each, "yaw", 0);
                    if (const auto off = each.find("dismount_offset_cm"); off != each.end() && !off->is_null())
                        attachment.dismount_offset_cm = vector3(*off, "dismount_offset_cm");
                    attachment.dismount_yaw = number_or(each, "dismount_yaw", 0.0);
                    vessel.attachments.push_back(std::move(attachment));
                }
            vessel.exports = exports_of(v);
            vessel.source = text_or(v, "source");
            if (!vessel.template_id || vessel.class_path.empty())
                throw std::runtime_error("a vessel needs its template id and class path");
            catalog.vessels_.push_back(std::move(vessel));
        }

    // The Rowboat.
    if (const auto it = document.find("rowboat"); it != document.end() && it->is_object()) {
        const auto& r = *it;
        Rowboat rowboat;
        rowboat.item_id = hex_id(r.at("item_id"), "rowboat item_id");
        rowboat.name = text_or(r, "name");
        rowboat.display_name = text_or(r, "display_name");
        if (const auto a = r.find("activation"); a != r.end() && a->is_object()) {
            rowboat.activation_id = hex_or_zero(*a, "id");
            rowboat.disabled_in_combat = a->value("disabled_in_combat", true);
        }
        rowboat.deploy_ability = hex_or_zero(r, "deploy_ability");
        rowboat.desummon_ability = hex_or_zero(r, "desummon_ability");
        rowboat.deployable_id = hex_or_zero(r, "deployable_id");
        rowboat.deployable_class_path = text_or(r, "deployable_class_path");
        rowboat.lifespan_s = number_or(r, "lifespan_s", 120);
        rowboat.required_water_depth_cm = number_or(r, "required_water_depth_cm", 0);
        rowboat.class_path = text_or(r, "class_path");
        rowboat.stats = stats_of(r);
        if (const auto d = r.find("durability_by_rarity"); d != r.end() && d->is_array())
            for (const auto& each : *d) rowboat.durability_by_rarity.push_back(number(each, "durability_by_rarity"));
        rowboat.durability_loss_per_use = number_or(r, "durability_loss_per_use", 1);
        rowboat.repairable = r.value("repairable", false);
        rowboat.records_to_load = id_list(r, "records_to_load");
        rowboat.vehicle_bar = bar(r);
        rowboat.spawn_delay_ms = static_cast<uint32_t>(number_or(r, "spawn_delay_ms", 470));
        rowboat.spawn_z_offset_cm = number_or(r, "spawn_z_offset_cm", 96);
        if (const auto s = r.find("scale"); s != r.end()) rowboat.scale = vector3(*s, "scale");
        rowboat.rider = rider_of(r);
        rowboat.ride_input_state = text_or(r, "ride_input_state");
        rowboat.exports = exports_of(r);
        if (!rowboat.item_id || rowboat.class_path.empty())
            throw std::runtime_error("the Rowboat needs its item id and class path");
        catalog.rowboat_ = std::move(rowboat);
    }

    // The deployables.
    if (const auto it = document.find("deployables"); it != document.end() && it->is_array())
        for (const auto& d : *it) {
            Deployable deployable;
            deployable.id = hex_id(d.at("id"), "deployable id");
            deployable.name = text_or(d, "name");
            deployable.class_path = text_or(d, "class_path");
            deployable.type = text_or(d, "type");
            deployable.restriction = text_or(d, "restriction");
            deployable.radius_cm = number_or(d, "radius_cm", 0);
            deployable.water_depth_cm = number_or(d, "water_depth_cm", 0);
            deployable.lifespan_s = number_or(d, "lifespan", 0);
            if (const auto c = d.find("cylinder"); c != d.end() && c->is_array() && c->size() == 2)
                deployable.cylinder = {(*c)[0].get<int32_t>(), (*c)[1].get<int32_t>()};
            deployable.rotation_steps = static_cast<int32_t>(number_or(d, "rotation_steps", 0));
            deployable.distance_offset_cm = number_or(d, "distance_offset_cm", 0);
            catalog.deployables_.push_back(std::move(deployable));
        }

    // The harbours.
    if (const auto it = document.find("harbors"); it != document.end() && it->is_array())
        for (const auto& h : *it) {
            Harbor harbor;
            harbor.node = text_or(h, "node");
            harbor.node_id = hex_id(h.at("node_id"), "harbor node_id");
            harbor.display = text_or(h, "display");
            harbor.center_cm = vector3(h.at("center_cm"), "center_cm");
            if (const auto m = h.find("harbor_master_cm"); m != h.end() && !m->is_null())
                harbor.harbor_master_cm = vector3(*m, "harbor_master_cm");
            harbor.layout = text_or(h, "layout");
            harbor.turn_in_radius_cm = number_or(h, "turn_in_radius_cm", 30000);
            if (const auto a = h.find("accepts"); a != h.end() && a->is_array())
                for (const auto& kind : *a) harbor.accepts.push_back(kind.get<std::string>());
            catalog.harbors_.push_back(std::move(harbor));
        }

    // The parts and the fish tanks.
    if (const auto it = document.find("ship_parts"); it != document.end() && it->is_array())
        for (const auto& p : *it) {
            ShipPart part;
            part.item_id = hex_id(p.at("item_id"), "ship part item_id");
            part.name = text_or(p, "name");
            part.display_name = text_or(p, "display_name");
            const auto slot = p.find("slot_value");
            if (slot != p.end() && slot->is_number()) part.slot = static_cast<uint8_t>(slot->get<int>());
            else if (const auto named = equip_slot_named(text_or(p, "slot"))) part.slot = *named;
            if (const auto s = p.find("stats"); s != p.end() && s->is_object())
                for (const auto& [name, range] : s->items())
                    if (range.is_array() && range.size() == 2)
                        part.stats[name] = {number(range[0], name.c_str()), number(range[1], name.c_str())};
            part.component = text_or(p, "component");
            catalog.parts_.push_back(std::move(part));
        }
    if (const auto it = document.find("fish_tanks"); it != document.end() && it->is_array())
        for (const auto& t : *it)
            catalog.fish_tanks_.push_back({hex_id(t.at("id"), "fish tank id"), text_or(t, "name"),
                                           static_cast<uint32_t>(number_or(t, "max_fish", 0)),
                                           static_cast<uint32_t>(number_or(t, "allowed_sizes_mask", 0)),
                                           text_or(t, "class_path")});
    catalog.recovery_range_cm_ = number_or(document, "vehicle_recovery_range_cm", 2000);
    return catalog;
}

BoatCatalog BoatCatalog::load(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return {};
    json document;
    try {
        document = json::parse(in);
    } catch (const std::exception& ex) {
        throw std::runtime_error(path.string() + " is not JSON: " + ex.what());
    }
    return from_json(document);
}

const Vessel* BoatCatalog::vessel(uint64_t template_id) const {
    for (const auto& each : vessels_)
        if (each.template_id == template_id) return &each;
    return nullptr;
}

const Vessel* BoatCatalog::vessel_by_class(std::string_view class_path) const {
    if (class_path.empty()) return nullptr;
    for (const auto& each : vessels_)
        if (each.class_path == class_path) return &each;
    return nullptr;
}

const Vessel* BoatCatalog::vessel_by_deed(uint64_t item_id) const {
    if (!item_id) return nullptr;
    for (const auto& each : vessels_)
        if (each.deed_item_id == item_id) return &each;
    return nullptr;
}

const Vessel* BoatCatalog::vessel_named(std::string_view name) const {
    const auto wanted = lower(name);
    for (const auto& each : vessels_)
        if (lower(each.name) == wanted || lower(each.display_name) == wanted) return &each;
    return nullptr;
}

const Deployable* BoatCatalog::deployable(uint64_t id) const {
    for (const auto& each : deployables_)
        if (each.id == id) return &each;
    return nullptr;
}

const Harbor* BoatCatalog::harbor(uint64_t node_id) const {
    for (const auto& each : harbors_)
        if (each.node_id == node_id) return &each;
    return nullptr;
}

const Harbor* BoatCatalog::harbor_named(std::string_view word) const {
    const auto wanted = lower(word);
    if (wanted.empty()) return nullptr;
    for (const auto& each : harbors_)
        if (lower(each.display).find(wanted) != std::string::npos || lower(each.node).find(wanted) != std::string::npos)
            return &each;
    return nullptr;
}

const Harbor* BoatCatalog::harbor_near(const std::array<double, 3>& at, double slack_cm) const {
    const Harbor* best = nullptr;
    double best_distance = std::numeric_limits<double>::max();
    for (const auto& each : harbors_) {
        if (!each.takes_boats()) continue;
        // Ground distance: a harbour's center is its node's, and the water
        // around it is a few metres lower than the quay.
        const double dx = at[0] - each.center_cm[0], dy = at[1] - each.center_cm[1];
        const double d = std::sqrt(dx * dx + dy * dy);
        if (d <= each.turn_in_radius_cm + slack_cm && d < best_distance) {
            best = &each;
            best_distance = d;
        }
    }
    return best;
}

const Harbor* BoatCatalog::harbor_of_master(const std::array<double, 3>& at, double reach_cm) const {
    for (const auto& each : harbors_)
        if (each.harbor_master_cm && distance(*each.harbor_master_cm, at) <= reach_cm) return &each;
    return nullptr;
}

const ShipPart* BoatCatalog::part(uint64_t item_id) const {
    for (const auto& each : parts_)
        if (each.item_id == item_id) return &each;
    return nullptr;
}

const FishTank* BoatCatalog::fish_tank_of_part(uint64_t item_id) const {
    const auto* found = part(item_id);
    if (!found || found->component.empty()) return nullptr;
    const auto name = found->component.substr(0, found->component.find(':'));
    for (const auto& tank : fish_tanks_)
        if (tank.name == name) return &tank;
    return nullptr;
}

bool BoatCatalog::is_potion_launcher_part(uint64_t item_id) const {
    const auto* found = part(item_id);
    if (!found || found->component.empty()) return false;
    const auto name = found->component.substr(0, found->component.find(':'));
    return name.rfind("Naval_Auxiliary_PotionLauncher", 0) == 0;
}

std::string BoatCatalog::summary() const {
    std::string vessels;
    for (const auto& each : vessels_) vessels += (vessels.empty() ? "" : ", ") + each.name;
    size_t boat_harbours = 0;
    for (const auto& each : harbors_) boat_harbours += each.takes_boats();
    return std::to_string(vessels_.size()) + " vessel(s) (" + vessels + "), " + (rowboat_ ? "the Rowboat, " : "no Rowboat, ") +
           std::to_string(boat_harbours) + " boat harbour(s), " + std::to_string(parts_.size()) + " ship part(s), " +
           std::to_string(fish_tanks_.size()) + " fish tank record(s)";
}

}  // namespace aoc::world::boats
