#pragma once
// The settlement-centre foliage the server has opened an AIntrepidStateIFA
// for (docs/gathering-wire.md "Node-layout foliage"), by the same identity a
// 945 request names a world cell's component: FoliageName#number and the
// component's UUID name#number. Unlike design/foliage-cells.json this changes
// at run time -- a node's level decides which components it has -- so the
// game server fills it in as it opens and retires those actors, and
// `GatheringCatalog::resolve` and the harvest's ground position ask it after
// the (immutable) world catalogs have not answered.
//
// Game thread only; no locking.
#include "world/gathering/foliage_cells.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

class NodeFoliageRegistry {
public:
    struct Component {
        FoliageCellComponent identity;
        // World position of each instance, by OriginalInstanceIndex.
        std::vector<std::array<double, 3>> positions;
    };

    // Replaces whatever `foliage_name`#`number` held.
    void set(const std::string& foliage_name, int32_t number, std::vector<Component> components) {
        cells_[{foliage_name, number}] = std::move(components);
    }
    void erase(const std::string& foliage_name, int32_t number) { cells_.erase({foliage_name, number}); }

    const FoliageCellComponent* find_component(const std::string& foliage_name, int32_t number,
                                               const std::string& uuid_name, int32_t uuid_number) const {
        const auto* found = find(foliage_name, number, uuid_name, uuid_number);
        return found ? &found->identity : nullptr;
    }

    std::optional<std::array<double, 3>> position(const std::string& foliage_name, int32_t number,
                                                  const std::string& uuid_name, int32_t uuid_number,
                                                  int32_t instance_index) const {
        const auto* found = find(foliage_name, number, uuid_name, uuid_number);
        if (!found || instance_index < 0 || static_cast<size_t>(instance_index) >= found->positions.size())
            return std::nullopt;
        return found->positions[static_cast<size_t>(instance_index)];
    }

private:
    const Component* find(const std::string& foliage_name, int32_t number, const std::string& uuid_name,
                          int32_t uuid_number) const {
        const auto it = cells_.find({foliage_name, number});
        if (it == cells_.end()) return nullptr;
        for (const auto& c : it->second)
            if (c.identity.uuid_name == uuid_name && c.identity.uuid_number == uuid_number) return &c;
        return nullptr;
    }

    std::map<std::pair<std::string, int32_t>, std::vector<Component>> cells_;
};

// What `retire_node_foliage_views` (net/game_server/node_foliage.inl) does, for one connection, with an actor a
// level change replaced -- pure so the decision can be tested.
enum class NodeFoliageRetire {
    None,     // this connection never had the actor: nothing to destroy
    Wake,     // dormant and its channel really closed: reopen it (no exports) so the Destroyed close lands on a live one
    Deliver,  // an open still in flight: push on
    Destroy,  // awake: the Destroyed close
};
// `closes_after_open` is `foliage_closes_after_open(mode)`: only under the two delta modes does a dormant view's
// channel stand closed. Under FreshReopen and NoDormancy `dormant` just means idle -- the channel is still open, a
// second bOpen would read as "channel already opened locally" -- so the close goes straight out.
inline NodeFoliageRetire node_foliage_retire_step(bool has_view, bool dormant, bool delivery_opened,
                                                  bool closes_after_open) {
    if (!has_view) return NodeFoliageRetire::None;
    if (dormant && closes_after_open) return NodeFoliageRetire::Wake;
    if (!dormant && !delivery_opened) return NodeFoliageRetire::Deliver;
    return NodeFoliageRetire::Destroy;
}

}  // namespace aoc::world
