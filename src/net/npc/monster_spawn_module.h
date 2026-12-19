#pragma once
#include "world/monster_catalog.h"
#include "util/runtime_paths.h"
#include <spdlog/spdlog.h>
#include <memory>

namespace aoc::net {

// Accessed from the GM dispatch while client_mu_ is held. Reload swaps a
// complete catalog; queued and active actors own immutable definition snapshots.
class MonsterSpawnModule {
public:
    const world::MonsterCatalog& catalog(const std::string& configured) {
        if (!catalog_) reload(configured);
        return *catalog_;
    }
    /// The catalog if one already stands, without loading it. `catalog()`
    /// above parses every Blueprint the first time nothing has: fine from the
    /// population's own startup or a GM's `!spawnmonster`, not from a
    /// player's cast on the packet path with `client_mu_` held (review of
    /// fix/casts-spare-friendly-creatures: with `--no-monster-population`,
    /// the first swing near a roster NPC would otherwise parse 927 Blueprint
    /// files -- 31 MB of JSON -- inside that one combat tick).
    const world::MonsterCatalog* loaded() const { return catalog_.get(); }
    const world::MonsterCatalog& reload(const std::string& configured);
private:
    std::shared_ptr<const world::MonsterCatalog> catalog_;
};

} // namespace aoc::net
