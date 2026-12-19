#include "features/nodes/data/node_roles_projection.h"

namespace aoc::nodes {

bool NodeRolesProjection::uses_gm_test_node(int64_t stored_mayor, int64_t stored_citizen, bool game_master) {
    return game_master && stored_mayor == 0 && stored_citizen == 0;
}

WireNodeRoles NodeRolesProjection::for_wire(int64_t stored_mayor, int64_t stored_citizen, bool game_master) {
    if (uses_gm_test_node(stored_mayor, stored_citizen, game_master)) {
        return {kGmMountTestNodeId, kGmMountTestNodeId};
    }
    return {stored_mayor, stored_citizen};
}

int64_t NodeRolesProjection::real_citizen_id(int64_t citizen) {
    return citizen == kGmMountTestNodeId ? 0 : citizen;
}

}  // namespace aoc::nodes
