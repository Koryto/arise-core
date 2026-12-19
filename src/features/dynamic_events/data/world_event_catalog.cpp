#include "features/dynamic_events/data/world_event_catalog.h"

#include "features/dynamic_events/data/event_schedule.h"
#include "features/dynamic_events/harbinger/harbinger_rules.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <set>
#include <stdexcept>

namespace aoc::dynamic_events {

using Json = nlohmann::json;

namespace {

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

std::string_view clean_event_title_override(std::string_view name) {
    static const std::pair<std::string_view, std::string_view> kOverrides[] = {
        {"zLegacy_ANV_Starter_Area_HammerRest_Event_ClayChamber", "Chamber of Guardians"},
        {"zLegacy_SAN_Prismarium_BossWaveEvent", "The Prismarium"},
        {"zLegacy_TUR_PyrespireVent_BossWaveEvent", "Pyrespire Vent"},
        {"zLegacy_RVR_HWH_Kingfish_Event_01", "Hall of the Bandit King"},
        {"zLegacy_EVT_RVR_BloomwatchBridgeBlockade", "Reclaim Bloomwatch Bridge"},
        {"GBL_EVT_HAR_Persistent", "Harbinger Awakening"},
        {"EVT_GBL_RVR_Firebrand_Lockout", "Firebrand Lockout"},
        {"GBL_EVT_HAR_LockoutReset", "Harbinger Lockout Reset"},
        {"JUN_EVT_HAR_Supplemental_Controller", "Jundark Harbinger"},
        {"SAN_EVT_HAR_Supplemental_Controller", "Sandsquall Harbinger"},
        {"TUR_EVT_HAR_Supplemental_Controller", "Turquoise Sea Harbinger"},
        {"zLegacy_WAVE_MA0005A_FGG_NerimedaPost", "Nerimeda Post"},
        {"zLegacy_WAVE_MA0005A_FGG_ThornsmarchPost", "Thornsmarch Post"},
        {"zLegacy_Event_GuideExample_001", "Guide Example"},
        {"zLegacy_ProgE_Template", "Progression Event"},
        {"zLegacy_TestEvent_Simone", "Simone's Trial"},
        {"zLegacy_TestingLocaleEditor_Event", "Locale Editor"},
        {"zLegacy_WizardTestEvent", "Wizard's Trial"},
    };
    for (const auto& [key, value] : kOverrides) {
        if (key == name) return value;
    }
    return {};
}

std::string_view clean_quest_title_override(std::string_view name) {
    static const std::pair<std::string_view, std::string_view> kOverrides[] = {
        {"zLegacy_SAN_Pocket_Dungeon_GypsumOutpost_EventWaves_SAN_Pocket_Dungeon_GypsumOutpost_EventWave01_Stage",
         "Gypsum Outpost Wave 1"},
        {"zLegacy_SAN_Pocket_Dungeon_GypsumOutpost_EventWaves_SAN_Pocket_Dungeon_GypsumOutpost_EventWave02_Stage",
         "Gypsum Outpost Wave 2"},
        {"GBL_EVT_HAR_Persistent_Narthex", "Harbinger Narthex"},
    };
    for (const auto& [key, value] : kOverrides) {
        if (key == name) return value;
    }
    return {};
}

std::string humanize_identifier(std::string_view raw) {
    std::string_view s = trimmed(raw);
    for (bool stripped = true; stripped;) {
        stripped = false;
        for (std::string_view prefix : {"zLegacy_", "EVT_", "GBL_", "CSQ_", "ProgE_", "WAVE_",
                                        "ANV_", "RVR_", "SAN_", "TUR_", "JUN_", "HAR_", "NCS_"}) {
            if (s.starts_with(prefix) && s.size() > prefix.size()) {
                s.remove_prefix(prefix.size());
                stripped = true;
                break;
            }
        }
    }
    for (bool stripped = true; stripped;) {
        stripped = false;
        for (std::string_view suffix : {"_TEST", "_Test", "_Template", "_Event", "_Stage"}) {
            if (s.ends_with(suffix) && s.size() > suffix.size()) {
                s.remove_suffix(suffix.size());
                stripped = true;
                break;
            }
        }
    }
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            continue;
        }
        if (i > 0 && s[i - 1] != '_') {
            const auto prev = static_cast<unsigned char>(s[i - 1]);
            const auto cur = static_cast<unsigned char>(c);
            const bool camel = (std::islower(prev) && std::isupper(cur)) ||
                               (std::isalpha(prev) && std::isdigit(cur)) ||
                               (std::isdigit(prev) && std::isalpha(cur));
            if (camel && !out.empty() && out.back() != ' ') out.push_back(' ');
        }
        out.push_back(c);
    }
    const auto view = trimmed(out);
    return view.empty() ? std::string("World Event") : std::string(view);
}

