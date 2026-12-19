#include "features/combat/data/cast_move_cancel.h"

namespace aoc::combat {

bool cast_cancelled_by_movement(bool cancels_on_move,
                       const abilities::UseReceipt& receipt,
                       std::chrono::steady_clock::time_point last_moved_at,
                       std::chrono::steady_clock::duration move_grace) {
    // A branch/release or a landed consumption notify has already left this cast phase.
    if (!cancels_on_move || !receipt.consumes_at
        || receipt.moved || receipt.struck || receipt.held) return false;
    // The grace counts from the press, not from `started`, the montage's own
    // clock, which a progress modifier moves (`UseReceipt::moved_with_cast`):
    // a step taken before a cast Divine Infusion completed is not one out of it.
    return last_moved_at > receipt.started - receipt.moved_by + move_grace
        && last_moved_at < *receipt.consumes_at && receipt.playing(last_moved_at);
}

}  // namespace aoc::combat
