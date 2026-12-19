#pragma once
#include <cstdint>
#include <stdexcept>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {
// One BaseModularAppearanceComponent.AppearanceIDs element (FAppearanceId):
// which design record the client dresses the character with. Domain value only;
// the wire order and handle live in the replication codec.
struct AppearanceEntry {
    uint64_t record_guid = 0;     // design-data record; the item record for equipment
    uint64_t type_id = 0;         // design-data type of that record
    uint8_t enchantment_level = 0;
    uint8_t equip_slot = 0;       // EEquipSlot index; the client requires < 83
    bool operator==(const AppearanceEntry&) const = default;
    void validate() const {
        if (!record_guid || !type_id) throw std::invalid_argument("Appearance entry needs record and type IDs");
        if (equip_slot >= 83) throw std::invalid_argument("Appearance equip slot must be below 83");
    }
};
// FCharacterCustomizationSaveData as the server keeps it: the values the
// client sent at character creation, which the lobby stores as create_info_hex
// and which the appearance component replicates back
// (docs/character-customization-wire.md). Only the two visibility flags are
// ever changed by the server; the rest is echoed unaltered.
struct CharacterCustomization {
    int32_t random_seed = 0;
    uint8_t race = 0, gender = 0;
    float skin_color_hue = 0, skin_color_pigmentation = 0;
    float normal_detail_strength01 = 0, normal_detail_strength02 = 0;
    int32_t skin_set = 0;
    int64_t eye_color = 0, eye_shape = 0, sclera_shape = 0, eyebrows = 0;
    int64_t head_hair = 0, head_hair_root_color = 0, head_hair_tip_color = 0;
    float head_hair_length = 0, head_hair_contrast = 0, head_hair_gradient = 0;
    int64_t facial_hair_lip = 0, facial_hair_chin = 0, facial_hair_cheek = 0;
    float facial_hair_lip_length = 0, facial_hair_chin_length = 0;
    float facial_hair_cheek_length = 0, eyelash_length = 0;
    int64_t facial_hair_root_color = 0, facial_hair_tip_color = 0;
    float facial_hair_contrast = 0, facial_hair_gradient = 0;
    int64_t racial_horns = 0;
    float racial_horns_length = 0;
    int64_t nail_color = 0;
    float nail_opacity = 0;
    bool helmet_visible = true, cape_visible = true;
    // BaseModularAppearanceComponent.SharedAppearanceInfoId, handles 4 and 5:
    // the design record that gives the character its body. It is not part of
    // the customization struct — the client inherits whatever the pawn spawn
    // carried, which is a generic PlayerCharacter record, so a Dunir came out
    // as the captured Kaelar. Zero means "leave the client's own".
    uint64_t shared_appearance_guid = 0;
    uint64_t shared_appearance_type = 0;
    // SectionsValues: the body's proportions per section, keyed by
    // EFCharacterCustomizationBodySections. This is what makes a Dunir a
    // Dunir — thigh and calf at a tenth of the neutral 0.5 — and the client
    // falls back to neutral ones when the map is not sent, which leaves a
    // short body hanging above the ground (docs/character-customization-wire.md).
    std::vector<std::pair<uint8_t, std::array<double, 3>>> body_sections;
    // DecalData (FCharacterCustomizationDecalData), DecalBlendGroups (FCharacterDecalBlendGroup),
    // and FaceMorphWeightMaps (TMap<FName, float>): emitted with changed=1 whenever declared in
    // the creation JSON (including empty arrays []) so GenerateFromSeed does not overwrite them (#1283).
    struct DecalEntry {
        int64_t guid = 0;
        float strength = 0.0f;
        float scale_u = 0.0f;
        float scale_v = 0.0f;
        uint8_t slot_index = 0;
        int64_t merge_section_material_base = 0;
        float offset_u = 0.0f;
        float offset_v = 0.0f;
        float angle = 0.0f;
        int64_t color = 0;
        float discoloration = 0.0f;
        bool operator==(const DecalEntry&) const = default;
    };
    struct DecalBlendGroupEntry {
        int64_t decal_appearance_guid = 0;
        int64_t color_guid = 0;
        float intensity = 0.0f;
        bool operator==(const DecalBlendGroupEntry&) const = default;
    };
    struct FaceMorphEntry {
        std::string name;
        float weight = 0.0f;
        bool operator==(const FaceMorphEntry&) const = default;
    };
    std::vector<DecalEntry> decals;
    bool decals_declared = false;
    std::vector<DecalBlendGroupEntry> decal_blend_groups;
    bool decal_blend_groups_declared = false;
    std::vector<FaceMorphEntry> face_morphs;
    bool face_morphs_declared = false;
    bool operator==(const CharacterCustomization&) const = default;
};

// What a retail NPC's NPCAppearanceComponent carries besides its gear
// (handles 4 and 7 of the same property stream; all 59 components of
// fixtures/reference trace have both, design generator --replay):
// SharedAppearanceInfoId.Guid and the CharacterCustomization struct as the
// server sent it, kept as the raw bits. The NPCAppearanceId behind them
// (handle 9) is not part of the look: whoever wears it names its own record
// there (NpcAppearanceCodec, docs/re/npc-appearance.md "The record behind the look").
struct NpcLook {
    uint64_t shared_appearance_guid = 0;
    uint32_t customization_bits = 0;
    std::vector<uint8_t> customization;   // LSB-first, customization_bits long
    bool operator==(const NpcLook&) const = default;
};

// One PlayerInfo.HeldItems element (EEquipSlot -> FRepHeldItemAppearance):
// which design record the client shows in a held-item slot on the body. A
// record of 0 is a slot with nothing in it, as retail sends every held slot
// it does not fill (fixture sf45: 23 elements, 15 of them 0).
struct HeldItemEntry {
    uint8_t equip_slot = 0;
    uint64_t record_guid = 0;
    uint8_t enchantment_level = 0;
    // Real equipped weapon record GUID when a cosmetic skin overrides record_guid (#1987);
    // 0 when unskinned so combat tag/school lookups fall back to record_guid.
    uint64_t combat_record_guid = 0;
    // Wire-appearance equality (ignores combat_record_guid so appearance tests & diffing stay unchanged).
    bool operator==(const HeldItemEntry& o) const {
        return equip_slot == o.equip_slot && record_guid == o.record_guid &&
               enchantment_level == o.enchantment_level;
    }
    bool exact_equals(const HeldItemEntry& o) const {
        return *this == o && combat_record_guid == o.combat_record_guid;
    }
    void validate() const {
        if (equip_slot >= 83) throw std::invalid_argument("Held item slot must be below 83");
    }
};
}
