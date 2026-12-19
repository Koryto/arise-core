#include "features/dynamic_events/data/world_event_sets.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace aoc::dynamic_events {

using Json = nlohmann::json;

namespace {

Vec3 vec3(const Json& value) {
    if (!value.is_array() || value.size() != 3) throw std::runtime_error("not a point: " + value.dump());
    return {value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
}

std::string text_of(const Json& row, const char* key) {
    const auto it = row.find(key);
    if (it == row.end() || it->is_null()) return {};
    return it->get<std::string>();
}

uint64_t id_of(const Json& row, const char* key) {
    const auto it = row.find(key);
    if (it == row.end() || it->is_null()) return 0;
    return record_id(*it);
}

std::vector<std::string> strings(const Json& row, const char* key) {
    std::vector<std::string> out;
    for (const auto& s : row.value(key, Json::array())) out.push_back(s.get<std::string>());
    return out;
}

EventRespawn::Rule rule_of(const std::string& name) {
    if (name == "Refill") return EventRespawn::Rule::Refill;
    if (name == "AllDead") return EventRespawn::Rule::AllDead;
    if (name == "NoRespawn") return EventRespawn::Rule::NoRespawn;
    throw std::runtime_error("unknown respawn rule " + name);
}

Json read_document(const std::filesystem::path& populations_dir) {
    const auto path = populations_dir / WorldEventSets::kFile;
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    auto document = Json::parse(file);
    if (document.value("schema_version", 0) != 1) throw std::runtime_error(path.string() + ": schema_version is not 1");
    return document;
}

}  // namespace

bool EventInteract::opens_reward_container() const {
    return std::any_of(responses.begin(), responses.end(),
                       [](const Response& r) { return r.type == "OpenRewardContainer"; });
}

const EventInteract* EventSetEntry::reward_container() const {
    for (const auto& i : interact)
        if (i.opens_reward_container()) return &i;
    return nullptr;
}

bool EventSetEntry::blood_hoard() const {
    return !interact.empty() && !classes.empty() &&
           std::all_of(classes.begin(), classes.end(),
                       [](const EventSetClass& c) { return c.class_name == kBloodHoardChestClass; });
}

const EventInteract* EventSetEntry::object_interact() const {
    if (const auto* chest = reward_container()) return chest;
    return blood_hoard() ? &interact.front() : nullptr;
}

std::string EventFilter::text() const {
    if (zones.empty()) return name + " (no zone)";
    std::string out;
    for (const auto& z : zones)
        out += (out.empty() ? "" : ", ") + (z.display.empty() ? z.name : z.display) + (z.verra ? "" : ", not on Verra");
    return name + " (zone" + (zones.size() == 1 ? " " : "s ") + out + ")";
}

const EventSetEntry* EventSet::entry(uint32_t key) const {
    for (const auto& e : entries)
        if (e.key == key) return &e;
    return nullptr;
}

std::optional<WorldEventSets> WorldEventSets::load(const std::filesystem::path& populations_dir, std::string_view event) {
    const auto document = read_document(populations_dir);
    const auto& events = document.at("events");
    for (const auto& [name, row] : events.items())
        if (same_name(name, event)) return from_json(name, row);
    return std::nullopt;
}

std::map<std::string, WorldEventSets, CaseLess> WorldEventSets::load_many(const std::filesystem::path& populations_dir,
                                                                           const std::vector<std::string>& events) {
    std::map<std::string, WorldEventSets, CaseLess> out;
    if (events.empty()) return out;
    const auto document = read_document(populations_dir);
    for (const auto& [name, row] : document.at("events").items())
        for (const auto& wanted : events)
            if (same_name(name, wanted)) {
                out.emplace(name, from_json(name, row));
                break;
            }
    return out;
}

WorldEventSets WorldEventSets::from_json(std::string_view event, const Json& row) {
    WorldEventSets out;
    out.event_ = std::string(event);
    out.quest_ = id_of(row, "quest");
    // Named copies: a loop over value(...).items() walks a temporary already destroyed.
    const auto sets = row.value("sets", Json::object());
    for (const auto& [key, s] : sets.items()) {
        EventSet set;
        set.id = record_id_text(key);
        set.name = text_of(s, "name");
        set.tags = strings(s, "tags");
        set.filter = id_of(s, "filter");
        for (const auto& e : s.value("entries", Json::array())) {
            EventSetEntry entry;
            entry.key = e.at("key").get<uint32_t>();
            entry.instance = id_of(e, "instance");
            entry.filter = id_of(e, "filter");
            entry.instance_name = text_of(e, "instance_name");
            entry.snapping = text_of(e, "snapping");
            const auto level = e.value("level", Json::array({1, 1}));
            entry.level_min = level.at(0).get<int32_t>();
            entry.level_max = level.at(1).get<int32_t>();
            if (entry.level_max < entry.level_min) std::swap(entry.level_min, entry.level_max);
            const auto& respawn = e.at("respawn");
            entry.respawn.rule = rule_of(respawn.at("rule").get<std::string>());
            entry.respawn.s = respawn.value("s", 0.0);
            entry.respawn.variance_s = respawn.value("variance_s", 0.0);
            for (const auto& a : e.value("alignments", Json::array())) entry.alignments.push_back(record_id(a));
            entry.alignments_without_guids = e.value("alignments_without_guids", false);
            if (const auto it = e.find("aggro_radius_cm"); it != e.end() && it->is_number())
                entry.aggro_radius_cm = it->get<double>();
            entry.tags = strings(e, "tags");
            entry.map_registration = id_of(e, "map_registration");
            for (const auto& i : e.value("interact", Json::array())) {
                EventInteract interact;
                interact.component_def = id_of(i, "component_def");
                interact.interaction = id_of(i, "interaction");
                const auto number = [&i](const char* key) {
                    const auto it = i.find(key);
                    return it != i.end() && it->is_number() ? it->get<double>() : 0.0;
                };
                interact.radius_cm = number("radius_cm");
                interact.tolerance_cm = number("tolerance_cm");
                interact.channel_s = number("channel_s");
                interact.busy_s = number("busy_s");
                if (const auto it = i.find("single_use"); it != i.end() && it->is_boolean())
                    interact.single_use = it->get<bool>();
                for (const auto& r : i.value("responses", Json::array())) {
                    EventInteract::Response response;
                    response.type = text_of(r, "type");
                    if (const auto it = r.find("max_reward_distance_cm"); it != r.end() && it->is_number())
                        response.max_reward_distance_cm = it->get<double>();
                    interact.responses.push_back(std::move(response));
                }
                entry.interact.push_back(std::move(interact));
            }
            for (const auto& c : e.value("classes", Json::array())) {
                EventSetClass choice;
                choice.class_name = text_of(c, "class");
                choice.class_path = text_of(c, "class_path");
                choice.asset_name = text_of(c, "asset_name");
                choice.asset = id_of(c, "asset");
                choice.asset_set = id_of(c, "asset_set");
                choice.weight = c.value("weight", 1u);
                choice.rare = c.value("rare", false);
                choice.blueprint = c.value("blueprint", false);
                choice.tags = strings(c, "tags");
                const auto names = strings(c, "display_names");
                if (!names.empty()) choice.display_name = names.front();
                entry.classes.push_back(std::move(choice));
            }
            set.entries.push_back(std::move(entry));
        }
        out.sets_.emplace(set.id, std::move(set));
    }
    for (const auto& p : row.value("placements", Json::array())) {
        EventSetPlacement placement;
        placement.quest = id_of(p, "quest");
        placement.objective = id_of(p, "objective");
        placement.list = text_of(p, "list");
        placement.action = p.value("action", 0);
        placement.spawn = p.value("spawn", 0);
        placement.set = id_of(p, "set");
        placement.slot = text_of(p, "slot");
        placement.location = id_of(p, "location");
        if (const auto it = p.find("anchor"); it != p.end() && it->is_object()) {
            placement.anchor_kind = text_of(*it, "kind");
            placement.note = text_of(*it, "note");
            placement.approximation = text_of(*it, "approximation");
            if (it->contains("at_cm")) placement.anchor_at = vec3(it->at("at_cm"));
            placement.anchor_group = id_of(*it, "group");
            placement.anchor_socket = id_of(*it, "socket");
            placement.anchor_parent = text_of(*it, "parent");
        }
        for (const auto& e : p.value("entries", Json::array()))
            placement.entries.push_back({e.at("key").get<uint32_t>(), vec3(e.at("at_cm")), e.value("yaw", 0.0),
                                         text_of(e, "approximation"), text_of(e, "note")});
        out.placements_.push_back(std::move(placement));
    }
    const auto kills = row.value("kills", Json::object());
    for (const auto& [key, k] : kills.items()) {
        EventKillPool pool;
        pool.by = text_of(k, "by");
        pool.approximation = text_of(k, "approximation");
        pool.note = text_of(k, "note");
        for (const auto& e : k.value("pool", Json::array()))
            pool.pool.insert({id_of(e, "set"), e.at("key").get<uint32_t>()});
        out.kills_.emplace(record_id_text(key), std::move(pool));
    }
    const auto filters = row.value("filters", Json::object());
    for (const auto& [key, f] : filters.items()) {
        EventFilter filter;
        filter.id = record_id_text(key);
        filter.name = text_of(f, "name");
        for (const auto& z : f.value("zones", Json::array())) {
            EventFilter::Zone zone;
            zone.id = id_of(z, "zone");
            zone.name = text_of(z, "name");
            zone.display = text_of(z, "display");
            zone.verra = z.value("verra", false);
            filter.zones.push_back(std::move(zone));
        }
        for (const auto& p : f.value("places", Json::array())) filter.places.insert(record_id(p));
        filter.unread = strings(f, "unread");
        out.filters_.emplace(filter.id, std::move(filter));
    }
    // Harbinger H1: the Master's Exterior groups, each set placement as the book takes an ActivateSpawns entry's.
    const auto exterior = row.value("exterior", Json::object());
    for (const auto& [region, x] : exterior.items()) {
        EventExterior ext;
        ext.region = region;
        ext.group = id_of(x, "group");
        ext.group_name = text_of(x, "group_name");
        int index = 0;
        for (const auto& p : x.value("placements", Json::array())) {
            EventSetPlacement placement;
            placement.quest = out.quest_;
            placement.list = "exterior " + region;
            placement.action = index++;
            placement.spawn = p.value("key", 0);
            placement.set = id_of(p, "set");
            placement.anchor_kind = "exterior_group";
            placement.anchor_group = ext.group;
            if (p.contains("at_cm")) placement.anchor_at = vec3(p.at("at_cm"));
            for (const auto& e : p.value("entries", Json::array()))
                placement.entries.push_back({e.at("key").get<uint32_t>(), vec3(e.at("at_cm")), e.value("yaw", 0.0)});
            ext.placements.push_back(std::move(placement));
        }
        out.exteriors_.emplace(region, std::move(ext));
    }
    return out;
}

size_t EventExterior::entries() const {
    size_t n = 0;
    for (const auto& p : placements) n += p.entries.size();
    return n;
}

const EventExterior* WorldEventSets::exterior(std::string_view region) const {
    const auto it = exteriors_.find(std::string(region));
    return it == exteriors_.end() ? nullptr : &it->second;
}

const EventSet* WorldEventSets::set(uint64_t id) const {
    const auto it = sets_.find(id);
    return it == sets_.end() ? nullptr : &it->second;
}

const EventSetPlacement* WorldEventSets::placement(uint64_t quest, uint64_t objective, std::string_view list, int action,
                                                   int spawn, std::string_view slot) const {
    for (const auto& p : placements_)
        if (p.quest == quest && p.objective == objective && p.list == list && p.action == action && p.spawn == spawn &&
            p.slot == slot)
            return &p;
    return nullptr;
}

const EventKillPool* WorldEventSets::kills(uint64_t objective) const {
    const auto it = kills_.find(objective);
    return it == kills_.end() ? nullptr : &it->second;
}

const EventFilter* WorldEventSets::filter(uint64_t id) const {
    const auto it = filters_.find(id);
    return it == filters_.end() ? nullptr : &it->second;
}

bool WorldEventSets::admits(uint64_t filter_id, uint64_t place) const {
    if (!filter_id) return true;
    const auto* f = filter(filter_id);
    return !f || f->admits(place);
}

std::shared_ptr<const WorldEventSets> WorldEventSetsCache::get(std::string_view event, std::string* error) {
    if (const auto it = loaded_.find(event); it != loaded_.end()) return it->second;
    try {
        ++reads_;
        auto sets = WorldEventSets::load(dir_, event);
        if (!sets) {
            if (error) *error = std::string(WorldEventSets::kFile) + " holds no event " + std::string(event);
            return nullptr;
        }
        auto shared = std::make_shared<const WorldEventSets>(std::move(*sets));
        loaded_.emplace(std::string(event), shared);
        return shared;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return nullptr;
    }
}

void WorldEventSetsCache::preload(const std::vector<std::string>& events, std::string* error) {
    std::vector<std::string> wanted;
    for (const auto& event : events)
        if (!loaded_.count(event)) wanted.push_back(event);
    if (wanted.empty()) return;
    try {
        ++reads_;
        for (auto& [name, sets] : WorldEventSets::load_many(dir_, wanted))
            loaded_.emplace(name, std::make_shared<const WorldEventSets>(std::move(sets)));
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
}

void WorldEventSetsCache::put(std::shared_ptr<const WorldEventSets> sets) {
    if (sets) loaded_[sets->event()] = std::move(sets);
}

}  // namespace aoc::dynamic_events
