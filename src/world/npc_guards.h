#pragma once
// Guards and creatures fighting each other (docs/creature-ai.md, "Guards";
// config/creature-ai.json `guards`).
//
// Retail runs one UAIIntelligenceComponent for both halves (SEEN in the
// CL439850 client, the guard brief's evidence):
//
//  * Notice. Every NPCDetectionInterval (NPCPawn 10 s) -- every
//    HeightenedNPCDetectionInterval (2 s) while the creature fights or for
//    DetectedHostileCooldown (10 s) after it last spotted a hostile -- it
//    gathers the NPCs within max(SightRadius, HearingRadius) + interval x
//    10 cm (tick protocol-ref). Each one not already hated, alive,
//    targetable and IsEnemy ((CombatPermissions & 3) == 1, protocol-ref) is
//    put through the ordinary notice test (protocol-ref: the adjusted radius,
//    heard or seen, line of sight, stealth, nobody new while it fights) and on
//    a pass goes on the map at threat 10 (protocol-ref).
//    `NpcGuardDetection` is that cadence.
//  * Protection. A friendly player it noticed has HandleProtectedPlayerHit
//    bound to their OnHit, renewed every UpdateProtectedPlayersInterval (6 s)
//    while they stay near (protocol-ref); an enemy hit landing on them puts
//    its instigator on the map, at any distance (protocol-ref).
//    `ProtectedPlayers` is that binding.
//  * The blow is the retail DamageMod with both NPC level penalties
//    (`npc_versus_npc_penalty`); a guard's Overtuned stat list does the rest.
//  * The kill: experience to the player who hurt the creature most
//    (`kill_credit`; the capture shows one such player paid).
//
// A creature on a hate map is keyed "npc:" and its actor in hex -- the owner
// key a creature's effects already carry (world/npc_effect_owner.h) -- beside
// the players' connection keys, so `NpcAggro` holds both unchanged.
//
// Pure: `test_npc_guards` runs it with no server.
#include "stats/stat_design_data.h"
#include "world/monster_definition.h"
#include "world/npc_aggro.h"
#include "world/npc_fight_back.h"
#include "world/npc_effect_owner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// A creature's key on a hate map: "npc:" and its actor in hex.
inline std::string npc_hate_key(uint64_t actor) { return npc_owner_key(actor); }
/// The creature a hate-map key names, or nothing for a player's.
inline std::optional<uint64_t> npc_of(std::string_view key) { return npc_owner_actor(key); }
inline bool is_npc_key(std::string_view key) { return npc_owner_actor(key).has_value(); }

// `is_enemy` and `is_friendly` (IsEnemy protocol-ref, IsFriendly protocol-ref) are in world/npc_aggro.h, beside the
// Hostility toward players that asks the same questions.

/// Protection requires a defined FRIENDLY answer (Help without Harm), resolved for this player now.
inline bool protection_eligible(const PlayerRelationship& relationship) { return relationship.defined && relationship.friendly; }

/// One creature's NPC gather cadence.
class NpcGuardDetection {
public:
    using Clock = std::chrono::steady_clock;

    /// NPCDetectionInterval, or HeightenedNPCDetectionInterval while it
    /// fights or within DetectedHostileCooldown of the last hostile it
    /// spotted (protocol-ref).
    static double interval_s(const NpcIntelligence& temper, bool heightened) {
        const double interval = heightened ? temper.heightened_npc_detection_interval_s
                                           : temper.npc_detection_interval_s;
        return interval > 0 ? interval : 2.0;
    }
    /// max(SightRadius, HearingRadius) + the interval x 10 cm: 2020 cm when
    /// heightened, 2100 cm at a guard's 10 s.
    static double gather_radius_cm(const NpcIntelligence& temper, double interval_s) {
        double reach = 0;
        if (temper.sight_enabled) reach = std::max(reach, temper.sight_radius_cm);
        if (temper.hearing_enabled) reach = std::max(reach, temper.hearing_radius_cm);
        return reach + std::max(0.0, interval_s) * 10.0;
    }

    /// Whether it is heightened now: fighting, or within the cooldown of the
    /// last hostile it spotted.
    bool heightened(uint64_t actor, const NpcIntelligence& temper, bool fighting, Clock::time_point now) const {
        if (fighting) return true;
        const auto it = entries_.find(actor);
        if (it == entries_.end() || !it->second.spotted.time_since_epoch().count()) return false;
        return std::chrono::duration<double>(now - it->second.spotted).count() < temper.detected_hostile_cooldown_s;
    }

