// Holds the bodies moved out of character_customization_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/character_customization_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

namespace {

// UE FName string-to-(base, Number) split: a trailing "_<N>" where <N> is "0" or a non-leading-zero decimal
// uint32 encodes as (base_without_suffix, N + 1). Verified against fixtures/reference trace pkt 78 handle 7 (#1283).
std::pair<std::string_view, uint32_t> split_fname_number(std::string_view full) {
    const auto sep = full.rfind('_');
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= full.size()) return {full, 0};
    const auto suffix = full.substr(sep + 1);
    if (suffix.size() > 1 && suffix[0] == '0') return {full, 0};
    uint64_t parsed = 0;
    for (const char ch : suffix) {
        if (ch < '0' || ch > '9') return {full, 0};
        parsed = parsed * 10 + static_cast<uint64_t>(ch - '0');
        if (parsed >= std::numeric_limits<uint32_t>::max()) return {full, 0};
    }
    return {full.substr(0, sep), static_cast<uint32_t>(parsed + 1)};
}

// Where the seed sits in a blob that has no base preset (docs/character-customization-wire.md, "Shape"): bit 0 is the
// base-preset bit, bit 1 the seed's changed bit, [2,34) its value, then Race [34,42) and Gender [42,50) as raw bytes --
// the widths `write_struct` writes (changed_int32, then two write_uint8). Retail's captured blobs confirm them: with
// these widths and the four skin floats and SkinSet one bit each, the first design id starts at bit 56 in every
// 478-bit blob (docs/npc-interaction-vendor-quest.md, 595-598), which another seed or race width would move.
constexpr uint32_t kSeedChangedBit = 1;
constexpr uint32_t kSeedFirstBit = 2;
constexpr int kSeedBits = 32;
constexpr uint32_t kThroughGender = 50;
// Race and Gender are the next two raw bytes whether or not the seed is written, so a seed left unchanged (its changed
// bit clear, no 32 bits behind it) moves them up to [2,10) and [10,18): Node_Guard_F's capture is laid out so.
constexpr int kRaceBits = 8;
constexpr int kGenderBits = 8;

// Whether `look` is a blob the layout above describes.
bool seed_is_placed(const world::NpcLook& look) {
    const auto& bytes = look.customization;
    if (look.customization_bits < kThroughGender || look.customization_bits > bytes.size() * 8)
        return false;
    return ue5::read_bits_at(bytes.data(), bytes.size(), 0, 1) == 0 &&
           ue5::read_bits_at(bytes.data(), bytes.size(), kSeedChangedBit, 1) == 1;
}

}  // namespace

BunchWriter CharacterCustomizationCodec::properties(const world::CharacterCustomization& values) {
        BunchWriter out;
        write_struct(out, values);
        return out;
}

