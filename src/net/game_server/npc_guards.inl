    // ---- Guards: creatures fighting creatures (world/npc_guards.h; docs/creature-ai.md, "Guards") ----
    //
    // Included inside GameServer, after npc_attacks.inl, npc_movement.inl and
    // npc_sight.inl, whose combat tick it is part of. What the stage brings,
    // each behind `guards.*` in config/creature-ai.json:
    //
    //   who fights      `npc_can_fight_npcs`: a class whose lineage detects NPCs and
    //                   is a Guard_* relationship to a plain player (scope
    //                   "guards"), armed with its tree's plan; a creature it
    //                   is IsEnemy of goes on its map by the NPC gather
    //                   (`notice_npcs`) or by protection (`protect_struck_player`)
    //   whom            hate-map keys "npc:<actor>" beside players' keys; a
    //                   creature's contenders are the players and the
    //                   creatures its map names (`add_npc_contenders`), and it
    //                   swings only at whom it may (`npc_may_harm_npc`; a
    //                   guard never at a player)
    //   the blow        `land_npc_on_npc`: retail's DamageMod over the two
    //                   creatures' sheets, both NPC level penalties; health
    //                   to every watcher, the confirmation to every player
    //                   within 1500 cm, the death to everyone who has it open
    //   after           the creature hit fights back (`npc_fights_back`), a
    //                   kill pays the player who hurt it most its experience
    //                   (`credit_guard_kill`), the guard leashes and resets on
    //                   its own tree's leash
    //
    // `guards.enabled` off: nothing here runs, every creature hates players
    // alone and the relationship lookup walks no context, as before.

    aoc::world::NpcGuardDetection npc_guard_detection_;
    aoc::world::ProtectedPlayers npc_protected_;
    // Whether a class fights creatures (`npc_class_in_combat_scope`), by its
    // definition -- its class path kept beside the answer, so a definition a
    // catalog reload freed and another reused the address of is asked again.
    struct NpcCombatScope {
        std::string class_path;
        bool fighter = false;
    };
    std::unordered_map<const aoc::world::MonsterDefinition*, NpcCombatScope> npc_class_combat_scope_;
    // The same answer for a spawn whose record adds alignments to its class's (`NpcPlacement::spawn_alignments`), by
    // `spawn_side_key`: a spawn the record makes NPC_Guard_Anvils fights as one, whatever its class.
    std::map<std::string, bool> npc_spawn_combat_scope_;
    // IsEnemy between two spawns, without and with the second on the
    // first's map (`npc_enemies`), by their `spawn_side_key`s.
    std::map<std::pair<std::string, std::string>, std::pair<bool, bool>> npc_enemies_;
    // Zero-allocation fast path for `npc_enemies` when neither spawn carries per-spawn alignments.
    aoc::world::NpcClassPairCache<std::pair<bool, bool>> npc_class_enemies_;
    // `guards.combat_info`: when each creature in a fight with a creature
    // last struck or was struck, for its bInCombat (`mark_npc_in_combat`).
    std::map<uint64_t, std::chrono::steady_clock::time_point> npc_in_combat_;
    // InCombatTimer (DefaultCombat.ini 6.0; the capture's guards clear
    // bInCombat 5.1-5.7 s after their kill).
    static constexpr double kNpcInCombatSeconds = 6.0;
    // Any watcher at all, for `send_npc_ability`'s `seen_by`: a swing at a
    // creature is shown when anybody watching its swinger was sent it.
    static constexpr const char* kAnyWatcher = "*";
    bool guards_on() const;
    bool npc_class_in_combat_scope(const aoc::world::MonsterDefinition& definition,
                           const std::vector<uint64_t>& spawn_alignments);
    bool npc_combat_scope_known(const aoc::world::NpcCombatant& npc) const;
    bool npc_armed(const aoc::world::NpcCombatant& npc);
    bool npc_can_fight_npcs(const aoc::world::NpcCombatant& npc);
    bool npc_enemies(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b, bool on_hate_map);
    bool npc_may_harm_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim);
    aoc::world::Contender npc_contender(const aoc::world::NpcCombatant& other);
    bool add_npc_contenders(uint64_t actor, std::vector<aoc::world::Contender>& out);
    bool npc_watched(const aoc::world::NpcCombatant& npc);

    /// `npc_watched` as of at most `kWatchedPopulationFor` ago, for a population creature: the ambient sweep and the scan's
    /// fighters ask it of every creature they hold, and `npc_watched` walks every connection for each one -- with the two
    /// 100/200 ms caches it replaces still 5 % of the combat thread (perf on the live server, 2026-11-03, 29 players).
    /// Gathered from the views instead: one walk over what each connection has open. A creature opened since is added by
    /// its open (`ambient_creature_opened`); one closed since counts as watched that much longer. Any other creature is asked now.
    /// Half a second: the gathering walks every open view of every connection (at 41 players still 2.5 % of the combat
    /// thread at 100 ms, perf on the live server 2026-11-04), and a creature walking on unseen half a second longer than
    /// it need is nothing anyone sees.
    static constexpr auto kWatchedPopulationFor = std::chrono::milliseconds(500);
    std::unordered_set<uint64_t> watched_population_;
    std::chrono::steady_clock::time_point watched_population_due_{};
    bool npc_watched_lately(const aoc::world::NpcCombatant& npc);
    bool swing_shown_to(const aoc::world::NpcCombatant& npc, const std::string& target);
    void forget_creature_guards(uint64_t actor);

    /// The creatures near (x, y) the notice scan asks (`npc_scanned`), off
    /// `NpcCombatWorld::nearby`'s grid, each `visit(actor)`ed once.
    template <typename Visit>
    void npcs_near(double x, double y, double radius_cm, Visit visit) {
        for (const auto& [actor, npc] : npc_combat().nearby(x, y, radius_cm, 0.0))
            if (npc_scanned(npc)) visit(actor);
    }
    void notice_npcs(aoc::world::NpcCombatant& npc, const aoc::world::NpcIntelligence& intelligence,
                     std::chrono::steady_clock::time_point now);
    bool npc_protects_player(const aoc::world::NpcCombatant& npc, const std::string& player);
    void protect_noticed_players(const aoc::world::NpcCombatant& npc, const std::vector<aoc::world::Contender>& world,
                                 const std::function<bool(const aoc::world::Contender&)>& noticed,
                                 std::chrono::steady_clock::time_point now);
    void protect_struck_player(const std::string& player, const aoc::world::NpcCombatant& attacker, uint64_t hit_id,
                               std::chrono::steady_clock::time_point now);
    /// A player's landed Enemy hit. Hate only, gated by guards.protect_from_players.
    void protect_struck_player_by_player(const std::string& player, const std::string& attacker, uint64_t hit_id,
                                         std::chrono::steady_clock::time_point now);
    NpcBlow npc_damage_on_npc(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwingLanding& landing,
                              const aoc::world::NpcCombatant& victim);
    NpcBlow sheet_blow_on_npc(const NpcAttackerSheet& sheet, int32_t level, double coefficient, uint64_t damage_hit,
                              const aoc::world::NpcCombatant& victim, bool rolls);
    // `NPC_LevelPenalty_Mit` in design/stat-curves.json (`DamageMath`'s own).
    static constexpr uint64_t kNpcLevelPenaltyMitCurve = 0x5429e85d892738b3ULL;
    void land_npc_on_npc(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::abilities::NpcSwingLanding& shot, size_t landing_index, uint64_t victim_actor);
    void log_npc_blow_on_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim,
                             const aoc::abilities::NpcSwing& swing, const NpcBlow& blow);
    void confirm_npc_on_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim,
                            const aoc::abilities::NpcSwing& swing, const aoc::abilities::NpcSwingLanding& landing,
                            const aoc::abilities::NpcHitRoll& roll, bool lethal, double computed, double taken);
    void npc_fights_back(aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc, int32_t damage,
                         std::chrono::steady_clock::time_point now);
    void queue_world_death(const aoc::world::NpcCombatant& npc);
    void npc_killed_by_npc(aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc,
                           const aoc::world::NpcStrike& strike, const aoc::abilities::NpcSwing& swing);
    void credit_guard_kill(const aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc,
                           const aoc::world::NpcStrike& strike);
    void mark_npc_in_combat(const aoc::world::NpcCombatant& npc, std::chrono::steady_clock::time_point now,
                            bool versus_player = false);
    void send_npc_in_combat(const aoc::world::NpcCombatant& npc, bool in_combat);
    void tick_npc_combat_info(std::chrono::steady_clock::time_point now);
