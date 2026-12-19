#pragma once
// The fields an ability leaves standing (docs/abilities.md).
//
// A hit that names a lingering zone puts one down where it landed, and the
// zone burns whatever is inside it every so many seconds until its lifetime
// runs out. `Mage_MagmaField` leaves one for eight seconds, ticking every
// two, over five metres.
//
// Nothing here knows about NPCs, channels or the wire. A zone says where it
// stands, how wide it is and when its next tick is due; finding what is
// inside it and taking the health off is the caller's, which is what keeps
// this testable without a server.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include "abilities/lingering_zone_catalog.h"
#include "world/relationships.h"

namespace aoc::world {

using ZoneClock = std::chrono::steady_clock;

/// One character a zone's hit is asked about: a creature or a player, as the
/// tick finds them standing in it (docs/abilities.md, "Whom a zone reaches").
struct ZoneCandidate {
    /// What the zone knows it by, in `cross` and in a crossing's `targets`:
    /// a creature's actor guid, a player's character actor -- the pawn's
    /// block base, the id the effect engine already binds the character
    /// under (net/character/character_effect_world.h). The two ranges do not
    /// meet.
    uint64_t actor = 0;
    bool player = false;
    /// The zone's owner itself, which a hit reaches only as Self.
    bool owner = false;
    bool alive = true;
    /// What the owner may do to it: for a player `GameServer::pair_permissions`
    /// (retail's rule), for a creature `RelationshipCatalog::permissions`;
    /// nothing when the relationship between the two is undefined.
    std::optional<uint8_t> permissions;
    /// In the owner's party (`HitCandidate::party`).
    bool party = false;
};

/// One tick of one standing zone: where to look and what to apply there.
struct ZoneTick {
    uint64_t instance = 0;      // which standing zone this came from
    uint64_t left_by = 0;       // the ability that left it, for the report back
    std::string owner;          // the character whose it is, for the damage it does
    std::string name;           // the zone record, for the log
    double x = 0, y = 0, z = 0;
    double radius = 0;          // centimetres
    int index = 0;              // 0 for the first tick of this zone
    // The moment the field landed, which applies the record's `InitialHits`
    // rather than its `LingeringHits`. Not a tick with a number: the ticks
    // keep their own counting so a field still burns as many times as its
    // lifetime over its interval says.
    bool initial = false;
    // The moment the field goes out, which applies its `EndHits` and nothing
    // else. A mine spends its whole life waiting for this one.
    bool ending = false;
    const abilities::LingeringZone* record = nullptr;
    // Someone walked in, or walked out. Not on the tick clock at all: these
    // happen when a target moves, which is why a zone has to remember who was
    // standing in it. `targets` names exactly who crossed, where every other
    // moment applies to whatever the zone covers.
    //
    // Last in the struct on purpose: every other field is positionally
    // initialised, here and in the tests, and putting these in the middle
    // silently shifted `record` into a bool.
    bool entering = false, leaving = false;
    std::vector<uint64_t> targets;
    // Since the zone's previous fired tick, for the `[Timing]` line
    // (`GameServer::burn`) that measures it against the record's own
    // interval; -1 for the first tick a zone ever fires, which has no
    // previous to measure from. Not an `optional<double>`: every other
    // field here is positionally initialised, and this one has to default
    // for `ending()` and `cross()`'s ticks, which are not on the interval
    // clock at all.
    double since_previous = -1;
    // The owner's facing when the zone was placed, degrees -- what a cone
    // field (`LingeringZone::cone`) opens along.
    double yaw = 0;
    // The zone's hits pass over its owner (`ZoneStand::spares_owner`).
    bool spares_owner = false;
    // (playtest 40f28ade) How long the field has left when this moment
    // happens, by its own clock. It bounds what the moment puts on: 64 of the
    // game's zone hits apply an effect with `bInfiniteDuration` and no number
    // of its own -- Arcane Circle's Arcane Might, every Bard dance's aura --
    // and an effect a ten-second circle grants has no business outliving the
    // circle. Zero means no bound, which is what a caller that is not a zone
    // means. Last, after develop's positional fields, so their initialisers
    // keep their places.
    double seconds_left = 0;
    // A creature's zone (`ZoneStand::creature`): `owner` is the creature's
    // id. Last, for the same reason.
    bool by_creature = false;
    std::optional<bool> pvp_force;
};

/// How a zone is stood when its record alone does not say.
///
/// A Bard dance or Music stands its field through its montage's
/// `UAoCAnimNotifyState_LingeringZone` (abilities/timing_catalog.h,
/// `ZoneWindow`). The field goes out when that window ends, not after the
/// record's own lifetime: `Bard_Dance_Maddening`'s record says 30 s and its
/// montage's window 4.32 s. Its hits spare its owner: what a dance puts on the
/// dancer comes from the ability's own press list and montage keys already,
/// and the field's overlap hits carry the same effects
/// (`Bard_Dance_Shielding_LingerOverlap`: Aura, TempHP, ICD;
/// `Bard_Dance_Nimble_LingerOverlap`: Nimble, Pep). Landing them on the Bard
/// again gave a second shield.
struct ZoneStand {
    std::optional<double> lifetime;
    bool spares_owner = false;
    // A creature's zone (the goblin shaman's ooze,
    // `GameServer::leave_creature_zones`): `owner` is the creature's id, and
    // its ticks land on players only, dealt from the creature's own sheet
    // (`GameServer::land_creature_zone_tick`), never by a player owner's rules.
    bool creature = false;
    std::optional<bool> pvp_force;
};

/// One zone standing in the world.
///
/// The tick clock is anchored at the moment the zone went down and every
/// tick is counted from there, so a slow frame does not make a field last
/// longer -- it makes it catch up.
class StandingZone {
public:
    StandingZone(uint64_t instance, uint64_t left_by, std::string owner,
                 const abilities::LingeringZone& record,
                 double x, double y, double z, double owner_yaw, ZoneClock::time_point placed,
                 const ZoneStand& stand = {})
        : instance_(instance), left_by_(left_by), owner_(std::move(owner)), record_(&record),
          x_(x), y_(y), z_(z), owner_yaw_(owner_yaw), placed_(placed),
          lifetime_(stand.lifetime.value_or(record.lifetime)), spares_owner_(stand.spares_owner),
          creature_(stand.creature), pvp_force_(stand.pvp_force) {}

