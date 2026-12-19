#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
namespace aoc::net {
using CharacterPosition = std::array<double, 3>;
inline bool valid_character_position(const CharacterPosition& p) {
    // Operational bound for the current Verra bootstrap (100 km per axis).
    // Reject non-finite/outlandish client reports before writing spawn data.
    for (double axis : p) if (!std::isfinite(axis) || std::abs(axis) > 10000000) return false;
    return true;
}
/// Whether a position differs from the last one written: there is none yet,
/// or they are a centimetre or more apart on some axis
/// (docs/character-position-persistence.md). Both writers ask it -- the
/// receive path before its once-a-second write, the teardown before it
/// writes the last grounded step (`forget_connection`) -- so the two agree
/// on which positions are new.
inline bool position_moved_on(const CharacterPosition& position,
                              const std::optional<CharacterPosition>& saved) {
    if (!saved) return true;
    for (size_t axis = 0; axis < 3; ++axis)
        if (std::abs(position[axis] - (*saved)[axis]) >= 1.0) return true;
    return false;
}
}
