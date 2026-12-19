// GameServer needs a live database, so this pins at the source where a ridden mount's move is handed to the position
// writer (docs/persistence.md "Positions"). Only the character's own grounded step went there, so a logout in the
// saddle came back at the last step on foot: on 2026-10-22 Elythra rode a Lionhold Charger for nine minutes and
// relogged where she had got on. A grounded move of the mount now goes over as the seat the dismount would put the
// rider on -- the mount's place plus the rider's capsule, retail's +197 -- and the three places that know that height
// share one constant, so the saved seat and the dismount's seat cannot drift apart.
#include "protocol/emit/mount_link_codec.h"
#include "source_pins.h"

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto inbound = without_comments(read_source(root / "src/net/game_server/game_server_inbound.cpp"));
    const auto inventory = without_comments(read_source(root / "src/features/inventory/net/game_server_inventory.cpp"));
    const auto boats = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
    const auto ship_view = without_comments(read_source(root / "src/net/boats/ship_view.cpp"));
    constexpr std::string_view height = "MountLinkCodec::kRiderSeatHeightCm";
    static_assert(aoc::protocol::emit::MountLinkCodec::kRiderSeatHeightCm == 197.0,
                  "the rider's seat is retail's +197 above the mount");

    // The ride's move: under the ride's own branch, a grounded move of the mount is handed over as the seat, and the
    // last saved position follows it, as the walker's step does in the receive path.
    const auto ride = between(inbound, "it->active_mount->where = move->location;", "} else if (it && it->active_boat",
                              "the ride's move");
    // And not a dead rider's: while it lies dead its respawn point is what is stored (R15-4,
    // EmberspringService::hold_dead_respawn).
    pin(has(ride, "if (move->movement_mode == 1 && !it->position_held_for_death()) {"),
        "only a grounded move of the mount of a rider not lying dead is saved",
        "movement_mode == 1 && !position_held_for_death");
    pin(has(ride, height), "the saved seat is the mount's place plus the rider's capsule", std::string(height));
    pin(in_order(ride, "aoc::net::position_moved_on(seat, it->position_last_saved)",
                 "position_writer_.submit(it->char_id, it->position_world, seat)"),
        "a seat that moved on is handed to the position writer", "position_moved_on, then submit");
    pin(has(ride, "it->position_last_saved = seat;"), "the last saved position follows the seat", "position_last_saved");

    // The dismount and the boat's unseat put the rider down at the same height, by the same name.
    pin(has(between(inventory, "aoc::protocol::emit::MountLinkCodec::unseated(", "cs.facing_deg", "the dismount"), height),
        "the dismount's seat uses the shared height", std::string(height));
    pin(has(between(boats, "const aoc::net::CharacterPosition detach_at = place", "boat.facing", "the boat's unseat"),
            height) &&
            has(between(ship_view, "std::array<double, 3> ship_helm_dismount_point(", "\n}", "ship_helm_dismount_point"),
                height),
        "the boat's unseat and fallback helm dismount point use the shared height", std::string(height));
    pin(!has(inventory, "+ 197.0") && !has(boats, "+ 197.0") && !has(ship_view, "+ 197.0"),
        "no bare 197 beside the constant", "197.0");
    return 0;
}
