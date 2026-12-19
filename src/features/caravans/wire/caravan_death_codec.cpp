// The bodies of caravan_death_codec.h; the header's own comment says which block comes from which fixture.
#include "features/caravans/wire/caravan_death_codec.h"

#include "features/caravans/wire/caravan_boost_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "features/caravans/wire/caravan_turn_in_codec.h"
#include "protocol/emit/effect_instance_codec.h"
#include "protocol/emit/npc_combat_codec.h"
#include "protocol/emit/quest_codec.h"

#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

namespace {

void check_finite(float value, const char* what) {
    if (!std::isfinite(value)) throw std::invalid_argument(std::string(what) + " must be finite");
}

// The CurrentEffects delta of one deleted item and no changed one, framed as the stats component's field 11: [key][base][NumDeleted 1][NumChanged 0][ReplicationID], 160 bits behind the flag bit
// (kill_death_a_pkt432 `wagon_stats`: [field 11][SIP 161][1][...]; docs/caravans-kill.md section 4.2 row 4).
BunchWriter effect_removed_field(const CaravanEffectRemoval& removal) {
    BunchWriter delta;
    delta.write_uint32(removal.array_key);
    delta.write_int32(static_cast<int32_t>(removal.base_key));
    delta.write_uint32(1);
    delta.write_uint32(0);
    delta.write_uint32(CaravanOpenCodec::kRoadEffectReplicationId);
    BunchWriter fields;
    CaravanOpenCodec::append_stats_field(fields, EffectInstanceCodec::kCurrentEffectsField, delta);
    return fields;
}

}  // namespace

// ---- the Health deltas -----------------------------------------------------------------------------------------------

aoc::wire::StatArrayItem CaravanDeathCodec::health_item(float health) {
    check_finite(health, "a wagon's Health");
    // The lethal hit's Health is 0 (L pkt321, A pkt433), never below it; `health > 0 ? ...` also turns a negative zero into the zero the captures send.
    return {CaravanOpenCodec::kHealthStat.replication_id, CaravanOpenCodec::kHealthStat.record, health > 0 ? health : 0.0f};
}

aoc::wire::StatArrayItem CaravanDeathCodec::move_speed_item(float move_speed) {
    check_finite(move_speed, "a wagon's Caravan_MoveSpeed");
    return {CaravanOpenCodec::kMoveSpeedStat.replication_id, CaravanOpenCodec::kMoveSpeedStat.record, move_speed};
}

float CaravanDeathCodec::move_speed_in_combat(float move_speed, bool in_combat) { return in_combat ? move_speed * kInCombatSpeedFactor : move_speed; }

// ---- the combat state ------------------------------------------------------------------------------------------------

BunchWriter CaravanDeathCodec::combat_state(const FIntrepidNetworkGUID& actor, bool in_combat) {
    const auto combat = CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kCombatInfoOffset);
    return NpcCombatCodec::in_combat(combat.ObjectId, combat.ServerId, combat.Randomizer, in_combat);
}

// ---- the death tick, block by block ----------------------------------------------------------------------------------

BunchWriter CaravanDeathCodec::second_actor_block() {
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(CaravanRideCodec::kAuthServerIdReplicated);
    properties.write_uint32(0);
    properties.write_sip(0);   // end of the changed handles
    return CaravanOpenCodec::actor_state(properties);
}

BunchWriter CaravanDeathCodec::rider_cleared(const FIntrepidNetworkGUID& actor) { return CaravanRideCodec::rider_ptr(actor, CaravanRideCodec::Reference{}); }

BunchWriter CaravanDeathCodec::stats(const FIntrepidNetworkGUID& actor, uint32_t array_key, uint32_t base_key, const std::optional<CaravanEffectRemoval>& road_effect) {
    const std::vector<aoc::wire::StatArrayItem> items = {health_item(0.0f)};
    if (!road_effect) return CaravanBoostCodec::public_change(actor, items, array_key, base_key);
    return CaravanBoostCodec::public_change(actor, items, array_key, base_key, effect_removed_field(*road_effect));
}

BunchWriter CaravanDeathCodec::interactable(const FIntrepidNetworkGUID& actor, const CaravanGuid& owner) {
    // Every input Busy: Current[0] (h1), Cached[0] (h3), Current[1] (h5), Cached[2] (h11) and Current[3] (h13) 0, and the ride's StateGuids (h10) the owner. The ride's own Current state (h9) is not in the block.
    const auto busy = CaravanOpenCodec::kBusyInteraction;
    CaravanTurnInCodec::Inputs states{busy, busy, busy, busy};
    states.cargo_cached = static_cast<uint8_t>(busy);
    states.ride_guids = owner;
    return CaravanOpenCodec::stable_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kInteractableOffset), CaravanTurnInCodec::inputs_properties(states), true);
}

BunchWriter CaravanDeathCodec::quest_attacked(const FIntrepidNetworkGUID& actor, const CaravanQuest& quest, const EventRowKeys& keys) {
    const BunchWriter variables = CaravanEventCodec::row_variables(quest, keys, kAttackCountAtDeath);
    const std::vector<std::pair<uint32_t, const BunchWriter*>> list{{QuestCodec::kVariablesField, &variables}};
    return CaravanOpenCodec::stable_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kQuestConsumerOffset), QuestCodec::fields(list), false);
}

BunchWriter CaravanDeathCodec::death_tick(const CaravanDeath& death) {
    BunchWriter out;
    const auto append = [&out](const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); };
    append(CaravanRideCodec::handed_back_in_place());
    append(rider_cleared(death.actor));
    append(CaravanOpenCodec::combat_info(death.actor, true));
    append(stats(death.actor, death.stats_array_key, death.stats_base_key, death.road_effect));
    append(interactable(death.actor, death.owner_guid));
    if (death.quest_held) append(quest_attacked(death.actor, death.quest, death.quest_keys));
    return out;
}

// ---- the failure tick ------------------------------------------------------------------------------------------------

BunchWriter CaravanDeathCodec::quest_deleted(const FIntrepidNetworkGUID& actor, const EventRowKeys& cache, const EventRowKeys& variables) {
    const BunchWriter instance_removed = CaravanEventCodec::row_cache_removed(cache);
    const BunchWriter variables_removed = CaravanEventCodec::row_variables_removed(variables);
    const std::vector<std::pair<uint32_t, const BunchWriter*>> list{{QuestCodec::kQuestCacheField, &instance_removed}, {QuestCodec::kVariablesField, &variables_removed}};
    return CaravanOpenCodec::stable_block(CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kQuestConsumerOffset), QuestCodec::fields(list), false);
}

BunchWriter CaravanDeathCodec::fade_start(const FIntrepidNetworkGUID& actor, double clock_seconds) {
    return CaravanTurnInCodec::fade_start(actor, clock_seconds + kFadeStartAfterClockSeconds);
}

}  // namespace aoc::protocol::emit
