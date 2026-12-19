// Holds the bodies moved out of crowd_control_shadow.h.
// The header's own file comment explains the thing.
#include "net/connection/crowd_control_shadow.h"

#include "protocol/emit/crowd_control_state_codec.h"

namespace aoc::net {

bool is_snare_only_change(bool snares, aoc::protocol::emit::CrowdControlAnimationRequest request) {
    return snares && !aoc::protocol::emit::CrowdControlStateCodec::end_lead(static_cast<uint8_t>(request));
}

CrowdControlSend decide_crowd_control_send(const CrowdControlShadow& shadow, bool snare_only,
                                           uint8_t status_flags, float snare_value) {
    if (!snare_only) return CrowdControlSend::kFull;
    if (!shadow.status_flags || *shadow.status_flags != status_flags) return CrowdControlSend::kFlagsAndSnareValue;
    if (!shadow.snare_value || *shadow.snare_value != snare_value) return CrowdControlSend::kSnareValueAlone;
    return CrowdControlSend::kNothing;
}

CrowdControlShadow shadow_after_send(CrowdControlShadow shadow, CrowdControlSend decision,
                                     uint8_t status_flags, float snare_value) {
    if (decision == CrowdControlSend::kNothing) return shadow;
    shadow.status_flags = status_flags;
    if (decision != CrowdControlSend::kFull) shadow.snare_value = snare_value;
    return shadow;
}

}  // namespace aoc::net
