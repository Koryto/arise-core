// The body of caravan_placement.h.
#include "features/caravans/net/caravan_placement.h"

#include "net/character/character_position.h"

#include <fmt/format.h>

#include <cmath>

namespace aoc::net {

PlacementCheck check_placement(const aoc::protocol::emit::DeployTransform& target, const std::array<double, 3>& anchor, double radius_cm, const char* anchor_name) {
    PlacementCheck out;
    if (!std::isfinite(target.yaw_deg())) {
        out.refusal = "its rotation is not a number";
        return out;
    }
    const auto& at = target.translation;
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) {
        out.refusal = "its TargetTransform's translation is not a number";
        return out;
    }
    if (!valid_character_position(at)) {
        out.refusal = "its TargetTransform lies outside the world";
        return out;
    }
    out.apart_cm = std::hypot(at[0] - anchor[0], at[1] - anchor[1]);
    if (out.apart_cm > radius_cm + aoc::protocol::emit::CaravanConversionCodec::kPlacementSlackCm)
        out.refusal = fmt::format("its TargetTransform stands {:.0f} cm from the {} across the ground, past the {:.0f} cm of the record's placement cylinder and the {:.0f} more that are allowed",
                                  out.apart_cm, anchor_name, radius_cm, aoc::protocol::emit::CaravanConversionCodec::kPlacementSlackCm);
    return out;
}

}  // namespace aoc::net