    /// A creature's zone (`ZoneStand::creature`): `owner()` is the creature's id.
    bool creature() const { return creature_; }
    // A queued future field has no snapshot until it actually appears.
    void capture_pvp_force(ZoneClock::time_point now, bool value);
    /// True only when this player-owned zone is already visible at `now` and has
    /// not yet captured a PvP force flag. Creature zones never hold a player's
    /// PvP force flag and must not trigger per-client `WorldState` locks.
    bool needs_pvp_force_capture(ZoneClock::time_point now) const {
        return !creature_ && !pvp_force_.has_value() && now >= placed_;
    }

    bool expired(ZoneClock::time_point now) const {
        if (cut_ || consumed_) return true;
        if (paused_) return false;
        return now - placed_ >= seconds(lifetime_);
    }

    /// Freezes the zone's remaining lifetime countdown (`SetDurationTimerPaused(true)`,
    /// e.g. Firebrand's `FlamePatch` while tethered to a Flame Minion). Periodic ticks
    /// continue until `expire_now()` or `cut()` is called.
    void pause() { paused_ = true; }
    void set_paused(bool paused) { paused_ = paused; }
    bool is_paused() const { return paused_; }

    /// Immediately expires the zone (unpausing if paused) so ending hits fire and
    /// overlap occupants exit cleanly on the next `crossings()`/`advance()` pass.
    void expire_now() {
        paused_ = false;
        consumed_ = true;
    }

    /// (playtest 2b2e62e3) Spent before its lifetime: a hit of its own that
    /// does nothing at all but be landed says the zone has done its job.
    /// `Ranger_BearTrap_Root` recurses into `Ranger_BearTrap_Consume`, an
    /// empty hit, and that is the trap snapping shut -- left standing, a trap
    /// that ticks every tenth of a second went on biting and rooting for its
    /// whole thirty seconds. It goes out the way an expired zone does, at the
    /// next `advance`, so its actor is closed by the same path -- unlike
    /// `cut`, its ending hits still fire.
    void consume() { consumed_ = true; }
    bool consumed() const { return consumed_; }

    /// Records one applied hit against FLingeringEffectRecordBase::ExpireAfterAppliedHits.
    /// Consumes the zone and returns true once the cap is reached.
    bool record_applied_hit() {
        ++applied_hits_;
        if (record_->expire_after_hits > 0 && applied_hits_ >= record_->expire_after_hits) {
            consumed_ = true;
            return true;
        }
        return false;
    }

    /// Whether the field has passed its DelayTime arming delay (e.g. Ranger_BearTrap_Base 2.0s).
    bool armed(ZoneClock::time_point now) const {
        return now >= placed_ + seconds(record_->delay_time);
    }

