// Holds the bodies moved out of netguid_allocator.h.
// The header's own file comment explains the thing.
#include "net/bootstrap/netguid_allocator.h"

namespace aoc::net::bootstrap {

void NetGUIDAllocator::allocate_for_character(CharacterProfile& profile) {
    profile.pc_netguid_obj           = alloc_dynamic_obj();
    profile.pawn_netguid_obj         = alloc_dynamic_obj();
    profile.player_state_netguid_obj = alloc_dynamic_obj();
}

void NetGUIDAllocator::use_captured_hatemost_netguids(CharacterProfile& profile) const {
    profile.pc_netguid_obj            = 10341530ULL;    // from pc_spawn fixture
    profile.pawn_netguid_obj          = 0;              // TODO(Phase D): extract from pkt#78
    profile.player_state_netguid_obj  = 0;              // TODO(Phase D)
}

}  // namespace aoc::net::bootstrap
