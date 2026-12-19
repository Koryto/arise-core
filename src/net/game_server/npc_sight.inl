    // ---- Line of sight (world/line_of_sight.h; docs/creature-ai.md, "Round 2: line of sight") ----
    //
    // Retail's IsWithinLineOfSight, asked where retail asks it and nowhere
    // else (round 2's line-of-sight report, SEEN in the client):
    //
    //   notice        a player noticed unprovoked is also in sight -- ANDed after
    //                 heard-or-seen, so hearing too needs sight (protocol-ref);
    //                 cached, Visibility (`noticer`, npc_attacks.inl)
    //   social        a friend joins a fight only if it sees the creature
    //                 fighting, not the player (protocol-ref); cached
    //                 (`tick_npc_social`)
    //   options       an STC_HasLineOfSight_C gate, its own Inverse and
    //                 WorldStaticOnly; cached (`fight_with_plan`)
    //   at use        an ability whose record sets bCheckTargetValidity and
    //                 bPerformLoSCheck is refused, CasterLostLineOfSight 28,
    //                 when its caster cannot see its target; uncached
    //                 (protocol-ref, design/ability-los.json)
    //   on hit        a hit whose targeting record asks it lands only on a
    //                 player who sees the creature -- the struck player's eye
    //                 to the creature's capsule (protocol-ref); cached
    //   chase arrival a chase with bCheckLOSAtArrival arrives only in sight,
    //                 and closes on to its MinDistanceIfNoLoS out of it
    //                 (protocol-ref); cached
    //
    // Never: AddHate on damage, GetMostHated or the soft claim, the leash,
    // NavAbuse. A creature keeps chasing a player it cannot see.
    //
    // Positions are each character's actor location, the middle of its
    // capsule: a creature's z (its feet plus its standing height), a
    // player's reported z. A creature's half height is its standing height
    // less the 2 cm it stands clear of the ground; a player's 96 cm.

    /// The test over the heights file and the structure collision, made once
    /// with `sight.*` -- and the abilities that ask it at their use -- with
    /// one line for the log: `[Combat] Line of sight: heights yes, structures
    /// yes; notice ON, ...`. Neither file: everything is visible, as before.
    const aoc::world::LineOfSight& npc_sight();
    std::optional<aoc::world::LineOfSight> npc_sight_;
    aoc::world::LosCache npc_sight_cache_;
    aoc::world::LosStats npc_sight_stats_;
    std::chrono::steady_clock::time_point npc_sight_swept_{};
    static uint64_t sight_player_id(const std::string& key);
    static double sight_half_height(const aoc::world::NpcCombatant& npc);
    bool sight_answer(uint64_t observer, const double observer_centre[3], uint64_t other, const double other_centre[3],
                      double other_half_height_cm, bool world_static_only, bool cached,
                      std::chrono::steady_clock::time_point now);
    bool npc_sees_player(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, bool world_static_only,
                         bool cached, std::chrono::steady_clock::time_point now);
    bool player_sees_npc(const aoc::world::Contender& who, const aoc::world::NpcCombatant& npc,
                         std::chrono::steady_clock::time_point now);
    bool npc_sees_npc(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b,
                      std::chrono::steady_clock::time_point now, bool world_static_only = false, bool cached = true);
    bool npc_sees_contender(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                            bool world_static_only, bool cached, std::chrono::steady_clock::time_point now);
    bool sight_lets_use(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, uint64_t ability_id,
                        const std::string& ability, std::chrono::steady_clock::time_point now);
    // (creature, ability) refused at its use and said, until it next swings.
    std::set<std::pair<uint64_t, uint64_t>> sight_refused_uses_;
    void sight_swung(uint64_t actor);
    void sight_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatPlan& plan,
                          const aoc::world::Contender& who, double edge_cm, ChaseStop& stop,
                          std::chrono::steady_clock::time_point now);
    std::set<uint64_t> sight_closing_;
    void tick_npc_sight(std::chrono::steady_clock::time_point now);
    void forget_creature_sight(uint64_t actor);
