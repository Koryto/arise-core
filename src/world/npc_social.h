#pragma once
// Linked pulls: a fight spreads to the idle friends standing next to it
// (docs/creature-ai.md, "Social"; hotfix 2, stage 2, R8; `social.enabled`).
//
// Retail (SEEN in the CL439850 client):
//
//  * AddHate with SpreadHate queues the new entry (protocol-ref);
//  * while it is in combat the creature gathers the NPCs within
//    int(AggroProximityLinkRadius) that are IsFriendly and not IsInCombat
//    (protocol-ref) -- 600 cm on NPCPawn;
//  * every AggroProximityLinkInterval (3 s) it adds each queued entry to each
//    gathered friend that has line of sight and does not hate that target
//    already, with SpreadHate false (protocol-ref) -- so a friend
//    pulled in this way never pulls its own friends: no chaining.
//
// Here the queue is `NpcFight::pending_spread` (NpcAggro::add_hate and the
// notice in NpcAggro::choose fill it; a linked add does not), the first spread
// of a fight goes out at once and the next no sooner than the interval after
// it (INFERRED: retail's timer starts expired), and the gather is asked of the
// caller (`PeersNear`). So is line of sight (`SocialSees`, round 2): the
// friend must see the creature whose fight it would join -- not the player --
// with the cached test (protocol-ref). Friendly is the
// caller's too: the server asks the design data's own relationship between
// the two classes (IsFriendly, world/relationships.h), and `shares_alignment`
// is the stand-in when there is none (INFERRED).
//
// Pure: `test_npc_social` runs it with no server.
#include "world/monster_definition.h"
#include "world/npc_aggro.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// A creature that might join a fight, where it stands.
struct SocialPeer {
    uint64_t actor = 0;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // It could fight a player at all: what the combat tick asks before it
    // lets one swing (a read temper, a relationship that lets it harm one,
    // something to swing and somewhere to show it).
    bool can_fight = true;
    bool leashing = false;   // on its way home: it neither notices nor joins
};

/// The creature whose fight spreads: where it stands, and its component's own
/// AggroProximityLinkRadius and AggroProximityLinkInterval.
struct SocialSource {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double link_radius_cm = 0;
    double link_interval_s = 3.0;
    bool may_spread = true;   // alive, not leashing, `social.enabled`
};

/// One friend pulled into a fight.
struct SocialLink {
    uint64_t from = 0, to = 0;
    std::string key;
    double distance_cm = 0;
};

/// Whether two classes share an alignment record, the Instigator every
/// creature is given aside (it never matches between two characters,
/// world/relationships.h).
inline bool shares_alignment(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    for (const auto one : a)
        if (one != MonsterDefinition::kInstigatorAlignment && std::find(b.begin(), b.end(), one) != b.end())
            return true;
    return false;
}

using SocialSourceOf = std::function<std::optional<SocialSource>(uint64_t actor)>;
using SocialPeersNear = std::function<std::vector<SocialPeer>(uint64_t actor, double radius_cm)>;
/// Whether `to` may join `from`'s fight against `key`: friendly, and -- a GM
/// spawn -- open on that player's connection.
using SocialAllowed = std::function<bool(uint64_t from, uint64_t to, const std::string& key)>;
/// Whether `to` sees `from`, the creature whose fight it would join.
using SocialSees = std::function<bool(uint64_t from, uint64_t to)>;

/// One tick of linked pulls: every fight whose queue is due spreads each
/// queued entry to every peer within its link radius (3D, centre to centre)
/// that can fight, is not leashing, holds nobody on its own map, does not
/// hate that key already, is allowed and -- with `sees` -- sees the source,
/// asked last; the pulls it made, in order. A fight whose source may not
/// spread drops its queue.
inline std::vector<SocialLink> spread_links(NpcAggro& aggro, const SocialSourceOf& source_of,
                                            const SocialPeersNear& peers_near, const SocialAllowed& allowed,
                                            NpcAggro::Clock::time_point now, const SocialSees* sees = nullptr) {
    struct Due {
        uint64_t from;
        SocialSource source;
        NpcFight::Spread spread;
    };
    std::vector<Due> due;
    std::vector<uint64_t> spreading;
    for (const auto& [actor, held] : aggro.all())
        if (!held.pending_spread.empty()) spreading.push_back(actor);
    for (const auto actor : spreading) {
        auto& fight = aggro.fight(actor);
        const auto source = source_of(actor);
        if (!source || !source->may_spread || !(source->link_radius_cm > 0)) {
            fight.pending_spread.clear();
            continue;
        }
        if (fight.last_link.time_since_epoch().count() &&
            std::chrono::duration<double>(now - fight.last_link).count() < source->link_interval_s)
            continue;
        for (auto& spread : fight.pending_spread) due.push_back({actor, *source, std::move(spread)});
        fight.pending_spread.clear();
        fight.last_link = now;
    }
    std::vector<SocialLink> links;
    for (const auto& one : due) {
        for (const auto& peer : peers_near(one.from, one.source.link_radius_cm)) {
            if (peer.actor == one.from || !peer.can_fight || peer.leashing) continue;
            const double dx = peer.x_cm - one.source.x_cm, dy = peer.y_cm - one.source.y_cm,
                         dz = peer.z_cm - one.source.z_cm;
            const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (distance > one.source.link_radius_cm) continue;
            if (const auto* fight = aggro.find(peer.actor); fight && !fight->hate.empty()) continue;
            if (!allowed(one.from, peer.actor, one.spread.key)) continue;
            if (sees && !(*sees)(one.from, peer.actor)) continue;
            aggro.add_hate(peer.actor, one.spread.key, one.spread.damage, one.spread.threat, now, /*link*/ true);
            links.push_back({one.from, peer.actor, one.spread.key, distance});
        }
    }
    return links;
}

}  // namespace aoc::world
