#pragma once
// The hold behind a creature's two-target area confirmation: one volume landing that strikes a rider and their summoned
// mount sends ONE ClientHitConfirmations FHitInst with both targets, the nearer first (retail packets 6422 and 6845 of
// aoc_tank_ability_rotation_20260203_165606; `npc_area_hit`, abilities/npc_damage.h). The rider's confirmation is built
// by `GameServer::confirm_npc_hit` and the mount's target by `land_npc_attack_on_mount`, two deliveries of the same
// landing, so the first is held until the second has landed and the pair goes out at the landing's flush.
//
// This is that bookkeeping and nothing else, so a test drives it with no server: who is paired, what is held, and what
// a flush sends. The server keeps one instance, asks it at its call sites, and sends what `take` returns.
#include "protocol/emit/hit_confirmation_codec.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::abilities {

class MountAreaPairs {
public:
    /// Whether the connection `owner_key` is in the saddle of their mount. The hate key of a mount names its owner
    /// whether or not they ride, so the owner standing beside an idle mount is not this pair.
    using IsRiding = std::function<bool(const std::string& owner_key)>;

    /// What one pair sends at the flush: the rider's hits, with the mount's target attached to `hits.front()` when
    /// `with_mount`. A rider whose pair did not form, or who was missed, comes out as on foot.
    struct Confirmation {
        std::string rider;
        std::vector<protocol::emit::HitInstance> hits;
        bool with_mount = false;
    };

    /// Forget what is held, then pair every owner of `reached` whose mount is also in `reached` (the hate key
    /// `world::mount_hate_owner` names the owner) and who is riding it. An owner is paired once.
    void arm(const std::vector<std::string>& reached, const IsRiding& is_riding);

    /// Forget everything held.
    void clear();

    /// Whether `rider` has a pair armed.
    bool armed(const std::string& rider) const;

    /// Hold the rider's confirmation of an armed pair: true, and `hits` is moved from. For anyone else false, and
    /// `hits` stays the caller's to send.
    bool hold_rider(const std::string& rider, std::vector<protocol::emit::HitInstance>& hits);

    /// Hold the mount's target of an armed pair; false for a rider with no pair armed.
    bool hold_mount(const std::string& rider, protocol::emit::HitTarget mount);

    /// Everything held, handed over and forgotten, in the order the pairs were armed. A pair with no rider's hits
    /// (the rider's delivery never came) is dropped. The mount is attached with `npc_area_hit` to `hits.front()`, the
    /// ability's own hit, only when a mount's target is held and no held hit is a miss: `npc_recursive_hit` clears the
    /// front's flags and leaves kHitMiss and the damage on the carried bounce, and a miss is not attached. Each
    /// target's impact normal is aimed at the creature at (from_x, from_y, from_z) first.
    std::vector<Confirmation> take(double from_x, double from_y, double from_z);

private:
    struct Hold {
        std::string rider;
        std::vector<protocol::emit::HitInstance> hits;
        std::optional<protocol::emit::HitTarget> mount;
    };
    std::vector<Hold> holds_;
};

}  // namespace aoc::abilities
