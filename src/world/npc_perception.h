#pragma once
// Whom a creature notices unprovoked, and how often it looks
// (docs/creature-ai.md, "Notice"; hotfix 2, stage 2, R1-R4).
//
// Retail's own test is client_routine (SEEN in the CL439850 client), run on
// every component tick against the players its detection gathered:
//
//  1. the player's actor centre within the creature's *adjusted* aggro
//     radius, measured in three dimensions (AActor::GetDistanceTo,
//     protocol-ref) -- AggroRadius times the level curve at the creature's
//     level, computed once when its character first resolves (protocol-ref);
//  2. and then heard or seen:
//       heard  bEnableHearing, within HearingRadius, and |dz| under
//              HearingVerticalTolerance -- any direction;
//       seen   bEnableSight, within SightRadius, |dz| under
//              SightVerticalTolerance, and inside +-SightConeAngle of the way
//              it faces.
//     A tolerance of zero or less is no vertical limit: the test is skipped
//     (SEEN). A cone of 180 or more sees all round.
//
// What a goblin (NPCPawn) comes to: noticed within 20 m (12.6 m at level 2,
// 2 m at level 1) if it is looking at you within 45 degrees of its nose, or
// within 8 m whichever way it faces; a wolf, a bear or a raven hears out to
// its whole 20 m; a skeleton sees nothing and hears 20 m.
//
//  3. and then in sight, heard or seen: IsWithinLineOfSight (protocol-ref) is
//     ANDed after the senses (protocol-ref; round 2), from the creature's eye
//     to the player's actor centre, retried to the top of their capsule
//     within 80 m, cached 2 s (world/line_of_sight.h). The caller hands the
//     trace in (`notices_in_sight`); it is asked only once a sense passed.
//  4. and then not hidden by stealth (protocol-ref), which stays
//     the caller's (`NpcAggro::choose`'s `perceives`, and the gather's own
//     predicate below).
//
// The players it tests are not the whole world. Every PCDetectionInterval
// (2.0 s) the component gathers the players within max(SightRadius,
// HearingRadius) + PCDetectionInterval x 10 cm (protocol-ref,
// the 10.0 at protocol-ref, SEEN), and only those are tested until the next
// gather (`NpcDetection`). A player who walks into a goblin's 8 m from
// outside its 20.2 m between two gathers is noticed at the next one, up to
// two seconds later -- the "it took a moment to notice me" retail has.
//
// And a gather lists a player it does not know only if the whole test passes
// at that moment (detect_loop protocol-ref, SEEN; aggro
// calibration C1, `notice.gather_perceives`): one it already knows
// (KnownCharacters, +0x8e0) and is not dead is listed without a test, any
// other is tested and listed -- and known from then on -- only on a pass.
// So a creature first notices a new player only on its gather tick, never
// the instant they cross the edge of its radius: a runner through a level 2
// goblin is noticed about 4 m out on average rather than at 12.6 m. Known
// players are tested on every scan, as before. KnownCharacters is never
// cleared but for a stale pointer: a leash keeps it, a death or a respawn (a
// new actor) does not, a logout drops the one player.
//
// Pure: no server, no clock of its own. `test_npc_perception` runs it.
#include "stats/rich_curve.h"
#include "world/monster_definition.h"
#include "world/npc_aggro.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aoc::world {

/// Where a creature stands and which way it faces, for the sight cone.
struct NpcPose {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
};

/// Which of the two senses noticed somebody, for the log.
enum class NpcSense : uint8_t { None, Heard, Seen };

inline const char* describe_sense(NpcSense sense) {
    switch (sense) {
    case NpcSense::Heard: return "heard";
    case NpcSense::Seen: return "seen";
    case NpcSense::None: break;
    }
    return "not noticed";
}

