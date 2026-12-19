#include "features/players/data/breath_move_selector.h"

namespace aoc::players {

const aoc::wire::PackedCharacterMove* BreathMoveSelector::select_foot_move(
    bool placed, bool judged,
    const aoc::wire::PackedCharacterMove* trusted,
    const std::vector<aoc::wire::PackedCharacterMove>& elevator_rides) {
    if (placed || judged) return nullptr;
    if (trusted) return trusted;
    if (!elevator_rides.empty()) return &elevator_rides.back();
    return nullptr;
}

}  // namespace aoc::players
