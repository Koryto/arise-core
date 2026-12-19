#include "world/story_quest_catalog.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace aoc::world {
namespace {
using Json = nlohmann::json;

void require(bool valid, const char* why) {
    if (!valid) throw std::runtime_error(std::string("treasure catalog: ") + why);
}

double positive(const Json& row, const char* key) {
    const auto& value = row.at(key);
    require(value.is_number(), "a distance/coefficient must be numeric");
    const double out = value.get<double>();
    require(std::isfinite(out) && out > 0 && out <= std::numeric_limits<float>::max(),
            "a distance/coefficient must be finite and positive");
    return out;
}

// Only the exported, unconditional Common-socket query/action subset is supported.
// Comparing the entire SDK struct prevents a new constraint/action field from being
// silently ignored. Descriptions are text only. Source: docs/treasure-maps.md:127-136
// and the three scoped objectives in design/story-quests.json, NOT a wire claim.
StoryTreasureQuery query(const Json& row, bool tagged) {
    StoryTreasureQuery out;
    out.tag = tagged ? "TreasureHunt.Common" : "";
    out.radius_cm = positive(row, "Radius");
    Json expected = {
        {"ParentName", "None"}, {"SocketSize", "None"}, {"Socket", nullptr},
        {"TagQuery", {{"TokenStreamVersion", 0},
                      {"TagDictionary", tagged ? Json::array({{{"TagName", out.tag}}}) : Json::array()},
                      {"QueryTokenStream", tagged ? Json::array({0, 1, 1, 1, 0}) : Json::array()},
                      {"UserDescription", row.at("TagQuery").at("UserDescription").get<std::string>()},
                      {"AutoDescription", row.at("TagQuery").at("AutoDescription").get<std::string>()}}},
        {"RequiredAreaOfInterest", {{"LocationType", "cCount"}, {"Biome", nullptr}, {"LevelZone", nullptr},
                                    {"ZOI", nullptr}, {"POI", nullptr}, {"Freehold", nullptr},
                                    {"NamedLocation", nullptr}, {"SpecialLocation", nullptr}}},
        {"bReserveAllChildren", false}, {"bCreateMarkerAtSocket", false}, {"Radius", out.radius_cm},
        {"MapMarkerOverride", {{"ObjectiveMapIconOverride", ""}, {"ObjectiveMapRadiusOverride", ""},
                               {"ObjectiveMapRadiusColorOverride", {{"R", 1.0}, {"G", 1.0}, {"B", 1.0}, {"A", 1.0}}},
                               {"HoverToolTip", ""}, {"MarkerOverrideBehavior", 0}}}};
    require(row == expected, "unsupported socket query");
    return out;
}

StoryTreasureAction action(const Json& row) {
    const auto& a = row.at("Action");
    const auto& spawns = a.at("SpawnIDs");
    require(spawns.is_array() && spawns.size() == 1, "one item-use population is supported");
    const auto& spawn = spawns.at(0);
    StoryTreasureAction out;
    out.population = story_treasure_id(spawn.at("PopulationSet").at("id"));
    out.population_type = story_treasure_id(spawn.at("PopulationSet").at("type"));
    out.query = query(spawn.at("SpawnQueryData"), false);
    const Json expected_spawn = {
        {"PopulationSet", spawn.at("PopulationSet")},
        {"OffsetLocation", {{"X", 0.0}, {"Y", 0.0}, {"Z", 0.0}}},
        {"OffsetRotation", {{"Pitch", 0.0}, {"Yaw", 0.0}, {"Roll", 0.0}}},
        {"SpawningStrategy", {{"SpawnStrategy", "Immediate"}, {"PhaseInTime", {{"MinSeconds", 0}, {"MaxSeconds", 0}}}}},
        {"DespawningStrategy", {{"DespawnStrategy", "Immediate"}, {"PhaseOutTime", {{"MinSeconds", 0}, {"MaxSeconds", 0}}}}},
        {"SpawnQueryData", spawn.at("SpawnQueryData")}};
    require(spawn.at("PopulationSet").size() == 2 && spawn == expected_spawn, "unsupported item-use spawn");
    const Json expected_action = {
        {"ActionType", "ActivateSpawns"}, {"AffectedParticipationGroups", Json::array()}, {"TargetAreaMapTypes", 0},
        {"TargetVariableName", "None"}, {"TargetVariableValue", 0}, {"SpawnIDs", spawns},
        {"TargetQuestID", nullptr}, {"TargetObjectiveId", nullptr}, {"SubQuestObjectiveScope", nullptr},
        {"ToastText", ""}, {"ItemData", nullptr}, {"AlignmentsToAssign", Json::array()},
        {"ItemsToRemoveAndQuantity", Json::array()},
        {"EffectData", {{"Context", "None"}, {"EffectId", nullptr}, {"PopFilter", "ContextPopOnly"}, {"Priority", 0}}},
        {"bRerunOnStartWhenReset", true}, {"WeatherData", {{"WeatherType", "Clear"}}},
        {"CullBasePopData", {{"CullPercent", 0.0}}}, {"FoliageSuppressionData", {{"bEnabled", false}}},
        {"FoliageSpawnData", {{"bEnabled", false}, {"SpawnDef", nullptr}}},
        {"LevelOverrideData", {{"bRemove", false}, {"LevelOverride", 0}, {"PopFilter", "WorldPopOnly"}, {"Priority", 0}}},
        {"NPCBlueprintFunctionData", {{"CommandLine", ""}, {"PopFilter", "ContextPopOnly"}}}};
    const auto& rule = row.at("ActivationRule");
    const Json expected_rule = {{"QueryDictionary", Json::array()}, {"TokenStream", Json::array()},
                               {"UserDescription", rule.at("UserDescription").get<std::string>()},
                               {"AutoDescription", rule.at("AutoDescription").get<std::string>()}};
    require(row.size() == 2 && rule == expected_rule && a == expected_action, "unsupported item-use action/rule");
    return out;
}
} // namespace