// The success tick: a stage's title row -- the first objective that is visible, a Custom with no rule, no timer and no
// action in any list, whose text (trimmed, not empty) is the stage's title -- or 0.
uint64_t title_row(const WorldQuest& stage, const std::map<uint64_t, WorldObjective>& objectives) {
    const auto title = trimmed(stage.title);
    if (title.empty()) return 0;
    for (const auto id : stage.objectives) {
        const auto it = objectives.find(id);
        if (it == objectives.end()) continue;
        const auto& o = it->second;
        if (o.hidden || o.type != WorldObjectiveType::Custom || o.criterion || o.timeout_s > 0) continue;
        if (std::any_of(kTriggers.begin(), kTriggers.end(), [&](Trigger t) { return !o.actions[t].empty(); })) continue;
        if (trimmed(o.text) == title) return id;
    }
    return 0;
}

// What a title row's text names: lower case, trimmed, a trailing "!" off.
WorldQuest::Outcome outcome_named(std::string_view text) {
    auto word = trimmed(text);
    while (!word.empty() && word.back() == '!') word.remove_suffix(1);
    const auto w = lower(std::string(trimmed(word)));
    if (w == "success") return WorldQuest::Outcome::Success;
    if (w == "failed" || w == "fail" || w == "event failed") return WorldQuest::Outcome::Failure;
    return WorldQuest::Outcome::None;
}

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

world::DialogueCriterion criterion_of(const Json& c) {
    world::DialogueCriterion criterion;
    criterion.kind = c.at("kind").get<std::string>();
    criterion.query = text_of(c, "query");
    criterion.op = c.value("op", std::string{"GreaterThanOrEqual"});
    criterion.value = c.contains("value") ? c.at("value").get<int64_t>() : 1;
    criterion.quest = id_of(c, "quest");
    criterion.objective = id_of(c, "objective");
    criterion.expression = text_of(c, "expression");
    criterion.variable = text_of(c, "variable");
    return criterion;
}

WorldRequirement requirement_of(const Json& row) {
    WorldRequirement out;
    for (const auto& c : row.value("criteria", Json::array())) out.criteria.push_back(criterion_of(c));
    out.tokens = parse_tokens(row.value("tokens", std::string{}));
    out.description = row.value("description", std::string{});
    out.uses_not = tokens_use_not(out.tokens);
    return out;
}

WorldActionType action_type(std::string_view name) {
    static const std::pair<std::string_view, WorldActionType> kTypes[] = {
        {"ActivateObjective", WorldActionType::ActivateObjective},
        {"RevealObjective", WorldActionType::RevealObjective},
        {"WakeObjective", WorldActionType::WakeObjective},
        {"HideObjective", WorldActionType::HideObjective},
        {"SucceedObjective", WorldActionType::SucceedObjective},
        {"FailObjective", WorldActionType::FailObjective},
        {"ResetObjective", WorldActionType::ResetObjective},
        {"DeactivateObjective", WorldActionType::DeactivateObjective},
        {"ActivateSpawns", WorldActionType::ActivateSpawns},
        {"DeactivateSpawns", WorldActionType::DeactivateSpawns},
        {"CompleteQuest", WorldActionType::CompleteQuest},
        {"FailQuest", WorldActionType::FailQuest},
        {"Toast", WorldActionType::Toast},
        {"IncrementQuestVariable", WorldActionType::IncrementQuestVariable},
        {"SetQuestVariable", WorldActionType::SetQuestVariable},
        {"SetWorldVariable", WorldActionType::SetWorldVariable},
        {"CloneCount", WorldActionType::CloneCount},
        // An action slot the editor left empty (373 in the data, design/world-events.json counts.actions): it carries
        // no field and does nothing (M4a; it was logged "None is not built").
        {"None", WorldActionType::None},
        {"ApplyEffect", WorldActionType::ApplyEffect},
        {"RemoveEffect", WorldActionType::RemoveEffect},
        {"SetAlignment", WorldActionType::SetAlignment},
        {"SetAreaMapVariable", WorldActionType::SetAreaMapVariable},
        {"ExecuteNPCBlueprintFunction", WorldActionType::ExecuteNPCBlueprintFunction},
    };
    for (const auto& [key, type] : kTypes)
        if (key == name) return type;
    return WorldActionType::Other;
}