/// How far off its facing (0..180 degrees) the point (x, y) lies from a
/// creature at (from_x, from_y) facing `yaw_deg`: the bearing folded about
/// its nose. Zero for a point on top of it.
inline double facing_off_deg(double from_x, double from_y, double yaw_deg, double x, double y) {
    const double dx = x - from_x, dy = y - from_y;
    if (std::hypot(dx, dy) < 1e-6) return 0.0;
    const double bearing = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
    return std::abs(std::remainder(bearing - yaw_deg, 360.0));
}

/// A creature's adjusted aggro radius: AggroRadius times its level curve at
/// `level` (client_routine, SEEN), or AggroRadius as written with no curve (a
/// guard's). `cap_cm` greater than zero holds it to that many centimetres --
/// `notice.cap_cm`, 0 by default (none); the playtest brain's old flat cap
/// was 1500 (`NpcAggro::kNoticeLimitCm`). The AggroRadius is the spawn's own
/// where it overrides the class's (`base_aggro_radius_cm`), the class's
/// otherwise: the overload on a temper reads the class's.
inline double notice_radius_cm(double aggro_radius_cm, std::span<const stats::RichKey> curve, double level,
                               double cap_cm = 0) {
    double radius = aggro_radius_cm;
    if (!curve.empty()) radius *= stats::rich_curve_eval(curve, static_cast<float>(level));
    if (cap_cm > 0) radius = std::min(radius, cap_cm);
    return std::max(0.0, radius);
}
inline double notice_radius_cm(const NpcIntelligence& temper, std::span<const stats::RichKey> curve, double level,
                               double cap_cm = 0) {
    return notice_radius_cm(temper.aggro_radius_cm, curve, level, cap_cm);
}

/// The AggroRadius a creature's notice starts from (docs/creature-ai.md,
/// "Notice"): its spawn's own where its population data overrides it and
/// `use_spawn` (`notice.spawn_override`) -- the asset's or the instance's,
/// NpcPlacement::aggro_radius_override_cm, which retail's
/// ApplyPopulationRecordData writes over the component's AggroRadius
/// (protocol-ref, SEEN) before the first tick multiplies it by
/// the level curve -- else its class's. An override of 0 is a creature that
/// notices nobody by proximity: `perceives_unprovoked` admits no distance
/// under a radius of 0, and a blow still puts its striker on its map, since
/// hate from damage does not pass through this test (TryAddHate protocol-ref).
inline double base_aggro_radius_cm(const NpcIntelligence& temper, std::optional<double> spawn_cm, bool use_spawn,
                                   bool ignore_zero_spawn = false) {
    if (!use_spawn || !spawn_cm) return temper.aggro_radius_cm;
    if (ignore_zero_spawn && *spawn_cm <= 0.0) return temper.aggro_radius_cm;
    return *spawn_cm;
}

/// Whether a placement of `region` ignores its spawn override of 0, the
/// `ignore_zero_spawn` of `base_aggro_radius_cm`: every spawn does with
/// `notice.ignore_zero_spawn_override` on (`everywhere`); otherwise only a
/// spawn of a region `notice.ignore_zero_override_regions` lists (OURS,
/// against retail, docs/creature-ai.md, "Notice").
inline bool ignores_zero_spawn_override(bool everywhere, const std::vector<std::string>& regions,
                                        const std::string& region) {
    return everywhere || std::find(regions.begin(), regions.end(), region) != regions.end();
}

/// A creature's adjusted radius as the server keeps it, and what it was
/// made of, for the notice line.
struct NpcNoticeRadius {
    double radius_cm = 0;
    double level = 1;        // the level its curve was read at
    bool set_level = false;  // rolled in its population set's range
    bool curve = false;      // its level curve was read
    bool spawn = false;      // its spawn's own AggroRadius, not its class's
    bool asset = false;      // ... its population asset's
    int32_t own_level = 1;   // the creature's level when it was computed
};

