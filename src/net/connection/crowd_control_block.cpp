// The block of a crowd-control decision. The header's own comment explains the thing.
#include "net/connection/crowd_control_block.h"

namespace aoc::net {

aoc::protocol::emit::BunchWriter crowd_control_block(CrowdControlSend decision, uint64_t component_guid,
                                                      uint32_t server_id, uint32_t randomizer,
                                                      const aoc::protocol::emit::CrowdControlState& state) {
    using aoc::protocol::emit::CrowdControlStateCodec;
    switch (decision) {
        case CrowdControlSend::kSnareValueAlone:
            return CrowdControlStateCodec::component_at_snare_value(component_guid, server_id, randomizer,
                                                                    state.snare_value);
        case CrowdControlSend::kFlagsAndSnareValue:
            return CrowdControlStateCodec::component_at_snare(component_guid, server_id, randomizer,
                                                              state.status_flags, state.snare_value);
        case CrowdControlSend::kFull:
        case CrowdControlSend::kNothing:
            break;
    }
    return CrowdControlStateCodec::component_at(component_guid, server_id, randomizer, state);
}

aoc::protocol::emit::BunchWriter displacement_block(uint64_t component_guid, uint32_t server_id,
                                                     uint32_t randomizer, uint8_t status_flags,
                                                     const aoc::protocol::emit::CrowdControlDisplacement& state) {
    return aoc::protocol::emit::CrowdControlStateCodec::component_at_displacement(component_guid, server_id,
                                                                                 randomizer, status_flags, state);
}

}  // namespace aoc::net
