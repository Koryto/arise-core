#include "world/story_quest_state.h"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace aoc::world {
namespace {
using Json = nlohmann::json;
void require(bool valid, const char* why) {
    if (!valid) throw std::runtime_error(std::string("treasure binding: ") + why);
}

StoryGuid guid(const Json& value) {
    const auto text = value.get<std::string>();
    require(text.size() == 32 && text.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos,
            "a GUID must contain exactly 32 hex digits");
    const auto parsed = commission_guid_of(text);
    require(parsed && *parsed != StoryGuid{}, "a GUID must not be zero");
    return *parsed;
}
uint32_t integer(const Json& value) {
    require(value.is_number_integer() && value >= 0 && value <= std::numeric_limits<uint32_t>::max(),
            "an integer is outside uint32 range");
    return value.get<uint32_t>();
}
const char* lifecycle_name(StoryTreasureLifecycle state) {
    switch (state) {
    case StoryTreasureLifecycle::Searching: return "searching";
    case StoryTreasureLifecycle::DigPrepared: return "dig_prepared";
    case StoryTreasureLifecycle::Committed: return "committed";
    case StoryTreasureLifecycle::Cancelled: return "cancelled";
    }
    throw std::runtime_error("treasure binding: unsupported lifecycle");
}
StoryTreasureLifecycle lifecycle(const std::string& value) {
    if (value == "searching") return StoryTreasureLifecycle::Searching;
    if (value == "dig_prepared") return StoryTreasureLifecycle::DigPrepared;
    if (value == "committed") return StoryTreasureLifecycle::Committed;
    if (value == "cancelled") return StoryTreasureLifecycle::Cancelled;
    throw std::runtime_error("treasure binding: unsupported lifecycle");
}

void validate_binding(const StoryQuestInstance& instance, const StoryTreasureState& t) {
    const auto scope = story_treasure_scope(instance.quest);
    require(scope && scope->biome != "TabletopMountains" && t.version == 1 && t.map_item == scope->map_item &&
            t.objective == scope->objective && t.biome == scope->biome,
            "unsupported version or map/objective/biome scope (Dunir has no sockets)");
    // Item TypeId from design/story-quests.json.types.item (same type the existing QuestCodec carries).
    require(t.map_type == 0x244fc238c1d3a8b5ULL && t.map_instance != StoryGuid{} &&
            t.objective_instance != StoryGuid{} && t.socket != 0, "missing or invalid map identity/socket");
    require(static_cast<unsigned>(t.rarity) < 6, "unsupported rarity");
    const auto* s = instance.objective(t.objective);
    require(s && s->instance == t.objective_instance, "objective instance does not belong to this quest");
    size_t matching = 0;
    for (const auto& objective : instance.objectives)
        if (objective.objective == t.objective || objective.instance == t.objective_instance) ++matching;
    require(matching == 1, "ambiguous objective binding");
    story_treasure_position(Json(t.socket_position_cm));
    story_treasure_position(Json(t.marker_center_cm));
    lifecycle_name(t.lifecycle); // validates in-memory enums as well as saved strings
    const bool prepared = t.lifecycle == StoryTreasureLifecycle::DigPrepared;
    const bool committed = t.lifecycle == StoryTreasureLifecycle::Committed;
    const bool cancelled = t.lifecycle == StoryTreasureLifecycle::Cancelled;
    require(t.pile.has_value() == (prepared || committed), "pile receipt does not match lifecycle");
    if (committed) {
        require(instance.status == StoryQuestStatus::Completed && s->completed && s->succeeded && !s->failed && !s->active,
                "committed dig must have a completed quest/objective");
    } else if (cancelled) {
        require(instance.status == StoryQuestStatus::Failed, "cancelled binding must be terminal");
    } else {
        require(instance.status == StoryQuestStatus::Active && s->counting(), "search/prepared binding must be active");
    }
    if (!t.pile) return;
    const auto& p = *t.pile;
    require(p.instance != StoryGuid{} && std::isfinite(p.expires_at) && p.expires_at > 0,
            "pile identity/expiry is invalid");
    require(!p.contents.empty(), "a committed/prepared dig needs its immutable rolled contents");
    std::set<std::string> ids;
    for (const auto& [slot, item] : p.contents) {
        (void)slot;
        require(item.variant.item_id && item.quantity && !item.instance,
                "only ordinary freshly rolled pile items are supported");
        const auto id = commission_guid_hex(guid(Json(item.instance_id)));
        require(ids.insert(id).second, "duplicate pile item GUID");
    }
}

void validate_settings(const StoryQuestInstance& instance, const StoryQuest& quest) {
    story_validate_treasure(instance);
    if (!instance.treasure) return;
    const auto& t = *instance.treasure;
    validate_binding(instance, t);
    require(instance.quest == quest.id, "quest definition does not match the instance");
    const auto* objective = quest.objective(t.objective);
    require(objective && objective->type == "TreasureMap" && objective->treasure_map,
            "bound objective lacks typed treasure settings");
    const auto& settings = *objective->treasure_map;
    require(settings.available && settings.map_item == t.map_item,
            "unavailable or unsupported map (no biome fallback)");
    const auto& rarity = settings.rarities.at(static_cast<size_t>(t.rarity));
    require(rarity.rarity == t.rarity && rarity.biome == t.biome &&
            std::isfinite(rarity.tracker_size_cm) && rarity.tracker_size_cm > 0 &&
            rarity.tracker_size_cm <= std::numeric_limits<float>::max(), "invalid rarity settings");
}
} // namespace