std::optional<StoryTreasureRarity> story_treasure_rarity(std::string_view name) {
    for (uint8_t i = 0; i < 6; ++i)
        if (name == story_treasure_rarity_name(static_cast<StoryTreasureRarity>(i)))
            return static_cast<StoryTreasureRarity>(i);
    return std::nullopt;
}

const char* story_treasure_rarity_name(StoryTreasureRarity rarity) {
    switch (rarity) {
    case StoryTreasureRarity::Common: return "Common";
    case StoryTreasureRarity::Uncommon: return "Uncommon";
    case StoryTreasureRarity::Rare: return "Rare";
    case StoryTreasureRarity::Heroic: return "Heroic";
    case StoryTreasureRarity::Epic: return "Epic";
    case StoryTreasureRarity::Legendary: return "Legendary";
    }
    throw std::runtime_error("unsupported treasure rarity");
}

uint64_t story_treasure_id(const Json& value) {
    const auto text = value.get<std::string>();
    require(text.size() > 2 && text.size() <= 18 && text.starts_with("0x") &&
            text.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos,
            "an ID must be a nonzero hexadecimal record");
    return StoryQuestCatalog::id(value); // existing checked record parser, after lexical validation
}

std::array<double, 3> story_treasure_position(const Json& value) {
    require(value.is_array() && value.size() == 3, "a position/rotation needs three components");
    std::array<double, 3> out{};
    for (size_t i = 0; i < out.size(); ++i) {
        require(value.at(i).is_number(), "a position/rotation must be numeric");
        out[i] = value.at(i).get<double>();
        require(std::isfinite(out[i]) && std::abs(out[i]) < static_cast<double>(std::numeric_limits<int64_t>::max()),
                "a position/rotation must be finite and quantizable");
    }
    return out;
}