    /// How long the field has left at `now`, against its own lifetime
    /// (`ZoneStand::lifetime`, a dance's montage window, or the record's own).
    /// Returns zero once cut, consumed, or past its lifetime; paused zones
    /// (e.g. Firebrand's `FlamePatch`) keep at least one tick remaining so
    /// infinite-duration overlap effects do not expire while paused.
    double left_now(ZoneClock::time_point now) const {
        if (cut_ || consumed_) return 0.0;
        const double remaining = std::max(0.0, lifetime_ - std::chrono::duration<double>(now - placed_).count());
        if (paused_) {
            const double floor_s = record_->tick > 0.0 ? record_->tick : std::max(lifetime_, 1.0);
            return std::max(floor_s, remaining);
        }
        return remaining;
    }

    /// Ends it now, with nothing more: no tick and no ending hits
    /// (`!clear`, net/test_stage.h). The next `advance` drops it.
    void cut() { cut_ = ended_ = true; }

    /// Whether the field has erupted yet. A zone is stood up when the ability
    /// is used but anchored at the montage's hit time, so between the two it
    /// is standing and not yet there.
    bool visible(ZoneClock::time_point now) const { return now >= placed_; }

    /// Every tick whose time has come since the last call.
    ///
    /// A field that ticks four times ticks four times: the count is the
    /// lifetime over the interval, and the last one is not allowed to land
    /// after the field is gone.
    std::vector<ZoneTick> due(ZoneClock::time_point now) {
        std::vector<ZoneTick> out;
        // A zone `!clear` cut, or a trap that has snapped shut (`consume`),
        // does nothing more before `advance` takes it away.
        if (cut_ || consumed_) return out;
        // A radius of zero is not a field: `covers()` and the crossings
        // lambda both test a flat distance against it, and a record the
        // exporter could not read a radius for is not the same as a record
        // that really is a point (abilities/lingering_zone_catalog.h,
        // `stands()`). Emitting ticks for one lands hits only on whoever
        // stands exactly on the cast point, which is not what "it has no
        // radius to burn inside" (below, `LingeringZones::place`) is
        // supposed to mean.
        if (!record_->has_area()) return out;
        const double tick_radius = record_->radius > 0.0 ? record_->radius : record_->bounding_radius();
        const auto total = record_->ticks();
        const auto armed_at = placed_ + seconds(record_->delay_time);
        const bool unlimited = paused_ && record_->tick > 0.0;
        while (unlimited || fired_ < total) {
            // From zero (after any DelayTime arming delay): the first tick is the field landing,
            // and it applies the record's `InitialHits` rather than its `LingeringHits`.
            const auto at = armed_at + seconds(record_->tick * fired_);
            if (at > now) break;
            // A zone a montage window stood goes out with the window, however
            // long its record would have let it tick.
            if (!unlimited && at - placed_ >= seconds(lifetime_)) break;
            // The clock advances either way, but a tick with nothing to
            // apply is not a tick. A mine has no recurring hits at all and
            // was being announced three times over its life, each time with
            // an empty list for the caller to look at.
            const bool landing = fired_ == 0 && !record_->initial.empty();
            // The catalog's Flare adapter matches its raw first-tick skip
            // on this zero-based clock; earlier scheduled ticks pass.
            const bool held_back = record_->last_tick_only && fired_ + 1 < total;
            if (landing || (!record_->hits.empty() && !held_back)) {
                // Since the last tick that actually fired, for the
                // `[Timing]` line; -1 (the field's own default) the first
                // time this zone fires at all. Measured on the clock the
                // tick really ran at, `now`, as the beam's and a status
                // effect's are: two scheduled times always differ by one
                // interval, so a late burn read "+0 ms".
                const double since_previous = last_fired_.time_since_epoch().count()
                    ? std::chrono::duration<double>(now - last_fired_).count() : -1;
                out.push_back({instance_, left_by_, owner_, record_->name, x_, y_, z_,
                               tick_radius, fired_, landing, false, record_,
                               false, false, {}, since_previous, owner_yaw_, spares_owner_, left_now(now),
                               creature_, pvp_force_});
                last_fired_ = now;
            }
            ++fired_;
        }
        return out;
    }