WorldObjectiveType objective_type(std::string_view name) {
    static const std::pair<std::string_view, WorldObjectiveType> kTypes[] = {
        {"Kill", WorldObjectiveType::Kill},           {"Custom", WorldObjectiveType::Custom},
        {"ContainerReward", WorldObjectiveType::ContainerReward}, {"SubQuest", WorldObjectiveType::SubQuest},
        {"DefendNPC", WorldObjectiveType::DefendNPC}, {"TurnIn", WorldObjectiveType::TurnIn},
        {"UseAbility", WorldObjectiveType::UseAbility}, {"Dialogue", WorldObjectiveType::Dialogue},
        {"Gather", WorldObjectiveType::Gather},       {"Interact", WorldObjectiveType::Interact},
    };
    for (const auto& [key, type] : kTypes)
        if (key == name) return type;
    return WorldObjectiveType::Other;
}

WorldAction action_of(const Json& row) {
    WorldAction action;
    action.type_name = row.at("type").get<std::string>();
    action.type = action_type(action.type_name);
    if (const auto it = row.find("if"); it != row.end() && !it->is_null()) action.condition = requirement_of(*it);
    action.quest = id_of(row, "quest");
    action.objective = id_of(row, "objective");
    action.sub_quest_scope = id_of(row, "sub_quest_scope");
    action.rerun_on_start = row.value("rerun_on_start_when_reset", true);
    action.variable = text_of(row, "variable");
    if (const auto it = row.find("value"); it != row.end() && it->is_number()) action.value = it->get<int64_t>();
    action.toast = text_of(row, "toast");
    for (const auto& s : row.value("spawns", Json::array())) {
        WorldSpawnRef ref;
        ref.set = id_of(s, "set");
        if (s.contains("offset_cm")) ref.offset_cm = vec3(s.at("offset_cm"));
        ref.spawn = text_of(s, "spawn");
        ref.despawn = text_of(s, "despawn");
        ref.parent = text_of(s, "parent");
        ref.socket = id_of(s, "socket");
        ref.radius_cm = s.value("radius_cm", 0.0);
        action.spawns.push_back(std::move(ref));
    }
    if (const auto it = row.find("effect"); it != row.end() && it->is_object()) {
        WorldEffectRef e;
        e.id = id_of(*it, "id");
        e.name = text_of(*it, "name");
        e.context = text_of(*it, "context");
        e.pop_filter = text_of(*it, "pop_filter");
        action.effect = std::move(e);
    }
    for (const auto& a : row.value("alignments", Json::array()))
        if (!a.is_null()) action.alignments.push_back(record_id(a));
    for (const auto& g : row.value("groups", Json::array()))
        if (g.is_string()) action.groups.push_back(g.get<std::string>());
    action.area_map_types = row.value("area_map_types", 0);
    if (const auto it = row.find("npc_function"); it != row.end() && it->is_object())
        action.npc_function = WorldNpcFunction{text_of(*it, "command"), text_of(*it, "pop_filter")};
    return action;
}

WorldActionLists lists_of(const Json& row) {
    WorldActionLists out;
    for (const auto trigger : kTriggers) {
        const auto it = row.find(std::string(trigger_key(trigger)));
        if (it == row.end()) continue;
        for (const auto& a : *it) out[trigger].push_back(action_of(a));
    }
    return out;
}

// M4b: a TurnIn, UseAbility, Dialogue or Gather objective's filter, from its own block of the file; nothing for any
// other objective.
std::optional<WorldDeed> deed_of(const Json& row) {
    const auto ids = [](const Json& list, std::vector<uint64_t>& out) {
        for (const auto& v : list)
            if (!v.is_null()) out.push_back(record_id(v));
    };
    WorldDeed d;
    if (const auto it = row.find("turn_in"); it != row.end() && it->is_object()) {
        ids(it->value("items", Json::array()), d.ids);
        ids(it->value("crate_items", Json::array()), d.ids);
        d.crate = it->value("crate", false);
        return d;
    }
    if (const auto it = row.find("use_ability"); it != row.end() && it->is_object()) {
        ids(it->value("abilities", Json::array()), d.ids);
        d.in_combat = it->value("in_combat", false);
        return d;
    }
    if (const auto it = row.find("dialogue"); it != row.end() && it->is_object()) {
        // Each source names its NPC by its population instance ({id, type}); the two Dialogue objectives of the file
        // name the same one twice (PROVEN).
        for (const auto& source : it->value("sources", Json::array()))
            if (const auto npc = source.find("PopulationInstanceId"); npc != source.end() && npc->is_object()) {
                const auto id = record_id(npc->at("id"));
                if (std::find(d.ids.begin(), d.ids.end(), id) == d.ids.end()) d.ids.push_back(id);
            }
        return d;
    }
    if (const auto it = row.find("gather"); it != row.end() && it->is_object()) {
        ids(it->value("interactions", Json::array()), d.ids);
        ids(it->value("items", Json::array()), d.items);
        d.per_interaction = it->value("per_interaction", false);
        return d;
    }
    return std::nullopt;
}

}  // namespace

