#include "abilities/mount_area_pairs.h"

#include "abilities/npc_damage.h"
#include "world/pet_hate.h"

#include <algorithm>
#include <utility>

namespace aoc::abilities {

void MountAreaPairs::arm(const std::vector<std::string>& reached, const IsRiding& is_riding) {
    holds_.clear();
    for (const auto& key : reached) {
        const auto owner = aoc::world::mount_hate_owner(key);
        if (!owner) continue;
        if (std::find(reached.begin(), reached.end(), *owner) == reached.end()) continue;
        if (armed(*owner)) continue;
        // The hate key names the mount's owner whether or not they are in the
        // saddle. A player standing next to an idle mount is not this pair.
        if (!is_riding(*owner)) continue;
        holds_.push_back(Hold{*owner, {}, std::nullopt});
    }
}

void MountAreaPairs::clear() { holds_.clear(); }

bool MountAreaPairs::armed(const std::string& rider) const {
    return std::any_of(holds_.begin(), holds_.end(), [&](const Hold& one) { return one.rider == rider; });
}

bool MountAreaPairs::hold_rider(const std::string& rider, std::vector<protocol::emit::HitInstance>& hits) {
    const auto held = std::find_if(holds_.begin(), holds_.end(), [&](const Hold& one) { return one.rider == rider; });
    if (held == holds_.end()) return false;
    held->hits = std::move(hits);
    return true;
}

bool MountAreaPairs::hold_mount(const std::string& rider, protocol::emit::HitTarget mount) {
    const auto held = std::find_if(holds_.begin(), holds_.end(), [&](const Hold& one) { return one.rider == rider; });
    if (held == holds_.end()) return false;
    held->mount = std::move(mount);
    return true;
}

std::vector<MountAreaPairs::Confirmation> MountAreaPairs::take(double from_x, double from_y, double from_z) {
    auto holds = std::move(holds_);
    holds_.clear();
    std::vector<Confirmation> out;
    for (auto& hold : holds) {
        if (hold.hits.empty()) continue;
        Confirmation one;
        one.rider = std::move(hold.rider);
        // A recursive miss clears the front flags and leaves kHitMiss on the
        // carried instance. Either one is a miss, and a miss is not attached.
        const bool rider_missed = std::any_of(hold.hits.begin(), hold.hits.end(), [](const auto& hit) {
            return (hit.target.flags & protocol::emit::kHitMiss) != 0;
        });
        if (hold.mount && !rider_missed) {
            // The bounce is not the host. npc_recursive_hit clears the
            // front's stat mods and leaves the damage, and ImpactNormal
            // (0, 0, -1), on the carried instance. Attaching the mount
            // there would overwrite that normal and put the mount on the
            // bounce. The ability's own hit is always the front.
            auto* host = &hold.hits.front();
            const auto aim = [&](protocol::emit::HitTarget& target) {
                if (target.x_cm == 0 && target.y_cm == 0 && target.z_cm == 0) return;
                if (const auto normal = impact_normal(target.x_cm, target.y_cm, target.z_cm, from_x, from_y, from_z))
                    target.normal = *normal;
            };
            aim(host->target);
            aim(*hold.mount);
            *host = npc_area_hit(std::move(*host), std::move(*hold.mount), from_x, from_y, from_z);
            one.with_mount = true;
        }
        one.hits = std::move(hold.hits);
        out.push_back(std::move(one));
    }
    return out;
}

}  // namespace aoc::abilities