/// Each creature's adjusted radius, computed on first ask and kept -- retail
/// computes AdjustedAggroRadius once, on the first AI tick (protocol-ref) --
/// but computed again whenever the creature's level is no longer the one it
/// was computed at. Retail's is not (aggro verification, "not to emulate": a
/// creature levelled after its first tick keeps its old level's radius);
/// here a creature whose level changes notices at its new one. `forget` on
/// a death, a respawn, a reroll or a despawn.
class NpcNoticeRadii {
public:
    template <typename Compute>
    const NpcNoticeRadius& get(uint64_t actor, int32_t level, Compute&& compute) {
        if (const auto it = radii_.find(actor); it != radii_.end() && it->second.own_level == level)
            return it->second;
        NpcNoticeRadius found = compute();
        found.own_level = level;
        return radii_.insert_or_assign(actor, found).first->second;
    }
    void forget(uint64_t actor) { radii_.erase(actor); }
    size_t size() const { return radii_.size(); }

private:
    std::map<uint64_t, NpcNoticeRadius> radii_;
};

/// Retail's notice test, client_routine (the file comment has it). `None` for
/// a corpse, for a contender the caller marks `unnoticeable` (in the air past
/// a jump, or on a mount flying, swimming or falling past the grace:
/// world/contender_ground.h, `notice.ignore_airborne`, this server's own;
/// a rider whose mount walks is noticed), and for a creature whose
/// component was never read or that does not detect players at all
/// (bDetectPlayers false).
inline NpcSense perceives_unprovoked(const NpcIntelligence& temper, double adjusted_radius_cm, const NpcPose& npc,
                                     const Contender& who) {
    if (!temper.read || !temper.detect_players || !who.alive || who.unnoticeable) return NpcSense::None;
    const double dx = who.x_cm - npc.x_cm, dy = who.y_cm - npc.y_cm, dz_signed = who.z_cm - npc.z_cm;
    const double d = std::sqrt(dx * dx + dy * dy + dz_signed * dz_signed);
    if (!(d < adjusted_radius_cm)) return NpcSense::None;
    const double dz = std::abs(dz_signed);
    const bool seen = temper.sight_enabled && d < temper.sight_radius_cm &&
                      (temper.sight_vertical_cm <= 0 || dz < temper.sight_vertical_cm) &&
                      (temper.sight_cone_deg >= 180.0 ||
                       facing_off_deg(npc.x_cm, npc.y_cm, npc.yaw_deg, who.x_cm, who.y_cm) < temper.sight_cone_deg);
    if (seen) return NpcSense::Seen;
    const bool heard = temper.hearing_enabled && d < temper.hearing_radius_cm &&
                       (temper.hearing_vertical_cm <= 0 || dz < temper.hearing_vertical_cm);
    return heard ? NpcSense::Heard : NpcSense::None;
}

/// Whether the creature sees `who` (IsWithinLineOfSight): the caller's trace,
/// through its cache.
using NpcSeesPredicate = std::function<bool(const Contender&)>;

/// Retail's test with its line of sight (the file comment's step 3): the
/// senses first (`perceives_unprovoked`), then -- only once one passed, so a
/// player out of its senses costs no trace -- `sees`, which a heard player
/// must pass as well as a seen one (protocol-ref ANDs it after both). Null
/// `sees` is no line-of-sight test (`sight.notice` off, or no geometry).
inline NpcSense notices_in_sight(const NpcIntelligence& temper, double adjusted_radius_cm, const NpcPose& npc,
                                 const Contender& who, const NpcSeesPredicate* sees) {
    const auto sense = perceives_unprovoked(temper, adjusted_radius_cm, npc, who);
    if (sense == NpcSense::None || !sees || (*sees)(who)) return sense;
    return NpcSense::None;
}

/// Which players each creature tests between two gathers (R4): retail's
/// PCDetectionInterval timer and the candidate list it fills.
class NpcDetection {
public:
    using Clock = std::chrono::steady_clock;

    /// Per second of PCDetectionInterval, how much past its farthest sense
    /// a gather reaches: 10.0 at protocol-ref (SEEN), so 20 cm at 2.0 s.
    static constexpr double kGatherCmPerIntervalSecond = 10.0;