    /// The last thing a zone does: one tick as it goes out, once.
    ///
    /// Separate from `due` because it is not on the tick clock. A field that
    /// ticks four times over eight seconds ends at eight seconds whether or
    /// not a fifth tick would have been due, and a mine with no recurring
    /// hits never enters `due` at all.
    std::vector<ZoneTick> ending(ZoneClock::time_point now) {
        // Only when there is something to do on the way out. `due` already
        // asks the record how many ticks it has; this asks whether it ends
        // with anything, so a field that does not is not announced as
        // ending to every caller in the game.
        // Tank_Wall has no disc (radius 0) but its `end` list names
        // Tank_Wall_Down_Hit (design/lingering-zones.json zone_id
        // 0x5429e45a7ea527d2). The hit applies nothing; it is still the
        // record's fall. Other zero-radius zones stay silent.
        const bool wall = record_->id == 0x5429e45a7ea527d2ULL;
        if (ended_ || record_->ending.empty() || !expired(now) || !(record_->has_area() || wall)) return {};
        ended_ = true;
        const double tick_radius = record_->radius > 0.0 ? record_->radius : record_->bounding_radius();
        // An ending has no field lifetime left, including an early consume;
        // passing 0.0 ensures an ending hit's own finite duration is not capped.
        return {{instance_, left_by_, owner_, record_->name, x_, y_, z_,
                 tick_radius, fired_, false, true, record_, false, false, {}, -1, owner_yaw_,
                 spares_owner_, 0.0, creature_, pvp_force_}};
    }

    /// Who walked in and who walked out since the last pass.
    ///
    /// A zone asks who is inside it at each tick and used to remember
    /// nothing between ticks, so it could not tell a target that has just
    /// walked in from one that was already standing there -- and
    /// `OnBeginOverlapHitsIds` and `OnEndOverlapHitsIds` never fired.
    /// Comparing this pass against the last is the whole of the fix.
    ///
    /// Returns at most two ticks: one for those who entered and one for
    /// those who left, each carrying exactly who crossed.
    std::vector<ZoneTick> cross(std::set<uint64_t> inside, ZoneClock::time_point now) {
        std::vector<ZoneTick> out;
        const double tick_radius = record_->radius > 0.0 ? record_->radius : record_->bounding_radius();
        const auto moment = [&](bool entering, std::vector<uint64_t> who) {
            if (who.empty()) return;
            ZoneTick tick{instance_, left_by_, owner_, record_->name, x_, y_, z_,
                          tick_radius, fired_, false, false, record_};
            tick.entering = entering;
            tick.leaving = !entering;
            tick.yaw = owner_yaw_;
            tick.spares_owner = spares_owner_;
            tick.seconds_left = left_now(now);
            tick.by_creature = creature_;
            tick.pvp_force = pvp_force_;
            tick.targets = std::move(who);
            out.push_back(std::move(tick));
        };
        if (!record_->on_enter.empty()) {
            std::vector<uint64_t> entered;
            std::set_difference(inside.begin(), inside.end(), occupants_.begin(), occupants_.end(),
                                std::back_inserter(entered));
            moment(true, std::move(entered));
        }
        // A zone with an entry hit is told who walks out as well, with or
        // without an exit hit of its own: what the entry put on that stands
        // until the zone ends (`Summoner_Void`'s infinite silence) has to
        // come off with them.
        if (!record_->on_leave.empty() || !record_->on_enter.empty()) {
            std::vector<uint64_t> left;
            std::set_difference(occupants_.begin(), occupants_.end(), inside.begin(), inside.end(),
                                std::back_inserter(left));
            moment(false, std::move(left));
        }
        occupants_ = std::move(inside);
        return out;
    }

    /// Whether this zone cares who crosses it at all. Most do not, and
    /// walking every combatant against one that does not is the cost this
    /// avoids.
    bool watches_crossings() const {
        // Same rule as `due`: a crossing requires a sphere/cone radius or box volumes.
        return !cut_ && record_->has_area() &&
               (!record_->on_enter.empty() || !record_->on_leave.empty());
    }

    /// Whether a point is inside this zone, by the same test its ticks use
    /// (`LingeringZones::inside`).
    bool covers(double x, double y, double body_radius = 0) const;

    uint64_t instance() const { return instance_; }
    uint64_t left_by() const { return left_by_; }
    const std::string& owner() const { return owner_; }
    /// Which way the character who left it was facing, in degrees.
    ///
    /// Only a record whose orientation is `Owner` uses it -- `Tank_Wall`
    /// does, and a wall that ignores it stands across the wrong axis.
    double owner_yaw() const { return owner_yaw_; }
    double x() const { return x_; }
    double y() const { return y_; }
    double z() const { return z_; }
    const abilities::LingeringZone& record() const { return *record_; }
    int fired() const { return fired_; }

