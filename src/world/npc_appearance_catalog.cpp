// Holds the bodies moved out of npc_appearance_catalog.h.
// The header's own file comment explains the thing.
#include "world/npc_appearance_catalog.h"

#include "protocol/emit/character_customization_codec.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

#include <nlohmann/json.hpp>

namespace aoc::world {

NpcAppearanceCatalog NpcAppearanceCatalog::load(const std::filesystem::path& path) {
        NpcAppearanceCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        try { input >> document; } catch (const std::exception&) { return catalog; }
        if (!document.is_array()) return catalog;
        for (const auto& row : document) {
            const auto record = parse(row.value("guid", std::string{}));
            if (!record) continue;
            // What bears on the look the record wears: its body (design generator), the two things that
            // decide its race and gender when its body does not (expected_race_gender), and whether every spawn of it rolls
            // a face of its own (pick_look).
            Record facts;
            facts.body = parse(row.value("shared_guid", std::string{}));
            facts.randomizes_race_gender = row.value("randomize_race_gender", false);
            facts.randomizes_customization = row.value("randomize_customization", false);
            if (row.contains("preset_race_gender")) facts.preset = parse_pair(row.at("preset_race_gender"));
            catalog.records_.emplace(record, facts);
            const nlohmann::json* own = row.contains("retail_look") ? &row.at("retail_look") : nullptr;
            auto gear = build_gear(row, own, false);
            if (!gear.empty()) catalog.gear_.emplace(record, std::move(gear));
            // "retail_look": design generator's shared_guid, customization_bits and customization_hex.
            if (own)
                if (auto parsed = parse_look(*own, 0)) catalog.looks_.emplace(record, std::move(*parsed));
            // "class_looks": the look an actor of one Blueprint class wears when retail dresses it from a different outfit of
            // the same record than the record's first (design generator). Each carries the capture's own
            // gear, which names the outfit.
            if (row.contains("class_looks"))
                for (const auto& [cls, listed] : row.at("class_looks").items()) {
                    auto variant_gear = build_gear(row, &listed, true);
                    if (!variant_gear.empty()) catalog.class_gear_[{record, cls}] = std::move(variant_gear);
                    if (auto parsed = parse_look(listed, 0)) catalog.class_looks_[{record, cls}] = std::move(*parsed);
                }
        }
        // npc-body-looks.json: for a body, the races and genders its RaceGenderAppearanceMap holds (`race_genders`), and
        // one captured customization per race and gender the body was seen worn by (`templates`). A record whose own
        // capture is not the race and gender it should be wears the template of its body for that pair, under its own
        // shared guid (the same guid by construction: the template was captured with it). And per race and gender the
        // faces that records which randomize their customization were seen wearing (`pools`), smallest first: the order is
        // the file's and pick_look indexes it.
        // One template is ours, not retail's: a `source.borrowed` entry (design generator BORROWED) is another
        // record's capture filed for a race and gender no capture shows on the body; it reads like any other template.
        if (std::ifstream bodies_input(path.parent_path() / "npc-body-looks.json"); bodies_input) try {
            nlohmann::json bodies;
            bodies_input >> bodies;
            for (const auto& body : bodies.at("bodies")) {
                const auto shared = parse(body.value("shared_guid", std::string{}));
                if (!shared) continue;
                // A body whose map holds one race and gender is that race and gender, whoever is placed with it.
                const auto pairs = body.value("race_genders", nlohmann::json::array());
                if (pairs.size() == 1)
                    if (const auto pair = parse_pair(pairs.front())) catalog.body_pairs_[shared] = *pair;
                for (const auto& entry : body.value("templates", nlohmann::json::array())) {
                    const auto pair = parse_pair(entry);
                    auto parsed = parse_look(entry, shared);
                    if (pair && parsed)
                        catalog.templates_.emplace(TemplateKey{shared, pair->race, pair->gender}, std::move(*parsed));
                }
                for (const auto& pool : body.value("pools", nlohmann::json::array())) {
                    const auto pair = parse_pair(pool);
                    if (!pair) continue;
                    auto& faces = catalog.pools_[TemplateKey{shared, pair->race, pair->gender}];
                    for (const auto& entry : pool.value("looks", nlohmann::json::array()))
                        if (auto parsed = parse_look(entry, shared)) faces.push_back(std::move(*parsed));
                }
            }
        } catch (const std::exception&) {
            // not JSON, or not the shape the tool writes: no templates or pools, the records keep only their own captures
            catalog.body_pairs_.clear();
            catalog.templates_.clear();
            catalog.pools_.clear();
        }
        // population-appearance-overrides.json: each population asset's own modular record (asset_appearance).
        if (std::ifstream assets_input(path.parent_path() / "population-appearance-overrides.json"); assets_input) try {
            nlohmann::json assets;
            assets_input >> assets;
            for (const auto& entry : assets.at("assets")) {
                const auto asset = parse(entry.value("asset", std::string{}));
                const auto appearance = parse(entry.value("appearance", std::string{}));
                if (!asset || !appearance) continue;
                catalog.assets_[asset] = AssetLook{appearance, parse_pair(entry)};
            }
        } catch (const std::exception&) {
            catalog.assets_.clear();   // not the shape the tool writes: every asset wears its Blueprint's record
        }
        return catalog;
}

RaceGender NpcAppearanceCatalog::expected_race_gender(uint64_t appearance_record, RaceGender cls_default) const {
    const auto record = records_.find(appearance_record);
    if (record == records_.end()) return cls_default;
    if (const auto body = body_pairs_.find(record->second.body); body != body_pairs_.end()) return body->second;
    if (record->second.randomizes_race_gender) return cls_default;
    return record->second.preset ? *record->second.preset : cls_default;
}

const NpcLook* NpcAppearanceCatalog::find_look(uint64_t appearance_record, const std::string& cls,
                                               RaceGender cls_default) const {
    if (const auto it = class_looks_.find({appearance_record, cls}); it != class_looks_.end()) return &it->second;
    const RaceGender expected = expected_race_gender(appearance_record, cls_default);
    // The record's own capture is one actor's: Bandit_Healer's is a Dunir man's (the actor was a Bandit_Healer_Dunir),
    // and a Bandit_Healer, a Kaelar man by its class, does not wear it. A blob no layout describes is taken as it is.
    if (const auto it = looks_.find(appearance_record); it != looks_.end()) {
        const auto decoded = protocol::emit::CharacterCustomizationCodec::race_gender(it->second);
        if (!decoded || *decoded == expected) return &it->second;
    }
    const auto record = records_.find(appearance_record);
    if (record == records_.end() || !record->second.body) return nullptr;
    const auto it = templates_.find(TemplateKey{record->second.body, expected.race, expected.gender});
    return it == templates_.end() ? nullptr : &it->second;
}

const NpcLook* NpcAppearanceCatalog::pick_look(uint64_t appearance_record, const std::string& cls, RaceGender cls_default,
                                               uint64_t key) const {
    const auto record = records_.find(appearance_record);
    // A look of the actor's class is the class's whatever the record randomizes (find_look's first rule), and a record that
    // names no body has no pool.
    if (record != records_.end() && record->second.randomizes_customization && record->second.body &&
        class_looks_.find({appearance_record, cls}) == class_looks_.end()) {
        const RaceGender expected = expected_race_gender(appearance_record, cls_default);
        const auto pool = pools_.find(TemplateKey{record->second.body, expected.race, expected.gender});
        if (pool != pools_.end() && pool->second.size() >= 2)
            return &pool->second[static_cast<size_t>(key % pool->second.size())];
    }
    return find_look(appearance_record, cls, cls_default);
}

std::optional<NpcLook> NpcAppearanceCatalog::parse_look(const nlohmann::json& look, uint64_t shared_guid) {
    NpcLook parsed;
    parsed.shared_appearance_guid = shared_guid ? shared_guid : parse(look.value("shared_guid", std::string{}));
    parsed.customization_bits = look.value("customization_bits", 0u);
    const auto hex = look.value("customization_hex", std::string{});
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        parsed.customization.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    if (parsed.shared_appearance_guid && parsed.customization.size() * 8 >= parsed.customization_bits) return parsed;
    return std::nullopt;
}

// {"race": "Dunir", "gender": "Female"}, the names design generator writes (world/race_gender.h) for a
// record's preset, a body's `race_genders` and a template.
std::optional<RaceGender> NpcAppearanceCatalog::parse_pair(const nlohmann::json& object) {
    if (!object.is_object()) return std::nullopt;
    const auto race = parse_race(object.value("race", std::string{}));
    const auto gender = parse_gender(object.value("gender", std::string{}));
    if (!race || !gender) return std::nullopt;
    return RaceGender{*race, *gender};
}

// `listing`: a retail_look (or class_looks entry) whose gear lists the capture's pieces, in its order and with its slots
// (design generator). Retail files a bandit's dagger under slot 4, which no name rule finds, so where the
// capture lists a piece its slot and its place in the array are the capture's. `by_listing`: the record has several
// outfits and retail dressed this actor from the one that holds the listed pieces, not the first.
std::vector<AppearanceEntry> NpcAppearanceCatalog::build_gear(const nlohmann::json& row, const nlohmann::json* listing,
                                                              bool by_listing) {
    std::vector<AppearanceEntry> gear;
    std::map<uint64_t, uint8_t> retail_slot;
    std::vector<uint64_t> retail_order;
    if (listing)
        for (const auto& listed : listing->value("gear", nlohmann::json::array())) {
            const auto guid = parse(listed.value("guid", std::string{}));
            retail_slot[guid] = static_cast<uint8_t>(listed.value("slot", 0));
            retail_order.push_back(guid);
        }
    // One outfit per record in the data seen so far; taking the first that carries anything keeps a later multi-outfit
    // record working rather than silently dressing nobody.
    for (const auto& outfit : row.value("outfits", nlohmann::json::array())) {
        if (by_listing && !retail_order.empty()) {
            const auto holds = [&](const nlohmann::json& piece) { return parse(piece.value("guid", std::string{})) == retail_order[0]; };
            const auto pieces = outfit.value("gear", nlohmann::json::array());
            if (std::none_of(pieces.begin(), pieces.end(), holds)) continue;
        }
        for (const auto& piece : outfit.value("gear", nlohmann::json::array())) {
            AppearanceEntry entry;
            entry.record_guid = parse(piece.value("guid", std::string{}));
            entry.type_id = parse(piece.value("type_id", std::string{}));
            entry.equip_slot = slot_of(piece.value("name", std::string{}));
            if (const auto listed = retail_slot.find(entry.record_guid); listed != retail_slot.end())
                entry.equip_slot = listed->second;
            if (!entry.record_guid || !entry.type_id || entry.equip_slot == kNoSlot) continue;
            // One piece per slot. QST_Helmlord_Avenmoor names its greaves from two of the record's offsets, and a slot
            // claimed twice is a body part dressed twice.
            const auto taken = [&](const AppearanceEntry& worn) { return worn.equip_slot == entry.equip_slot; };
            if (std::none_of(gear.begin(), gear.end(), taken)) gear.push_back(entry);
        }
        if (!gear.empty()) break;
    }
    // Retail's order: stable, so pieces the capture does not list keep theirs, after the listed ones.
    std::stable_sort(gear.begin(), gear.end(), [&](const AppearanceEntry& x, const AppearanceEntry& y) {
        const auto rank = [&](const AppearanceEntry& e) {
            const auto at = std::find(retail_order.begin(), retail_order.end(), e.record_guid);
            return at - retail_order.begin();
        };
        return rank(x) < rank(y);
    });
    return gear;
}

uint8_t NpcAppearanceCatalog::slot_of(const std::string& name) {
        const auto cut = name.rfind('_');
        if (cut == std::string::npos) return kNoSlot;
        const auto suffix = name.substr(cut + 1);
        // Retail's NPC streams put the head piece in slot 0, never in 1: slot 0 for 3 847 gear entries across the 7 941 captured
        // NPCAppearanceComponent opens, slot 1 for none (design generator --scan).
        if (suffix == "Head" || suffix == "Head0") return 0;
        if (suffix == "Chest" || suffix == "Torso") return 2;  // Chest
        if (suffix == "Forearms") return 3;                    // Wrists
        if (suffix == "Hands") return 4;
        if (suffix == "Legs") return 5;
        if (suffix == "Feet" || suffix == "Boots") return 6;
        if (suffix == "Shoulders") return 7;
        if (suffix == "Back") return 8;
        if (suffix == "Waist") return 9;                       // Belt
        // Node_CitizenshipManager_Outfit names its pieces HeavyTorso_0A, HeavyLegs_0A, ...: the slot ends the name
        // before a two-hex-digit variant (design/npc-appearances.json:737).
        if (suffix.size() == 2 && std::isxdigit(static_cast<unsigned char>(suffix[0])) &&
            std::isxdigit(static_cast<unsigned char>(suffix[1]))) {
            const auto base = name.substr(0, cut);
            const auto ends = [&](const char* tail) {
                const std::string t = tail;
                return base.size() >= t.size() && base.compare(base.size() - t.size(), t.size(), t) == 0;
            };
            if (ends("Head")) return 0;   // slot 0, as above
            if (ends("Torso")) return 2;
            if (ends("Hands")) return 4;
            if (ends("Legs")) return 5;
            if (ends("Boots")) return 6;
            if (ends("Shoulders")) return 7;
            if (ends("Waist")) return 9;
        }
        if (name.find("_Weapon_") != std::string::npos) {
            if (name.find("bow_2H_") != std::string::npos) return 17;  // Ranged
            // Retail puts the Construct Tank's shield (Gear_Weapon_Shield_0H_Tank, 0x5429e5969e9208e4)
            // in slot 16 (design/npc-appearances.json:2548-2551).
            if (name.find("_OH_") != std::string::npos ||
                name.find("_0H_") != std::string::npos) return 16;     // Secondary
            if (name.find("_1H_") != std::string::npos ||
                name.find("_2H_") != std::string::npos) return 15;     // Primary
        }
        return kNoSlot;
}

bool NpcAppearanceCatalog::keeps_record(std::string_view mesh, bool has_look) {
    // config/monsters/blueprints/Bandit_Fighter.json:343 (/Game/Characters/Skeleton/SK_PC_MASTER.0) and
    // Nurse_Pelomneh.json:276 (/Game/Characters/PC/Base_Mesh/Male/DUN/SK_DUN_M_A_0_PREVIEW_ONLY.0, a placeholder body
    // whose record no capture gives a customization).
    const bool player_race_body = mesh.starts_with("/Game/Characters/Skeleton/SK_PC_MASTER") ||
                                  mesh.starts_with("/Game/Characters/PC/");
    return player_race_body || has_look;
}

uint64_t NpcAppearanceCatalog::parse(const std::string& text) {
        if (text.empty()) return 0;
        try { return std::stoull(text, nullptr, 0); }
        catch (const std::exception&) { return 0; }
}

}  // namespace aoc::world
