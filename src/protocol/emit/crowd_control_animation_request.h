#pragma once
// `ECrowdControlAnimationRequest` (docs/client type layout
// client type layout): the montage slot a lock's record
// asks a creature's `CrowdControlMontages[request]` for, and the byte
// CrowdControlState replicates as AnimationRequest
// (protocol/emit/crowd_control_state_codec.h). One definition for both the
// wire and the crowd-control record catalog that reads it out of the design
// data (abilities/crowd_control_record_catalog.h).
#include <cstdint>

namespace aoc::protocol::emit {

enum class CrowdControlAnimationRequest : uint8_t {
    kStunned = 0,
    kTripped = 1,
    kSleep = 2,
    kCustom = 242,
    kNone = 255,
};

}  // namespace aoc::protocol::emit