    /// Moves a zone that is meant to follow its owner
    /// (`abilities::LingeringZone::follows_owner`) to where they now stand.
    /// A no-op for anyone to call on a zone that is not attached: the caller
    /// (`LingeringZones::follow`) is what decides which zones to ask.
    ///
    /// The tick clock, the hit lists and the lifetime are untouched, and the
    /// zone keeps catching whatever it covers -- which is now a moving circle
    /// rather than a stationary one.
    void move_to(double x, double y, double z) { x_ = x; y_ = y; z_ = z; }

private:
    static ZoneClock::duration seconds(double value) {
        return std::chrono::milliseconds(static_cast<int64_t>(value * 1000.0));
    }
    uint64_t instance_, left_by_;
    std::string owner_;
    const abilities::LingeringZone* record_;
    double x_, y_, z_;
    double owner_yaw_ = 0;
    ZoneClock::time_point placed_;
    double lifetime_ = 0;
    bool spares_owner_ = false;
    bool creature_ = false;
    std::optional<bool> pvp_force_;
    bool ended_ = false;
    bool cut_ = false;
    bool consumed_ = false;
    bool paused_ = false;
    int fired_ = 0;
    int applied_hits_ = 0;
    std::set<uint64_t> occupants_;
    // When the last tick that actually fired ran (not when it was due), for
    // `due()`'s own `[Timing]` field above; epoch zero until the first one does.
    ZoneClock::time_point last_fired_{};
};

/// Every zone standing right now.
class LingeringZones {
public:
    /// Puts a zone down. An incomplete record is refused rather than stood
    /// up with an invented lifetime, which would never stop burning.
    ///
    /// "Complete" is the test for a field that burns. A zone that names an
    /// actor of its own stands up on its lifetime alone -- most zones do,
    /// including 173 that name the shared engine actor rather than a
    /// Blueprint of their own (abilities/lingering_zone_catalog.h, `stands()`).
    /// `placeable()` does not promise a radius, so `place()` cannot refuse a
    /// zone on that alone -- what it does promise is that such a zone
    /// applies nothing: `StandingZone::due`, `ending` and `watches_crossings`
    /// all refuse to emit a tick or watch a crossing for one whose
    /// `record.radius` is not greater than zero, so it stands, and is drawn,
    /// and does not burn a point nobody can be standing on.
    const StandingZone* place(uint64_t left_by, std::string owner,
                              const abilities::LingeringZone& record,
                              double x, double y, double z, double owner_yaw,
                              ZoneClock::time_point now, const ZoneStand& stand = {}) {
        if (!record.placeable()) return nullptr;
        if (stand.lifetime && !(*stand.lifetime > 0)) return nullptr;
        standing_.emplace_back(++last_instance_, left_by, std::move(owner), record,
                               x, y, z, owner_yaw, now, stand);
        ++topology_revision_;
        return &standing_.back();
    }

    /// Moves every zone that is meant to follow its owner
    /// (`abilities::LingeringZone::follows_owner`) to where they now stand.
    /// Call this before `advance` and `crossings`: both read a zone's fixed
    /// `x()`/`y()`/`z()`, and `Tank_IntimidatingAura_Linger` (`AttachedInstigator`,
    /// 750 cm) and `Tank_Aegis` (`AttachedInstigator`, 450 cm) are both
    /// records a caster is meant to carry rather than leave behind
    /// (world/lingering_zones.h doc, above).
    ///
    /// `position_of` is asked for the owner's current position, by the
    /// owner's own character key, once per attached zone, and returns
    /// nothing for an owner who is not connected right now -- the zone then
    /// stays exactly where it last was, rather than snapping to the origin a
    /// missing position would otherwise read as.
    template <typename PositionOf>
    void follow(PositionOf position_of) {
        for (auto& zone : standing_) {
            if (!zone.record().follows_owner()) continue;
            std::optional<std::array<double, 3>> at;
            if constexpr (std::is_invocable_v<PositionOf, const StandingZone&>) {
                at = position_of(zone);
            } else {
                at = position_of(zone.owner());
            }
            if (at) zone.move_to((*at)[0], (*at)[1], (*at)[2]);
        }
    }