std::vector<uint8_t> parse_tokens(std::string_view hex) {
    if (hex.size() % 2) throw std::runtime_error("a TokenStream of odd length: " + std::string(hex));
    std::vector<uint8_t> out;
    for (size_t i = 0; i < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(std::string(hex.substr(i, 2)), nullptr, 16)));
    return out;
}

bool tokens_use_not(const std::vector<uint8_t>& tokens) {
    size_t at = 0;
    bool found = false;
    std::function<bool()> group = [&]() -> bool {
        if (at + 2 > tokens.size()) return false;
        const uint8_t op = tokens[at], count = tokens[at + 1];
        at += 2;
        if (op == 4) {
            found = true;
            return false;
        }
        if (op == 0 || op == 2) {
            for (uint8_t i = 0; i < count; ++i)
                if (!group()) return false;
            return true;
        }
        if (op == 1 || op == 3 || op == 5) {
            at += count;
            return at <= tokens.size();
        }
        return false;
    };
    group();
    return found;
}

bool WorldActionLists::has_spawns() const {
    for (const auto& list : lists)
        for (const auto& a : list)
            if (a.type == WorldActionType::ActivateSpawns && !a.spawns.empty()) return true;
    return false;
}

WorldEventCatalog WorldEventCatalog::load(const std::filesystem::path& design_dir) {
    const auto path = design_dir / kFile;
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    return from_json(Json::parse(file));
}