std::optional<StoryTreasureScope> story_treasure_scope(uint64_t quest) {
    // Exact approved maps and objectives: design/story-quests.json's item_offers,
    // docs/treasure-maps.md ("Scoped client data"). Dunir stays unavailable until
    // TabletopMountains has TreasureHunt.Common sockets.
    switch (quest) {
    case 0x5429e8cf356f1cf6ULL: return StoryTreasureScope{0x5429e8cf356f1cf7ULL, 0x5429e6dbabd90070ULL, "Riverlands"};
    case 0x5429e8cf356f1cf8ULL: return StoryTreasureScope{0x5429e8cf356f1cf9ULL, 0x5429e73d0bf4000eULL, "Riverlands"};
    case 0x5429e8cf356f1cfaULL: return StoryTreasureScope{0x5429e8cf356f1cfbULL, 0x5429e78663e30000ULL, "Desert"};
    case 0x5429e8cf356f1cfeULL: return StoryTreasureScope{0x5429e8cf356f1cffULL, 0x5429e7e3f9e80004ULL, "Tropics"};
    case 0x5429e8cf356f1d00ULL: return StoryTreasureScope{0x5429e8cf356f1d01ULL, 0x5429e80f561a0008ULL, "Jungle"};
    case 0x5429e8cf356f1d02ULL: return StoryTreasureScope{0x5429e8cf356f1d03ULL, 0x5429e87fd4bd0001ULL, "TabletopMountains"};
    default: return std::nullopt;
    }
}

