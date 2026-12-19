// Holds the bodies moved out of character_customization_source.h.
// The header's own file comment explains the thing.
#include "net/world_state/character_customization_source.h"
#include "world/race_gender.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string_view>

#include <nlohmann/json.hpp>

namespace aoc::net::world_state {

namespace {

// Extracts one brace-balanced JSON object starting at `raw[start] == '{'`.
// Tracks JSON string literals and backslash escapes so braces inside string values
// never truncate the object. If the input ends mid-string (synthetic raw-byte probes
// with unescaped '"' or '\'), falls back to plain brace depth matching.
std::optional<std::string> extract_balanced_json_object(std::string_view raw, size_t start) {
    if (start >= raw.size() || raw[start] != '{') return std::nullopt;
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (size_t i = start; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                in_string = false;
            }
            continue;
        }
        if (ch == '"') {
            in_string = true;
        } else if (ch == '{') {
            ++depth;
        } else if (ch == '}' && --depth == 0) {
            return std::string(raw.substr(start, i - start + 1));
        }
    }
    if (in_string) {
        int plain_depth = 0;
        for (size_t i = start; i < raw.size(); ++i) {
            if (raw[i] == '{') {
                ++plain_depth;
            } else if (raw[i] == '}' && --plain_depth == 0) {
                return std::string(raw.substr(start, i - start + 1));
            }
        }
    }
    return std::nullopt;
}

bool looks_like_customization_object(std::string_view candidate) {
    if (candidate.size() < 2 || candidate.front() != '{' || candidate.back() != '}') return false;
    if (candidate.find("\"presetGuid\"") != std::string_view::npos) return true;
    return nlohmann::json::parse(candidate.begin(), candidate.end(), nullptr, false).is_object();
}

// Walks backwards from `pos` (inside a JSON object) to the opening '{' of the enclosing
// JSON object, skipping nested sibling objects and braces inside JSON string literals.
size_t find_enclosing_object_open(std::string_view raw, size_t pos) {
    int depth = 0;
    bool in_string = false;
    for (size_t i = pos; i > 0; --i) {
        const size_t idx = i - 1;
        const char ch = raw[idx];
        if (ch == '"') {
            size_t backslashes = 0;
            for (size_t b = idx; b > 0 && raw[b - 1] == '\\'; --b) ++backslashes;
            if ((backslashes % 2) == 0) in_string = !in_string;
            continue;
        }
        if (in_string) continue;
        if (ch == '}') {
            ++depth;
        } else if (ch == '{') {
            if (depth == 0) return idx;
            --depth;
        }
    }
    return std::string_view::npos;
}

}  // namespace

std::optional<std::string> extract_customization_json_raw(std::string_view raw) {
    // 1. Real CreateCharacterInfo / CharacterData protobuf blobs carry the JSON object
    //    as the map value of key "CustomizationDataKey" (field 1 = key, field 2 = value).
    //    Key order inside the JSON is not fixed (e.g. nlohmann::json alphabetical dumps
    //    from CreateInfoPatcher place "bIsCapeVisible" before "presetGuid", #2027).
    static constexpr std::string_view kCustomizationKey = "CustomizationDataKey";
    for (size_t key_pos = raw.find(kCustomizationKey);
         key_pos != std::string_view::npos;
         key_pos = raw.find(kCustomizationKey, key_pos + kCustomizationKey.size())) {
        const size_t after_key = key_pos + kCustomizationKey.size();
        // Fast path: protobuf map entry field 2 (tag 0x12, wire type 2) + varint length.
        if (after_key < raw.size() && static_cast<uint8_t>(raw[after_key]) == 0x12u) {
            size_t pos = after_key + 1;
            uint64_t len = 0;
            unsigned shift = 0;
            bool ok = false;
            while (pos < raw.size() && shift < 64) {
                const uint8_t byte = static_cast<uint8_t>(raw[pos++]);
                len |= static_cast<uint64_t>(byte & 0x7Fu) << shift;
                if ((byte & 0x80u) == 0) {
                    ok = true;
                    break;
                }
                shift += 7;
            }
            if (ok && len >= 2 && len <= raw.size() - pos) {
                const std::string_view payload = raw.substr(pos, static_cast<size_t>(len));
                const size_t first = payload.find_first_not_of(" \t\r\n");
                const size_t last = payload.find_last_not_of(" \t\r\n");
                if (first != std::string_view::npos && payload[first] == '{' && payload[last] == '}') {
                    const std::string_view trimmed = payload.substr(first, last - first + 1);
                    if (looks_like_customization_object(trimmed)) {
                        return std::string(trimmed);
                    }
                }
            }
        }
        // General fallback when "CustomizationDataKey" uses non-standard framing before '{'.
        const size_t scan_end = std::min(raw.size(), after_key + 16);
        const size_t brace = raw.find('{', after_key);
        if (brace != std::string_view::npos && brace < scan_end) {
            if (auto obj = extract_balanced_json_object(raw, brace); obj && looks_like_customization_object(*obj)) {
                return obj;
            }
        }
    }

    // 2. Fallback for synthetic blobs without "CustomizationDataKey": literal {"presetGuid"
    //    first, then any enclosing JSON object containing "presetGuid": at any key position.
    if (const size_t start = raw.find("{\"presetGuid\""); start != std::string_view::npos) {
        return extract_balanced_json_object(raw, start);
    }
    static constexpr std::string_view kPresetKey = "\"presetGuid\":";
    for (size_t key_pos = raw.find(kPresetKey);
         key_pos != std::string_view::npos;
         key_pos = raw.find(kPresetKey, key_pos + kPresetKey.size())) {
        const size_t start = find_enclosing_object_open(raw, key_pos);
        if (start == std::string_view::npos) continue;
        if (auto obj = extract_balanced_json_object(raw, start)) {
            if (key_pos < start + obj->size()) return obj;
        }
    }
    return std::nullopt;
}

