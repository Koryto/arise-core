#pragma once
// What a creature's movement update carries while its swing plays a montage whose travel is root motion
// (docs/creature-lunges.md, "Root motion on the wire").
//
// The block is ACharacter::RepRootMotion and its encoder is protocol/emit/rep_root_motion_codec.h;
// design generator holds the frames it is built to. The codec leaves one thing to its
// caller: which update says what. It writes the montage's reference (h40) and bIsActive (h41) only when the
// block carries a reference -- the first update of a swing, per watcher -- and every later update of that swing
// is h44, h45, h46 and h51. This component decides that, per creature and per watching client.
//
// WHERE THE LINE IS
// -----------------
// The feed knows when each swing's montage began and how long it runs, which watchers it has already given the
// montage's reference to, and what the creature's position is as of this update. It does not know how a
// montage is made known to a client: a reference is the NetGUID the watcher's own connection has for the asset,
// and exporting the asset to that connection is the server's. That is `INpcRootMotionSink::montage_for`, so
// the feed runs with no GameServer, against a fake in its test. It owns all its state; nothing here is global.
//
// The feed is not wired into the movement updates by this header: whoever sends them calls `begin` when a swing
// whose `NpcSwing::root_motion()` is set starts its montage, `attach` for each watcher's update while
// `active`, and `end` when the swing is over (src/abilities/npc_attack_catalog.h).
#include "abilities/cast_section_catalog.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/rep_root_motion_codec.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace aoc::net {

/// When a swing's montage began on the server and how many seconds after that it is over.
struct NpcMontageClock {
    std::chrono::steady_clock::time_point began;
    double ends_s = 0.0;
};

/// Seconds since the montage began; never negative (a `now` before `began` is 0). This is the block's
/// Position (h44) and is the one place the montage's own time is worked out: a branch jump or a loop would
/// extend it here, so that every watcher reads the same time.
double npc_montage_position(const NpcMontageClock& clock, std::chrono::steady_clock::time_point now);

/// What the feed needs from the server: a montage as one watcher's connection knows it.
class INpcRootMotionSink {
public:
    virtual ~INpcRootMotionSink() = default;

    /// The montage's NetGUID as `watcher` knows it, exporting the asset to that watcher first when it has not
    /// seen it. `std::nullopt` when it could not be exported to that watcher now; the feed then sends that
    /// watcher no block for the update and asks again with the next one.
    virtual std::optional<protocol::emit::FIntrepidNetworkGUID> montage_for(
        const std::string& watcher, const abilities::CastSectionCatalog::Montage& montage) = 0;
};

class NpcRootMotionFeed {
public:
    explicit NpcRootMotionFeed(INpcRootMotionSink& sink);

    /// A creature's swing starts playing `montage` at `began`, over `ends_s` seconds later. A new `use` for
    /// the actor starts a fresh feed: no watcher has been told the montage. The same `use` again while the
    /// feed's montage is not over at `began` only moves the clock and keeps the watchers already told; if that
    /// montage is over by `began` (its swing never reached `end`, and a creature's use numbers start again when
    /// it is made again), the new swing replaces the feed exactly as a new `use` does. Every other creature's
    /// feed whose montage is over at `began` is dropped, so the map holds the creatures swinging now and no more.
    void begin(uint64_t actor, uint32_t use, const abilities::CastSectionCatalog::Montage& montage,
               std::chrono::steady_clock::time_point began, double ends_s);

    /// The creature's swing is over (it died, was knocked out of it, or finished): its feed is dropped. An actor
    /// with no feed is left alone.
    void end(uint64_t actor);

    /// The block for one watcher's update of `actor` at `now`, from the creature's position, yaw (degrees) and
    /// velocity `(vx, vy, vz)` (cm/s) as that update carries them. `std::nullopt` when the actor has no feed or its
    /// montage is over at `now` (the feed is dropped then), and when this watcher has not been told the montage
    /// and the sink could not give its reference: the watcher stays untold, so the next update asks again.
    /// The first block a watcher gets of a use carries `animation` (h40 and h41); later ones do not. The sink
    /// is asked at most once per call and never for a watcher already told.
    std::optional<protocol::emit::RepRootMotion> attach(uint64_t actor, const std::string& watcher,
                                                        std::chrono::steady_clock::time_point now, double x,
                                                        double y, double z, double yaw, double vx, double vy,
                                                        double vz = 0.0);

    /// Whether the actor has a feed whose montage is not over at `now`.
    bool active(uint64_t actor, std::chrono::steady_clock::time_point now) const;

private:
    struct Feed {
        uint32_t use = 0;
        abilities::CastSectionCatalog::Montage montage;
        NpcMontageClock clock;
        std::set<std::string> told;   // the watchers that have the montage's reference
    };

    INpcRootMotionSink& sink_;
    std::map<uint64_t, Feed> feeds_;
};

}  // namespace aoc::net
