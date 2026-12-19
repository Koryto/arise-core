#pragma once
// ============================================================================
//  features/caravans/net/wagon_driver.h
//
//  The character a call on a wagon is for, as the components that decide on it (Collect Cargo, Turn In) see it: whose it is, its name and whether it is dead. A subset of CaravanPlayer
//  (caravan_service.h), which the service hands over for each call.
// ============================================================================
#include <array>
#include <cstdint>
#include <string>

namespace aoc::net {

struct WagonDriver {
    std::array<uint32_t, 4> guid{};   // its CharacterGuid: the wagon's owner, and Collect Cargo's 236 instigator
    std::string name;
    bool dead = false;
};

}  // namespace aoc::net