void story_validate_objectives_envelope(const Json& column) {
    if (!column.is_object() || (!column.contains("treasure") && !column.contains("version"))) return;
    require(column.contains("version") && integer(column.at("version")) == 1 && column.contains("treasure") &&
            column.at("treasure").is_object(), "incomplete or unsupported objectives envelope");
}

Json story_treasure_json(const StoryQuestInstance& instance) {
    require(instance.treasure.has_value(), "no treasure to serialize");
    const auto& t = *instance.treasure;
    validate_binding(instance, t);
    Json pile = nullptr;
    if (t.pile) {
        auto contents = Json::array();
        for (const auto& [slot, item] : t.pile->contents)
            contents.push_back({{"slot", slot}, {"item", fmt::format("{:#x}", item.variant.item_id)},
                                {"variation", item.variant.variation_id ? Json(fmt::format("{:#x}", item.variant.variation_id)) : Json(nullptr)},
                                {"quantity", item.quantity}, {"quality", item.quality}, {"instance", item.instance_id}});
        pile = {{"instance", commission_guid_hex(t.pile->instance)}, {"expires_at", t.pile->expires_at},
                {"contents", contents}};
    }
    return {{"version", t.version}, {"map_item", fmt::format("{:#x}", t.map_item)},
            {"map_type", fmt::format("{:#x}", t.map_type)}, {"map_instance", commission_guid_hex(t.map_instance)},
            {"rarity", story_treasure_rarity_name(t.rarity)}, {"objective", fmt::format("{:#x}", t.objective)},
            {"objective_instance", commission_guid_hex(t.objective_instance)}, {"socket", fmt::format("{:#x}", t.socket)},
            {"biome", t.biome}, {"socket_position_cm", t.socket_position_cm}, {"marker_center_cm", t.marker_center_cm},
            {"lifecycle", lifecycle_name(t.lifecycle)}, {"pile", pile}};
}

std::optional<StoryTreasureState> story_treasure_from_json(const Json& column, const StoryQuestInstance& instance) {
    story_validate_objectives_envelope(column);
    if (!column.is_object() || !column.contains("treasure")) {
        require(!story_treasure_scope(instance.quest), "a scoped map cannot restore without its binding");
        return std::nullopt;
    }
    const auto& row = column.at("treasure");
    require(row.size() == 13, "incomplete/unsupported treasure fields");
    StoryTreasureState t;
    t.version = integer(row.at("version"));
    t.map_item = story_treasure_id(row.at("map_item"));
    t.map_type = story_treasure_id(row.at("map_type"));
    t.map_instance = guid(row.at("map_instance"));
    const auto rarity = story_treasure_rarity(row.at("rarity").get<std::string>());
    require(rarity.has_value(), "unsupported rarity");
    t.rarity = *rarity;
    t.objective = story_treasure_id(row.at("objective"));
    t.objective_instance = guid(row.at("objective_instance"));
    t.socket = story_treasure_id(row.at("socket"));
    t.biome = row.at("biome").get<std::string>();
    t.socket_position_cm = story_treasure_position(row.at("socket_position_cm"));
    t.marker_center_cm = story_treasure_position(row.at("marker_center_cm"));
    t.lifecycle = lifecycle(row.at("lifecycle").get<std::string>());
    const auto& pile = row.at("pile");
    if (!pile.is_null()) {
        require(pile.is_object() && pile.size() == 3 && pile.at("contents").is_array(), "malformed pile receipt");
        StoryTreasurePile p;
        p.instance = guid(pile.at("instance"));
        p.expires_at = pile.at("expires_at").get<double>();
        for (const auto& entry : pile.at("contents")) {
            require(entry.is_object() && entry.size() == 6, "malformed pile slot");
            const auto slot = integer(entry.at("slot"));
            LootPileItem item;
            item.variant.item_id = story_treasure_id(entry.at("item"));
            if (!entry.at("variation").is_null()) item.variant.variation_id = story_treasure_id(entry.at("variation"));
            item.quantity = integer(entry.at("quantity"));
            item.quality = integer(entry.at("quality"));
            item.instance_id = commission_guid_hex(guid(entry.at("instance")));
            require(p.contents.emplace(slot, std::move(item)).second, "duplicate pile slot");
        }
        t.pile = std::move(p);
    }
    validate_binding(instance, t);
    return t;
}

void story_validate_treasure(const StoryQuestInstance& instance) {
    if (instance.treasure) validate_binding(instance, *instance.treasure);
    else require(!story_treasure_scope(instance.quest), "a scoped map requires a binding");
}

