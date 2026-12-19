#pragma once
// Optional seam for the private Tunnel/Open gRPC service.
// Standalone core builds link no_tunnel_service.cpp (returns nullptr so Tunnel/Open answers UNIMPLEMENTED).
// When modules/accounts-platform is present, it links aoc_tunnel_service and provides the real implementation.

#include <cstdint>
#include <memory>
#include <string>

#include <grpcpp/impl/service_type.h>

namespace aoc::accounts {
class GameTokenResolver;
}
namespace aoc::net {
class UdpTunnels;
}

namespace aoc::tunnel {

inline constexpr uint32_t kLoopbackPort = 17777;

std::unique_ptr<grpc::Service> create_tunnel_service(
    aoc::net::UdpTunnels& tunnels,
    const aoc::accounts::GameTokenResolver& tokens,
    bool auth_required,
    std::string game_ip,
    uint16_t game_port,
    bool require_tunnel);

}  // namespace aoc::tunnel
