#pragma once
// A population point's respawn, independent of its corpse (round 2, stage 4;
// docs/creature-ai.md, "Round 2: respawn"; docs/monster-population.md).
//
// Retail (SEEN, Lance Feb 7 `combat_npc_trigger/Friendly/Guard soldier
// FRIENDLY aggro.pcap`): three Sickly Goblins died at 4.981, 5.382 and
// 5.583 s, and new actors opened at the same three spawn points to the
// centimetre 9.756, 10.298 and 10.097 s later -- on channels of their own,
// with a NetGUID block of their own (26 ids a spawn there), and an open
// identical to the first. The corpses' channels stayed open to the end of
// the capture; a corpse with no loot in the same capture closed 15.000 s
// after its death, Destroyed. So the respawn's clock starts at the death and
// the respawn is another actor; the corpse keeps its own clock.
//
// `PopulationSlots` is the slots' half of that, with nothing of the wire in
// it: which actor stands on each point now, which points wait for their
// successor and until when. `corpse_step` is the corpse's half: when a
// corpse turns public and when it goes, from APOCConstantsBP's
// GameConstants (SEEN) and ABaseCharacter's DeathLifespan default.
// GameServer (monster_population.inl, mob_loot.inl) does what they say.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

/// A respawn longer than this outlives a restart (world.population_respawns,
/// storage/postgres/population_respawn_store.h; docs/monster-population.md
/// "Long respawns"): a world boss's days -- Tumok the Wretched's 255600-262800 s
/// (PopulationInstance WorldBoss_CyclopsShaman_Tumok_the_Wretched: RespawnTime
/// 259200, RespawnVariance 3600). A day was the importer's and the loader's
/// bound before him, so no field or dungeon creature -- a named one's hour and
/// a half included -- is kept; a restart stands those again as before.
inline constexpr int32_t kKeptRespawnSeconds = 86400;
inline bool respawn_is_kept(int32_t respawn_seconds) { return respawn_seconds > kKeptRespawnSeconds; }

/// The steady clock the slots run on and the wall clock a kept respawn is
/// stored in, read together once: a steady time to seconds since the epoch
/// and back. A restart's steady clock starts anew; the wall clock does not.
struct RespawnClocks {
    std::chrono::steady_clock::time_point steady_now;
    double wall_now_s = 0;

    static RespawnClocks now() {
        return {std::chrono::steady_clock::now(),
                std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count()};
    }
    double wall_of(std::chrono::steady_clock::time_point at) const {
        return wall_now_s + std::chrono::duration<double>(at - steady_now).count();
    }
    /// Clamped to a century either way: a hand-edited row (a millisecond epoch
    /// for a second one) must not overflow the steady clock's nanoseconds and
    /// come out in the past.
    std::chrono::steady_clock::time_point steady_of(double epoch_s) const {
        constexpr double kCentury = 100.0 * 365 * 86400;
        const double offset = std::clamp(epoch_s - wall_now_s, -kCentury, kCentury);
        return steady_now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<double>(offset));
    }
};

/// One point of the population: what stands on it, or the corpse it waits
/// behind for its successor.
struct PopulationSlot {
    uint64_t actor = 0;            // the one standing, or the last that died
    bool waiting = false;          // `actor` died; a successor is due at `respawn_at`
    bool never = false;            // ...and its respawn was 0: none ever is
    std::chrono::steady_clock::time_point died_at{}, respawn_at{};
    uint32_t spawns = 0;           // successors stood up so far (each its own NetGUID block)
};

class PopulationSlots {
public:
    using Clock = std::chrono::steady_clock;

    /// At load: `actor` stands on the point `key`. False, and nothing kept,
    /// for a key already taken or an actor already on a point.
    bool add(const std::string& key, uint64_t actor) {
        if (!actor || slots_.count(key) || by_actor_.count(actor)) return false;
        slots_[key].actor = actor;
        by_actor_[actor] = key;
        return true;
    }

    /// At load: the point `key` has no one on it yet and waits until
    /// `respawn_at` -- a death before a restart, kept by
    /// storage/postgres/population_respawn_store.h. No actor stands on it,
    /// so its successor is the first (`stood` takes the place of `add`).
    /// False for a key already taken.
    bool add_waiting(const std::string& key, Clock::time_point died_at, Clock::time_point respawn_at) {
        if (slots_.count(key)) return false;
        auto& slot = slots_[key];
        slot.waiting = true;
        slot.died_at = died_at;
        slot.respawn_at = respawn_at;
        queue_.emplace(respawn_at, key);
        return true;
    }
    /// The point `actor` stands on now (or lies on, waiting), or null for
    /// one that is no point's current actor: a corpse whose successor stands,
    /// a roster or GM creature.
    const std::string* key_of(uint64_t actor) const {
        const auto it = by_actor_.find(actor);
        return it == by_actor_.end() ? nullptr : &it->second;
    }
    const PopulationSlot* find(const std::string& key) const {
        const auto it = slots_.find(key);
        return it == slots_.end() ? nullptr : &it->second;
    }

    /// `actor` died at `died_at`, with `respawn_seconds` rolled for it
    /// (`NpcCombatWorld::mark_dead`; 0 or less never stands up again). True
    /// when that is the death of a point's current actor not already
    /// waiting: the point waits now, for `died_at + respawn_seconds` -- the
    /// death, not its corpse going.
    bool died(uint64_t actor, Clock::time_point died_at, int32_t respawn_seconds) {
        const auto key = by_actor_.find(actor);
        if (key == by_actor_.end()) return false;
        auto& slot = slots_.at(key->second);
        if (slot.waiting) return false;
        slot.waiting = true;
        slot.died_at = died_at;
        slot.never = respawn_seconds <= 0;
        slot.respawn_at = died_at + std::chrono::seconds(slot.never ? 0 : respawn_seconds);
        if (!slot.never) queue_.emplace(slot.respawn_at, key->second);
        return true;
    }

