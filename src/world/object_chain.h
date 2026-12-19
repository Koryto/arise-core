#pragma once
// A static object named by the chain of its outers, as retail's export lists print it ("Name <- Outer <- ... <-
// /package/path", docs/game/re/other-player-opens.json), with the network checksum each link is exported under. The
// floor a body stands on is one (features/players/data/landscape_floor.h); an open writes it as a package-map export
// (NpcEmitter::chain_export) and names its innermost link by reference (ReplicatedBasedMovement.MovementBase).
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

struct ObjectChainLink {
    std::string name;
    uint32_t checksum = 0;
};

struct ObjectChain {
    /// Innermost first; the last link is the package path.
    std::vector<ObjectChainLink> links;

    bool empty() const { return links.empty(); }
    /// The chain as retail prints it. Two chains are the same object exactly when their keys are.
    std::string key() const {
        std::string out;
        for (const auto& link : links) out += (out.empty() ? "" : " <- ") + link.name;
        return out;
    }
};

}  // namespace aoc::world
