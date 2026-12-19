// The characters of the two starting areas (world/starter_npc_catalog.h): the catalog read from
// design/starter-npcs.json, the lookup of a population row's character, and the dressing of a placement with what
// the character has in retail.
#include "world/starter_npc_catalog.h"

#include "world/npc_display_name.h"
#include "world/npc_face.h"
#include "world/standing_spots.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace aoc::world {

uint64_t StarterNpcCatalog::record_id(const nlohmann::json& value) {
    const auto text = value.get<std::string>();
    size_t used = 0;
    const uint64_t id = std::stoull(text, &used, 0);
    if (used != text.size()) throw std::runtime_error("not a record id: " + text);
    return id;
}

StarterNpcCatalog StarterNpcCatalog::from_json(const nlohmann::json& document) {
    StarterNpcCatalog catalog;
    catalog.open_dialogue_pid_ = record_id(document.at("open_dialogue_pid"));
    const auto places = document.value("places", nlohmann::json::array());
    for (auto it = places.begin(); it != places.end(); ++it) {
        const auto& row = *it;
        StarterPlace place;
        // The layout generator keys its places by name and supplies an anchor rather than a radius.
        place.key = places.is_object() ? it.key() : row.at("key").get<std::string>();
        place.region = row.value("region", std::string{});
        place.name = row.value("name", std::string{});
        place.x_cm = row.value("x_cm", 0.0);
        place.y_cm = row.value("y_cm", 0.0);
        if (places.is_object() && row.contains("anchor_cm")) {
            place.x_cm = row.at("anchor_cm").at(0).get<double>();
            place.y_cm = row.at("anchor_cm").at(1).get<double>();
        }
        place.radius_cm = row.value("radius_cm", 0.0);
        catalog.places_.push_back(std::move(place));
    }
    const auto whole = document.value("whole_slots", nlohmann::json::object());
    for (auto it = whole.begin(); it != whole.end(); ++it) {
        if (!it->is_number() || !(it->get<double>() > 0 && it->get<double>() < 100))
            throw std::runtime_error(it.key() + ": a whole slot that is not part of a hundred");
        catalog.whole_slots_.insert(it.key());
    }
    for (const auto& row : document.at("npcs")) {
        StarterNpc npc;
        npc.key = row.at("key").get<std::string>();
        npc.spawn = record_id(row.at("spawn"));
        if (row.contains("asset")) npc.asset = record_id(row.at("asset"));
        npc.record = row.value("record", std::string{});
        npc.name = row.value("name", std::string{});
        npc.place = row.value("place", std::string{});
        npc.stands = row.value("stands", std::string{});
        npc.population_yaw = npc.stands == "node-layouts" &&
                             row.value("provenance", nlohmann::json::object()).value("population_yaw", false);
        // A plot NPC stands where its plot spawns it (PlotActors): no position of its own.
        if (npc.stands != "plot") {
            const auto& at = row.at("position_cm");
            npc.x_cm = at.at(0).get<double>();
            npc.y_cm = at.at(1).get<double>();
            npc.z_cm = at.at(2).get<double>();
        }
        npc.yaw_deg = row.value("yaw_deg", 0.0);
        npc.retail_class = row.value("retail_class", std::string{});
        npc.class_path = row.value("class_path", std::string{});
        npc.alias_of = row.value("alias_of", std::string{});
        // The race and gender of the retail class an alias row stands in for (design generator):
        // the Blueprint it is imported as has the class's name and not its BaseCharacterInfo.
        if (row.contains("class_race") || row.contains("class_gender")) {
            const auto race = parse_race(row.value("class_race", std::string{}));
            const auto gender = parse_gender(row.value("class_gender", std::string{}));
            if (!race || !gender) throw std::runtime_error(npc.key + ": a class race or gender that is not one");
            npc.class_race_gender = RaceGender{*race, *gender};
        }
        if (row.contains("appearance")) npc.appearance = record_id(row.at("appearance"));
        npc.appearance_name = row.value("appearance_name", std::string{});
        if (row.contains("voice")) npc.voice = record_id(row.at("voice"));
        npc.voice_name = row.value("voice_name", std::string{});
        // The generator writes them only when set (design generator), so a present field of
        // zero, or an idle animation the enum does not have, is a file that is wrong and not a default.
        if (row.contains("emote_anim")) {
            npc.emote_anim = record_id(row.at("emote_anim"));
            if (!npc.emote_anim) throw std::runtime_error(npc.key + ": an emote of zero");
        }
        if (row.contains("idle_anim")) {
            const auto& value = row.at("idle_anim");
            const int64_t idle = value.is_number_integer() ? value.get<int64_t>() : 0;
            if (idle < 1 || idle >= kIdleAnimationMax)
                throw std::runtime_error(npc.key + ": an idle animation outside ECharacterIdle's 1..28");
            npc.idle_anim = static_cast<uint8_t>(idle);   // range-checked above
        }
        if (row.contains("icd")) {
            const auto& icd_row = row.at("icd");
            StarterNpcIcd icd;
            icd.id = record_id(icd_row.at("id"));
            icd.name = icd_row.value("name", std::string{});
            icd.radius_cm = icd_row.value("radius_cm", 0.0);
            icd.tolerance_cm = icd_row.value("tolerance_cm", 0.0);
            for (const auto& input_row : icd_row.value("inputs", nlohmann::json::array())) {
                StarterNpcIcd::Input input;
                input.zone = input_row.at("zone").get<int32_t>();
                input.pid = record_id(input_row.at("pid"));
                input.pid_name = input_row.value("pid_name", std::string{});
                if (input.zone < 0 || input.zone > 3) throw std::runtime_error(npc.key + ": an input past the fourth");
                icd.inputs.push_back(std::move(input));
            }
            npc.icd = std::move(icd);
        }
        if (row.contains("dialogue_root")) npc.dialogue_root = record_id(row.at("dialogue_root"));
        npc.dialogue_root_name = row.value("dialogue_root_name", std::string{});
        for (const auto& quest_row : row.value("offered_quests", nlohmann::json::array())) {
            StarterNpcQuest quest;
            quest.quest = record_id(quest_row.at("quest"));
            const auto node = quest_row.value("node", std::string{});
            if (!node.empty()) quest.node = record_id(quest_row.at("node"));
            quest.quest_name = quest_row.value("quest_name", std::string{});
            quest.node_name = quest_row.value("node_name", std::string{});
            npc.offered_quests.push_back(std::move(quest));
        }
        npc.row = row.value("row", std::string{});
        npc.slot = row.value("slot", std::string{});
        npc.slot_percent = row.value("slot_percent", 100.0);
        if (!std::isfinite(npc.x_cm) || !std::isfinite(npc.y_cm) || !std::isfinite(npc.yaw_deg))
            throw std::runtime_error(npc.key + ": a position that is no number");
        if (npc.name.size() > 96) throw std::runtime_error(npc.key + ": a name longer than a nameplate takes");
        if (catalog.by_key_.count(npc.key)) throw std::runtime_error(npc.key + ": listed twice");
        catalog.by_key_[npc.key] = catalog.npcs_.size();
        // A plot NPC is one per instance (what it says does not depend on the plot); it has no position
        // for `find` to match, so it has its own index.
        if (npc.stands == "plot") {
            if (!catalog.by_plot_spawn_.emplace(npc.spawn, catalog.npcs_.size()).second)
                throw std::runtime_error(npc.key + ": a plot NPC of this instance is listed twice");
        } else {
            catalog.by_spawn_.emplace(npc.spawn, catalog.npcs_.size());
        }
        catalog.npcs_.push_back(std::move(npc));
    }
    return catalog;
}

