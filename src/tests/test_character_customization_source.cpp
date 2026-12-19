// What the client's creation blob decodes to: every branch of the hex reader,
// the literal {"presetGuid" marker and its brace match, and every JSON field
// group (record ids, floats, int32s, the race/gender name tables and the
// 29-entry body-section table) at the edges of each limit.
#include "net/world_state/character_customization_source.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using aoc::net::world_state::customization_json_of;
using aoc::net::world_state::customization_of;
using aoc::world::CharacterCustomization;

namespace {

// EFCharacterCustomizationBodySections in the module's own order; index i is
// the byte the section is stored under, and body_sections carries that byte.
const char* const kSections[] = {
    "none", "lowerArms", "upperArms", "clavicle", "thigh", "calf", "neck",
    "lowerAbdomen", "abdomen", "chest", "hips", "size", "mouthGroup",
    "noseGroup", "eyeGroup", "browGroup", "earGroup", "jaw", "eyeSocketL",
    "eyeSocketR", "eyeInnerR", "eyeInnerL", "eyeOuterL", "eyeOuterR",
    "smilerL", "smilerR", "forehead", "cheeks", "racialGroup"};
static_assert(std::size(kSections) == 29);

std::string hex_of(const std::string& raw) {
    static const char* const digits = "0123456789abcdef";
    std::string out;
    out.reserve(raw.size() * 2);
    for (const char c : raw) {
        const auto byte = static_cast<unsigned char>(c);
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0f]);
    }
    return out;
}