    /// The ticks due across every standing zone, oldest zone first, and the
    /// ones that have burnt out are dropped. Call `crossings` before this:
    /// a zone that is dropped here can no longer say who was standing in it.
    std::vector<ZoneTick> advance(ZoneClock::time_point now) {
        std::vector<ZoneTick> out;
        for (auto& zone : standing_) {
            for (auto& tick : zone.due(now)) out.push_back(std::move(tick));
            // After its own ticks and before it is dropped, so what a field
            // does on the way out still reaches the caller.
            for (auto& tick : zone.ending(now)) out.push_back(std::move(tick));
        }
        if (std::erase_if(standing_, [&](const StandingZone& zone) { return zone.expired(now); }) > 0)
            ++topology_revision_;
        return out;
    }

    /// The crossings across every zone that cares about them.
    ///
    /// `inside_of` is asked, per zone, who is standing in it right now. It is
    /// asked only for the zones that have an entry or exit list, because most
    /// zones have neither and walking every combatant against one of those
    /// would be the whole cost of this for nothing.
    template <typename InsideOf>
    std::vector<ZoneTick> crossings(ZoneClock::time_point now, InsideOf inside_of) {
        std::vector<ZoneTick> out;
        for (auto& zone : standing_) {
            if (!zone.watches_crossings()) continue;
            // Native overlap end removes infinite effects even when the
            // field ends through its expiry condition instead of walking.
            if (zone.expired(now)) {
                for (auto& tick : zone.cross({}, now)) out.push_back(std::move(tick));
                continue;
            }
            if (!zone.visible(now) || !zone.armed(now)) continue;
            for (auto& tick : zone.cross(inside_of(zone), now)) out.push_back(std::move(tick));
        }
        return out;
    }

    /// Whether a point is inside a zone, flat: a field on the ground catches
    /// what stands on it, not what flies over it.
    static bool covers(const ZoneTick& tick, double x, double y, double body_radius = 0) {
        return inside(tick.record, tick.radius, tick.x, tick.y, tick.yaw, x, y, body_radius);
    }

    /// The one inside test: a disc of `radius`, a forward cone along `yaw`, or
    /// one or more rotated boxes (`record->boxes` when `radius == 0`). The body
    /// counts as slack, as it does for every other shape.
    static bool inside(const abilities::LingeringZone* record, double radius, double zx, double zy,
                       double yaw_deg, double x, double y, double body_radius) {
        const auto dx = x - zx, dy = y - zy;
        if (record && record->cone) {
            const auto& cone = *record->cone;
            const double yaw = yaw_deg * 3.14159265358979323846 / 180.0;
            const double ahead = dx * std::cos(yaw) + dy * std::sin(yaw) + cone.apex_behind;
            const double across = -dx * std::sin(yaw) + dy * std::cos(yaw);
            if (ahead <= 0) return false;
            const double along = std::hypot(ahead, across);
            if (along < cone.min_reach - body_radius || along > cone.max_reach + body_radius) return false;
            const double half = cone.angle * 0.5 * 3.14159265358979323846 / 180.0;
            const double spread = std::abs(across) - body_radius;
            return spread <= 0 || std::atan2(spread, ahead) <= half;
        }
        if (record && !record->boxes.empty() && !(record->radius > 0.0)) {
            constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
            const double yaw = yaw_deg * kDegToRad;
            const double forward = dx * std::cos(yaw) + dy * std::sin(yaw);
            const double side = -dx * std::sin(yaw) + dy * std::cos(yaw);
            for (const auto& box : record->boxes) {
                const double px = forward - box.offset_x;
                const double py = side - box.offset_y;
                double lx = px, ly = py;
                if (box.yaw_deg != 0.0) {
                    const double by = box.yaw_deg * kDegToRad;
                    const double cr = std::cos(by), sr = std::sin(by);
                    lx = px * cr + py * sr;
                    ly = -px * sr + py * cr;
                }
                if (std::abs(lx) <= box.extent_x + body_radius
                    && std::abs(ly) <= box.extent_y + body_radius)
                    return true;
            }
            return false;
        }
        const auto reach = radius + body_radius;
        return dx * dx + dy * dy <= reach * reach;
    }

    /// The farthest from the placement point `inside` takes anything in before the body is added: the disc's
    /// radius, the cone's reach, or the box set's bounding radius. What a zone asks the creatures' grid for
    /// (`NpcCombatWorld::nearby`).
    static double reach(const abilities::LingeringZone* record, double radius) {
        if (record && record->cone) return static_cast<double>(record->cone->max_reach);
        if (record && !record->boxes.empty() && !(record->radius > 0.0)) return record->bounding_radius();
        return radius;
    }