WorldEventCatalog WorldEventCatalog::from_json(const Json& document) {
    WorldEventCatalog catalog;
    if (document.value("schema_version", 0) != 1)
        throw std::runtime_error("world-events.json: schema_version " + document.value("schema_version", Json()).dump() +
                                 " is not 1");
    for (const auto& [key, row] : document.at("locations").items()) {
        WorldLocation l;
        l.id = record_id_text(key);
        l.table = text_of(row, "table");
        l.name = text_of(row, "name");
        l.display = text_of(row, "display");
        l.layout_image = text_of(row, "layout_image");
        if (row.contains("origin")) l.origin = vec3(row.at("origin"));
        if (row.contains("map_location")) l.map_location = vec3(row.at("map_location"));
        if (row.contains("extents"))
            l.extents = WorldBox{vec3(row.at("extents").at("min")), vec3(row.at("extents").at("max"))};
        l.level = id_of(row, "level");
        catalog.locations_.emplace(l.id, std::move(l));
    }
    for (const auto& [key, row] : document.at("objectives").items()) {
        WorldObjective o;
        o.id = record_id_text(key);
        o.name = text_of(row, "name");
        o.text = text_of(row, "text");
        o.description = text_of(row, "description");
        o.type_name = text_of(row, "type");
        o.type = objective_type(o.type_name);
        o.awake = row.value("awake", false);
        o.hidden = row.value("hidden", false);
        o.optional = row.value("optional", false);
        o.completes_quest = row.value("completes_quest", false);
        o.succeed_on_timeout = row.value("succeed_on_timeout", false);
        o.timer_bar = row.value("timer_bar", false);
        o.count = static_cast<uint32_t>(std::max<int64_t>(1, row.value("count", int64_t{1})));
        o.timeout_s = row.value("timeout_s", 0.0);
        o.display_flavor = row.value("display_flavor", 0);
        o.hidden_tracker_map = row.value("hidden_tracker_map", 0);
        o.complete_toast = id_of(row, "complete_toast");
        o.fail_toast = id_of(row, "fail_toast");
        o.cleanup_actions_on_complete = row.value("cleanup_actions_on_complete", false);
        if (const auto it = row.find("criterion"); it != row.end() && !it->is_null()) o.criterion = criterion_of(*it);
        if (const auto it = row.find("kill"); it != row.end() && !it->is_null()) {
            WorldKillFilter k;
            for (const auto& s : it->value("sets", Json::array())) k.sets.push_back(record_id(s));
            for (const auto& s : it->value("instances", Json::array())) k.instances.push_back(record_id(s));
            if (const auto tags = it->find("tags"); tags != it->end() && tags->is_object())
                for (const auto& t : tags->value("tags", Json::array())) k.tags.push_back(t.get<std::string>());
            k.use_quest_context = it->value("use_quest_context", false);
            k.disable_dynamic_markers = it->value("disable_dynamic_markers", false);
            o.kill = std::move(k);
        }
        if (const auto it = row.find("defend"); it != row.end() && it->is_object()) {
            WorldDefend d;
            for (const auto& s : it->value("sets", Json::array())) d.sets.push_back(record_id(s));
            d.use_quest_context = it->value("use_quest_context", false);
            d.disable_dynamic_markers = it->value("disable_dynamic_markers", false);
            d.succeed_on_complete = it->value("succeed_on_complete", false);
            o.defend = std::move(d);
        }
        o.deed = deed_of(row);
        if (const auto it = row.find("sub_quest"); it != row.end() && it->is_object()) {
            o.sub_quest = id_of(*it, "quest");
            o.sub_quest_data.quest = o.sub_quest;
            o.sub_quest_data.how = it->value("how", o.sub_quest_data.how);
            o.sub_quest_data.locality_override = it->value("locality_override", o.sub_quest_data.locality_override);
            o.sub_quest_data.wait = it->value("wait", true);
        }
        if (const auto it = row.find("markers"); it != row.end() && it->is_object()) {
            WorldMarkerSettings m;
            m.display = it->value("display", m.display);
            m.epsilon_cm = it->value("epsilon_cm", m.epsilon_cm);
            m.max_clusters = it->value("max_clusters", m.max_clusters);
            m.max_radius_cm = it->value("max_radius_cm", m.max_radius_cm);
            m.merge_cm = it->value("merge_cm", m.merge_cm);
            m.min_points = it->value("min_points", m.min_points);
            m.min_radius_cm = it->value("min_radius_cm", m.min_radius_cm);
            m.weighted_center = it->value("weighted_center", m.weighted_center);
            o.markers = std::move(m);
        }
        o.actions = lists_of(row);
        // M4b approximations (world_event_catalog.h): an empty predicate expression holds at once; Aeterna's "Time
        // Remaining" counts its seconds.
        if (o.type == WorldObjectiveType::Custom && !o.criterion && o.timeout_s <= 0 &&
            o.name.ends_with("_Predicate_Expression") && !o.actions[Trigger::Success].empty())
            o.holds_at_once = true;
        if (o.type == WorldObjectiveType::Custom && o.text == "Time Remaining" && o.count > 1 && o.timeout_s <= 0) {
            o.timer_from_count = true;
            o.timeout_s = o.count;
            o.succeed_on_timeout = true;
        }
        catalog.objectives_.emplace(o.id, std::move(o));
    }
    for (const auto& [key, row] : document.at("quests").items()) {
        WorldQuest q;
        q.id = record_id_text(key);
        q.name = text_of(row, "name");
        q.title = text_of(row, "title");
        q.description = text_of(row, "description");
        q.flavor = text_of(row, "flavor");
        q.locality = text_of(row, "locality");
        q.cleanup_spawns_on_exit = row.value("cleanup_spawns_on_exit", false);
        q.default_activate = row.value("default_activate", false);
        q.repeatable = row.value("repeatable", false);
        q.can_abandon = row.value("can_abandon", false);
        q.succeed_on_timeout = row.value("succeed_on_timeout", false);
        q.disabled = row.value("disabled", false);
        q.timeout_s = row.value("timeout_s", 0.0);
        q.level = row.value("level", 0);
        q.join_toast = id_of(row, "join_toast");
        q.leave_toast = id_of(row, "leave_toast");
        for (const auto& o : row.value("objectives", Json::array())) q.objectives.push_back(record_id(o));
        for (const auto& r : row.value("rewards", Json::array())) q.rewards.push_back(record_id(r));
        for (const auto& v : row.value("variables", Json::array()))
            q.variables.push_back({v.at("name").get<std::string>(), v.value("value", int64_t{0})});
        if (const auto it = row.find("activation"); it != row.end() && !it->is_null()) q.activation = requirement_of(*it);
        q.actions = lists_of(row);
        catalog.quests_.emplace(q.id, std::move(q));
    }
    for (const auto& [key, row] : document.at("slots").items()) {
        WorldSlot s;
        s.key = key;
        s.quest = id_of(row, "quest");
        s.quest_name = text_of(row, "quest_name");
        s.cron = text_of(row, "cron");
        s.display_name = text_of(row, "display_name");
        s.family = text_of(row, "family");
        s.realm_time = row.value("realm_time", false);
        s.game_time = row.value("game_time", false);
        s.priority = row.value("priority", 0);
        s.index = row.value("index", 0);
        s.marker_radius_cm = row.value("marker_radius_cm", 0.0);
        if (const auto it = row.find("location"); it != row.end() && it->is_object()) {
            s.location = id_of(*it, "record");
            s.location_type = text_of(*it, "type");
        }
        s.wire_location = id_of(row, "wire_location");
        s.area_level_zone = id_of(row, "area_level_zone");
        const auto civil = [&row](const char* name) -> std::optional<int64_t> {
            const auto it = row.find(name);
            if (it == row.end() || !it->is_object()) return std::nullopt;
            return seconds_from_civil({it->value("Year", 1970), it->value("Month", 1), it->value("Day", 1),
                                       it->value("Hour", 0), it->value("Minute", 0), 0});
        };
        s.start_civil = civil("start");
        s.end_civil = civil("end");  // read as written: an end not after the start closes the slot (WorldSlot::closed)
        catalog.slots_.emplace(key, std::move(s));
    }
    for (const auto& row : document.at("events")) {
        WorldEvent e;
        e.name = text_of(row, "name");
        e.title = text_of(row, "title");
        e.kind = text_of(row, "kind");
        e.family = text_of(row, "family");
        e.origin = text_of(row, "origin");
        e.quest = id_of(row, "quest");
        e.hidden = row.value("hidden", false);
        e.disabled = row.value("disabled", false);
        for (const auto& s : row.value("slots", Json::array())) e.slots.push_back(s.get<std::string>());
        if (const auto it = row.find("place"); it != row.end() && it->is_object()) e.place = id_of(*it, "location");
        e.gm_only = text_of(row, "gm_only");
        for (const auto& t : row.value("tree", Json::array()))
            e.tree.push_back({id_of(t, "quest"), id_of(t, "parent"), id_of(t, "via")});
        if (const auto lt = row.find("legacy_trackers"); lt != row.end() && lt->is_object()) {
            e.tracker_def = text_of(*lt, "event_def_name");
            const auto vec = [](const Json& t, const char* name) {
                const auto v = t.value(name, Json::array());
                return v.size() == 3 ? Vec3{v[0].get<double>(), v[1].get<double>(), v[2].get<double>()} : Vec3{};
            };
            for (const auto& t : lt->value("trackers", Json::array())) {
                WorldTracker w;
                w.name = text_of(t, "name");
                w.type = text_of(t, "type");
                w.radius_cm = t.value("radius_cm", 0.0);
                w.yaw_deg = t.value("yaw", 0.0);
                w.extents_cm = vec(t, "extents_cm");
                w.offset_cm = vec(t, "offset_cm");
                for (const auto& st : t.value("stages", Json::array())) w.stages.push_back(st.get<std::string>());
                e.trackers.push_back(std::move(w));
            }
        }
        catalog.root_index_[e.quest] = catalog.events_.size();
        catalog.events_.push_back(std::move(e));
    }
    if (const auto toasts = document.find("toasts"); toasts != document.end()) {
        const auto keys = toasts->value("keys", Json::object());
        const auto key = [&](const char* name, std::string& out) {
            if (const auto it = keys.find(name); it != keys.end()) out = it->value("key", out);
        };
        key("started", catalog.started_key_);
        key("abandoned", catalog.abandoned_key_);
        key("expired", catalog.expired_key_);
        key("completed", catalog.completed_key_);
    }
    catalog.counts_ = document.value("counts", Json::object());
    // M3: the reward tables, in the reward-table catalog's own schema (design generator
    // reward_catalog). A file written before M3 (a flat map of tables) or none: no tables, said once in problems.
    auto& problems = catalog.problems_;
    if (const auto it = document.find("reward_tables"); it != document.end() && it->is_object() && it->contains("tables")) {
        try {
            catalog.reward_tables_ = items::RewardTableCatalog::from_json(*it);
        } catch (const std::exception& e) {
            problems.push_back(std::string("reward_tables do not read: ") + e.what());
        }
    } else if (it != document.end()) {
        problems.push_back("reward_tables are not in the reward-table catalog's schema (a file from before M3)");
    }
    if (!catalog.reward_tables_.empty())
        for (const auto& [id, q] : catalog.quests_)
            for (const auto table : q.rewards)
                if (!catalog.reward_tables_.find(table))
                    problems.push_back("quest " + q.name + ": reward table " + id_text(table) + " is not in the file");

    // Every reference, checked once.
    const auto check_lists = [&](const std::string& owner, const WorldActionLists& lists) {
        for (const auto trigger : kTriggers)
            for (const auto& a : lists[trigger]) {
                if (a.quest && !catalog.quests_.count(a.quest))
                    problems.push_back(owner + " " + std::string(trigger_key(trigger)) + " " + a.type_name +
                                       ": quest " + id_text(a.quest) + " is not in the file");
                if (a.objective && !catalog.objectives_.count(a.objective))
                    problems.push_back(owner + " " + std::string(trigger_key(trigger)) + " " + a.type_name +
                                       ": objective " + id_text(a.objective) + " is not in the file");
            }
    };
    for (auto& [id, q] : catalog.quests_) {
        bool ends_itself = false;
        for (const auto o : q.objectives) {
            const auto it = catalog.objectives_.find(o);
            if (it == catalog.objectives_.end()) {
                problems.push_back("quest " + q.name + ": objective " + id_text(o) + " is not in the file");
                continue;
            }
            const auto& d = it->second;
            if (d.completes_quest) q.completes_by_objective = true;
            if (d.type != WorldObjectiveType::Custom || d.criterion || d.timeout_s > 0) ends_itself = true;
        }
        if (q.timeout_s <= 0 && q.succeed_on_timeout && !ends_itself && !q.objectives.empty()) {
            q.timeout_s = WorldQuest::kAssumedStageTimeout_s;
            q.timeout_assumed = true;
        }
        q.ends_only_on_timeout = q.timeout_s > 0 && !ends_itself;
        check_lists("quest " + q.name, q.actions);
    }
    // The success tick (world_event_catalog.h `WorldQuest::outcome`): each stage of a tree whose title row names an
    // outcome. A Success stage its own Timeout fails is left plain: a run could show "Success" ticked and then end
    // with Event Expired.
    for (const auto& e : catalog.events_)
        for (const auto& node : e.tree) {
            if (!node.parent) continue;
            const auto it = catalog.quests_.find(node.quest);
            if (it == catalog.quests_.end()) continue;
            auto& stage = it->second;
            const auto row = title_row(stage, catalog.objectives_);
            if (!row) continue;
            const auto outcome = outcome_named(catalog.objectives_.at(row).text);
            if (outcome == WorldQuest::Outcome::None) continue;
            if (outcome == WorldQuest::Outcome::Success && stage.timeout_s > 0 && !stage.succeed_on_timeout) continue;
            stage.outcome = outcome;
            stage.outcome_row = row;
        }
    // Normalize raw internal/empty titles after outcome_row matching so no event toast or list line
    // displays raw CacheDB identifiers, while keeping root-untitled events marked hidden.
    std::set<uint64_t> root_quests;
    for (auto& e : catalog.events_) {
        root_quests.insert(e.quest);
        const auto root_it = catalog.quests_.find(e.quest);
        if (root_it != catalog.quests_.end() && root_it->second.title.empty()) {
            e.hidden = true;
        }
        const auto override_title = clean_event_title_override(e.name);
        if (!override_title.empty()) {
            e.title = std::string(override_title);
        } else if (trimmed(e.title).empty() || e.title.find('_') != std::string::npos) {
            e.title = humanize_identifier(trimmed(e.title).empty() ? std::string_view(e.name) : std::string_view(e.title));
        }
        if (root_it != catalog.quests_.end()) {
            auto& rq = root_it->second;
            if (!override_title.empty() || trimmed(rq.title).empty() || rq.title.find('_') != std::string::npos) {
                rq.title = e.title;
            }
        }
    }
    for (auto& [id, q] : catalog.quests_) {
        if (root_quests.count(id)) continue;
        if (const auto override_title = clean_quest_title_override(q.name); !override_title.empty()) {
            q.title = std::string(override_title);
        } else if (!trimmed(q.title).empty() && q.title.find('_') != std::string::npos) {
            q.title = humanize_identifier(q.title);
        }
    }
    for (const auto& [id, o] : catalog.objectives_) check_lists("objective " + o.name, o.actions);
    for (const auto& [key, s] : catalog.slots_) {
        if (!catalog.quests_.count(s.quest)) problems.push_back("slot " + key + ": quest " + id_text(s.quest) + " is not in the file");
        if (s.location && !catalog.locations_.count(s.location))
            problems.push_back("slot " + key + ": location " + id_text(s.location) + " is not in the file");
    }
    for (const auto& e : catalog.events_) {
        for (const auto& node : e.tree)
            if (!catalog.quests_.count(node.quest))
                problems.push_back("event " + e.name + ": quest " + id_text(node.quest) + " is not in the file");
        for (const auto& s : e.slots)
            if (!catalog.slots_.count(s)) problems.push_back("event " + e.name + ": slot " + s + " is not in the file");
    }
    return catalog;
}

