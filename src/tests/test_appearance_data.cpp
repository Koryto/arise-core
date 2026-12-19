// Character customization JSON parser and UE5 wire-format serializer.
#include "net/character/appearance_data.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using aoc::net::CharacterCustomizationData;
using aoc::net::parse_customization_json;
using aoc::net::serialize_customization_to_wire;
using aoc::net::build_appearance_payload_bits;

int main() {
    // Default constructor initializes all fields to SDK and module defaults.
    {
        CharacterCustomizationData d;
        assert(d.preset_guid == 0);
        assert(d.random_seed == 0);
        assert(d.skin_color_hue == 0.5f);
        assert(d.skin_color_pigmentation == 0.5f);
        assert(d.normal_detail_strength01 == 0.0f);
        assert(d.normal_detail_strength02 == 0.0f);
        assert(d.skin_set == 0);
        assert(d.eye_color == 0);
        assert(d.eye_shape == 0);
        assert(d.sclera_shape == 0);
        assert(d.eyebrows == 0);
        assert(d.head_hair == 0);
        assert(d.head_hair_root_color == 0);
        assert(d.head_hair_tip_color == 0);
        assert(d.head_hair_length == 0.5f);
        assert(d.head_hair_contrast == 0.5f);
        assert(d.head_hair_gradient == 0.5f);
        assert(d.facial_hair_lip == 0);
        assert(d.facial_hair_chin == 0);
        assert(d.facial_hair_cheek == 0);
        assert(d.facial_hair_lip_length == 0.0f);
        assert(d.facial_hair_chin_length == 0.0f);
        assert(d.facial_hair_cheek_length == 0.0f);
        assert(d.eyelash_length == 0.5f);
        assert(d.facial_hair_root_color == 0);
        assert(d.facial_hair_tip_color == 0);
        assert(d.facial_hair_contrast == 0.5f);
        assert(d.facial_hair_gradient == 0.5f);
        assert(d.racial_horns == 0);
        assert(d.racial_horns_length == 0.0f);
        assert(d.nail_color == 0);
        assert(d.nail_opacity == 0.0f);
        assert(d.is_helmet_visible == true);
        assert(d.is_cape_visible == true);
        assert(d.gender_enum == 0);
        assert(d.race_enum == 0);
        assert(d.class_enum == 0);
        assert(d.force_hide_held_items == false);
    }

    // Rejects empty inputs, whitespace-only strings, and non-object JSON without mutating target.
    {
        CharacterCustomizationData d;
        d.preset_guid = 999;
        assert(!parse_customization_json(std::string(""), d));
        assert(d.preset_guid == 999);

        assert(!parse_customization_json(std::string("   \t\r\n"), d));
        assert(d.preset_guid == 999);

        assert(!parse_customization_json(std::string("[1, 2, 3]"), d));
        assert(d.preset_guid == 999);

        assert(!parse_customization_json(std::string("\"presetGuid\": 100"), d));
        assert(d.preset_guid == 999);

        assert(!parse_customization_json(std::string("12345"), d));
        assert(d.preset_guid == 999);

        assert(!parse_customization_json(std::string("true"), d));
        assert(d.preset_guid == 999);
    }

    // Empty JSON object resets every field to its documented parser default.
    {
        CharacterCustomizationData d;
        d.preset_guid = 123;
        d.random_seed = 456;
        d.skin_color_hue = 0.1f;
        d.skin_color_pigmentation = 0.2f;
        d.normal_detail_strength01 = 0.3f;
        d.normal_detail_strength02 = 0.4f;
        d.skin_set = 5;
        d.eye_color = 10;
        d.eye_shape = 11;
        d.sclera_shape = 12;
        d.eyebrows = 13;
        d.head_hair = 20;
        d.head_hair_root_color = 21;
        d.head_hair_tip_color = 22;
        d.head_hair_length = 0.8f;
        d.head_hair_contrast = 0.9f;
        d.head_hair_gradient = 0.7f;
        d.facial_hair_lip = 30;
        d.facial_hair_chin = 31;
        d.facial_hair_cheek = 32;
        d.facial_hair_lip_length = 0.6f;
        d.facial_hair_chin_length = 0.7f;
        d.facial_hair_cheek_length = 0.8f;
        d.eyelash_length = 0.9f;
        d.facial_hair_root_color = 33;
        d.facial_hair_tip_color = 34;
        d.facial_hair_contrast = 0.1f;
        d.facial_hair_gradient = 0.2f;
        d.racial_horns = 40;
        d.racial_horns_length = 0.5f;
        d.nail_color = 50;
        d.nail_opacity = 0.6f;
        d.is_helmet_visible = false;
        d.is_cape_visible = false;
        d.gender_enum = 5;
        d.race_enum = 5;
        d.class_enum = 5;
        d.force_hide_held_items = true;

        assert(parse_customization_json(std::string("  \t\r\n{\n}"), d));
        assert(d.preset_guid == 0);
        assert(d.random_seed == 0);
        assert(d.skin_color_hue == 0.5f);
        assert(d.skin_color_pigmentation == 0.5f);
        assert(d.normal_detail_strength01 == 0.0f);
        assert(d.normal_detail_strength02 == 0.0f);
        assert(d.skin_set == 0);
        assert(d.eye_color == 0);
        assert(d.eye_shape == 0);
        assert(d.sclera_shape == 0);
        assert(d.eyebrows == 0);
        assert(d.head_hair == 0);
        assert(d.head_hair_root_color == 0);
        assert(d.head_hair_tip_color == 0);
        assert(d.head_hair_length == 0.5f);
        assert(d.head_hair_contrast == 0.5f);
        assert(d.head_hair_gradient == 0.5f);
        assert(d.facial_hair_lip == 0);
        assert(d.facial_hair_chin == 0);
        assert(d.facial_hair_cheek == 0);
        assert(d.facial_hair_lip_length == 0.0f);
        assert(d.facial_hair_chin_length == 0.0f);
        assert(d.facial_hair_cheek_length == 0.0f);
        assert(d.eyelash_length == 0.5f);
        assert(d.facial_hair_root_color == 0);
        assert(d.facial_hair_tip_color == 0);
        assert(d.facial_hair_contrast == 0.5f);
        assert(d.facial_hair_gradient == 0.5f);
        assert(d.racial_horns == 0);
        assert(d.racial_horns_length == 0.0f);
        assert(d.nail_color == 0);
        assert(d.nail_opacity == 0.0f);
        assert(d.is_helmet_visible == true);
        assert(d.is_cape_visible == true);
        assert(d.gender_enum == 0);
        assert(d.race_enum == 0);
        assert(d.class_enum == 0);
        assert(d.force_hide_held_items == false);
    }

    // Parses all 38 customization fields from well-formed JSON into their distinct values.
    {
        const std::string full_json =
            "{\n"
            "  \"presetGuid\": 10000000001,\n"
            "  \"randomSeed\": 42001,\n"
            "  \"skinColorHue\": 0.125,\n"
            "  \"skinColorPigmentation\": 0.875,\n"
            "  \"normalDetailStrength01\": 0.25,\n"
            "  \"normalDetailStrength02\": 0.75,\n"
            "  \"skinSet\": 7,\n"
            "  \"eyeColor\": 20000000001,\n"
            "  \"eyeShape\": 20000000002,\n"
            "  \"scleraShape\": 20000000003,\n"
            "  \"eyebrows\": 20000000004,\n"
            "  \"headHair\": 30000000001,\n"
            "  \"headHairRootColor\": 30000000002,\n"
            "  \"headHairTipColor\": 30000000003,\n"
            "  \"headHairLength\": 0.625,\n"
            "  \"headHairContrast\": 0.375,\n"
            "  \"headHairGradient\": 0.8125,\n"
            "  \"facialHairLip\": 40000000001,\n"
            "  \"facialHairChin\": 40000000002,\n"
            "  \"facialHairCheek\": 40000000003,\n"
            "  \"facialHairLipLength\": 0.0625,\n"
            "  \"facialHairChinLength\": 0.1875,\n"
            "  \"facialHairCheekLength\": 0.3125,\n"
            "  \"eyelashLength\": 0.4375,\n"
            "  \"facialHairRootColor\": 40000000004,\n"
            "  \"facialHairTipColor\": 40000000005,\n"
            "  \"facialHairContrast\": 0.5625,\n"
            "  \"facialHairGradient\": 0.6875,\n"
            "  \"racialHorns\": 50000000001,\n"
            "  \"racialHornsLength\": 0.9375,\n"
            "  \"nailColor\": 60000000001,\n"
            "  \"nailOpacity\": 0.5,\n"
            "  \"bIsHelmetVisible\": false,\n"
            "  \"bIsCapeVisible\": false,\n"
            "  \"bForceHideHeldItems\": true,\n"
            "  \"gender\": \"Female\",\n"
            "  \"race\": \"Dunir\",\n"
            "  \"class\": \"Bard\"\n"
            "}";

        CharacterCustomizationData d;
        assert(parse_customization_json(full_json, d));
        assert(d.preset_guid == 10000000001LL);
        assert(d.random_seed == 42001);
        assert(d.skin_color_hue == 0.125f);
        assert(d.skin_color_pigmentation == 0.875f);
        assert(d.normal_detail_strength01 == 0.25f);
        assert(d.normal_detail_strength02 == 0.75f);
        assert(d.skin_set == 7);
        assert(d.eye_color == 20000000001LL);
        assert(d.eye_shape == 20000000002LL);
        assert(d.sclera_shape == 20000000003LL);
        assert(d.eyebrows == 20000000004LL);
        assert(d.head_hair == 30000000001LL);
        assert(d.head_hair_root_color == 30000000002LL);
        assert(d.head_hair_tip_color == 30000000003LL);
        assert(d.head_hair_length == 0.625f);
        assert(d.head_hair_contrast == 0.375f);
        assert(d.head_hair_gradient == 0.8125f);
        assert(d.facial_hair_lip == 40000000001LL);
        assert(d.facial_hair_chin == 40000000002LL);
        assert(d.facial_hair_cheek == 40000000003LL);
        assert(d.facial_hair_lip_length == 0.0625f);
        assert(d.facial_hair_chin_length == 0.1875f);
        assert(d.facial_hair_cheek_length == 0.3125f);
        assert(d.eyelash_length == 0.4375f);
        assert(d.facial_hair_root_color == 40000000004LL);
        assert(d.facial_hair_tip_color == 40000000005LL);
        assert(d.facial_hair_contrast == 0.5625f);
        assert(d.facial_hair_gradient == 0.6875f);
        assert(d.racial_horns == 50000000001LL);
        assert(d.racial_horns_length == 0.9375f);
        assert(d.nail_color == 60000000001LL);
        assert(d.nail_opacity == 0.5f);
        assert(d.is_helmet_visible == false);
        assert(d.is_cape_visible == false);
        assert(d.force_hide_held_items == true);
        assert(d.gender_enum == 1);  // Female -> 1
        assert(d.race_enum == 7);    // Dunir -> 7
        assert(d.class_enum == 6);   // Bard -> 6
    }

    // Parses both quoted string and bare number integers, handles negatives, and defaults non-numeric values.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"presetGuid\": \"9876543210\"}"), d));
        assert(d.preset_guid == 9876543210LL);

        assert(parse_customization_json(std::string("{\"presetGuid\": 9876543210}"), d));
        assert(d.preset_guid == 9876543210LL);

        assert(parse_customization_json(std::string("{\"presetGuid\": -42}"), d));
        assert(d.preset_guid == -42LL);

        assert(parse_customization_json(std::string("{\"presetGuid\": \"not_a_number\"}"), d));
        assert(d.preset_guid == 0LL);

        assert(parse_customization_json(std::string("{\"presetGuid\": \"\"}"), d));
        assert(d.preset_guid == 0LL);

        assert(parse_customization_json(std::string("{\"presetGuid\":\t \"777\"}"), d));
        assert(d.preset_guid == 777LL);
    }

    // Parses positive, negative, and scientific-notation floats, and falls back to default on invalid values.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"skinColorHue\": -0.25}"), d));
        assert(d.skin_color_hue == -0.25f);

        assert(parse_customization_json(std::string("{\"skinColorHue\": 2.5e-1}"), d));
        assert(d.skin_color_hue == 0.25f);

        assert(parse_customization_json(std::string("{\"skinColorHue\": \"invalid_hue\"}"), d));
        assert(d.skin_color_hue == 0.5f);

        assert(parse_customization_json(std::string("{\"skinColorHue\": true}"), d));
        assert(d.skin_color_hue == 0.5f);
    }

    // Parses boolean true/false literals and falls back to respective defaults on unexpected tokens.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"bIsHelmetVisible\": true, \"bIsCapeVisible\": false, \"bForceHideHeldItems\": true}"), d));
        assert(d.is_helmet_visible == true);
        assert(d.is_cape_visible == false);
        assert(d.force_hide_held_items == true);

        assert(parse_customization_json(std::string("{\"bIsHelmetVisible\": false, \"bIsCapeVisible\": true, \"bForceHideHeldItems\": false}"), d));
        assert(d.is_helmet_visible == false);
        assert(d.is_cape_visible == true);
        assert(d.force_hide_held_items == false);

        assert(parse_customization_json(std::string("{\"bIsHelmetVisible\": 1, \"bIsCapeVisible\": \"true\", \"bForceHideHeldItems\": 99}"), d));
        assert(d.is_helmet_visible == true);
        assert(d.is_cape_visible == true);
        assert(d.force_hide_held_items == false);
    }

    // Maps gender names Male and Female, defaults unknown names to 0, and falls back to integer values.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"gender\": \"Male\"}"), d));
        assert(d.gender_enum == 0);

        assert(parse_customization_json(std::string("{\"gender\": \"Female\"}"), d));
        assert(d.gender_enum == 1);

        assert(parse_customization_json(std::string("{\"gender\": \"UnknownGender\"}"), d));
        assert(d.gender_enum == 0);

        assert(parse_customization_json(std::string("{\"gender\": 1}"), d));
        assert(d.gender_enum == 1);

        assert(parse_customization_json(std::string("{\"gender\": 2}"), d));
        assert(d.gender_enum == 2);
    }

    // Maps all nine canonical race strings, handles unknown race names, and supports numeric race IDs.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"race\": \"Kaelar\"}"), d));
        assert(d.race_enum == 2);

        assert(parse_customization_json(std::string("{\"race\": \"Vaelune\"}"), d));
        assert(d.race_enum == 3);

        assert(parse_customization_json(std::string("{\"race\": \"Pyrai\"}"), d));
        assert(d.race_enum == 4);

        assert(parse_customization_json(std::string("{\"race\": \"Renkai\"}"), d));
        assert(d.race_enum == 5);

        assert(parse_customization_json(std::string("{\"race\": \"Empyreans\"}"), d));
        assert(d.race_enum == 6);

        assert(parse_customization_json(std::string("{\"race\": \"Dunir\"}"), d));
        assert(d.race_enum == 7);

        assert(parse_customization_json(std::string("{\"race\": \"Empyrean\"}"), d));
        assert(d.race_enum == 8);

        // UTF-8 encoding of Niküa: \xC3\xBC
        assert(parse_customization_json(std::string("{\"race\": \"Nik\xC3\xBC""a\"}"), d));
        assert(d.race_enum == 9);

        assert(parse_customization_json(std::string("{\"race\": \"Tulnar\"}"), d));
        assert(d.race_enum == 10);

        assert(parse_customization_json(std::string("{\"race\": \"UnknownRace\"}"), d));
        assert(d.race_enum == 0);

        assert(parse_customization_json(std::string("{\"race\": 8}"), d));
        assert(d.race_enum == 8);
    }

    // Maps all eight canonical class archetype strings, handles unknown class names, and supports numeric class IDs.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"class\": \"Fighter\"}"), d));
        assert(d.class_enum == 0);

        assert(parse_customization_json(std::string("{\"class\": \"Tank\"}"), d));
        assert(d.class_enum == 1);

        assert(parse_customization_json(std::string("{\"class\": \"Mage\"}"), d));
        assert(d.class_enum == 2);

        assert(parse_customization_json(std::string("{\"class\": \"Cleric\"}"), d));
        assert(d.class_enum == 3);

        assert(parse_customization_json(std::string("{\"class\": \"Rogue\"}"), d));
        assert(d.class_enum == 4);

        assert(parse_customization_json(std::string("{\"class\": \"Ranger\"}"), d));
        assert(d.class_enum == 5);

        assert(parse_customization_json(std::string("{\"class\": \"Bard\"}"), d));
        assert(d.class_enum == 6);

        assert(parse_customization_json(std::string("{\"class\": \"Summoner\"}"), d));
        assert(d.class_enum == 7);

        assert(parse_customization_json(std::string("{\"class\": \"Paladin\"}"), d));
        assert(d.class_enum == 0);

        assert(parse_customization_json(std::string("{\"class\": 5}"), d));
        assert(d.class_enum == 5);
    }

    // String extractor returns empty on missing closing quotes or unquoted string values.
    {
        CharacterCustomizationData d;
        assert(parse_customization_json(std::string("{\"race\": \"Dunir}"), d));
        assert(d.race_enum == 0);

        assert(parse_customization_json(std::string("{\"race\": Dunir}"), d));
        assert(d.race_enum == 0);
    }

    // Serializes 36 wire fields in SDK declaration order to exactly 198 bytes (1584 bits) verified via ue5 readers.
    {
        CharacterCustomizationData d;
        d.preset_guid = 0x0123456789ABCDEFLL;
        d.random_seed = 0x12345678;
        d.skin_color_hue = 0.125f;
        d.skin_color_pigmentation = 0.875f;
        d.normal_detail_strength01 = 0.25f;
        d.normal_detail_strength02 = 0.75f;
        d.skin_set = 19;
        d.eye_color = 0x1122334455667788LL;
        d.eye_shape = 0x2233445566778899LL;
        d.sclera_shape = 0x33445566778899AALL;
        d.eyebrows = 0x445566778899AABBLL;
        d.head_hair = 0x5566778899AABBCCLL;
        d.head_hair_root_color = 0x66778899AABBCCDDLL;
        d.head_hair_tip_color = 0x778899AABBCCDDEELL;
        d.head_hair_length = 0.625f;
        d.head_hair_contrast = 0.375f;
        d.head_hair_gradient = 0.8125f;
        d.facial_hair_lip = 0x0818283848586878LL;
        d.facial_hair_chin = 0x1929394959697989LL;
        d.facial_hair_cheek = 0x2A3A4A5A6A7A8A9ALL;
        d.facial_hair_lip_length = 0.0625f;
        d.facial_hair_chin_length = 0.1875f;
        d.facial_hair_cheek_length = 0.3125f;
        d.eyelash_length = 0.4375f;
        d.facial_hair_root_color = 0x3B4B5B6B7B8B9BBALL;
        d.facial_hair_tip_color = 0x4C5C6C7C8C9CCBBDLL;
        d.facial_hair_contrast = 0.5625f;
        d.facial_hair_gradient = 0.6875f;
        d.racial_horns = 0x5D6D7D8D9D0D1D2DLL;
        d.racial_horns_length = 0.9375f;
        d.nail_color = 0x6E7E8E9E0E1E2E3ELL;
        d.nail_opacity = 0.5f;
        d.is_helmet_visible = true;
        d.is_cape_visible = false;

        std::vector<uint8_t> wire;
        serialize_customization_to_wire(d, wire);
        assert(wire.size() == 198);

        const auto* data = wire.data();
        const auto len = wire.size();
        size_t at = 0;

        auto read_float_at = [&](size_t& bit_off) -> float {
            uint32_t raw = static_cast<uint32_t>(ue5::read_bits(data, len, bit_off, 32));
            float f = 0.0f;
            std::memcpy(&f, &raw, sizeof(f));
            return f;
        };

        // 1. preset_guid (uint64, 64 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.preset_guid));
        // 2. random_seed (uint32, 32 bits)
        assert(ue5::read_bits(data, len, at, 32) == static_cast<uint32_t>(d.random_seed));
        // 3. skin_color_hue (float, 32 bits)
        assert(read_float_at(at) == d.skin_color_hue);
        // 4. skin_color_pigmentation (float, 32 bits)
        assert(read_float_at(at) == d.skin_color_pigmentation);
        // 5. normal_detail_strength01 (float, 32 bits)
        assert(read_float_at(at) == d.normal_detail_strength01);
        // 6. normal_detail_strength02 (float, 32 bits)
        assert(read_float_at(at) == d.normal_detail_strength02);
        // 7. skin_set (uint32, 32 bits)
        assert(ue5::read_bits(data, len, at, 32) == static_cast<uint32_t>(d.skin_set));

        // 8-11. eyes and eyebrows (4 x uint64, 256 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.eye_color));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.eye_shape));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.sclera_shape));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.eyebrows));

        // 12-14. head hair guids (3 x uint64, 192 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.head_hair));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.head_hair_root_color));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.head_hair_tip_color));
        // 15-17. head hair sliders (3 x float, 96 bits)
        assert(read_float_at(at) == d.head_hair_length);
        assert(read_float_at(at) == d.head_hair_contrast);
        assert(read_float_at(at) == d.head_hair_gradient);

        // 18-20. facial hair guids (3 x uint64, 192 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.facial_hair_lip));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.facial_hair_chin));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.facial_hair_cheek));
        // 21-24. facial hair and eyelash lengths (4 x float, 128 bits)
        assert(read_float_at(at) == d.facial_hair_lip_length);
        assert(read_float_at(at) == d.facial_hair_chin_length);
        assert(read_float_at(at) == d.facial_hair_cheek_length);
        assert(read_float_at(at) == d.eyelash_length);
        // 25-26. facial hair colors (2 x uint64, 128 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.facial_hair_root_color));
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.facial_hair_tip_color));
        // 27-28. facial hair contrast and gradient (2 x float, 64 bits)
        assert(read_float_at(at) == d.facial_hair_contrast);
        assert(read_float_at(at) == d.facial_hair_gradient);

        // 29-30. racial horns and length (uint64 + float, 96 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.racial_horns));
        assert(read_float_at(at) == d.racial_horns_length);

        // 31-32. nail color and opacity (uint64 + float, 96 bits)
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(d.nail_color));
        assert(read_float_at(at) == d.nail_opacity);

        // 33-34. empty TArrays DecalData and DecalBlendGroups (2 x uint32 count=0, 64 bits)
        assert(ue5::read_bits(data, len, at, 32) == 0);
        assert(ue5::read_bits(data, len, at, 32) == 0);

        // 35-36. visibility booleans (2 x uint8, 16 bits)
        assert(ue5::read_bits(data, len, at, 8) == 1);
        assert(ue5::read_bits(data, len, at, 8) == 0);

        // Total bits read equals total bits written
        assert(at == wire.size() * 8);
        assert(at == 1584);
    }

    // Verifies visibility flag encoding, output vector clearing, and RepSkip field invariance.
    {
        CharacterCustomizationData d;
        d.is_helmet_visible = false;
        d.is_cape_visible = true;

        std::vector<uint8_t> wire(64, 0xEE);
        serialize_customization_to_wire(d, wire);
        assert(wire.size() == 198);

        const auto* data = wire.data();
        const auto len = wire.size();
        size_t at = 196 * 8;
        assert(ue5::read_bits(data, len, at, 8) == 0);
        assert(ue5::read_bits(data, len, at, 8) == 1);
        assert(at == 1584);

        CharacterCustomizationData d_repskip = d;
        d_repskip.gender_enum = 1;
        d_repskip.race_enum = 8;
        d_repskip.class_enum = 5;
        d_repskip.force_hide_held_items = true;

        std::vector<uint8_t> wire_repskip;
        serialize_customization_to_wire(d_repskip, wire_repskip);
        assert(wire == wire_repskip);
    }

    // Mode 0 of build_appearance_payload_bits emits 0 bits and clears the output buffer.
    {
        CharacterCustomizationData d;
        std::vector<uint8_t> out_bits = {0xAA, 0xBB, 0xCC};
        uint32_t bits = build_appearance_payload_bits(d, 128, 10, 20, out_bits);
        assert(bits == 0);
        assert(out_bits.empty());
    }

    std::cout << "appearance data: 198 wire bytes, 36 fields, mode 0 payload\n";
    return 0;
}