void StoryQuestCatalog::load_treasure_sockets(const Json& document) {
    if (!document.contains("treasure_sockets")) return; // old design catalogs
    const auto& root = document.at("treasure_sockets");
    require(root.is_object() && root.size() == 3 && root.at("tag") == "TreasureHunt.Common", "unsupported socket fields/tag");
    require(root.at("by_biome").is_object(), "sockets must be grouped by biome");
    std::set<uint64_t> ids;
    const auto load = [&](const Json& rows, std::vector<StoryTreasureSocket>& into) {
        require(rows.is_array(), "sockets must be an array");
        for (const auto& row : rows) {
            StoryTreasureSocket socket;
            socket.id = story_treasure_id(row.at("id"));
            require(ids.insert(socket.id).second, "duplicate socket ID");
            socket.name = row.at("name").get<std::string>();
            require(!socket.name.empty(), "socket name is empty");
            socket.location_cm = story_treasure_position(row.at("location_cm"));
            socket.rotation_deg = story_treasure_position(row.at("rotation_deg"));
            socket.tags = row.at("tags").get<std::vector<std::string>>();
            require(std::find(socket.tags.begin(), socket.tags.end(), "TreasureHunt.Common") != socket.tags.end(),
                    "socket does not carry the required tag");
            if (!row.at("zoi").is_null()) socket.zoi = story_treasure_id(row.at("zoi"));
            into.push_back(std::move(socket));
        }
        std::sort(into.begin(), into.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    };
    for (const auto& [biome, rows] : root.at("by_biome").items()) {
        require(biome == "Riverlands" || biome == "TabletopMountains" || biome == "Tropics" || biome == "Jungle" ||
                biome == "Highlands" || biome == "Desert" || biome == "Default", "unsupported socket biome");
        load(rows, treasure_sockets_[biome]);
    }
    load(root.at("unmapped"), unmapped_treasure_sockets_);
}

const StoryTreasureSocket* StoryQuestCatalog::treasure_socket(std::string_view biome, uint64_t socket) const {
    const auto it = treasure_sockets_.find(std::string(biome));
    if (it == treasure_sockets_.end()) return nullptr; // no Default/unmapped fallback
    const auto& rows = it->second;
    const auto found = std::lower_bound(rows.begin(), rows.end(), socket,
                                      [](const auto& row, uint64_t id) { return row.id < id; });
    return found != rows.end() && found->id == socket ? &*found : nullptr;
}

void StoryQuestCatalog::load_treasure_settings(StoryQuest& quest, const Json& row) {
    const auto scope = story_treasure_scope(quest.id);
    size_t count = 0;
    for (size_t i = 0; i < quest.objectives.size(); ++i) {
        auto& objective = quest.objectives[i];
        const auto& source = row.at("objectives").at(i);
        if (!source.contains("treasure_map")) {
            require(objective.type != "TreasureMap", "TreasureMap objective lacks settings");
            continue;
        }
        require(scope && scope->objective == objective.id && objective.type == "TreasureMap",
                "settings outside the exact approved map scope");
        ++count;
        const auto& offers = row.at("item_offers");
        require(offers.is_array() && offers.size() == 1 && offers.at(0).at("action") == "OfferQuest" &&
                !offers.at(0).contains("root") && story_treasure_id(offers.at(0).at("item")) == scope->map_item,
                "map offer is not the exact scoped item");
        const auto& config = source.at("treasure_map");
        StoryTreasureSettings settings;
        settings.map_item = scope->map_item;
        require(config.is_object() && (config.size() == 5 ||
                (config.size() == 6 && config.contains("unavailable_reason"))), "unsupported treasure settings fields");
        require(config.at("kit_items").is_array() && !config.at("kit_items").empty(), "missing kit items");
        for (const auto& kit : config.at("kit_items")) {
            const auto id = story_treasure_id(kit);
            require(std::find(settings.kit_items.begin(), settings.kit_items.end(), id) == settings.kit_items.end(),
                    "duplicate kit item");
            settings.kit_items.push_back(id);
        }
        require(config.at("on_item_use").is_array() && !config.at("on_item_use").empty(), "missing item-use actions");
        for (const auto& entry : config.at("on_item_use")) settings.on_item_use.push_back(action(entry));
        settings.loot_pile_blueprint = config.at("loot_pile_blueprint").get<std::string>();
        require(settings.loot_pile_blueprint == "/Game/GameBlueprints/TreasureLootPile.TreasureLootPile_C",
                "unsupported loot pile blueprint");
        settings.available = config.at("available").get<bool>();
        settings.unavailable_reason = config.value("unavailable_reason", std::string{});
        const auto& rarities = config.at("rarities");
        require(rarities.is_array() && rarities.size() == 6, "exactly six rarities are required");
        for (size_t r = 0; r < settings.rarities.size(); ++r) {
            const auto& entry = rarities.at(r);
            auto& rarity = settings.rarities[r];
            const auto parsed = story_treasure_rarity(entry.at("rarity").get<std::string>());
            require(parsed && static_cast<size_t>(*parsed) == r, "rarities must be Common through Legendary, once in order");
            rarity.rarity = *parsed;
            require(entry.size() == 8 && entry.at("rewards").is_array() && !entry.at("rewards").empty(),
                    "malformed rarity settings/rewards");
            for (const auto& reward : entry.at("rewards")) rarity.rewards.push_back(story_treasure_id(reward));
            rarity.query = query(entry.at("query"), true);
            rarity.biome = entry.at("biome").get<std::string>();
            require(rarity.biome == scope->biome, "map biome does not match its exact scope");
            rarity.tracker_size_cm = positive(entry, "tracker_size_cm");
            rarity.min_item_use_distance_cm = positive(entry, "min_item_use_distance_cm");
            rarity.minimum_ghost_points = positive(entry, "minimum_ghost_points");
            rarity.skew_modifier = positive(entry, "skew_modifier");
            require(rarity.skew_modifier <= 1, "skew modifier is outside (0,1]");
        }
        const auto sockets = treasure_sockets_.find(std::string(scope->biome));
        const bool covered = sockets != treasure_sockets_.end() && !sockets->second.empty();
        require(settings.available == covered && (covered || !settings.unavailable_reason.empty()),
                "availability disagrees with the required biome sockets");
        // Activation follows socket coverage only (biomes with sockets; Dunir has none), never the
        // exported playable/server flags, so a malformed export cannot enable a map.
        quest.playable = quest.reachable = settings.available;
        objective.server = settings.available ? "treasure_map" : "none: " + settings.unavailable_reason;
        objective.treasure_map = std::move(settings);
    }
    require(!scope || count == 1, "a scoped map needs its one treasure objective");
}

} // namespace aoc::world