const WorldEvent* WorldEventCatalog::event(std::string_view name) const {
    for (const auto& e : events_)
        if (same_name(e.name, name)) return &e;
    return nullptr;
}

const WorldEvent* WorldEventCatalog::event_of_root(uint64_t quest) const {
    const auto it = root_index_.find(quest);
    return it == root_index_.end() ? nullptr : &events_[it->second];
}

std::vector<const WorldEvent*> WorldEventCatalog::named(std::string_view words) const {
    const auto wanted = lower(std::string(words));
    if (wanted.empty()) return {};
    std::vector<const WorldEvent*> whole, prefix, part;
    for (const auto& e : events_) {
        const auto name = lower(e.name), title = lower(e.title);
        if (name == wanted || title == wanted || name.ends_with("_" + wanted)) whole.push_back(&e);
        else if (name.starts_with(wanted)) prefix.push_back(&e);
        else if (name.find(wanted) != std::string::npos || title.find(wanted) != std::string::npos) part.push_back(&e);
    }
    for (auto* tier : {&whole, &prefix, &part}) {
        if (tier->empty()) continue;
        std::vector<const WorldEvent*> slotted;
        for (const auto* e : *tier)
            if (!e->slots.empty()) slotted.push_back(e);
        return slotted.empty() ? *tier : slotted;
    }
    return {};
}