    /// How far a gather reaches: max(SightRadius when sight is on,
    /// HearingRadius when hearing is on) + PCDetectionInterval x 10 cm.
    /// NPCPawn: max(2000, 800) + 20 = 2020 cm.
    static double gather_radius_cm(const NpcIntelligence& temper) {
        double reach = 0;
        if (temper.sight_enabled) reach = std::max(reach, temper.sight_radius_cm);
        if (temper.hearing_enabled) reach = std::max(reach, temper.hearing_radius_cm);
        return reach + std::max(0.0, temper.detection_interval_s) * kGatherCmPerIntervalSecond;
    }

    /// When a creature's first gather falls after its first scan: its actor
    /// guid modulo two seconds, in milliseconds, so a world of creatures
    /// does not all gather on one tick (SERVER: retail's timers start at
    /// each one's own BeginPlay, which this server has no moment for).
    static Clock::duration phase(uint64_t actor) {
        return std::chrono::milliseconds(static_cast<int64_t>(actor % 2000));
    }

    /// Whether a gather lists a player it does not know yet: retail's whole
    /// test at that moment (protocol-ref -- the senses, line of sight, stealth).
    using Perceive = std::function<bool(const Contender&)>;

    /// How long between two asks still counts as being asked all along
    /// (SERVER). The server asks a creature on every scanning pass, about
    /// every 128 ms, while anybody is within its senses; a gap longer than
    /// this means nobody was, or it was fighting or walking home, when its
    /// beat fell.
    static constexpr double kAskedAllAlongS = 0.5;

