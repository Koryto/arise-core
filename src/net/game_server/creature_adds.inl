// Included in the GameServer class body (game_server.h), after dynamic_event_chests.inl. The adds' server side
// (features/creature_adds/README.md, docs/creature-ai.md "Adds: effects that stand creatures"): the relay that carries out what
// the tracker (features/creature_adds/net/creature_adds.h) asks through ICreatureAddsSink, and the hooks that feed it. NO RULE
// IS HERE: which effect stands what, where, at which level and when an add goes are the tracker's.
//
//  * Landing: the effect engine tells `effect_landed` (EffectRelay, net/effect_engine.h) for every landing; the tracker keeps
//    the ones a creature put on and the file lists, and stands them at the next `tick_creature_adds`.
//  * Stand: a placed population creature (`stand_placed_creature`), as `dynamic_event_stand` stands one: its class's Blueprint,
//    role Ambient, behaviour Data, respawn 0, at its point grounded by `gm_authored_spot`. A class with no Blueprint this
//    server can open is refused. Native mode only, and not on a relay.
//  * Death (`note_creature_add_deaths`, from `tick_population_slots`): an add never stands up again (`never_respawn`), its corpse
//    lies on the corpse clock whatever killed it (`ensure_population_corpse`) and the actor is retired once the corpse is gone
//    (`sweep_creature_add_corpses`), so no entry of `population_actors_` outlives it.

// ---- the relay ----------------------------------------------------------------------------------------------------------

struct CreatureAddsRelay final : aoc::creature_adds::ICreatureAddsSink {
    GameServer& server;
    explicit CreatureAddsRelay(GameServer& owner) : server(owner) {}
    std::optional<aoc::creature_adds::CreatureView> creature(uint64_t actor) override { return server.creature_add_view(actor); }
    uint64_t stand(const aoc::creature_adds::SpawnRecord& record, aoc::creature_adds::Vec3 at, double yaw_deg, int level,
                   uint64_t instigator) override {
        return server.creature_add_stand(record, at, yaw_deg, level, instigator);
    }
    void retire(uint64_t actor, const std::string& why) override { server.creature_add_retire(actor, why); }
    void copy_threat(uint64_t from, uint64_t to, bool values) override { server.creature_add_copy_threat(from, to, values); }
};

// The catalog and the relay first: the tracker holds references to both.
std::optional<aoc::creature_adds::SpawnNpcCatalog> creature_adds_catalog_;
CreatureAddsRelay creature_adds_relay_{*this};
std::optional<aoc::creature_adds::CreatureAdds> creature_adds_;
/// Every add standing or lying dead, and those whose death was noted and whose corpse the sweep waits on.
std::set<uint64_t> creature_add_actors_;
std::set<uint64_t> creature_add_corpses_;
std::mt19937_64 creature_adds_random_{aoc::util::random_seed64()};
uint64_t creature_add_counter_ = 0;
void creature_adds_start();
void creature_adds_landed(const std::string& owner_key, uint64_t actor, uint64_t effect_id);
void tick_creature_adds();
std::optional<aoc::creature_adds::CreatureView> creature_add_view(uint64_t actor);
uint64_t creature_add_stand(const aoc::creature_adds::SpawnRecord& record, aoc::creature_adds::Vec3 at, double yaw_deg, int level,
                            uint64_t instigator);
void creature_add_retire(uint64_t actor, const std::string& why);
void creature_add_copy_threat(uint64_t from, uint64_t to, bool values);
void note_creature_add_deaths(const std::vector<uint64_t>& deaths);
void sweep_creature_add_corpses();
