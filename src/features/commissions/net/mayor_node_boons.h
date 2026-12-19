#pragma once
// The node boons of finished mayoral commissions on the characters standing in the node's zone of influence
// (docs/mayor-commissions.md "Node boons"). A commission that reaches its completion count gives its node the modifications
// of its node reward for 24 h (MayorCommissions::staged_completion -> NodeMayorCommissions::boons); each modification puts
// character effects on whoever stands in that node's zone of influence while it lasts (MayorNodeRewardCatalog, the chain
// t213 EffectsIds -> t209 ZOIEffects -> t4). This is the pass that does it: once a second it works out, for every character
// online, the effects the node under its feet gives it, puts on the ones it does not hold with the time the boon has left, and
// takes off what it put on once the character has walked out, the boon has ended or the character no longer qualifies. A boon is
// put on again, at the next pass, when the node the character stands in or its citizenship of that node is no longer the one it
// was put on for, so that its SourceNode -- and the "<node> Boons" group the client sorts it into -- follows (`reput`).
// A persistent boon on a corpse stays owned until the engine accepts its removal; after revival it is kept if still
// wanted for the same node/citizenship, otherwise removed or put on again through the normal pass.
//
// The same pass puts on the boons of the node's standing buildings (`building_effects`: the Factory's "Hardened Picks", the
// Memorial Site's "Essence Font", docs/settlement-building-boons.md), for as long as the character stands in the zone, and
// tells `put_on` whether the bearer is a citizen of that node: those effects' stat mods size themselves on it.
//
// Who qualifies, from the ZOI entry (FAreaOfInterestActorEffect): a `Character` effect (a `Caravan` one is no character's: the
// buildings' go on the wagon, CaravanService and features/nodes/data/caravan_node_boons.h; the commissions' are not played);
// `citizen_only` (a NodeCitizen alignment / bRequireOrgAffiliation) needs the character to be a citizen of that node (inferred
// reading of "org affiliation": the node's citizenship, docs/mayor-commissions.md); MinimumReputationRank is the character's
// reputation rank at the node. An entry with CanBeAppliedGlobally (the citizen boons of the commissions, two of the buildings')
// is also held by the node's citizens wherever they stand, at MinimumReputationRankForGlobalApplication (`Presence::home`; #1894).
// The client's own sort supports that reading: it keeps a "<citizen node> Boons" group apart from the zone's (by SourceNode
// against CitizenNodeGuid), which only differs from the zone's group for a boon held outside its node.
//
// Nothing here touches the effect engine, a socket or a clock: all of it goes through `Hooks`, which GameServer fills (the
// effect engine's put_on_caster / release, zone_players and zone_node_at, the node roles and reputations). Threads: every call
// is made under the server's client_mu_, the combat loop's, with MayorCommissions::tick.
#include "features/commissions/data/mayor_node_reward_catalog.h"
#include "features/commissions/net/mayor_commissions.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace aoc::net {

class MayorNodeBoons {
public:
    /// A character online and where it stands.
    struct Presence {
        std::string key;       // the connection (the effect's instigator, as put_on_caster is given it)
        uint64_t actor = 0;    // the effect engine's actor for the character
        int64_t node = 0;      // the node whose zone of influence it stands in, 0 where none
        bool citizen = false;  // a citizen (or the mayor) of `node`
        uint8_t rank = 0;      // its reputation rank at `node` (ENodeReputationRank)
        int64_t home = 0;      // the node it is a citizen (or the mayor) of, 0 for none: that node's global boons go everywhere
        uint8_t home_rank = 0; // its reputation rank at `home`
    };
    struct Hooks {
        std::function<double()> now_seconds;                             // the GameClock, as the commissions' expirations
        std::function<std::vector<Presence>()> online;                   // every character that can hold an effect now
        std::function<bool(uint64_t actor, uint64_t effect)> holds;      // the actor holds that effect
        /// Puts `effect` on the actor for `seconds` -- infinite: the record's own duration, a building's endless boon -- as the
        /// boon of `node` (its SourceNode), for a bearer that is (`citizen`) or is not a citizen of it: what the boon's own
        /// stat mods ask (Node_IsPlayerCitizenOfNode, world/npc_effect_context.h). True when it stands afterwards.
        std::function<bool(const std::string& key, uint64_t actor, uint64_t effect, double seconds, int64_t node, bool citizen)> put_on;
        /// True when the owned effect was removed or no longer stands (including an actor that left). False means
        /// it still stands, so ownership is retained and removal retried: the engine refuses changes on a corpse.
        std::function<bool(const std::string& key, uint64_t actor, uint64_t effect)> take_off;
        std::function<std::vector<aoc::world::NodeBoonEffect>(int64_t node)> relic_effects;
        /// The ZOI effects of the node's standing buildings and finished expansions (world::settlement_zoi_effects,
        /// docs/settlement-building-boons.md): held, without an end, while the character stands in the zone.
        std::function<std::vector<aoc::world::NodeBoonEffect>(int64_t node)> building_effects;
    };

    /// `commissions`, `rewards` and the hooks live as long as the component. `reput` (AOC_NODE_BOON_REPUT): a boon held for one
    /// node, or for a non-citizen, that is now wanted for another node, or for a citizen (or the reverse), comes off and goes on
    /// again at the next pass; false leaves it standing as it was first put on.
    MayorNodeBoons(MayorCommissions& commissions, const aoc::world::MayorNodeRewardCatalog& rewards, Hooks hooks,
                   bool reput = true)
        : reput_(reput), commissions_(commissions), rewards_(rewards), hooks_(std::move(hooks)) {}

    /// One pass, at most once a second of the GameClock (`kPassSeconds`); a pass with no boon standing and nothing put on is two
    /// lookups.
    void tick();

    /// How many (character, effect) pairs this component holds on characters now, for the tests and the log.
    size_t held() const { return held_.size(); }

    static constexpr double kPassSeconds = 1.0;

private:
    struct Key {
        uint64_t actor;
        uint64_t effect;
        bool operator<(const Key& other) const { return std::tie(actor, effect) < std::tie(other.actor, other.effect); }
    };
    /// What the pass put on, retained until removal is acknowledged, per (actor, effect): its connection key and the node and the
    /// citizenship it was put on for. The client puts a boon in the "your citizen node" or the "this zone's node" group by its
    /// SourceNode against the character's CitizenNodeGuid, names the group after that node, and sorts again only when an entry
    /// changes (docs/mayor-commissions.md "Node boons"): when either differs from the character's now, the boon is put on again.
    struct Held {
        std::string key;
        int64_t node = 0;
        bool citizen = false;
    };
    std::map<Key, Held> held_;
    bool reput_ = true;           // AOC_NODE_BOON_REPUT
    std::set<uint64_t> refused_;  // effects `put_on` refused, said once
    double next_pass_ = 0;
    MayorCommissions& commissions_;
    const aoc::world::MayorNodeRewardCatalog& rewards_;
    Hooks hooks_;
};

}  // namespace aoc::net
