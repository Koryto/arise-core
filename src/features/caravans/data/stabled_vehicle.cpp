// ============================================================================
//  features/caravans/data/stabled_vehicle.cpp -- see stabled_vehicle.h.
// ============================================================================
#include "features/caravans/data/stabled_vehicle.h"

#include "features/caravans/data/basic_caravan.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"

#include <utility>

namespace aoc::net {

using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::GuidHex;

uint64_t launch_node_of(const std::vector<StabledVehicle>& vehicles) {
    for (const auto& vehicle : vehicles)
        if (vehicle.awaits_placement()) return vehicle.stabled_node;
    return 0;
}

std::optional<VehicleMint::Guid> VehicleMint::guid(const IdSource& source) {
    for (int attempt = 0; attempt < kIdAttempts; ++attempt)
        if (const auto words = CharacterGuidCodec::parse(source())) return Guid{*words, GuidHex::format(*words)};
    return std::nullopt;
}

std::optional<std::vector<StabledPart>> VehicleMint::basic_caravan_parts(const IdSource& source, uint64_t made_ticks) {
    std::vector<StabledPart> parts;
    parts.reserve(BasicCaravan::kParts.size());
    for (const auto& part : BasicCaravan::kParts) {
        const auto id = guid(source);
        if (!id) return std::nullopt;
        StabledPart made;
        made.slot = static_cast<uint8_t>(part.slot);
        made.base = true;
        made.item.id = id->text;
        made.item.variant.item_id = part.record;
        made.item.quantity = BasicCaravan::kPartQuantity;
        // Quality 1 and durability 0: the decode of each part of the three retail opens and of the purchase's 235 (docs/caravans-actor.md 2.4 row 12); the creation time is
        // the purchase second, the same in all six (docs/caravans-master.md A.3).
        made.item.creation = aoc::items::ItemCreationState{BasicCaravan::kPartQuality, 0.0f, made_ticks};
        parts.push_back(std::move(made));
    }
    return parts;
}

std::optional<StabledVehicle> VehicleMint::basic_caravan(const IdSource& source, uint64_t made_ticks, uint64_t node) {
    StabledVehicle vehicle;
    const auto own = guid(source);
    if (!own) return std::nullopt;
    vehicle.guid = own->text;
    vehicle.type = StabledVehicle::kCaravan;
    vehicle.template_id = BasicCaravan::kRecord;
    vehicle.stabled_node = node;
    vehicle.state = StabledVehicle::kStabled;
    vehicle.created_ticks = made_ticks;
    vehicle.crates = empty_crate_store(vehicle.template_id);   // born with its store, empty: what `load` reads back for a vehicle that holds no crate
    auto parts = basic_caravan_parts(source, made_ticks);
    if (!parts) return std::nullopt;
    vehicle.parts = std::move(*parts);
    return vehicle;
}

}  // namespace aoc::net