    /// `reach` measured from the placement point for a cone as well: its reach runs from the apex, `apex_behind`
    /// behind that point, so nothing `inside` takes in stands farther than the two together (before the body).
    static double farthest(const abilities::LingeringZone* record, double radius) {
        return reach(record, radius) + (record && record->cone ? std::abs(record->cone->apex_behind) : 0.0);
    }

    /// Spends one standing zone early (`StandingZone::consume`). False when
    /// nothing of that instance is standing.
    bool consume(uint64_t instance) {
        for (auto& zone : standing_)
            if (zone.instance() == instance) { zone.consume(); return true; }
        return false;
    }

    /// Freezes the remaining lifetime of standing zone `instance_id`
    /// (`SetDurationTimerPaused(true)` for Firebrand's `FlamePatch`).
    bool pause(uint64_t instance_id) {
        for (auto& zone : standing_)
            if (zone.instance() == instance_id) { zone.pause(); return true; }
        return false;
    }

    /// Freezes or unfreezes the remaining lifetime of standing zone `instance_id`.
    bool set_paused(uint64_t instance_id, bool paused) {
        for (auto& zone : standing_)
            if (zone.instance() == instance_id) { zone.set_paused(paused); return true; }
        return false;
    }

    /// Whether standing zone `instance_id` currently has its duration timer paused.
    bool is_paused(uint64_t instance_id) const {
        for (const auto& zone : standing_)
            if (zone.instance() == instance_id) return zone.is_paused();
        return false;
    }

    /// Immediately expires standing zone `instance_id` (even if paused), letting
    /// ending hits and overlap exits run on the next `crossings()`/`advance()`.
    bool expire_now(uint64_t instance_id) {
        for (auto& zone : standing_)
            if (zone.instance() == instance_id) { zone.expire_now(); return true; }
        return false;
    }

    /// Records a landed hit against `ExpireAfterAppliedHits` on one standing zone;
    /// returns true if that hit consumed the zone.
    bool note_hit(uint64_t instance) {
        for (auto& zone : standing_)
            if (zone.instance() == instance) return zone.record_applied_hit();
        return false;
    }

    /// Whether one of a zone's hits lands on someone it covers.
    ///
    /// Every hit used to land on every creature a zone covered and on no
    /// player, whatever the hit was for: a Tank's Absorption Field shielded
    /// the goblins in it and never a second player, and a Magma Field could
    /// not burn anyone who was not a creature. Now the hit's own mask decides,
    /// read against what the zone's owner may do to the candidate
    /// (world/relationships.h, `hit_is_for`), with two answers kept as they
    /// were because there is nothing to read them against:
    ///
    ///   * a hit whose mask the export did not carry lands as it always
    ///     did -- on every creature, on no player;
    ///   * a creature whose relationship to the owner is undefined is read as
    ///     one the owner may Harm or Hunt: struck by every hit for enemies or
    ///     prey, as before -- reading "undefined" as "out of reach" would make
    ///     any class a later export misses silently immune to a damage zone
    ///     or a hunting trap. A hit for no enemy and no prey -- a Bard song's
    ///     buff (Self + Party), an Arcane Circle (Self), Smoke Bomb's self
    ///     overlap -- does not, unless a Party bit meets a creature in the
    ///     owner's party (a stand-in bot's body, `candidate.party`): such a
    ///     hit used to land on every undefined creature in the zone, which
    ///     then carried a player's aura no retail mask gives it (patch parity
    ///     t_653856ad, "creatures no longer show stray buffs"). Tank and
    ///     Cleric zones never get here undefined: their creature candidates
    ///     carry engaged permissions (`pair_permissions(...).value_or(0)`).
    ///
    /// A player is never undefined in that sense. Without the relationships
    /// every player is reached as Self or not at all.
    static bool reaches(const abilities::LingeringHit& hit, const ZoneCandidate& candidate) {
        if (!hit.whom_read) return !candidate.player;
        const bool undefined = !candidate.player && !candidate.owner && !candidate.permissions;
        constexpr uint8_t kUndefined = combat_action::kHarm | combat_action::kHunt;
        return hit_is_for(hit.targets, hit.types, hit.life_states,
                          {candidate.owner, candidate.player, candidate.alive,
                           undefined ? kUndefined : candidate.permissions.value_or(0),
                           candidate.party});
    }

