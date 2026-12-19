#pragma once

#include "abilities/use_receipt.h"

#include <chrono>

namespace aoc::combat {

// A cast with an actual CancelOnMove branch never reaches deferred payment
// after the caster walks out. The existing receipt settles that whole use.
bool cast_cancelled_by_movement(bool cancels_on_move,
                       const abilities::UseReceipt& receipt,
                       std::chrono::steady_clock::time_point last_moved_at,
                       std::chrono::steady_clock::duration move_grace);

}  // namespace aoc::combat
