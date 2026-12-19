#pragma once

#include "protocol/emit/intrepid_netguid.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::abilities { class EffectRecordCatalog; }
namespace aoc::world { struct StatusEffect; }
namespace aoc::protocol::emit { class BunchWriter; struct EffectInstance; }

namespace aoc::net {

// One opened mount's CurrentEffects receipt on one connection. Send failures
// keep the old receipt so the same delta can be retried in sequence.
struct MountStatusEffectView {
    struct Stamp {
        uint64_t record = 0;
        std::string instigator;
        std::chrono::steady_clock::time_point applied{}, expires{};
        int stacks = 1;
        std::optional<bool> pvp_forced;
        bool operator==(const Stamp&) const = default;
    };
    using Entry = std::function<protocol::emit::EffectInstance(const world::StatusEffect&, double)>;
    using Send = std::function<bool(const protocol::emit::BunchWriter&)>;

    protocol::emit::FIntrepidNetworkGUID actor{};
    uint64_t generation = 0;
    std::string owner_key;
    uint32_t array_key = 0;
    std::map<uint32_t, Stamp> shown;
    std::set<uint32_t> pending_ends;

    void bind(const protocol::emit::FIntrepidNetworkGUID& current_actor,
              uint64_t current_generation, const std::string& current_owner);
    bool end(uint32_t item, const Send& send);
    void sync(const std::vector<world::StatusEffect>& effects,
              std::chrono::steady_clock::time_point now,
              const abilities::EffectRecordCatalog& records,
              const Entry& make_entry, const Send& send);
};

}  // namespace aoc::net