    /// The keys `actor` tests on this scanning pass: gathered afresh when its
    /// timer has come round, the last gather's otherwise. The first call
    /// starts its timer `phase(actor)` from now and gathers then. A creature
    /// that is fighting is never asked (R5), so it never gathers.
    ///
    /// With no `perceives` (`notice.gather_perceives` off) a gather lists
    /// every player whose actor centre is within `gather_radius_cm` of
    /// `pose`, and a timer long past -- a creature asked again after a
    /// while -- is brought round at once and stays on its own beat after.
    ///
    /// With it, retail's admission (detect_loop protocol-ref,
    /// SEEN): of the players within reach, one it knows and who is alive is
    /// listed without a test; any other only if `perceives` passes now, and
    /// is known from then on. And a beat that fell while the creature was not
    /// being asked (`kAskedAllAlongS`) found nobody it could notice -- nobody
    /// was within its senses -- so a creature asked again after a while lists
    /// nobody until its next beat, rather than gathering at once and noticing
    /// whoever has just crossed the edge of its senses.
    const std::vector<std::string>& candidates(uint64_t actor, const NpcIntelligence& temper, const NpcPose& pose,
                                               const std::vector<Contender>& world, Clock::time_point now,
                                               const Perceive* perceives = nullptr) {
        auto& entry = entries_[actor];
        auto asked_before = entry.asked;
        entry.asked = now;
        if (!entry.started) {
            entry.started = true;
            entry.next_refresh = now + phase(actor);
            asked_before = now;
        }
        if (now < entry.next_refresh) return entry.candidates;
        const bool asked_all_along =
            std::chrono::duration<double>(now - asked_before).count() <= kAskedAllAlongS;
        entry.candidates.clear();
        entry.admitted.clear();
        const auto interval = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(temper.detection_interval_s > 0 ? temper.detection_interval_s : 2.0));
        // On its own beat: the next refresh after `now` on the grid the
        // first one started.
        const auto behind = now - entry.next_refresh;
        entry.next_refresh += interval * (behind / interval + 1);
        if (perceives && !asked_all_along) {
            ++entry.missed;
            return entry.candidates;
        }
        const double reach = gather_radius_cm(temper);
        const double reach_sq = reach * reach;
        for (const auto& who : world) {
            const double dx = who.x_cm - pose.x_cm, dy = who.y_cm - pose.y_cm, dz = who.z_cm - pose.z_cm;
            if (!(dx * dx + dy * dy + dz * dz <= reach_sq)) continue;
            if (!perceives) {
                entry.candidates.push_back(who.key);
                continue;
            }
            // Known and not dead (protocol-ref, INFERRED "is dead"): listed
            // untested. Otherwise the whole test now, which a corpse fails.
            if (who.alive && entry.known.count(who.key)) {
                entry.candidates.push_back(who.key);
            } else if ((*perceives)(who)) {
                entry.known.insert(who.key);
                entry.admitted.insert(who.key);
                entry.candidates.push_back(who.key);
            }
        }
        ++entry.gathers;
        return entry.candidates;
    }

    /// Whether `actor` knows `key` (KnownCharacters): it passed a gather's
    /// whole test once, since the creature stood up.
    bool knows(uint64_t actor, const std::string& key) const {
        const auto it = entries_.find(actor);
        return it != entries_.end() && it->second.known.count(key);
    }
    size_t known_count(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0 : it->second.known.size();
    }
    /// Whether `key` was tested and listed -- first met -- at `actor`'s last
    /// gather, rather than listed because it was known already. For the log.
    bool admitted_at_last_gather(uint64_t actor, const std::string& key) const {
        const auto it = entries_.find(actor);
        return it != entries_.end() && it->second.admitted.count(key);
    }
    /// How many beats found the creature not asked all along, for the tests.
    size_t missed(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0 : it->second.missed;
    }

    /// When the next gather is due, or nothing for a creature never asked.
    std::optional<Clock::time_point> next_refresh(uint64_t actor) const {
        const auto it = entries_.find(actor);
        if (it == entries_.end() || !it->second.started) return std::nullopt;
        return it->second.next_refresh;
    }
    /// How many gathers a creature has made, for the tests.
    size_t gathers(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0 : it->second.gathers;
    }

    /// The list emptied and the timer kept: a creature back from a leash
    /// gathers again on its own beat, testing nobody stale meanwhile. Whom
    /// it knows is kept: retail's KnownCharacters outlives a leash.
    void clear_candidates(uint64_t actor) {
        if (const auto it = entries_.find(actor); it != entries_.end()) {
            it->second.candidates.clear();
            it->second.admitted.clear();
        }
    }
    /// Everything forgotten, whom it knows too: a death, a respawn (a new
    /// actor), a despawn.
    void forget(uint64_t actor) { entries_.erase(actor); }
    /// A player gone from the world -- a logout -- is known by nobody and on
    /// no list: retail drops a stale weak pointer from KnownCharacters
    /// (protocol-ref, the mapping INFERRED).
    void forget_player(const std::string& key) {
        for (auto& [actor, entry] : entries_) {
            entry.known.erase(key);
            entry.admitted.erase(key);
            entry.candidates.erase(std::remove(entry.candidates.begin(), entry.candidates.end(), key),
                                   entry.candidates.end());
        }
    }

private:
    struct Entry {
        bool started = false;
        Clock::time_point next_refresh{};
        Clock::time_point asked{};
        std::vector<std::string> candidates;
        std::unordered_set<std::string> known;      // KnownCharacters
        std::unordered_set<std::string> admitted;   // tested and listed at the last gather
        size_t gathers = 0;
        size_t missed = 0;
    };
    std::unordered_map<uint64_t, Entry> entries_;
};

/// #1790's witness (npc_attacks.cpp `say_unseen_hate`): a player whose floor is more than this above or below a
/// creature's is on another storey -- the Citadel of Steel Bloom's are 9 m apart. Not a rule of the fight, only of the
/// line that says a creature took hate from one it cannot see there.
inline constexpr double kOtherStoreyCm = 500.0;
inline bool on_other_storey(double creature_floor_cm, double player_floor_cm) {
    return std::abs(player_floor_cm - creature_floor_cm) > kOtherStoreyCm;
}

}  // namespace aoc::world