    /// Every waiting point whose time has come, soonest first.
    std::vector<std::string> due(Clock::time_point now) const {
        std::vector<std::string> out;
        for (const auto& [at, key] : queue_) {
            if (at > now) break;
            out.push_back(key);
        }
        return out;
    }

    /// A due point that may not stand up yet (its hours of the day): asked
    /// again at `until`.
    void defer(const std::string& key, Clock::time_point until) {
        auto it = slots_.find(key);
        if (it == slots_.end() || !it->second.waiting || it->second.never) return;
        queue_.erase({it->second.respawn_at, key});
        it->second.respawn_at = until;
        queue_.emplace(until, key);
    }

    /// A waiting point nothing can stand up on (what it would stand up from
    /// is gone): it waits for good, as one whose respawn was 0.
    void give_up(const std::string& key) {
        auto it = slots_.find(key);
        if (it == slots_.end() || !it->second.waiting) return;
        queue_.erase({it->second.respawn_at, key});
        it->second.never = true;
    }

    /// The number the next successor on `key` is minted under (its block key).
    uint32_t next_spawn(const std::string& key) const {
        const auto* slot = find(key);
        return slot ? slot->spawns + 1 : 1;
    }

    /// The successor stands: `successor` is the point's actor now, and the
    /// one it replaced is no point's any more (its corpse goes on its own
    /// clock). False for a point that was not waiting.
    bool stood(const std::string& key, uint64_t successor) {
        auto it = slots_.find(key);
        if (it == slots_.end() || !it->second.waiting || !successor || by_actor_.count(successor)) return false;
        auto& slot = it->second;
        queue_.erase({slot.respawn_at, key});
        by_actor_.erase(slot.actor);
        slot.actor = successor;
        slot.waiting = false;
        slot.never = false;
        slot.died_at = slot.respawn_at = {};
        ++slot.spawns;
        by_actor_[successor] = key;
        return true;
    }

    size_t size() const { return slots_.size(); }
    size_t waiting() const {
        size_t n = 0;
        for (const auto& [key, slot] : slots_) n += slot.waiting;
        return n;
    }
    size_t queued() const { return queue_.size(); }

private:
    std::map<std::string, PopulationSlot> slots_;
    std::unordered_map<uint64_t, std::string> by_actor_;
    std::set<std::pair<Clock::time_point, std::string>> queue_;   // waiting, by respawn_at
};

/// A corpse's lifetimes (APOCConstantsBP GameConstants, SEEN in
/// `angle4/bp_out/APOCConstantsBP.json`, named by the game's own enum):
/// [153] ASHES_CORPSE_LIFESPAN_AFTER_LOOT 4.0 s ([154] 20 s for a boss),
/// [184] ASHES_LOOT_BECOME_PUBLIC_DURATION 60 s ([192] 120 s for a boss),
/// [185] ASHES_LOOT_DESTROY_DURATION 120 s ([193] 240 s for a boss); a
/// corpse with no loot at all goes at ABaseCharacter's DeathLifespan, 15 s
/// by default (exe protocol-ref). The captures agree: taken away 3974-4030 ms
/// after its last item, 15.0 s after a death with no loot, public at
/// 60.045 s (docs/mob-drops.md, "How long it stays").
struct CorpseTimes {
    std::chrono::milliseconds after_emptied{4000};
    std::chrono::seconds without_loot{15};
    std::chrono::seconds public_after{60};
    std::chrono::seconds loot_lifetime{120};
    bool boss = false;

    /// A boss's ([154], [192], [193]); DeathLifespan has no boss variant.
    static CorpseTimes for_boss() {
        CorpseTimes t;
        t.after_emptied = std::chrono::milliseconds(20000);
        t.public_after = std::chrono::seconds(120);
        t.loot_lifetime = std::chrono::seconds(240);
        t.boss = true;
        return t;
    }
};

/// Where a corpse's clock stands.
struct CorpseClock {
    std::chrono::steady_clock::time_point died_at{}, emptied_at{};
    bool dropped = false;      // it held anything at all
    bool emptied = false;      // ...and nothing is left on it
    bool public_loot = false;  // its loot was made public already
};

enum class CorpseStep { Keeps, TurnsPublic, Goes };
struct CorpseVerdict {
    CorpseStep step = CorpseStep::Keeps;
    const char* why = nullptr;   // for a corpse that goes, the log's reason
};

/// What a corpse does at `now`: goes 15 s after a death that dropped
/// nothing, 4 s after it was emptied, at the end of its loot's lifetime
/// unlooted; turns public at its public time; keeps otherwise.
inline CorpseVerdict corpse_step(const CorpseClock& corpse, std::chrono::steady_clock::time_point now,
                                 const CorpseTimes& times = {}) {
    if (!corpse.dropped)
        return now - corpse.died_at >= times.without_loot ? CorpseVerdict{CorpseStep::Goes, "it dropped nothing, 15 s"}
                                                         : CorpseVerdict{};
    if (corpse.emptied)
        return now - corpse.emptied_at >= times.after_emptied
                   ? CorpseVerdict{CorpseStep::Goes, times.boss ? "emptied, a boss's 20 s" : "emptied, 4 s"}
                   : CorpseVerdict{};
    if (now - corpse.died_at >= times.loot_lifetime)
        return {CorpseStep::Goes, times.boss ? "unlooted, a boss's 240 s" : "unlooted"};
    if (!corpse.public_loot && now - corpse.died_at >= times.public_after) return {CorpseStep::TurnsPublic, nullptr};
    return {};
}

}  // namespace aoc::world
