#include "features/tunnel/net/tunnel_seam.h"

namespace aoc::tunnel {

std::unique_ptr<grpc::Service> create_tunnel_service(
    aoc::net::UdpTunnels& /*tunnels*/,
    const aoc::accounts::GameTokenResolver& /*tokens*/,
    bool /*auth_required*/,
    std::string /*game_ip*/,
    uint16_t /*game_port*/,
    bool /*require_tunnel*/) {
    return nullptr;
}

}  // namespace aoc::tunnel
