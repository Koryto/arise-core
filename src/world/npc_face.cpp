#include "world/npc_face.h"

#include "util/random_hex.h"
#include "world/monster_definition.h"

#include <cmath>

namespace aoc::world {
namespace {

// A coordinate in whole metres as the number the key mixes: std::llround rounds half away from zero, and a negative metre
// is its two's complement. Two spawns of one record are further apart than a metre.
uint64_t metres(double cm) { return static_cast<uint64_t>(std::llround(cm / 100.0)); }

}  // namespace

uint64_t npc_spawn_key(const NpcPlacement& placement) {
    uint64_t key = util::splitmix64(placement.spawn_record);
    key = util::splitmix64(key ^ metres(placement.x_cm));
    return util::splitmix64(key ^ metres(placement.y_cm));
}

void wear_appearance_record(NpcPlacement& placement, uint64_t record, const std::string& archetype, RaceGender wearer,
                            const NpcAppearanceCatalog* outfits) {
    placement.appearance_record = record;
    placement.appearance_gear.clear();
    placement.appearance_look.reset();
    if (!outfits) return;
    // By the Blueprint's class: General_Gear_Base_Vendor and Node_Merchant_F name one record and wear different outfits.
    if (const auto* gear = outfits->find(record, archetype)) placement.appearance_gear = *gear;
    if (const auto* face = outfits->pick_look(record, archetype, wearer, npc_spawn_key(placement)))
        placement.appearance_look = *face;
}

bool dress_npc_face(NpcPlacement& placement, const NpcAppearanceCatalog& outfits) {
    const auto& definition = placement.monster_definition;
    if (placement.appearance_record != 0 || !has_appearance_record(definition)) return false;
    // The population asset's own record first (NpcAppearanceCatalog::asset_appearance): a gender_mix woman of
    // Node_Villager_M's class wears Node_Villager_F, not her class's man.
    const uint64_t own = placement.definition_guid ? outfits.asset_appearance(placement.definition_guid) : 0;
    if (own && own != definition->appearance_record) {
        const RaceGender wearer = outfits.asset_race_gender(placement.definition_guid).value_or(definition->race_gender);
        wear_appearance_record(placement, own, definition->archetype, wearer, &outfits);
        return true;
    }
    // By the Blueprint's class and its race and gender, as MonsterCatalog::load chose the look the class wears.
    const NpcLook* face = outfits.pick_look(definition->appearance_record, definition->archetype, definition->race_gender,
                                            npc_spawn_key(placement));
    if (!face || (definition->look && *definition->look == *face)) return false;
    placement.appearance_record = definition->appearance_record;
    placement.appearance_gear = definition->gear;
    placement.appearance_look = *face;
    return true;
}

}  // namespace aoc::world