StarterNpcCatalog StarterNpcCatalog::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return {};
    return from_json(nlohmann::json::parse(input));
}

const StarterPlace* StarterNpcCatalog::place(const std::string& key) const {
    for (const auto& each : places_)
        if (each.key == key) return &each;
    return nullptr;
}

void StarterNpcCatalog::merge(const std::filesystem::path& supplement) {
    std::ifstream input(supplement);
    if (!input) throw std::runtime_error("missing starter NPC supplement: " + supplement.string());
    nlohmann::json document;
    input >> document;
    auto extra = from_json(document);
    if (open_dialogue_pid_ && open_dialogue_pid_ != extra.open_dialogue_pid_)
        throw std::runtime_error("starter NPC supplement open_dialogue_pid mismatch");

    // Build every index on a private candidate. Even a late duplicate cannot partly poison the live base.
    auto merged = *this;
    if (!merged.open_dialogue_pid_) merged.open_dialogue_pid_ = extra.open_dialogue_pid_;
    for (auto& npc : extra.npcs_) {
        const auto index = merged.npcs_.size();
        if (!merged.by_key_.emplace(npc.key, index).second)
            throw std::runtime_error(npc.key + ": starter NPC supplement key listed twice");
        if (npc.stands == "plot") {
            if (!merged.by_plot_spawn_.emplace(npc.spawn, index).second)
                throw std::runtime_error("duplicate starter NPC plot spawn in supplement");
        } else {
            merged.by_spawn_.emplace(npc.spawn, index);
        }
        merged.npcs_.push_back(std::move(npc));
    }
    for (auto& place : extra.places_)
        if (!merged.place(place.key)) merged.places_.push_back(std::move(place));
    merged.whole_slots_.insert(extra.whole_slots_.begin(), extra.whole_slots_.end());
    *this = std::move(merged);
}

