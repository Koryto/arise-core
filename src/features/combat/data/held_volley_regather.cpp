#include "features/combat/data/held_volley_regather.h"

namespace aoc::combat {

bool HeldVolleyRegatherPolicy::should_regather(bool is_held, bool gathers_targets, bool has_fires,
                                               bool stranded_use, bool already_struck,
                                               bool already_locked) noexcept {
    return is_held && gathers_targets && has_fires && !stranded_use && !already_struck && !already_locked;
}

bool HeldVolleyRegatherPolicy::is_locked_hit(bool matches_use, bool hit_looped, bool hit_branched,
                                             bool hit_from_release) noexcept {
    return matches_use && (hit_looped || hit_branched || hit_from_release);
}

bool HeldVolleyRegatherPolicy::is_replaceable_hit(bool matches_use, bool hit_looped, bool hit_branched,
                                                  bool hit_from_release) noexcept {
    return matches_use && !hit_looped && !hit_branched && !hit_from_release;
}

}  // namespace aoc::combat
