// Character customization source edges: hex nibble rejection boundaries, marker and brace matching, JSON type limits and refusals, reverse section ordering, and appearance validation limits.
#include "net/world_state/character_customization_source.h"
#include "world/appearance.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::net::world_state::customization_json_of;
using aoc::net::world_state::customization_of;
using aoc::world::AppearanceEntry;
using aoc::world::CharacterCustomization;
using aoc::world::HeldItemEntry;

namespace {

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

const char* const kSections[] = {
    "none", "lowerArms", "upperArms", "clavicle", "thigh", "calf", "neck",
    "lowerAbdomen", "abdomen", "chest", "hips", "size", "mouthGroup",
    "noseGroup", "eyeGroup", "browGroup", "earGroup", "jaw", "eyeSocketL",
    "eyeSocketR", "eyeInnerR", "eyeInnerL", "eyeOuterL", "eyeOuterR",
    "smilerL", "smilerR", "forehead", "cheeks", "racialGroup"};
static_assert(std::size(kSections) == 29);

}  // namespace

int main() {
    // ---- 1. Hex reader: invalid nibbles just outside bounds on low and high positions, odd lengths, and mid-stream rejection
    // Boundary characters just below and above '0'..'9', 'A'..'F', 'a'..'f':
    // '/' (0x2F), ':' (0x3A), '@' (0x40), 'G' (0x47), '`' (0x60), 'g' (0x67).
    assert(!customization_json_of("0/"));
    assert(!customization_json_of("0:"));
    assert(!customization_json_of("0@"));
    assert(!customization_json_of("0G"));
    assert(!customization_json_of("0`"));
    assert(!customization_json_of("0g"));
    assert(!customization_json_of("a/"));
    assert(!customization_json_of("a:"));
    assert(!customization_json_of("a@"));
    assert(!customization_json_of("aG"));
    assert(!customization_json_of("a`"));
    assert(!customization_json_of("ag"));
    assert(!customization_json_of("F/"));
    assert(!customization_json_of("F:"));
    assert(!customization_json_of("F@"));
    assert(!customization_json_of("FG"));
    assert(!customization_json_of("F`"));
    assert(!customization_json_of("Fg"));

    assert(!customization_json_of("/f"));
    assert(!customization_json_of(":f"));
    assert(!customization_json_of("@f"));
    assert(!customization_json_of("Gf"));
    assert(!customization_json_of("`f"));
    assert(!customization_json_of("gf"));
    assert(!customization_json_of("/F"));
    assert(!customization_json_of(":F"));
    assert(!customization_json_of("@F"));
    assert(!customization_json_of("GF"));
    assert(!customization_json_of("`F"));
    assert(!customization_json_of("gF"));

    assert(!customization_json_of("1"));
    assert(!customization_json_of("123"));
    assert(!customization_json_of("12345"));
    assert(!customization_json_of("0123456789a"));

    assert(!customization_json_of(hex_of("{\"presetGuid\":\"") + "0g" + hex_of("\"}")));
    assert(!customization_json_of(hex_of("{\"presetGuid\":\"") + "g0" + hex_of("\"}")));
    assert(!customization_json_of(hex_of("{\"presetGuid\":\"") + ":0" + hex_of("\"}")));
    assert(!customization_json_of(hex_of("{\"presetGuid\":\"") + "0:" + hex_of("\"}")));

    // ---- 2. Marker search and brace matching: balanced braces inside values, deep nesting, prior braces, trailing braces, and unclosed blocks
    const std::string balanced_raw = "{\"presetGuid\":\"{balanced}\"}";
    const auto balanced_res = customization_json_of(hex_of(balanced_raw));
    assert(balanced_res.has_value());
    assert(*balanced_res == balanced_raw);

    const std::string double_balanced = "{\"presetGuid\":\"{{}}\"}";
    const auto double_res = customization_json_of(hex_of(double_balanced));
    assert(double_res.has_value());
    assert(*double_res == double_balanced);

    const std::string deep_raw = "{\"presetGuid\":{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":1}}}}}}";
    const auto deep_res = customization_json_of(hex_of(deep_raw));
    assert(deep_res.has_value());
    assert(*deep_res == deep_raw);

    const std::string prior_braces = "{\"skip_me\":{\"sub\":[1,2]}}{\"presetGuid\":\"found_me\"}";
    const auto prior_res = customization_json_of(hex_of(prior_braces));
    assert(prior_res.has_value());
    assert(*prior_res == "{\"presetGuid\":\"found_me\"}");

    const std::string trailing_braces = "{\"presetGuid\":\"obj\"}}}}";
    const auto trailing_res = customization_json_of(hex_of(trailing_braces));
    assert(trailing_res.has_value());
    assert(*trailing_res == "{\"presetGuid\":\"obj\"}");

    assert(!customization_json_of(hex_of("{\"presetGuid\":{\"a\":{\"b\":1}}")));
    assert(!customization_json_of(hex_of("{\"presetGuid\"")));
    assert(!customization_json_of(hex_of("prefix{\"presetGuid\"")));
    assert(!customization_json_of(hex_of("{\"presetGuix\":\"val\"}")));
    assert(!customization_json_of(hex_of("{\"presetGui\":\"val\"}")));
    assert(!customization_json_of(hex_of("{presetGuid:\"val\"}")));
    assert(!customization_json_of(hex_of("{\"PresetGuid\":\"val\"}")));
    assert(!customization_json_of(hex_of("{\"presetguid\":\"val\"}")));

    // ---- 3. JSON parse errors inside matched braces: customization_json_of succeeds, but customization_of refuses
    assert(customization_json_of(hex_of("{\"presetGuid\":}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":,}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":,}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":[1,2,]} ")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":[1,2,]} ")));
    assert(customization_json_of(hex_of("{\"presetGuid\":{\"a\":1,}}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":{\"a\":1,}}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":NaN}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":NaN}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":+100}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":+100}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":007}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":007}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":undefined}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":undefined}")));
    assert(customization_json_of(hex_of("{\"presetGuid\":'single_quotes'}")).has_value());
    assert(!customization_of(hex_of("{\"presetGuid\":'single_quotes'}")));

    // ---- 4. All 14 ID fields decoded from numeric JSON integers: limits (int64 min/max), signs, and distinct field mapping
    const int64_t kMin64 = std::numeric_limits<int64_t>::min();
    const int64_t kMax64 = std::numeric_limits<int64_t>::max();
    const std::string numeric_ids_blob =
        "{\"presetGuid\":\"ids\","
        "\"eyeColor\":10000000001,"
        "\"eyeShape\":-20000000002,"
        "\"scleraShape\":" + std::to_string(kMax64) + ","
        "\"eyebrows\":" + std::to_string(kMin64) + ","
        "\"headHair\":50000000005,"
        "\"headHairRootColor\":-60000000006,"
        "\"headHairTipColor\":70000000007,"
        "\"facialHairLip\":-80000000008,"
        "\"facialHairChin\":90000000009,"
        "\"facialHairCheek\":-100000000010,"
        "\"facialHairRootColor\":110000000011,"
        "\"facialHairTipColor\":-120000000012,"
        "\"racialHorns\":130000000013,"
        "\"nailColor\":-140000000014}";
    const auto opt_num_ids = customization_of(hex_of(numeric_ids_blob));
    assert(opt_num_ids.has_value());
    const auto& nids = *opt_num_ids;
    assert(nids.eye_color == 10000000001LL);
    assert(nids.eye_shape == -20000000002LL);
    assert(nids.sclera_shape == kMax64);
    assert(nids.eyebrows == kMin64);
    assert(nids.head_hair == 50000000005LL);
    assert(nids.head_hair_root_color == -60000000006LL);
    assert(nids.head_hair_tip_color == 70000000007LL);
    assert(nids.facial_hair_lip == -80000000008LL);
    assert(nids.facial_hair_chin == 90000000009LL);
    assert(nids.facial_hair_cheek == -100000000010LL);
    assert(nids.facial_hair_root_color == 110000000011LL);
    assert(nids.facial_hair_tip_color == -120000000012LL);
    assert(nids.racial_horns == 130000000013LL);
    assert(nids.nail_color == -140000000014LL);

    // ---- 5. ID field string parsing limits: string int64 min/max, underflow/overflow handling, and non-integer refusals
    const std::string str_ids_blob =
        "{\"presetGuid\":\"str_ids\","
        "\"eyeColor\":\"-9223372036854775808\","
        "\"eyeShape\":\"9223372036854775807\","
        "\"scleraShape\":\"+9876543210\","
        "\"eyebrows\":\"00012345\","
        "\"headHair\":\"0\","
        "\"headHairRootColor\":\"-9223372036854775809\","
        "\"headHairTipColor\":\"9223372036854775808\","
        "\"facialHairLip\":\"not_numeric\","
        "\"facialHairChin\":\"\","
        "\"facialHairCheek\":\"   \","
        "\"facialHairRootColor\":1.5,"
        "\"facialHairTipColor\":-0.5,"
        "\"racialHorns\":false,"
        "\"nailColor\":[100]}";
    const auto opt_str_ids = customization_of(hex_of(str_ids_blob));
    assert(opt_str_ids.has_value());
    const auto& sids = *opt_str_ids;
    assert(sids.eye_color == kMin64);
    assert(sids.eye_shape == kMax64);
    assert(sids.sclera_shape == 9876543210LL);
    assert(sids.eyebrows == 12345LL);
    assert(sids.head_hair == 0LL);
    assert(sids.head_hair_root_color == 0LL);
    assert(sids.head_hair_tip_color == 0LL);
    assert(sids.facial_hair_lip == 0LL);
    assert(sids.facial_hair_chin == 0LL);
    assert(sids.facial_hair_cheek == 0LL);
    assert(sids.facial_hair_root_color == 0LL);
    assert(sids.facial_hair_tip_color == 0LL);
    assert(sids.racial_horns == 0LL);
    assert(sids.nail_color == 0LL);

    // ---- 6. All 15 float fields: negative values, distinct mapping across all members, and type rejections
    const std::string neg_floats_blob =
        "{\"presetGuid\":\"neg_floats\","
        "\"skinColorHue\":-0.5,"
        "\"skinColorPigmentation\":-0.25,"
        "\"normalDetailStrength01\":-1.5,"
        "\"normalDetailStrength02\":-0.125,"
        "\"headHairLength\":-0.375,"
        "\"headHairContrast\":-0.625,"
        "\"headHairGradient\":-0.75,"
        "\"facialHairLipLength\":-0.0625,"
        "\"facialHairChinLength\":-0.875,"
        "\"facialHairCheekLength\":-0.9375,"
        "\"eyelashLength\":-0.3125,"
        "\"facialHairContrast\":-0.6875,"
        "\"facialHairGradient\":-0.1875,"
        "\"racialHornsLength\":-0.4375,"
        "\"nailOpacity\":-0.5625}";
    const auto opt_floats = customization_of(hex_of(neg_floats_blob));
    assert(opt_floats.has_value());
    const auto& f = *opt_floats;
    assert(f.skin_color_hue == -0.5f);
    assert(f.skin_color_pigmentation == -0.25f);
    assert(f.normal_detail_strength01 == -1.5f);
    assert(f.normal_detail_strength02 == -0.125f);
    assert(f.head_hair_length == -0.375f);
    assert(f.head_hair_contrast == -0.625f);
    assert(f.head_hair_gradient == -0.75f);
    assert(f.facial_hair_lip_length == -0.0625f);
    assert(f.facial_hair_chin_length == -0.875f);
    assert(f.facial_hair_cheek_length == -0.9375f);
    assert(f.eyelash_length == -0.3125f);
    assert(f.facial_hair_contrast == -0.6875f);
    assert(f.facial_hair_gradient == -0.1875f);
    assert(f.racial_horns_length == -0.4375f);
    assert(f.nail_opacity == -0.5625f);

    const std::string float_rejections_blob =
        "{\"presetGuid\":\"f_rejects\","
        "\"skinColorHue\":\"0.5\","
        "\"skinColorPigmentation\":false,"
        "\"normalDetailStrength01\":[1.0],"
        "\"normalDetailStrength02\":{\"v\":1.0},"
        "\"headHairLength\":-7,"
        "\"headHairContrast\":1.25e-1}";
    const auto opt_f_rej = customization_of(hex_of(float_rejections_blob));
    assert(opt_f_rej.has_value());
    assert(opt_f_rej->skin_color_hue == 0.0f);
    assert(opt_f_rej->skin_color_pigmentation == 0.0f);
    assert(opt_f_rej->normal_detail_strength01 == 0.0f);
    assert(opt_f_rej->normal_detail_strength02 == 0.0f);
    assert(opt_f_rej->head_hair_length == -7.0f);
    assert(opt_f_rej->head_hair_contrast == 0.125f);

    // ---- 7. Integer fields (randomSeed, skinSet): int32 min/max limits and non-integer/string rejections
    const int32_t kMin32 = std::numeric_limits<int32_t>::min();
    const int32_t kMax32 = std::numeric_limits<int32_t>::max();
    const std::string int_limits_1 =
        "{\"presetGuid\":\"int1\",\"randomSeed\":" + std::to_string(kMin32)
        + ",\"skinSet\":" + std::to_string(kMax32) + "}";
    const auto opt_int1 = customization_of(hex_of(int_limits_1));
    assert(opt_int1.has_value());
    assert(opt_int1->random_seed == kMin32);
    assert(opt_int1->skin_set == kMax32);

    const std::string int_limits_2 =
        "{\"presetGuid\":\"int2\",\"randomSeed\":" + std::to_string(kMax32)
        + ",\"skinSet\":" + std::to_string(kMin32) + "}";
    const auto opt_int2 = customization_of(hex_of(int_limits_2));
    assert(opt_int2.has_value());
    assert(opt_int2->random_seed == kMax32);
    assert(opt_int2->skin_set == kMin32);

    const std::string int_rejects =
        "{\"presetGuid\":\"int_rej\",\"randomSeed\":\"12345\",\"skinSet\":\"67890\"}";
    const auto opt_int_rej = customization_of(hex_of(int_rejects));
    assert(opt_int_rej.has_value());
    assert(opt_int_rej->random_seed == 0);
    assert(opt_int_rej->skin_set == 0);

    const std::string int_rejects_bool_null =
        "{\"presetGuid\":\"int_rej2\",\"randomSeed\":true,\"skinSet\":null}";
    const auto opt_int_rej2 = customization_of(hex_of(int_rejects_bool_null));
    assert(opt_int_rej2.has_value());
    assert(opt_int_rej2->random_seed == 0);
    assert(opt_int_rej2->skin_set == 0);

    // ---- 8. Gender and race name table: absent keys, case sensitivity, leading/trailing whitespace, and non-string types
    const auto opt_no_rg = customization_of(hex_of("{\"presetGuid\":\"none\"}"));
    assert(opt_no_rg.has_value());
    assert(opt_no_rg->race == 0 && opt_no_rg->gender == 0);

    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"kaelar\"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"KAELAR\"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"Kaelar \"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\" Kaelar\"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"tulnar\"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":\"TULNAR\"}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"FEMALE\"}"))->gender == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"MALE\"}"))->gender == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"male\"}"))->gender == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":\"Female \"}"))->gender == 0);

    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":{}}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":[\"Kaelar\"]}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":true}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"race\":null}"))->race == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":{}}"))->gender == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":[\"Female\"]}"))->gender == 0);
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"gender\":true}"))->gender == 0);

    // ---- 9. Body sections ordering and sum of parts: all 29 sections supplied in strict reverse order with non-zero 3D coordinates
    std::string rev_sections = "{\"presetGuid\":\"rev_secs\",\"sectionsValues\":{";
    for (int i = 28; i >= 0; --i) {
        if (i < 28) rev_sections += ',';
        const double x_val = static_cast<double>(i + 1);
        const double y_val = -x_val * 0.5;
        const double z_val = x_val * 0.25;
        rev_sections += std::string("\"") + kSections[i] + "\":{\"x\":"
            + std::to_string(x_val) + ",\"y\":" + std::to_string(y_val)
            + ",\"z\":" + std::to_string(z_val) + "}";
    }
    rev_sections += "}}";

    const auto opt_rev = customization_of(hex_of(rev_sections));
    assert(opt_rev.has_value());
    assert(opt_rev->body_sections.size() == 29);

    double sum_x = 0.0, sum_y = 0.0, sum_z = 0.0;
    for (size_t i = 0; i < 29; ++i) {
        assert(opt_rev->body_sections[i].first == static_cast<uint8_t>(i));
        const double expected_x = static_cast<double>(i + 1);
        const double expected_y = -expected_x * 0.5;
        const double expected_z = expected_x * 0.25;
        assert(opt_rev->body_sections[i].second[0] == expected_x);
        assert(opt_rev->body_sections[i].second[1] == expected_y);
        assert(opt_rev->body_sections[i].second[2] == expected_z);
        sum_x += opt_rev->body_sections[i].second[0];
        sum_y += opt_rev->body_sections[i].second[1];
        sum_z += opt_rev->body_sections[i].second[2];
    }
    assert(sum_x == 435.0);
    assert(sum_y == -217.5);
    assert(sum_z == 108.75);

    // ---- 10. Body sections limits and malformed rows: single boundary keys, out-of-order keys, missing/invalid axes, and non-object sectionsValues
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"none\":{\"x\":10,\"y\":20,\"z\":30}}}"));
        assert(val.has_value() && val->body_sections.size() == 1);
        assert(val->body_sections[0].first == 0);
        assert((val->body_sections[0].second == std::array<double, 3>{10.0, 20.0, 30.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"racialGroup\":{\"x\":-1,\"y\":-2,\"z\":-3}}}"));
        assert(val.has_value() && val->body_sections.size() == 1);
        assert(val->body_sections[0].first == 28);
        assert((val->body_sections[0].second == std::array<double, 3>{-1.0, -2.0, -3.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"racialGroup\":{\"x\":28},\"none\":{\"x\":1}}}"));
        assert(val.has_value() && val->body_sections.size() == 2);
        assert(val->body_sections[0].first == 0 && val->body_sections[0].second[0] == 1.0);
        assert(val->body_sections[1].first == 28 && val->body_sections[1].second[0] == 28.0);
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"lowerArms\":{\"y\":2.5},\"upperArms\":{\"z\":3.5},\"clavicle\":{\"x\":1.5}}}"));
        assert(val.has_value() && val->body_sections.size() == 3);
        assert(val->body_sections[0].first == 1);
        assert((val->body_sections[0].second == std::array<double, 3>{0.0, 2.5, 0.0}));
        assert(val->body_sections[1].first == 2);
        assert((val->body_sections[1].second == std::array<double, 3>{0.0, 0.0, 3.5}));
        assert(val->body_sections[2].first == 3);
        assert((val->body_sections[2].second == std::array<double, 3>{1.5, 0.0, 0.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"thigh\":{\"x\":\"str\",\"y\":true,\"z\":null},\"calf\":{\"x\":[1],\"y\":{\"a\":1},\"z\":false}}}"));
        assert(val.has_value() && val->body_sections.size() == 2);
        assert(val->body_sections[0].first == 4);
        assert((val->body_sections[0].second == std::array<double, 3>{0.0, 0.0, 0.0}));
        assert(val->body_sections[1].first == 5);
        assert((val->body_sections[1].second == std::array<double, 3>{0.0, 0.0, 0.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"neck\":{\"X\":1.0,\"Y\":2.0,\"Z\":3.0}}}"));
        assert(val.has_value() && val->body_sections.size() == 1);
        assert(val->body_sections[0].first == 6);
        assert((val->body_sections[0].second == std::array<double, 3>{0.0, 0.0, 0.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"neck\":{\"x\":1.0,\"y\":2.0,\"z\":3.0,\"w\":4.0,\"extra\":\"ignored\"}}}"));
        assert(val.has_value() && val->body_sections.size() == 1);
        assert(val->body_sections[0].first == 6);
        assert((val->body_sections[0].second == std::array<double, 3>{1.0, 2.0, 3.0}));
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"None\":{\"x\":1.0},\"NONE\":{\"x\":1.0},\"RacialGroup\":{\"x\":1.0},\"none_extra\":{\"x\":1.0}}}"));
        assert(val.has_value() && val->body_sections.empty());
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{\"none\":true,\"lowerArms\":123,\"upperArms\":\"str\",\"clavicle\":[1],\"thigh\":{\"x\":7.0}}}"));
        assert(val.has_value() && val->body_sections.size() == 1);
        assert(val->body_sections[0].first == 4);
        assert(val->body_sections[0].second[0] == 7.0);
    }
    {
        const auto val = customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":{}}"));
        assert(val.has_value() && val->body_sections.empty());
    }
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":true}"))->body_sections.empty());
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":false}"))->body_sections.empty());
    assert(customization_of(hex_of("{\"presetGuid\":\"x\",\"sectionsValues\":\"str\"}"))->body_sections.empty());
    assert(customization_of(hex_of("{\"presetGuid\":\"x\"}"))->body_sections.empty());

    // ---- 11. AppearanceEntry and HeldItemEntry validation limits and throws
    {
        AppearanceEntry entry;
        entry.record_guid = 1001;
        entry.type_id = 2002;
        entry.equip_slot = 82;
        entry.validate();
        assert(entry.equip_slot == 82);

        bool threw_83 = false;
        try {
            AppearanceEntry bad = entry;
            bad.equip_slot = 83;
            bad.validate();
        } catch (const std::invalid_argument&) {
            threw_83 = true;
        }
        assert(threw_83);

        bool threw_255 = false;
        try {
            AppearanceEntry bad = entry;
            bad.equip_slot = 255;
            bad.validate();
        } catch (const std::invalid_argument&) {
            threw_255 = true;
        }
        assert(threw_255);

        bool threw_guid0 = false;
        try {
            AppearanceEntry bad = entry;
            bad.record_guid = 0;
            bad.validate();
        } catch (const std::invalid_argument&) {
            threw_guid0 = true;
        }
        assert(threw_guid0);

        bool threw_type0 = false;
        try {
            AppearanceEntry bad = entry;
            bad.type_id = 0;
            bad.validate();
        } catch (const std::invalid_argument&) {
            threw_type0 = true;
        }
        assert(threw_type0);

        AppearanceEntry zero_slot = entry;
        zero_slot.equip_slot = 0;
        zero_slot.validate();
        assert(zero_slot.equip_slot == 0);
    }
    {
        HeldItemEntry entry;
        entry.record_guid = 3003;
        entry.equip_slot = 82;
        entry.validate();
        assert(entry.equip_slot == 82);

        bool threw_83 = false;
        try {
            HeldItemEntry bad = entry;
            bad.equip_slot = 83;
            bad.validate();
        } catch (const std::invalid_argument&) {
            threw_83 = true;
        }
        assert(threw_83);

        // A record of 0 is an empty held slot (retail sends every held slot, fixture sf45), not a refusal.
        HeldItemEntry empty_slot = entry;
        empty_slot.record_guid = 0;
        empty_slot.validate();
        assert(empty_slot.record_guid == 0);

        HeldItemEntry zero_slot = entry;
        zero_slot.equip_slot = 0;
        zero_slot.validate();
        assert(zero_slot.equip_slot == 0);
    }

    // ---- 12. CharacterCustomization operator== discrimination across all members
    {
        const CharacterCustomization baseline{};
        assert(baseline == CharacterCustomization{});

        CharacterCustomization c = baseline;
        c.random_seed = 1; assert(!(c == baseline)); c = baseline;
        c.race = 1; assert(!(c == baseline)); c = baseline;
        c.gender = 1; assert(!(c == baseline)); c = baseline;
        c.skin_color_hue = 1.0f; assert(!(c == baseline)); c = baseline;
        c.skin_color_pigmentation = 1.0f; assert(!(c == baseline)); c = baseline;
        c.normal_detail_strength01 = 1.0f; assert(!(c == baseline)); c = baseline;
        c.normal_detail_strength02 = 1.0f; assert(!(c == baseline)); c = baseline;
        c.skin_set = 1; assert(!(c == baseline)); c = baseline;
        c.eye_color = 1; assert(!(c == baseline)); c = baseline;
        c.eye_shape = 1; assert(!(c == baseline)); c = baseline;
        c.sclera_shape = 1; assert(!(c == baseline)); c = baseline;
        c.eyebrows = 1; assert(!(c == baseline)); c = baseline;
        c.head_hair = 1; assert(!(c == baseline)); c = baseline;
        c.head_hair_root_color = 1; assert(!(c == baseline)); c = baseline;
        c.head_hair_tip_color = 1; assert(!(c == baseline)); c = baseline;
        c.head_hair_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.head_hair_contrast = 1.0f; assert(!(c == baseline)); c = baseline;
        c.head_hair_gradient = 1.0f; assert(!(c == baseline)); c = baseline;
        c.facial_hair_lip = 1; assert(!(c == baseline)); c = baseline;
        c.facial_hair_chin = 1; assert(!(c == baseline)); c = baseline;
        c.facial_hair_cheek = 1; assert(!(c == baseline)); c = baseline;
        c.facial_hair_lip_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.facial_hair_chin_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.facial_hair_cheek_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.eyelash_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.facial_hair_root_color = 1; assert(!(c == baseline)); c = baseline;
        c.facial_hair_tip_color = 1; assert(!(c == baseline)); c = baseline;
        c.facial_hair_contrast = 1.0f; assert(!(c == baseline)); c = baseline;
        c.facial_hair_gradient = 1.0f; assert(!(c == baseline)); c = baseline;
        c.racial_horns = 1; assert(!(c == baseline)); c = baseline;
        c.racial_horns_length = 1.0f; assert(!(c == baseline)); c = baseline;
        c.nail_color = 1; assert(!(c == baseline)); c = baseline;
        c.nail_opacity = 1.0f; assert(!(c == baseline)); c = baseline;
        c.helmet_visible = false; assert(!(c == baseline)); c = baseline;
        c.cape_visible = false; assert(!(c == baseline)); c = baseline;
        c.shared_appearance_guid = 1; assert(!(c == baseline)); c = baseline;
        c.shared_appearance_type = 1; assert(!(c == baseline)); c = baseline;
        c.body_sections.push_back(std::make_pair(uint8_t{0}, std::array<double, 3>{1.0, 2.0, 3.0}));
        assert(!(c == baseline));
    }

    // ---- 13. Blob isolation: server defaults for visibility and body record are preserved regardless of creation blob contents
    {
        const std::string ignored_fields_blob =
            "{\"presetGuid\":\"ignored\","
            "\"bIsHelmetVisible\":false,"
            "\"bIsCapeVisible\":false,"
            "\"sharedAppearanceGuid\":999999,"
            "\"sharedAppearanceType\":888888}";
        const auto val = customization_of(hex_of(ignored_fields_blob));
        assert(val.has_value());
        assert(val->helmet_visible == true);
        assert(val->cape_visible == true);
        assert(val->shared_appearance_guid == 0);
        assert(val->shared_appearance_type == 0);
    }

    std::cout << "test_character_customization_source_edges: hex boundaries, brace nesting, JSON limits, reverse section ordering, and validation limits verified\n";
    return 0;
}