    /// Whether its gather falls now: the interval it is on now -- heightened
    /// or not, asked afresh -- has passed since its last gather (retail's
    /// tick asks the elapsed time against the interval each tick). The first
    /// call starts it at a phase of its own (its actor guid modulo the calm
    /// interval, SERVER: retail's timer starts at its BeginPlay) and gathers
    /// then. `every_scan` (`guards.npc_detection_intervals` off): always due.
    bool due(uint64_t actor, const NpcIntelligence& temper, bool fighting, Clock::time_point now,
             bool every_scan = false) {
        auto& entry = entries_[actor];
        if (every_scan) {
            entry.started = true;
            entry.last = now;
            ++entry.gathers;
            return true;
        }
        const auto seconds = [](double value) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value));
        };
        if (!entry.started) {
            entry.started = true;
            const double calm = interval_s(temper, false);
            const auto span_ms = std::max<int64_t>(1, static_cast<int64_t>(calm * 1000.0));
            const auto phase = std::chrono::milliseconds(static_cast<int64_t>(actor % static_cast<uint64_t>(span_ms)));
            entry.last = now + phase - seconds(calm);
        }
        const double interval = interval_s(temper, heightened(actor, temper, fighting, now));
        if (now - entry.last < seconds(interval)) return false;
        entry.last = now;
        ++entry.gathers;
        return true;
    }

    /// It spotted a hostile now: the detected-hostile flag (protocol-ref).
    void spotted(uint64_t actor, Clock::time_point now) { entries_[actor].spotted = now; }

    size_t gathers(uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? 0 : it->second.gathers;
    }
    /// When it last gathered, or nothing for a creature never asked.
    std::optional<Clock::time_point> last(uint64_t actor) const {
        const auto it = entries_.find(actor);
        if (it == entries_.end() || !it->second.started) return std::nullopt;
        return it->second.last;
    }
    void forget(uint64_t actor) { entries_.erase(actor); }

private:
    struct Entry {
        bool started = false;
        Clock::time_point last{};
        Clock::time_point spotted{};
        size_t gathers = 0;
    };
    std::map<uint64_t, Entry> entries_;
};

/// Who each protecting creature protects (bProtectFriendlyPlayers): a
/// friendly player it noticed, bound until a renewal every
/// UpdateProtectedPlayersInterval finds them no longer near.
class ProtectedPlayers {
public:
    using Clock = std::chrono::steady_clock;

    /// `guard` noticed friendly `player` now: bound, or kept bound.
    void protect(uint64_t guard, const std::string& player, Clock::time_point now) {
        auto& entry = guards_[guard];
        if (!entry.renewed.time_since_epoch().count()) entry.renewed = now;
        entry.players.insert(player);
    }

    /// The renewal: every `interval_s` the players `still_near` no longer answers
    /// for are let go (protocol-ref). The keys let go.
    template <typename Near>
    std::vector<std::string> renew(uint64_t guard, double interval_s, Clock::time_point now, Near still_near) {
        std::vector<std::string> dropped;
        const auto it = guards_.find(guard);
        if (it == guards_.end()) return dropped;
        auto& entry = it->second;
        if (std::chrono::duration<double>(now - entry.renewed).count() < interval_s) return dropped;
        entry.renewed = now;
        for (auto player = entry.players.begin(); player != entry.players.end();) {
            if (still_near(*player)) {
                ++player;
                continue;
            }
            dropped.push_back(*player);
            player = entry.players.erase(player);
        }
        if (entry.players.empty()) guards_.erase(it);
        return dropped;
    }

    /// Every creature protecting `player`, in actor order.
    std::vector<uint64_t> protectors(const std::string& player) const {
        std::vector<uint64_t> found;
        for (const auto& [guard, entry] : guards_)
            if (entry.players.count(player)) found.push_back(guard);
        return found;
    }
    bool protects(uint64_t guard, const std::string& player) const {
        const auto it = guards_.find(guard);
        return it != guards_.end() && it->second.players.count(player);
    }
    void forget(uint64_t guard) { guards_.erase(guard); }
    void forget_player(const std::string& player) {
        for (auto it = guards_.begin(); it != guards_.end();) {
            it->second.players.erase(player);
            if (it->second.players.empty()) it = guards_.erase(it);
            else ++it;
        }
    }
    size_t size() const { return guards_.size(); }

private:
    struct Entry {
        std::set<std::string> players;
        Clock::time_point renewed{};
    };
    std::map<uint64_t, Entry> guards_;
};