    /// Whether what a hit deals lands on someone it has reached: its damage,
    /// as against the effects it applies.
    ///
    /// On a creature, always -- the hit's mask already said so, and it is
    /// what the records mean: `GoblinShaman_OozingBombLingering_Hit` is for
    /// everyone, and its damage asks `HasAlignment(GetTarget(), Goblin)` to
    /// deal a goblin half. On the owner, always: a hit for Self is the record
    /// asking for it. On any other player only if the owner may Harm them. For
    /// a creature's zone that is the creature's own permissions -- a guard's
    /// on its hate map -- and for a player's it is retail's rule for the two
    /// players (`GameServer::pair_permissions`): a zone for its owner's allies
    /// may put its effects on another player the owner may not harm, and its
    /// damage only on one the owner may.
    static bool harms(const ZoneCandidate& candidate) {
        if (!candidate.player || candidate.owner) return true;
        return candidate.permissions && (*candidate.permissions & combat_action::kHarm);
    }

    size_t standing() const { return standing_.size(); }

    /// The zones themselves, for whoever has to draw them. A field's damage
    /// is this server's and its picture is the client's, and the two meet
    /// here: the same zone, asked twice.
    const std::vector<StandingZone>& all() const { return standing_; }
    void capture_pvp_force(const std::string& owner, ZoneClock::time_point now, bool value);
    /// True if any standing player zone is visible at `now` and still awaits its first-write-wins PvP force snapshot.
    bool has_uncaptured_pvp_force(ZoneClock::time_point now) const {
        return std::any_of(standing_.begin(), standing_.end(),
                           [now](const StandingZone& z) { return z.needs_pvp_force_capture(now); });
    }
    /// True if any standing player zone owned by `owner` is visible at `now` and awaits PvP force capture.
    bool has_uncaptured_pvp_force_for(std::string_view owner, ZoneClock::time_point now) const {
        return std::any_of(standing_.begin(), standing_.end(), [owner, now](const StandingZone& z) {
            return z.owner() == owner && z.needs_pvp_force_capture(now);
        });
    }
    /// Monotonic counter incremented whenever a zone is added to or removed from `standing_`.
    uint64_t topology_revision() const noexcept { return topology_revision_; }
    /// True if any standing zone follows its owner (`follows_owner()`).
    bool has_following_zones() const {
        return std::any_of(standing_.begin(), standing_.end(),
                           [](const StandingZone& z) { return z.record().follows_owner(); });
    }
    void clear() {
        if (!standing_.empty()) {
            standing_.clear();
            ++topology_revision_;
        }
    }

    /// Ends every zone `owner` left (`StandingZone::cut`); how many.
    size_t cut_owned_by(const std::string& owner) {
        size_t cut = 0;
        for (auto& zone : standing_)
            if (zone.owner() == owner && !zone.expired(ZoneClock::now())) {
                zone.cut();
                ++cut;
            }
        return cut;
    }

    /// Takes back those of `instances` (the zones whose notify a cancelled use
    /// never reached, `aoc::net::take_back_zones`) that are not in the world
    /// yet at `now` (`StandingZone::visible`): they go as if never stood up -- no tick, no
    /// ending hits, and no actor to close, as none is opened before then. One
    /// already in the world stays. How many it took back.
    size_t take_back(const std::vector<uint64_t>& instances, ZoneClock::time_point now) {
        const auto removed = std::erase_if(standing_, [&](const StandingZone& zone) {
            return !zone.visible(now)
                   && std::find(instances.begin(), instances.end(), zone.instance()) != instances.end();
        });
        if (removed > 0) ++topology_revision_;
        return removed;
    }

    /// Ends the zones `instances` names and nothing else (a montage
    /// window's field whose montage ended early, `retire_montage_fields`):
    /// one not in the world yet at `now` goes as if never stood up
    /// (`take_back`); one already in it is cut (`StandingZone::cut`), so it
    /// ticks no more and its actor closes. Unlike `cut_owned_by`, the
    /// owner's other zones stay. How many it ended.
    size_t retire(const std::vector<uint64_t>& instances, ZoneClock::time_point now) {
        size_t ended = take_back(instances, now);
        for (auto& zone : standing_)
            if (!zone.expired(now)
                && std::find(instances.begin(), instances.end(), zone.instance()) != instances.end()) {
                zone.cut();
                ++ended;
            }
        return ended;
    }

private:
    std::vector<StandingZone> standing_;
    uint64_t last_instance_ = 0;
    uint64_t topology_revision_ = 0;
};

inline bool StandingZone::covers(double x, double y, double body_radius) const {
    const double r = record_->radius > 0.0 ? record_->radius : record_->bounding_radius();
    return LingeringZones::inside(record_, r, x_, y_, owner_yaw_, x, y, body_radius);
}
}
