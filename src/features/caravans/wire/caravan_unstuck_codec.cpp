// The bodies of caravan_unstuck_codec.h; the header's own comment says what the Unstuck is and where each block was read.
#include "features/caravans/wire/caravan_unstuck_codec.h"

#include "protocol/emit/active_ability_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/wire/ue5_primitives.h"

#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

namespace {

ObjectReference reference_of(const FIntrepidNetworkGUID& guid) { return {guid.ObjectId, guid.ServerId, guid.Randomizer}; }

FIntrepidNetworkGUID ability_component(const FIntrepidNetworkGUID& wagon) {
    return CaravanOpenCodec::component_at(wagon, CaravanOpenCodec::kAbilityOffset);
}

// One use of the ability as ReplicatedActiveAbilities holds it, before anything of it has moved: pkt62's item. Every field this does not set is
// ActiveAbility's own default, which are pkt62's values -- the cast duration 0, play rate 1, montage position 0 and no jump, branch predicted, the
// slot group "DefaultGroup" -- and the targets and the placement are empty (an Unstuck is aimed at nothing).
ActiveAbility use_of(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint64_t montage, uint32_t counter) {
    ActiveAbility ability;
    ability.ability_id = CaravanUnstuckCodec::kAbility;
    ability.server_instance_id = instance_id;
    ability.instigator = reference_of(wagon);
    ability.montage = ObjectReference{montage, 0, 0};
    ability.animation_counter = static_cast<int32_t>(counter);
    return ability;
}

// The payload of a component block, header off: [rep layout 0][not the actor][the object, 128 bits][stably named 1][SIP payload bits][payload]
// -- the shape CooldownCodec and ActiveAbilityCodec write on a component whose NetGUID is whole. What the two writers say of their field is all
// in the payload ([SerializeInt field][SIP bits][the legacy bit][the delta]), so it is what is reused when two fields share one block.
BunchWriter payload_of(const BunchWriter& block) {
    const size_t bytes = (block.bit_pos() + 7) / 8;
    size_t at = 2 + 128 + 1;
    const uint64_t bits = ue5::read_sip(block.data(), bytes, at);
    if (at > block.bit_pos() || bits != block.bit_pos() - at)
        throw std::logic_error("a component block whose payload is not what its header says");
    BunchWriter out;
    out.write_bit_range(block.data(), at, static_cast<size_t>(bits));
    return out;
}

}  // namespace

// ---- the montage and the use ---------------------------------------------------------------------------------------------------

BunchWriter CaravanUnstuckCodec::montage_exports() {
    // Two levels, as pkt62 has them: the montage named inside its package, the package by its full path; each of flags 5 (a path and a network
    // checksum) with the checksum 0, which is what the capture's own export says.
    ExportEntry entry = ExportEntry::asset(kMontage, kMontageName);
    entry.has_checksum = true;
    ExportEntry package = ExportEntry::asset(kMontagePackage, kMontagePath);
    package.has_checksum = true;
    entry.outer = std::make_unique<ExportEntry>(std::move(package));
    std::vector<ExportEntry> entries;
    entries.push_back(std::move(entry));
    BunchWriter out;
    PackageMapExporter::write_export_section(out, entries);
    return out;
}

BunchWriter CaravanUnstuckCodec::cast_started(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item,
                                              uint32_t replaced_item, uint64_t montage) {
    return ActiveAbilityCodec::monster_ability(reference_of(ability_component(wagon)), array_key, replaced_item, item,
                                               use_of(wagon, instance_id, montage, 0));
}

BunchWriter CaravanUnstuckCodec::cast_ended(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item,
                                            uint32_t counter, uint32_t cooldown_key, uint32_t cooldown_item, const AbilityCooldown& cooldown) {
    const auto component = ability_component(wagon);
    ActiveAbility jump = use_of(wagon, instance_id, kMontage, counter);
    jump.montage_position = kResumeSeconds;
    jump.may_jump = true;
    // Retail's block holds both fields; the two writers' own blocks are the same bits behind a header each, so their payloads are joined under one.
    const BunchWriter cooldowns = CooldownCodec::cooldown_at(component, cooldown_key, cooldown_item, cooldown);
    const BunchWriter use = ActiveAbilityCodec::monster_ability(reference_of(component), array_key, 0, item, jump);
    BunchWriter body = payload_of(cooldowns);
    const BunchWriter use_field = payload_of(use);
    body.write_bit_range(use_field.data(), 0, use_field.bit_pos());
    BunchWriter out;
    append_component_block(out, body, component.ObjectId, false, component.ServerId, component.Randomizer);
    return out;
}

BunchWriter CaravanUnstuckCodec::cast_over(const FIntrepidNetworkGUID& wagon, int32_t instance_id, uint32_t array_key, uint32_t item,
                                           uint32_t counter) {
    return ActiveAbilityCodec::monster_ability(reference_of(ability_component(wagon)), array_key, 0, item, use_of(wagon, instance_id, 0, counter));
}

BunchWriter CaravanUnstuckCodec::cooldown_removed(const FIntrepidNetworkGUID& wagon, uint32_t array_key, uint32_t item) {
    if (!array_key || array_key > 0x7fffffff || !item) throw std::invalid_argument("Invalid cooldown delta");
    const auto component = ability_component(wagon);
    BunchWriter delta;
    delta.write_uint32(array_key);
    delta.write_uint32(array_key - 1);   // the key it builds on
    delta.write_uint32(1);               // one item deleted
    delta.write_uint32(0);               // and none changed
    delta.write_uint32(item);
    BunchWriter fields;
    fields.write_serialize_int(CooldownCodec::kCooldownsField, kAbilityFieldMax);
    fields.write_sip(1 + delta.bit_pos());
    fields.write_bit(1);                 // the bit in front of the delta, set as cooldown_at has it
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    BunchWriter out;
    append_component_block(out, fields, component.ObjectId, false, component.ServerId, component.Randomizer);
    return out;
}

// ---- the controller's RPCs and the wagon ---------------------------------------------------------------------------------------

BunchWriter CaravanUnstuckCodec::preview(const std::array<double, 3>& wagon, double yaw_deg) {
    CaravanConversionCodec::Preview spot;
    spot.record = kDeployable;
    spot.rotation = CaravanConversionCodec::rotation_of_yaw(yaw_deg);
    spot.translation = wagon;
    return CaravanConversionCodec::spawn_preview(spot);
}

BunchWriter CaravanUnstuckCodec::relocated(const std::array<double, 3>& floor, double yaw_deg, float server_time, bool handed_back) {
    VehiclePlace place{floor[0], floor[1], floor[2] + kRelocationRiseCm, yaw_deg};
    place.velocity_cm_s = kFallVelocityCmS;
    VehicleState state;
    state.place = place;
    if (handed_back) {
        state.handed_back = true;
        state.base_id = kBaseId;
        state.input_cleared = true;
    }
    state.server_time = server_time;
    state.movement_mode = kMovementModeFalling;
    return CaravanConversionCodec::vehicle_state(state);
}

BunchWriter CaravanUnstuckCodec::landed(const std::array<double, 3>& floor, double yaw_deg, float server_time) {
    const auto at = resting_at(floor);
    VehicleState state;
    state.place = VehiclePlace{at[0], at[1], at[2], yaw_deg};
    state.server_time = server_time;
    state.movement_mode = kMovementModeWalking;
    return CaravanConversionCodec::vehicle_state(state);
}

std::array<double, 3> CaravanUnstuckCodec::resting_at(const std::array<double, 3>& floor) {
    return {floor[0], floor[1], floor[2] + kRestHeightCm};
}

}  // namespace aoc::protocol::emit
