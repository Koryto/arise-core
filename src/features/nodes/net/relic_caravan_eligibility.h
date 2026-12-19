#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace aoc::net {

struct TurnInNode;

struct RelicCaravanDestination {
    uint64_t node = 0;
    uint8_t level = 0;
    double distance_cm = 0;
};

// Strict native XYZ/radius/stage/type checks, with the server's separate relic
// minimum and deterministic closest destination. See docs/node-relic-wire.md.
std::optional<RelicCaravanDestination> find_relic_caravan_destination(
    std::span<const TurnInNode> nodes, const std::array<double, 3>& at,
    uint8_t vehicle_type, uint8_t minimum_relic_level);

/// Why a caravan carrying a relic at `at` delivers it nowhere, when it stands inside a node's turn-in radius: the nearest
/// such node and what it lacks. Nothing when it stands in no node's radius (it is only on its way), or when it could
/// deliver (`find_relic_caravan_destination` has a node). Our own reply: retail's delivery message is stripped
/// (docs/node-relic-wire.md); without it a wagon driven into an Encampment did nothing and said nothing, which players
/// read as "there is no place to turn in relics" (2026-11-10).
struct RelicCaravanRefusal {
    uint64_t node = 0;
    enum class Why : uint8_t { NoCaravans, LevelUnknown, BelowLevel } why = Why::BelowLevel;
    uint8_t level = 0;      // the node's level now (BelowLevel)
    uint8_t needed = 0;     // the higher of the node's own caravan minimum and the relic's
};
std::optional<RelicCaravanRefusal> explain_no_relic_destination(
    std::span<const TurnInNode> nodes, const std::array<double, 3>& at,
    uint8_t vehicle_type, uint8_t minimum_relic_level);

}  // namespace aoc::net