void story_validate_treasure(const StoryQuestInstance& instance, const StoryQuest& quest, const StoryTypes& types) {
    validate_settings(instance, quest);
    if (!instance.treasure) return;
    require(instance.treasure->map_type == types.item, "map type does not match the catalog");
}

void story_validate_treasure(const StoryQuestInstance& instance, const StoryQuestCatalog& catalog) {
    story_validate_treasure(instance);
    if (!instance.treasure) return;
    const auto* quest = catalog.quest(instance.quest);
    require(quest != nullptr, "quest is absent from catalog");
    story_validate_treasure(instance, *quest, catalog.types());
    const auto& t = *instance.treasure;
    const auto* socket = catalog.treasure_socket(t.biome, t.socket);
    require(socket && socket->location_cm == t.socket_position_cm, "socket/position no longer matches its exact biome");
}

bool story_marker_shown(const StoryQuestInstance& instance, const StoryQuest& quest, uint64_t objective) {
    const auto* o = quest.objective(objective);
    const auto* s = instance.objective(objective);
    if (!o || !s) return false;
    if (!o->treasure_map && !instance.treasure) return story_marker_shown(*s, *o);
    validate_settings(instance, quest);
    return instance.treasure && instance.treasure->objective == objective && s->counting() && !s->hidden &&
           (instance.treasure->lifecycle == StoryTreasureLifecycle::Searching ||
            instance.treasure->lifecycle == StoryTreasureLifecycle::DigPrepared);
}

protocol::emit::QuestObjectiveMarkerWire story_marker_wire(const StoryQuestInstance& instance,
                                                           const StoryQuest& quest, uint64_t objective) {
    const auto* o = quest.objective(objective);
    const auto* s = instance.objective(objective);
    require(o && s, "marker objective is absent");
    if (!o->treasure_map && !instance.treasure) return story_marker_wire(*s, *o);
    protocol::emit::QuestObjectiveMarkerWire out;
    out.objective = objective;
    out.requester = s->instance;
    if (!story_marker_shown(instance, quest, objective)) return out;
    const auto& t = *instance.treasure;
    const auto& p = t.marker_center_cm;
    protocol::emit::QuestMarkerCluster cluster;
    cluster.display = 1; // RadiusArea: existing QuestCodec/StoryMarker representation, quest_codec.h:173-175
    cluster.center = protocol::emit::QuestCodec::quantize(p[0], p[1], p[2]);
    cluster.radius = static_cast<float>(o->treasure_map->rarities.at(static_cast<size_t>(t.rarity)).tracker_size_cm);
    // Retail pkt245 sends 1 (docs/treasure-maps.md "Decoded marker finding"); the server, not the
    // client's circle, still decides the dig (TreasureMaps::validate_dig).
    cluster.completes_goto = true;
    out.locations.push_back(cluster);
    return out;
}

namespace {

bool reveals_objective(const std::vector<StoryAction>& actions, uint64_t objective_id) {
    for (const auto& a : actions)
        if (a.type == "RevealObjective" && a.objective == objective_id) return true;
    return false;
}

bool is_revealed_elsewhere(const StoryQuest& quest, uint64_t child_id) {
    if (reveals_objective(quest.on_start, child_id) || reveals_objective(quest.on_success, child_id) ||
        reveals_objective(quest.on_failure, child_id))
        return true;
    for (const auto& other : quest.objectives) {
        if (other.id == child_id) continue;
        if (reveals_objective(other.on_start, child_id) || reveals_objective(other.on_success, child_id) ||
            reveals_objective(other.on_failure, child_id))
            return true;
    }
    return false;
}

bool increments_variable(const StoryObjective& objective, const std::string& variable) {
    for (const auto& a : objective.on_success)
        if (a.type == "IncrementQuestVariable" && a.variable == variable) return true;
    return false;
}

} // namespace

void StoryQuestBook::reveal_orphan_turn_ins(StoryQuestInstance& q, const StoryQuest& quest,
                                            const StoryObjective& parent, StoryEffects* fx) {
    if (!parent.custom || parent.custom->kind != "LocalQuestVariable" || parent.custom->variable.empty()) return;
    for (const auto& o : quest.objectives) {
        if (o.type != "TurnIn") continue;
        auto* child = q.objective(o.id);
        if (!child || !child->counting() || !child->hidden) continue;
        if (!increments_variable(o, parent.custom->variable)) continue;
        if (is_revealed_elsewhere(quest, o.id)) continue;
        child->hidden = false;
        if (fx) {
            fx->changed.insert(q.quest);
            fx->said.push_back(o.name + " is revealed (sub-objective of " + parent.name + ")");
        }
    }
}

void StoryQuestBook::reconcile_revealed_turn_ins(const StoryQuestCatalog& catalog) {
    for (auto& q : active_) {
        if (q.status != StoryQuestStatus::Active) continue;
        const auto* quest = catalog.quest(q.quest);
        if (!quest) continue;
        for (const auto& s : q.objectives) {
            if (!s.counting() || s.hidden) continue;
            const auto* o = quest->objective(s.objective);
            if (o) reveal_orphan_turn_ins(q, *quest, *o, nullptr);
        }
    }
}

} // namespace aoc::world