std::optional<std::string> customization_json_of(const std::string& create_info_hex) {
    if (create_info_hex.size() % 2) return std::nullopt;
    std::string raw;
    raw.reserve(create_info_hex.size() / 2);
    for (size_t i = 0; i + 1 < create_info_hex.size(); i += 2) {
        const auto digit = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int high = digit(create_info_hex[i]), low = digit(create_info_hex[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        raw.push_back(static_cast<char>(high * 16 + low));
    }
    return extract_customization_json_raw(raw);
}

std::optional<world::CharacterCustomization> customization_of(const std::string& create_info_hex) {
    const auto json = customization_json_of(create_info_hex);
    if (!json) return std::nullopt;
    nlohmann::json document;
    try { document = nlohmann::json::parse(*json); }
    catch (const std::exception&) { return std::nullopt; }
    // Record ids are strings in the blob; floats and the seed are numbers.
    auto id = [&](const char* key) -> int64_t {
        const auto found = document.find(key);
        if (found == document.end()) return 0;
        if (found->is_string()) { try { return std::stoll(found->get<std::string>()); } catch (const std::exception&) { return 0; } }
        return found->is_number_integer() ? found->get<int64_t>() : 0;
    };
    auto number = [&](const char* key) -> float {
        const auto found = document.find(key);
        return found != document.end() && found->is_number() ? found->get<float>() : 0.0f;
    };
    auto integer = [&](const char* key) -> int32_t {
        const auto found = document.find(key);
        return found != document.end() && found->is_number_integer() ? found->get<int32_t>() : 0;
    };
    auto text = [&](const char* key) -> std::string {
        const auto found = document.find(key);
        return found != document.end() && found->is_string() ? found->get<std::string>() : std::string{};
    };
    auto named = [&](const char* key, const auto& names) -> uint8_t {
        const auto found = document.find(key);
        if (found == document.end() || !found->is_string()) return 0;
        const auto name = found->get<std::string>();
        for (size_t i = 0; i < std::size(names); ++i) if (names[i] == name) return static_cast<uint8_t>(i);
        return 0;
    };
    world::CharacterCustomization values;
    // EFCharacterCustomizationBodySections, in its own order; the blob names
    // the sections in camelCase and gives each an {x,y,z}.
    static const char* const sections[] = {
        "none", "lowerArms", "upperArms", "clavicle", "thigh", "calf", "neck",
        "lowerAbdomen", "abdomen", "chest", "hips", "size", "mouthGroup",
        "noseGroup", "eyeGroup", "browGroup", "earGroup", "jaw", "eyeSocketL",
        "eyeSocketR", "eyeInnerR", "eyeInnerL", "eyeOuterL", "eyeOuterR",
        "smilerL", "smilerR", "forehead", "cheeks", "racialGroup", "cCount"};
    if (const auto found = document.find("sectionsValues");
        found != document.end() && found->is_object()) {
        for (uint8_t key = 0; key < std::size(sections); ++key) {
            const auto entry = found->find(sections[key]);
            if (entry == found->end() || !entry->is_object()) continue;
            auto axis = [&](const char* name) {
                const auto value = entry->find(name);
                return value != entry->end() && value->is_number() ? value->get<double>() : 0.0;
            };
            values.body_sections.push_back({key, {axis("x"), axis("y"), axis("z")}});
        }
    }
    auto obj_id = [](const nlohmann::json& obj, const char* key) -> int64_t {
        const auto found = obj.find(key);
        if (found == obj.end()) return 0;
        if (found->is_string()) { try { return std::stoll(found->get<std::string>()); } catch (const std::exception&) { return 0; } }
        return found->is_number_integer() ? found->get<int64_t>() : 0;
    };
    auto obj_num = [](const nlohmann::json& obj, const char* key) -> float {
        const auto found = obj.find(key);
        return found != obj.end() && found->is_number() ? found->get<float>() : 0.0f;
    };
    auto obj_u8 = [](const nlohmann::json& obj, const char* key) -> uint8_t {
        const auto found = obj.find(key);
        if (found == obj.end() || !found->is_number_integer()) return 0;
        const auto raw = found->get<int64_t>();
        return raw >= 0 && raw <= 255 ? static_cast<uint8_t>(raw) : uint8_t{0};
    };
    if (const auto found = document.find("decalData"); found != document.end() && found->is_array()) {
        values.decals_declared = true;
        for (const auto& item : *found) {
            if (!item.is_object()) continue;
            world::CharacterCustomization::DecalEntry entry;
            entry.guid = obj_id(item, "guid");
            entry.strength = obj_num(item, "strength");
            entry.scale_u = obj_num(item, "scaleU");
            entry.scale_v = obj_num(item, "scaleV");
            entry.slot_index = obj_u8(item, "slotIndex");
            entry.merge_section_material_base = obj_id(item, "mergeSectionMaterialBase");
            entry.offset_u = obj_num(item, "offsetU");
            entry.offset_v = obj_num(item, "offsetV");
            entry.angle = obj_num(item, "angle");
            entry.color = obj_id(item, "color");
            entry.discoloration = obj_num(item, "discoloration");
            values.decals.push_back(entry);
        }
    }
    if (const auto found = document.find("decalBlendGroups"); found != document.end() && found->is_array()) {
        values.decal_blend_groups_declared = true;
        for (const auto& item : *found) {
            if (!item.is_object()) continue;
            world::CharacterCustomization::DecalBlendGroupEntry entry;
            entry.decal_appearance_guid = obj_id(item, "decalAppearanceGuid");
            entry.color_guid = obj_id(item, "colorGuid");
            entry.intensity = obj_num(item, "intensity");
            values.decal_blend_groups.push_back(entry);
        }
    }
    if (const auto found = document.find("faceMorphWeightMaps"); found != document.end() && found->is_object()) {
        values.face_morphs_declared = true;
        for (auto it = found->begin(); it != found->end(); ++it) {
            if (!it.value().is_number()) continue;
            values.face_morphs.push_back({it.key(), it.value().get<float>()});
        }
    }
    values.random_seed = integer("randomSeed");
    values.gender = named("gender", world::kGenderNames);
    values.race = named("race", world::kRaceNames);
    values.skin_color_hue = number("skinColorHue");
    values.skin_color_pigmentation = number("skinColorPigmentation");
    values.normal_detail_strength01 = number("normalDetailStrength01");
    values.normal_detail_strength02 = number("normalDetailStrength02");
    values.skin_set = integer("skinSet");
    values.eye_color = id("eyeColor");
    values.eye_shape = id("eyeShape");
    values.sclera_shape = id("scleraShape");
    values.eyebrows = id("eyebrows");
    values.head_hair = id("headHair");
    values.head_hair_root_color = id("headHairRootColor");
    values.head_hair_tip_color = id("headHairTipColor");
    values.head_hair_length = number("headHairLength");
    values.head_hair_contrast = number("headHairContrast");
    values.head_hair_gradient = number("headHairGradient");
    values.facial_hair_lip = id("facialHairLip");
    values.facial_hair_chin = id("facialHairChin");
    values.facial_hair_cheek = id("facialHairCheek");
    values.facial_hair_lip_length = number("facialHairLipLength");
    values.facial_hair_chin_length = number("facialHairChinLength");
    values.facial_hair_cheek_length = number("facialHairCheekLength");
    values.eyelash_length = number("eyelashLength");
    values.facial_hair_root_color = id("facialHairRootColor");
    values.facial_hair_tip_color = id("facialHairTipColor");
    values.facial_hair_contrast = number("facialHairContrast");
    values.facial_hair_gradient = number("facialHairGradient");
    values.racial_horns = id("racialHorns");
    values.racial_horns_length = number("racialHornsLength");
    values.nail_color = id("nailColor");
    values.nail_opacity = number("nailOpacity");
    // The two flags are the player's live choice, not the creation blob's.
    return values;
}

}  // namespace aoc::net::world_state
