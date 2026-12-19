// The bodies of caravan_boost_codec.h; the header's own comment says what is held against retail and what is inferred.
#include "features/caravans/wire/caravan_boost_codec.h"

#include "features/caravans/wire/caravan_open_codec.h"
#include "features/caravans/wire/caravan_ride_codec.h"
#include "protocol/emit/component_block.h"

#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

// One custom-delta field of the wagon's StatsComponent with `items` in it, in the framing of the open's and the ride's blocks of the same
// arrays (CaravanOpenCodec::append_stats_field, CaravanRideCodec::owner_stats): [SerializeInt field][SIP length][flag 1][the delta], inside the
// stably named component's block. `after`, when given, is more fields in the same framing, written behind the first.
BunchWriter stats_change(const FIntrepidNetworkGUID& actor, uint32_t field, const std::vector<aoc::wire::StatArrayItem>& items,
                         uint32_t array_key, uint32_t base_key, const BunchWriter* after = nullptr) {
    // The delta's own checks (no items, a key that is no positive int32) are stat_array_delta's; a chain that goes backwards is this one's.
    if (base_key >= array_key) throw std::invalid_argument("a stat delta builds on an older key than its own");
    const auto bytes = aoc::wire::stat_array_delta(array_key, static_cast<int32_t>(base_key), items);
    BunchWriter delta;
    delta.write_bit_range(bytes.data(), 0, bytes.size() * 8);
    BunchWriter fields;
    CaravanOpenCodec::append_stats_field(fields, field, delta);
    if (after) fields.write_bit_range(after->data(), 0, after->bit_pos());
    const auto stats = CaravanOpenCodec::component_at(actor, CaravanOpenCodec::kStatsOffset);
    BunchWriter out;
    append_component_block(out, fields, stats.ObjectId, false, stats.ServerId, stats.Randomizer);
    return out;
}

}  // namespace

BunchWriter CaravanBoostCodec::public_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                             uint32_t array_key, uint32_t base_key) {
    return stats_change(actor, kStatRepInt32EveryoneProxy, items, array_key, base_key);
}

BunchWriter CaravanBoostCodec::public_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                             uint32_t array_key, uint32_t base_key, const BunchWriter& after) {
    return stats_change(actor, kStatRepInt32EveryoneProxy, items, array_key, base_key, &after);
}

BunchWriter CaravanBoostCodec::owner_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                            uint32_t array_key, uint32_t base_key) {
    return stats_change(actor, CaravanRideCodec::kStatRepInt32Owner, items, array_key, base_key);
}

}  // namespace aoc::protocol::emit