const StarterNpc* StarterNpcCatalog::find(uint64_t spawn, double x_cm, double y_cm) const {
    const StarterNpc* best = nullptr;
    double best_distance = kMatchCm;
    const auto [first, last] = by_spawn_.equal_range(spawn);
    for (auto it = first; it != last; ++it) {
        const auto& npc = npcs_[it->second];
        const double distance = StandingSpots::gap_cm(npc.x_cm, npc.y_cm, x_cm, y_cm);
        if (distance <= best_distance) {
            best = &npc;
            best_distance = distance;
        }
    }
    return best;
}

const StarterNpcIcd::Input* StarterNpcCatalog::teleport_input(const StarterNpc& npc, const ActionTeleportCatalog& teleports,
                                                              std::optional<int32_t> zone) {
    if (!npc.icd) return nullptr;
    for (const auto& input : npc.icd->inputs) {
        if (zone && input.zone != *zone) continue;
        if (teleports.for_pid(input.pid)) return &input;
    }
    return nullptr;
}

bool dress_starter_npc(NpcPlacement& placement, const StarterNpc& npc, const StarterNpcCatalog& catalog,
                       const NpcAppearanceCatalog* outfits, bool dialogue_opens, bool viewer_maps,
                       const ActionTeleportCatalog* teleports) {
    if (is_name(npc.name)) placement.display_name = npc.name;
    if (!npc.population_yaw) placement.yaw_deg = npc.yaw_deg;
    // A row is one asset's: the other alternative of its slot (the gender_mix villager of the other gender, the unarmed
    // guard of an armed one's spot) is found by the same spawn and spot but is not the row's character, and keeps its own
    // record for dress_npc_face to give it (NpcAppearanceCatalog::asset_appearance) -- where the catalog has one. With
    // population-appearance-overrides.json missing, or no record for that asset, nothing could give it one, and it is
    // dressed in the row's look, as before the file.
    const bool rows_asset = !npc.asset || !placement.definition_guid || npc.asset == placement.definition_guid || !outfits ||
                            outfits->asset_appearance(placement.definition_guid) == 0;
    if (npc.appearance && rows_asset) {
        // The look suits the race and gender the character is: its retail class's when the row stands in for one
        // (the Gateway sentries are Quest_NPC_Master here and a Female class there), else the Blueprint's own. A record
        // that randomizes its customization gives it one face of its body's pool, by the spawn it stands in
        // (NpcAppearanceCatalog::pick_look, world/npc_face.h): two villagers of one record do not share a face.
        const RaceGender wearer = npc.class_race_gender ? *npc.class_race_gender
                                : placement.monster_definition ? placement.monster_definition->race_gender : RaceGender{};
        wear_appearance_record(placement, npc.appearance, placement.archetype, wearer, outfits);
    }
    // Retail fills InteractInfo for every character a population record stands, one that cannot be talked to
    // included (the villagers of fixtures/reference trace pkt24, 153 and 180 have no ICD and send h28 h31 h32 h34 h35).
    placement.interact_info.pop_instance = npc.spawn;
    // The character that stands, as the client is told it: the row's asset, or the placement's own when the row is its
    // slot's other alternative's (that character is not the row's, and neither is its asset).
    placement.interact_info.pop_asset = rows_asset && npc.asset ? npc.asset : placement.definition_guid;
    placement.interact_info.voice = npc.voice;
    give_starter_idle(placement, npc);
    const auto* talk = npc.dialogue_root && dialogue_opens ? catalog.dialogue_input(npc) : nullptr;
    const auto* teleport = teleports ? StarterNpcCatalog::teleport_input(npc, *teleports) : nullptr;
    if (!talk && !teleport) return false;
    NpcPlacement::Interactable interaction;
    interaction.component_def = npc.icd->id;
    std::vector<protocol::emit::InteractionMapEntry> entries;
    for (const auto* input : {talk, teleport}) {
        if (!input || interaction.inputs[static_cast<size_t>(input->zone)]) continue;
        interaction.inputs[static_cast<size_t>(input->zone)] = input->pid;
        entries.push_back({input->zone, true});
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    if (viewer_maps) {
        interaction.visible = entries;
        interaction.gameplay = entries;
    } else {
        interaction.visible.emplace();
        interaction.gameplay.emplace();
    }
    placement.interactable = std::move(interaction);
    return true;
}

}  // namespace aoc::world