const WorldQuest* WorldEventCatalog::quest(uint64_t id) const {
    const auto it = quests_.find(id);
    return it == quests_.end() ? nullptr : &it->second;
}

const WorldObjective* WorldEventCatalog::objective(uint64_t id) const {
    const auto it = objectives_.find(id);
    return it == objectives_.end() ? nullptr : &it->second;
}

const WorldLocation* WorldEventCatalog::location(uint64_t id) const {
    const auto it = locations_.find(id);
    return it == locations_.end() ? nullptr : &it->second;
}

const WorldSlot* WorldEventCatalog::slot(std::string_view key) const {
    const auto it = slots_.find(std::string(key));
    return it == slots_.end() ? nullptr : &it->second;
}

std::string_view WorldEventCatalog::outcome_key(RunOutcome outcome) const {
    switch (outcome) {
    case RunOutcome::Completed: return completed_key_;
    case RunOutcome::Failed:
    case RunOutcome::Expired:
    case RunOutcome::Closed: return expired_key_;
    }
    return expired_key_;
}

bool WorldEventCatalog::stands_creatures(const WorldEvent& event) const {
    for (const auto& node : event.tree) {
        const auto* q = quest(node.quest);
        if (!q) continue;
        if (q->actions.has_spawns()) return true;
        for (const auto o : q->objectives)
            if (const auto* d = objective(o); d && d->actions.has_spawns()) return true;
    }
    return false;
}

std::vector<std::string> WorldEventCatalog::unsupported_types(const WorldEvent& event) const {
    std::set<std::string> seen;
    std::vector<std::string> out;
    // Harbinger H0: of the Master, only its core runs (harbinger/harbinger_rules.h), and its three P3 chests -- optional
    // Interact objectives no server path opens -- are held, as a DefendNPC tracker with nothing to track is.
    const auto core = harbinger::core_quests(event);
    for (const auto& node : event.tree) {
        const auto* q = quest(node.quest);
        if (!q || !core.count(node.quest)) continue;
        for (const auto o : q->objectives) {
            const auto* d = harbinger::left_out(event, node.quest, o) ? nullptr : objective(o);
            if (!d) continue;
            // M4b adds DefendNPC (rule 2.3.9) and the four a participant's act counts.
            const bool runs = (d->type != WorldObjectiveType::Interact || harbinger::held_interact(event, node.quest, *d)) &&
                              d->type != WorldObjectiveType::Other;
            if (!runs && seen.insert(d->type_name).second) out.push_back(d->type_name);
        }
    }
    return out;
}

}  // namespace aoc::dynamic_events
