#pragma once
// The creatures an effect stands (docs/creature-ai.md, "Adds: effects that stand creatures"): when an effect a creature put on
// lands and design/spawn-npcs.json lists SpawnNPC records for it, each record stands one creature -- an add -- at the point
// data/spawn_location makes of it, at a level the record sets, hating whom its instigator hates. This component keeps the adds
// and ends them; every touch of the world goes through ICreatureAddsSink, which GameServer implements
// (net/game_server/creature_adds.inl). The rules are INFERRED; no protocol observations shows an add.
#include "features/creature_adds/data/spawn_location.h"
#include "features/creature_adds/data/spawn_npc_catalog.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::creature_adds {

/// A creature as the tracker asks about it.
struct CreatureView {
    Vec3 at;
    double yaw_deg = 0;
    int level = 1;
    bool alive = false;
    bool fighting = false;   // it holds somebody on its hate map
    // A world boss -- a world-boss placement, or an elite rank the settings call uncapped (`Limits`) -- whose chain
    // holds any number of adds. Asked of a chain's root only.
    bool uncapped = false;
};

class ICreatureAddsSink {
public:
    virtual ~ICreatureAddsSink() = default;
    /// The actor as it stands now; nothing for one that is gone. A character answers with its place only.
    virtual std::optional<CreatureView> creature(uint64_t actor) = 0;
    /// Stands the creature `record` names; its actor, or 0 when it cannot stand (the sink says why).
    virtual uint64_t stand(const SpawnRecord& record, Vec3 at, double yaw_deg, int level, uint64_t instigator) = 0;
    /// Takes a living add off the board for good.
    virtual void retire(uint64_t actor, const std::string& why) = 0;
    /// Puts every key `from` hates on `to`'s hate map: with `from`'s own damage and threat when `values`, else threat 1 and damage 0.
    virtual void copy_threat(uint64_t from, uint64_t to, bool values) = 0;
};

/// How many live adds one chain may hold (`CreatureAdds`; config/creature-ai.json `adds.max_per_chain`).
struct AddLimits {
    size_t max_per_chain = 8;
};

class CreatureAdds {
public:
    using Clock = std::chrono::steady_clock;

    // ponytail: a ceiling no retail record gives (the biggest list is eight records, Ancient_One_Siren_Add_01..06 and Ocular
    // 1..8); an effect that lands again while the chain holds this many adds nothing. Per-record limits when retail data
    // names them. It is counted per root, the first creature of the chain: an add may stand adds of its own (Sklarisha's
    // nymph turns into a Scorpion_Giant_SklarishaSpawnAdult by Sklarisha_ScorpionNymphToLargeScorpion_SummonNPC, with no
    // cooldown check in ST_Scorpion_SklarishaNymph), and a cap per direct instigator let eight nymphs stand eight giants
    // each. A root the sink calls `uncapped` (a world boss) is not held to it: Skla'Risha's carapace alone stands nine
    // nymphs and each submerge five more (config/creature-ai.json `adds`).
    using Limits = AddLimits;
    /// An add that is alive and out of combat this long after it stood is retired (INFERRED: nothing in the data says).
    static constexpr std::chrono::seconds kIdleAfterStand{5};

    /// `unit`: a uniform double in [0, 1), the random source of RandIntRange and of a record's radius.
    CreatureAdds(const SpawnNpcCatalog& catalog, ICreatureAddsSink& sink, std::function<double()> unit, Limits limits = {})
        : catalog_(catalog), sink_(sink), unit_(std::move(unit)), limits_(limits) {}

    /// An effect landed on `target`; `owner_key` is who put it there. Only a creature's ("npc:<actor>",
    /// world/npc_effect_owner.h) stands adds; a player's, or an effect the file does not list, is ignored. The stand itself waits
    /// for the next `tick`, so nothing is put into the world from inside the effect engine's own call.
    void landed(const std::string& owner_key, uint64_t target, uint64_t effect_id);

    /// Applies a direct StateTree AoCSTT_ApplyEffect immediately (without waiting for the next `tick` or going through
    /// the effect engine), used when a creature's post-ability transition summons an add and immediately enters
    /// AoCSTT_NpcDeath in the same tick (#1654).
    void apply_direct_effect(uint64_t instigator, uint64_t target, uint64_t effect_id, Clock::time_point now);

    /// Stands what landed since the last tick, then ends the adds whose reason has come.
    void tick(Clock::time_point now);

    size_t live() const { return adds_.size(); }
    /// Whether `actor` is currently tracked as a living creature add.
    bool is_tracked(uint64_t actor) const;
    /// The direct instigator actor that stood `actor`, or nullopt if `actor` is not tracked.
    std::optional<uint64_t> instigator_of(uint64_t actor) const;
    /// The live adds of the chain whose root is `root` (an add's own adds included), and those still to stand: what
    /// GetArraySize(GetSpawnedNpcsFromInstigator()) asks of the root (INFERRED: the whole chain, not its direct adds).
    size_t live_of(uint64_t root) const;

private:
    struct Pending {
        uint64_t instigator = 0, target = 0, effect = 0;
    };
    struct Add {
        uint64_t actor = 0, instigator = 0;
        uint64_t root = 0;   // the instigator's root when the instigator is itself an add, else the instigator
        bool persists = false;
        Clock::time_point stood;
    };
    void stand_all(const Pending& pending, Clock::time_point now);

    const SpawnNpcCatalog& catalog_;
    ICreatureAddsSink& sink_;
    std::function<double()> unit_;
    Limits limits_;
    std::vector<Pending> pending_;
    std::vector<Add> adds_;
};

}  // namespace aoc::creature_adds
