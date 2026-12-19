#pragma once

#include <cstdint>

namespace aoc::net {

// AActor handles and ENetRole values shared by the actor emitters in this
// folder, for this client build. Handle 1 is AuthServerIDReplicated
// (docs/gathering-wire.md:828, docs/game/re/other-player-layout.md:109);
// handles 8 and 16 are RemoteRole and Role (docs/node-layout-wire.md:36-37);
// the ENetRole numbers are in docs/client-restart-live.md.
struct ActorReplicationConstants {
    static constexpr uint32_t kAuthServerIdHandle = 1;
    static constexpr uint32_t kRemoteRoleHandle = 8;
    static constexpr uint32_t kRoleHandle = 16;
    static constexpr uint32_t kSimulatedProxy = 1;
    static constexpr uint32_t kAuthority = 4;
};

} // namespace aoc::net