/// Whether a protected player's hit adds its instigator to a protector's
/// map (protocol-ref): an Enemy hit (ApplicableTargets 2), the protector not
/// leashing (retail's TryAddHate refuses, protocol-ref), the instigator not
/// on its map already. No distance and no relationship is asked.
inline bool protect_adds(uint8_t applicable_targets, bool protector_leashing, bool already_hated) {
    return applicable_targets == 2 && !protector_leashing && !already_hated;
}

/// A player's landed Enemy hit on a protected player. Same map rules as
/// protect_adds. Flag off, a self-hit, an empty key, or an npc: key adds
/// nothing. The hate key is the attacker's connection key, not an npc: key.
inline bool player_protect_adds(bool protect_from_players, uint8_t applicable_targets,
                                bool protector_leashing, bool already_hated,
                                std::string_view victim_key, std::string_view attacker_key) {
    if (!protect_from_players) return false;
    if (victim_key.empty() || attacker_key.empty() || victim_key == attacker_key) return false;
    if (is_npc_key(attacker_key)) return false;
    return protect_adds(applicable_targets, protector_leashing, already_hated);
}

/// Who a kill no player landed pays (`guards.kill_credit`): nobody ("none"),
/// the player with the most damage on the victim's map ("top_damager"), or
/// every player with damage ("damagers"). Players only -- a creature's key
/// is never paid -- and only damage above zero.
///
/// "top_damager" ranks the creatures on the map too (#989): the killer's own
/// `killer_blow` -- the last blow, which never reached the map because the
/// victim was dead -- is added to `killer_key`'s damage, and when a creature
/// out-damaged every player the kill pays nobody. One arrow and a guard doing
/// the rest is no experience; a player who did most of the work is still
/// paid. A tie between a player and a creature goes to the player.
inline std::vector<std::string> kill_credit(const std::map<std::string, HateEntry>& hate, std::string_view mode,
                                            const std::string& killer_key = {}, float killer_blow = 0) {
    std::vector<std::string> paid;
    if (mode == "none") return paid;
    std::vector<std::pair<std::string, float>> damagers;
    float creatures = 0;   // the most damage any one creature dealt
    for (const auto& [key, entry] : hate) {
        if (is_npc_key(key)) {
            creatures = std::max(creatures, entry.damage + (key == killer_key ? killer_blow : 0.0f));
            continue;
        }
        if (entry.damage > 0) damagers.emplace_back(key, entry.damage);
    }
    if (!killer_key.empty() && !hate.count(killer_key)) creatures = std::max(creatures, killer_blow);
    if (damagers.empty()) return paid;
    if (mode == "damagers") {
        for (const auto& [key, damage] : damagers) paid.push_back(key);
        return paid;
    }
    const auto top = std::max_element(damagers.begin(), damagers.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second < b.second;
        return a.first > b.first;   // a tie to the lower key
    });
    if (top->second < creatures) return paid;   // a creature did more than any player
    paid.push_back(top->first);
    return paid;
}

/// NPCLvPenaltyDmg x 1/NPCLvPenaltyMit for an NPC striking an NPC: the
/// damage curve at the attacker's lead and one over the mitigation curve at
/// the victim's lead (docs/abilities.md:2270-2330, DamageMod; both apply when
/// the instigator and the target are both NPCs). A curve missing, or at
/// nothing, is one.
inline double npc_versus_npc_penalty(const stats::StatCurve* dmg, const stats::StatCurve* mit, int32_t attacker_level,
                                     int32_t victim_level) {
    double factor = 1.0;
    if (dmg) {
        const double value = dmg->evaluate(static_cast<float>(std::max(0, attacker_level - victim_level)));
        if (value > 0 && std::isfinite(value)) factor *= value;
    }
    if (mit) {
        const double value = mit->evaluate(static_cast<float>(std::max(0, victim_level - attacker_level)));
        if (value > 0 && std::isfinite(value)) factor /= value;
    }
    return factor;
}

/// `guards.lethal`: a fighter's blow on a creature deals at least what it
/// has left. Whether the floor raised it is the second.
inline std::pair<double, bool> lethal_floor(double amount, double remaining, bool on) {
    if (!on || !(remaining > amount)) return {amount, false};
    return {remaining, true};
}

/// A creature's health as a whole number to take off: what the blow came
/// to, rounded half up, at least one -- a creature's health is whole here.
inline int32_t npc_blow_points(double amount) {
    if (!(amount > 0) || !std::isfinite(amount)) return 0;
    const double rounded = std::floor(amount + 0.5);
    if (rounded >= 2147483647.0) return 2147483647;
    return std::max<int32_t>(1, static_cast<int32_t>(rounded));
}

}  // namespace aoc::world