std::string recase(const std::string& raw, bool every_other) {
    std::string out = raw;
    for (size_t i = 0; i < out.size(); ++i) {
        if (every_other && (i % 2)) continue;
        const char c = out[i];
        if (c >= 'a' && c <= 'f') out[i] = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

std::string byte_of(int value) {
    std::string out(1, '\0');
    out[0] = static_cast<char>(static_cast<unsigned char>(value));
    return out;
}

}  // namespace

int main() {
    // ---- the hex reader: every nibble, both cases, and the two rejections.
    // Byte values 0x7b and 0x7d are left out: they are the braces the marker
    // match counts, so a brace inside the string would never close.
    for (int value = 0; value < 256; ++value) {
        if (value == 0x7b || value == 0x7d) continue;
        const std::string raw = std::string("{\"presetGuid\":\"") + byte_of(value) + "\"}";
        const auto read = customization_json_of(hex_of(raw));
        assert(read.has_value() && *read == raw);   // exact bytes back
        // The same blob in upper case and in alternating case reads the same.
        const auto upper = customization_json_of(recase(hex_of(raw), false));
        const auto mixed = customization_json_of(recase(hex_of(raw), true));
        assert(upper.has_value() && *upper == raw);
        assert(mixed.has_value() && *mixed == raw);
    }

    // Odd lengths never reach the digit table; the first pair is 0..15 in
    // both cases and nothing else is a hex digit.
    assert(!customization_json_of(""));
    assert(!customization_json_of("0"));
    assert(!customization_json_of("f"));
    assert(!customization_json_of("zz"));
    assert(!customization_json_of("ZZ"));
    assert(!customization_json_of("0x"));        // a 0x prefix is not a digit
    assert(!customization_json_of("G0"));
    assert(!customization_json_of(":0"));        // ':' is one past '9'
    assert(!customization_json_of("@0"));        // '@' is one below 'A'
    assert(!customization_json_of("`0"));        // '`' is one below 'a'
    assert(!customization_json_of("/0"));
    assert(!customization_json_of("-0"));
    assert(!customization_json_of(" 0"));
    // Even length, but the trailing digit is what makes it odd.
    const std::string whole = hex_of("{\"presetGuid\":\"a\"}");
    assert(customization_json_of(whole).has_value());
    assert(!customization_json_of(whole + "f"));
    assert(!customization_json_of("0" + whole));
    assert(!customization_json_of("0x" + whole));   // even, but 'x' is not hex

    // ---- the marker: a literal `{"presetGuid"`, key-order-independent objects, and the matching brace.
    assert(!customization_json_of(hex_of("{\"presetGuid2\":\"x\"}")));
    assert(!customization_json_of(hex_of("{\"presetGuid \" : \"x\"}")));   // no literal match
    assert(customization_json_of(hex_of("{\"a\":1,\"presetGuid\":\"x\"}")).value_or("") ==
           "{\"a\":1,\"presetGuid\":\"x\"}");  // #2027: presetGuid may appear at any key position
    assert(!customization_json_of(hex_of("{\"presetGuid\":\"x\"")));         // unclosed
    assert(!customization_json_of(hex_of("{\"presetGuid\":\"x\",\"d\":[{\"a\":1},{\"b\":2}]")));
    assert(!customization_json_of(hex_of("not json at all")));

    // Framing bytes before the object are skipped, and the blob continues past
    // the closing brace: the first matching object is the whole answer.
    const std::string with_frame = std::string("\x0a\x2b\x0c") + "{\"presetGuid\":\"x\"}TRAILING";
    assert(customization_json_of(hex_of(with_frame)).value_or("y") == "{\"presetGuid\":\"x\"}");
    const std::string two_objects = "{\"presetGuid\":\"first\"}{\"presetGuid\":\"second\"}";
    assert(customization_json_of(hex_of(two_objects)).value_or("z") == "{\"presetGuid\":\"first\"}");
    // Nested braces balance: the decal objects come along and nothing is cut.
    const std::string nested = "{\"presetGuid\":\"x\",\"decalData\":[{\"a\":{\"b\":[1,2]}}],\"randomSeed\":5}";
    assert(customization_json_of(hex_of(nested)).value_or("w") == nested);
    // A null customization is a well-formed optional holding the defaults.
    {
        const auto values = customization_of(hex_of("{\"presetGuid\":null}"));
        assert(values.has_value() && *values == CharacterCustomization{});
    }

    // ---- the race and gender name tables, name by name, in order.
    const char* const races[] = {"Kaelar", "Vaelune", "Vek", "Renkai",
                                 "Empyrean", "Pyrai", "Dunir", "Nikua", "Tulnar"};
    static_assert(std::size(races) == 9);
    for (size_t i = 0; i < std::size(races); ++i) {
        const auto values = customization_of(hex_of(std::string("{\"presetGuid\":\"x\",\"race\":\"")
                                                    + races[i] + "\"}"));
        assert(values && values->race == static_cast<uint8_t>(i));
    }
    {
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"Female\"}"))->race == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"\"}"))->race == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":1}"))->race == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"Male\"}"))->gender == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"Female\"}"))->gender == 1);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"female\"}"))->gender == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"Male2\"}"))->gender == 0);
        assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":0}"))->gender == 0);
    }

    // ---- type dispatch: which JSON kind feeds which reader, all in one blob.
    // Ids take a numeric string through stoll or a number through get<int64_t>;
    // the float readers take any number but not a string, a bool or null; the
    // int32 readers take an integer only.
    {
        const std::string blob =
            "{\"presetGuid\":\"x\","
            "\"skinColorHue\":2,\"skinColorPigmentation\":\"0.5\","
            "\"normalDetailStrength01\":true,\"normalDetailStrength02\":null,"
            "\"skinSet\":7,\"randomSeed\":5.5,\"race\":1,\"gender\":null,"
            "\"eyeColor\":42,\"eyeShape\":3.5,\"scleraShape\":true,\"eyebrows\":null,"
            "\"headHair\":[1,2],\"headHairRootColor\":{\"a\":1},\"headHairTipColor\":\"12x\","
            "\"facialHairLip\":\"\",\"facialHairChin\":\"-7\","
            "\"facialHairCheek\":\"9223372036854775807\","
            "\"facialHairRootColor\":\"9223372036854775808\"}";
        const auto values = customization_of(hex_of(blob));
        assert(values.has_value());
        assert(values->skin_color_hue == 2.0f);        // an integer is a number
        assert(values->skin_color_pigmentation == 0.0f);  // a numeric string is not
        assert(values->normal_detail_strength01 == 0.0f);  // a bool is not a number
        assert(values->normal_detail_strength02 == 0.0f);  // neither is null
        assert(values->skin_set == 7);
        assert(values->random_seed == 0);              // 5.5 is not an integer
        assert(values->race == 0 && values->gender == 0);
        assert(values->eye_color == 42);               // integer id
        assert(values->eye_shape == 0);                // 3.5 is not an integer
        assert(values->sclera_shape == 0);             // bool
        assert(values->eyebrows == 0);                 // null
        assert(values->head_hair == 0);                // array
        assert(values->head_hair_root_color == 0);     // object
        assert(values->head_hair_tip_color == 12);     // stoll stops at 'x'
        assert(values->facial_hair_lip == 0);          // nothing to convert
        assert(values->facial_hair_chin == -7);        // a signed numeric string
        assert(values->facial_hair_cheek == 9223372036854775807LL);
        assert(values->facial_hair_root_color == 0);   // out of int64 range
    }

    // ---- the full blob, every field carrying a distinct value.
    const std::string blob =
        "{\"presetGuid\":\"0123456789ABCDEF\",\"randomSeed\":17078,"
        "\"race\":\"Tulnar\",\"gender\":\"Female\","
        "\"skinColorHue\":0.25,\"skinColorPigmentation\":0.5,"
        "\"normalDetailStrength01\":1.0,\"normalDetailStrength02\":0.125,\"skinSet\":3,"
        "\"eyeColor\":\"1111111111111111111\",\"eyeShape\":\"2222222222222222222\","
        "\"scleraShape\":\"3333333333333333333\",\"eyebrows\":\"4444444444444444444\","
        "\"headHair\":\"6064631912527953920\",\"headHairRootColor\":\"6666666666666666666\","
        "\"headHairTipColor\":\"7777777777777777777\","
        "\"headHairLength\":0.375,\"headHairContrast\":0.625,\"headHairGradient\":0.75,"
        "\"facialHairLip\":\"8888888888888888888\",\"facialHairChin\":\"999999999999999999\","
        "\"facialHairCheek\":\"1010101010101010101\","
        "\"facialHairLipLength\":0.0625,\"facialHairChinLength\":0.875,"
        "\"facialHairCheekLength\":0.9375,\"eyelashLength\":0.3125,"
        "\"facialHairRootColor\":\"1111111111111111112\","
        "\"facialHairTipColor\":\"1212121212121212121\","
        "\"facialHairContrast\":0.6875,\"facialHairGradient\":0.1875,"
        "\"racialHorns\":\"1313131313131311313\",\"racialHornsLength\":0.4375,"
        "\"nailColor\":\"1414141414141414141\",\"nailOpacity\":0.5625,"
        "\"bIsHelmetVisible\":false,\"bIsCapeVisible\":false,"
        "\"decalData\":[],\"decalBlendGroups\":[],\"faceMorphWeightMaps\":{},"
        "\"sectionsValues\":{"
        "\"none\":{\"x\":1,\"y\":2,\"z\":3},"
        "\"thigh\":{\"x\":0.125,\"y\":0.25,\"z\":0.375},"
        "\"chest\":{\"x\":-0.5,\"y\":0,\"z\":1},"
        "\"mouthGroup\":{},"
        "\"noseGroup\":\"not-an-object\","
        "\"browGroup\":null,"
        "\"earGroup\":5,"
        "\"jaw\":{\"y\":0.125},"
        "\"unknownSection\":{\"x\":9},"
        "\"racialGroup\":{\"x\":0.25,\"y\":0.5,\"z\":0.75}}}";

    {
        const auto values = customization_of(hex_of(blob));
        assert(values.has_value());
        const auto& v = *values;
        assert(v.random_seed == 17078);
        assert(v.race == 8 && v.gender == 1);          // Tulnar, Female
        assert(v.skin_color_hue == 0.25f);
        assert(v.skin_color_pigmentation == 0.5f);
        assert(v.normal_detail_strength01 == 1.0f);
        assert(v.normal_detail_strength02 == 0.125f);
        assert(v.skin_set == 3);
        assert(v.eye_color == 1111111111111111111LL);
        assert(v.eye_shape == 2222222222222222222LL);
        assert(v.sclera_shape == 3333333333333333333LL);
        assert(v.eyebrows == 4444444444444444444LL);
        assert(v.head_hair == 6064631912527953920LL);
        assert(v.head_hair_root_color == 6666666666666666666LL);
        assert(v.head_hair_tip_color == 7777777777777777777LL);
        assert(v.head_hair_length == 0.375f);
        assert(v.head_hair_contrast == 0.625f);
        assert(v.head_hair_gradient == 0.75f);
        assert(v.facial_hair_lip == 8888888888888888888LL);
        assert(v.facial_hair_chin == 999999999999999999LL);
        assert(v.facial_hair_cheek == 1010101010101010101LL);
        assert(v.facial_hair_lip_length == 0.0625f);
        assert(v.facial_hair_chin_length == 0.875f);
        assert(v.facial_hair_cheek_length == 0.9375f);
        assert(v.eyelash_length == 0.3125f);
        assert(v.facial_hair_root_color == 1111111111111111112LL);
        assert(v.facial_hair_tip_color == 1212121212121212121LL);
        assert(v.facial_hair_contrast == 0.6875f);
        assert(v.facial_hair_gradient == 0.1875f);
        assert(v.racial_horns == 1313131313131311313LL);
        assert(v.racial_horns_length == 0.4375f);
        assert(v.nail_color == 1414141414141414141LL);
        assert(v.nail_opacity == 0.5625f);
        // The two flags are the player's live choice, not the blob's, and the
        // body record is left to the client's own.
        assert(v.helmet_visible && v.cape_visible);
        assert(v.shared_appearance_guid == 0 && v.shared_appearance_type == 0);

        // Six of the 29 names are objects: none(0), thigh(4), chest(9),
        // mouthGroup(12), jaw(17), racialGroup(28). noseGroup, browGroup and
        // earGroup are not objects and unknownSection is not in the table, so
        // all four are dropped; the keys come out ascending.
        const uint8_t keys[] = {0, 4, 9, 12, 17, 28};
        const std::array<double, 3> axes[] = {
            {1, 2, 3}, {0.125, 0.25, 0.375}, {-0.5, 0, 1}, {0, 0, 0},
            {0, 0.125, 0}, {0.25, 0.5, 0.75}};
        assert(v.body_sections.size() == std::size(keys));
        for (size_t i = 0; i < v.body_sections.size(); ++i) {
            assert(v.body_sections[i].first == keys[i]);
            assert(v.body_sections[i].second == axes[i]);
        }
        // jaw has no x and no z, and mouthGroup has none at all: 0, not a miss.
        assert(v.body_sections[4].second[0] == 0.0 && v.body_sections[4].second[2] == 0.0);
        // The sum of the parts: 1 + 0.125 - 0.5 + 0 + 0 + 0.25 and so on.
        double sum_x = 0, sum_y = 0, sum_z = 0;
        for (const auto& section : v.body_sections) {
            sum_x += section.second[0];
            sum_y += section.second[1];
            sum_z += section.second[2];
        }
        assert(sum_x == 0.875 && sum_y == 2.875 && sum_z == 5.125);

        // The reader is a pure function of the blob: the same bytes in
        // alternating upper/lower case hex decode to the same values. (Hex it
        // once -- hex_of is an encoder, and encoding the hex text again would
        // hand the reader the ASCII of the digits, not the blob.)
        const auto again = customization_of(recase(hex_of(blob), true));
        assert(again.has_value());
        assert(*again == v);
    }

    // ---- the body-section table itself: all 29 names, each carrying its own
    // index as x, so a swapped or dropped name lands on the wrong key.
    {
        std::string all = "{\"presetGuid\":\"x\",\"sectionsValues\":{";
        for (size_t i = 0; i < std::size(kSections); ++i) {
            if (i) all += ',';
            all += std::string("\"") + kSections[i] + "\":{\"x\":" + std::to_string(i + 1)
                 + ",\"y\":0,\"z\":0}";
        }
        all += "}}";
        const auto values = customization_of(hex_of(all));
        assert(values.has_value() && values->body_sections.size() == std::size(kSections));
        for (size_t i = 0; i < values->body_sections.size(); ++i) {
            assert(values->body_sections[i].first == static_cast<uint8_t>(i));
            assert(values->body_sections[i].second[0] == static_cast<double>(i + 1));
            assert(values->body_sections[i].second[1] == 0.0);
        }
    }

    // ---- sectionsValues must be an object; the loop is over the table, not
    // over what the blob happened to send.
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":[]}"))->body_sections.empty());
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":null}"))->body_sections.empty());
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":7}"))->body_sections.empty());
    {
        // A float is a number, so it fills an axis just like a double.
        const auto values = customization_of(
            hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"jaw\":{\"x\":0.5}}}"));
        assert(values && values->body_sections.size() == 1);
        assert(values->body_sections[0].first == 17);
        assert(values->body_sections[0].second[0] == 0.5);
        assert(values->body_sections[0].second[1] == 0.0);
    }

    // ---- #1283: cCount (index 29), DecalData, DecalBlendGroups, and FaceMorphWeightMaps (including empty declarations).
    {
        const auto empty_declared = customization_of(hex_of(
            "{\"presetGuid\":\"x\",\"decalData\":[],\"decalBlendGroups\":[],\"faceMorphWeightMaps\":{},"
            "\"sectionsValues\":{\"cCount\":{\"x\":0.25,\"y\":0.5,\"z\":0.75}}}"));
        assert(empty_declared.has_value());
        assert(empty_declared->decals_declared && empty_declared->decals.empty());
        assert(empty_declared->decal_blend_groups_declared && empty_declared->decal_blend_groups.empty());
        assert(empty_declared->face_morphs_declared && empty_declared->face_morphs.empty());
        assert(empty_declared->body_sections.size() == 1 && empty_declared->body_sections[0].first == 29);
        assert(empty_declared->body_sections[0].second[0] == 0.25);

        const auto full = customization_of(hex_of(
            "{\"presetGuid\":\"x\","
            "\"decalData\":[{\"guid\":\"12345\",\"strength\":0.75,\"scaleU\":1.0,\"scaleV\":2.0,"
            "\"slotIndex\":3,\"mergeSectionMaterialBase\":\"67890\",\"offsetU\":0.1,\"offsetV\":-0.2,"
            "\"angle\":0.5,\"color\":\"99999\",\"discoloration\":0.25}],"
            "\"decalBlendGroups\":[{\"decalAppearanceGuid\":\"111\",\"colorGuid\":\"222\",\"intensity\":0.8}],"
            "\"faceMorphWeightMaps\":{\"nose_Bridge_Hooked_0\":0.42,\"temples_Width\":-0.5,\"racial_2\":1.0}}"));
        assert(full.has_value());
        assert(full->decals.size() == 1 && full->decals[0].guid == 12345 && full->decals[0].slot_index == 3
               && full->decals[0].merge_section_material_base == 67890 && full->decals[0].color == 99999);
        assert(full->decal_blend_groups.size() == 1 && full->decal_blend_groups[0].decal_appearance_guid == 111
               && full->decal_blend_groups[0].color_guid == 222);
        assert(full->face_morphs.size() == 3);
    }

    // ---- #2027: alphabetical JSON keys (e.g. CreateInfoPatcher nlohmann::json::dump) under CustomizationDataKey
    // and braces inside JSON string values survive extraction intact.
    {
        const std::string sorted_json =
            "{\"bIsCapeVisible\":true,\"bIsHelmetVisible\":false,\"class\":\"Rogue\","
            "\"eyeColor\":\"1111111111111111111\",\"gender\":\"Female\",\"headHair\":\"6064631912527953920\","
            "\"note\":\"brace}inside\\\"string\",\"presetGuid\":\"0\",\"race\":\"Dunir\","
            "\"randomSeed\":4242,\"sectionsValues\":{\"jaw\":{\"x\":0.25,\"y\":-0.5,\"z\":0.75}},"
            "\"skinColorHue\":0.25}";
        // Protobuf map entry: field 1 = "CustomizationDataKey", field 2 = sorted_json.
        std::string pb_entry;
        pb_entry.push_back('\x0a');
        pb_entry.push_back(static_cast<char>(20));
        pb_entry += "CustomizationDataKey";
        pb_entry.push_back('\x12');
        size_t len = sorted_json.size();
        while (len >= 0x80) {
            pb_entry.push_back(static_cast<char>((len & 0x7Fu) | 0x80u));
            len >>= 7;
        }
        pb_entry.push_back(static_cast<char>(len));
        pb_entry += sorted_json;
        pb_entry += "TRAILING_PROTO_BYTES";

        const auto extracted_pb = customization_json_of(hex_of(pb_entry));
        assert(extracted_pb.has_value() && *extracted_pb == sorted_json);
        const auto parsed_pb = customization_of(hex_of(pb_entry));
        assert(parsed_pb.has_value());
        assert(parsed_pb->race == 6 && parsed_pb->gender == 1);  // Dunir, Female
        assert(parsed_pb->random_seed == 4242);
        assert(parsed_pb->eye_color == 1111111111111111111LL);
        assert(parsed_pb->head_hair == 6064631912527953920LL);
        assert(parsed_pb->skin_color_hue == 0.25f);
        assert(parsed_pb->body_sections.size() == 1 && parsed_pb->body_sections[0].first == 17);
        assert((parsed_pb->body_sections[0].second == std::array<double, 3>{0.25, -0.5, 0.75}));

        // Same alphabetically-sorted JSON without protobuf CustomizationDataKey framing (fallback path).
        const auto extracted_raw = customization_json_of(hex_of("PREFIX" + sorted_json + "SUFFIX"));
        assert(extracted_raw.has_value() && *extracted_raw == sorted_json);
    }

    // ---- a blob the extractor rejects stays rejected all the way through.
    assert(!customization_of(hex_of("{\"presetGuid2\":\"x\"}")));
    assert(!customization_of("0badc0de"));
    assert(!customization_of(hex_of("{\"presetGuid\":")));
    assert(!customization_of(hex_of("{\"presetGuid\"}")));   // marker, no value: a parse error
    assert(!customization_of(hex_of("{\"presetGuid\"x}")));

    std::cout << "test_character_customization_source: 29 body sections, "
                 "9 races, 2 genders, hex and JSON edges verified\n";
    return 0;
}