void CharacterCustomizationCodec::write_struct(BunchWriter& out, const world::CharacterCustomization& v) {
        out.write_bit(0); // no base preset, so no PresetGuid follows
        changed_int32(out, v.random_seed);
        // The no-record branch (protocol-ref): one raw byte each, no bit.
        out.write_uint8(v.race);
        out.write_uint8(v.gender);
        changed_float(out, v.skin_color_hue);
        changed_float(out, v.skin_color_pigmentation);
        changed_float(out, v.normal_detail_strength01);
        changed_float(out, v.normal_detail_strength02);
        changed_int32(out, v.skin_set);
        for (const int64_t id : {v.eye_color, v.eye_shape, v.sclera_shape, v.eyebrows,
                                 v.head_hair, v.head_hair_root_color, v.head_hair_tip_color})
            changed_int64(out, id);
        changed_float(out, v.head_hair_length);
        changed_float(out, v.head_hair_contrast);
        changed_float(out, v.head_hair_gradient);
        for (const int64_t id : {v.facial_hair_lip, v.facial_hair_chin, v.facial_hair_cheek})
            changed_int64(out, id);
        changed_float(out, v.facial_hair_lip_length);
        changed_float(out, v.facial_hair_chin_length);
        changed_float(out, v.facial_hair_cheek_length);
        changed_float(out, v.eyelash_length);
        changed_int64(out, v.facial_hair_root_color);
        changed_int64(out, v.facial_hair_tip_color);
        changed_float(out, v.facial_hair_contrast);
        changed_float(out, v.facial_hair_gradient);
        changed_int64(out, v.racial_horns);
        changed_float(out, v.racial_horns_length);
        changed_int64(out, v.nail_color);
        changed_float(out, v.nail_opacity);
        // DecalData (protocol-ref / protocol-ref): emit changed=1 even when empty if declared so GenerateFromSeed decals do not leak in (#1283).
        if (!v.decals_declared && v.decals.empty()) {
            out.write_bit(0);
        } else {
            out.write_bit(1);
            out.write_uint32(static_cast<uint32_t>(v.decals.size()));
            for (const auto& d : v.decals) {
                out.write_bit(1);
                out.write_uint64(static_cast<uint64_t>(d.guid));
                out.write_float(d.strength);
                out.write_float(d.scale_u);
                out.write_float(d.scale_v);
                out.write_uint8(d.slot_index);
                out.write_uint64(static_cast<uint64_t>(d.merge_section_material_base));
                out.write_float(d.offset_u);
                out.write_float(d.offset_v);
                out.write_float(d.angle);
                out.write_uint64(static_cast<uint64_t>(d.color));
                out.write_float(d.discoloration);
            }
        }
        // DecalBlendGroups (protocol-ref / protocol-ref).
        if (!v.decal_blend_groups_declared && v.decal_blend_groups.empty()) {
            out.write_bit(0);
        } else {
            out.write_bit(1);
            out.write_uint32(static_cast<uint32_t>(v.decal_blend_groups.size()));
            for (const auto& g : v.decal_blend_groups) {
                out.write_bit(1);
                out.write_uint64(static_cast<uint64_t>(g.decal_appearance_guid));
                out.write_uint64(static_cast<uint64_t>(g.color_guid));
                out.write_float(g.intensity);
            }
        }
        changed_bool(out, v.helmet_visible);
        changed_bool(out, v.cape_visible);
        // SectionsValues. A changed map is the bit, a four-byte count and then
        // one entry per pair: the section as a byte and the FVector as three
        // doubles (the value serializer copies eight bytes per component above
        // engine net version 0x3ec).
        if (v.body_sections.empty()) {
            out.write_bit(0);
        } else {
            out.write_bit(1);
            out.write_uint32(static_cast<uint32_t>(v.body_sections.size()));
            for (const auto& [section, value] : v.body_sections) {
                out.write_uint8(section);
                for (const double component : value) out.write_double(component);
            }
        }
        // FaceMorphWeightMaps (protocol-ref): TMap<FName, float> with UE _<N> -> (base, N+1) splitting (#1283).
        if (!v.face_morphs_declared && v.face_morphs.empty()) {
            out.write_bit(0);
        } else {
            out.write_bit(1);
            out.write_uint32(static_cast<uint32_t>(v.face_morphs.size()));
            for (const auto& m : v.face_morphs) {
                const auto [base, number] = split_fname_number(m.name);
                out.write_fname_string(std::string(base), static_cast<int32_t>(number));
                out.write_float(m.weight);
            }
        }
}

std::optional<int32_t> CharacterCustomizationCodec::random_seed(const world::NpcLook& look) {
    if (!seed_is_placed(look)) return std::nullopt;
    const auto& bytes = look.customization;
    const auto value = ue5::read_bits_at(bytes.data(), bytes.size(), kSeedFirstBit, kSeedBits);
    return static_cast<int32_t>(static_cast<uint32_t>(value));
}

std::optional<world::NpcLook> CharacterCustomizationCodec::with_random_seed(const world::NpcLook& look, int32_t seed) {
    if (!seed_is_placed(look)) return std::nullopt;
    world::NpcLook out = look;
    // patch_bits clears the bits it writes as well as setting them (write_bits, ue5_primitives.cpp), so nothing of the
    // old seed stays.
    ue5::patch_bits(out.customization.data(), out.customization.size(), kSeedFirstBit, static_cast<uint32_t>(seed),
                    kSeedBits);
    return out;
}

std::optional<world::RaceGender> CharacterCustomizationCodec::race_gender(const world::NpcLook& look) {
    const auto& bytes = look.customization;
    if (look.customization_bits > bytes.size() * 8) return std::nullopt;
    // A base preset (bit 0 set) is followed by its PresetGuid, and where Race sits then is in no source.
    if (ue5::read_bits_at(bytes.data(), bytes.size(), 0, 1) != 0) return std::nullopt;
    const bool seed_written = ue5::read_bits_at(bytes.data(), bytes.size(), kSeedChangedBit, 1) == 1;
    const uint32_t race_at = kSeedFirstBit + (seed_written ? kSeedBits : 0);
    if (look.customization_bits < race_at + kRaceBits + kGenderBits) return std::nullopt;
    const auto race = ue5::read_bits_at(bytes.data(), bytes.size(), race_at, kRaceBits);
    const auto gender = ue5::read_bits_at(bytes.data(), bytes.size(), race_at + kRaceBits, kGenderBits);
    // ECharacterRace holds nine values and ECharacterGender two (client type layout, :2484-2490):
    // another byte means the bits are not what this layout says, not that a character is a race nobody has.
    if (race >= std::size(world::kRaceNames) || gender >= std::size(world::kGenderNames)) return std::nullopt;
    return world::RaceGender{static_cast<uint8_t>(race), static_cast<uint8_t>(gender)};
}

}  // namespace aoc::protocol::emit
