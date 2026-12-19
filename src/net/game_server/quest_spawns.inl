// Included inside GameServer (game_server.h), after quest_objects.inl.
//
// The world work of world/quest_spawns.h (#46 round 4, step 9): what a story quest's ActivateSpawns and
// DeactivateSpawns stand and take away. The component decides which objects and creatures a population set holds
// (design/quest-objects.json `spawned_by`, `creatures`); this stands them.
//
// * Objects. A quest object whose set does not stand for a viewer is absent for them (`quest_object_absent`, asked of
//   `QuestSpawns::stands_for`): never opened (`tick_quest_objects`), closed on a connection that has it open, refused to
//   a late F. Activating its set lets the next world tick open it within the radius for the viewers it stands for;
//   deactivating closes it on the next tick. The object itself is placed once at start-up with the rest
//   (`initialize_quest_objects`); what using it does (gone for a time, back at a time) is kept on the site's record of
//   use for a shared set and on the character's own record for a character's own (`QuestObjectUsed`, `QuestObjectSite::own`).
// * Creatures. The Cursed Helot Spirit and the Last Moot's three Assassin Spirits are minted as population actors on
//   demand (`stand_placed_creature`, as a dev API creature and an item giver are): no respawn,
//   `spawn_record` the t230 instance a Kill objective's `kill.spawns` names, so the kill is credited by
//   `credit_story_kill` like any creature's. A creature is a (spawn, entry of its set) pair: the three spirits are one
//   instance at three entries, three actors. They are taken off the board, alive or a corpse, by a DeactivateSpawns of
//   their set (`retire_placed_creature`).
// * Whose. A set is the character's own when its objective has bInstancedSpawns (FNarrativeObjectiveV2 +0x190: the
//   Cursed Horn, the Cleansed Horn and the Helot of The Final Call 08 to 10) and shared when it has not (the Place Cursed
//   Horn, the Last Moot's spirits; world/quest_spawns.h has the census; a set that any such action names is the character's
//   own for every action that names it, the Glyphs' ambush among them: our rule, the user, 2026-10-23). The component
//   keeps them apart and tells the sink
//   the owner of every call, and this relay honours it (#46 round 5, step 4; our reading, docs/starter-quests.md 9.4
//   "Quest spawns"): a character's own object stands for that character and has its own record of use (`quest_spawn_object`);
//   a character's own creature is one actor for each owner (`quest_spawn_stand`, `quest_spawn_remove`, `quest_spawn_actors_`),
//   opened to that character's connection alone (`tick_monster_population`), noticing and hating that character alone
//   (`quest_spawn_contenders`, tick_npc_attacks), reached by that character's area hits alone (`creatures_near_for`) and
//   counted as a kill for that character alone (`credit_story_kill`). A character who leaves the world loses its sets and
//   actors (`quest_spawns_forget_character`, forget_connection_locked); the next login gives them back (the restore below).
// * Restored. The active sets are not stored, so a character's story book read from the store (`story_book`, login) has
//   its running quests' sets turned on again, `quest_spawns_restore`: through the same `quest_spawn_run` a step's own
//   request goes through, so a member that stands is not stood twice and one that does not stand is (a horn a finished
//   step took away, a killed Helot) -- its creatures only when a running Kill objective of the book would count their
//   kill (The Final Call's 09, The Last Moot's 03), its objects always. Our own rule, written in world/quest_spawns.h
//   and docs/starter-quests.md.
// Logged "[QuestSpawn] ...".

/// The sink of `quest_spawns_`: thin forwards to the members below, as ItemGiverRelay is to item_givers.inl.
struct QuestSpawnRelay final : aoc::world::IQuestSpawnSink {
    GameServer& server;
    explicit QuestSpawnRelay(GameServer& owner) : server(owner) {}
    void stand_object(const aoc::world::QuestObjectPlacement& object, const std::string& owner) override {
        server.quest_spawn_object(object, true, owner);
    }
    void remove_object(const aoc::world::QuestObjectPlacement& object, const std::string& owner) override {
        server.quest_spawn_object(object, false, owner);
    }
    void stand_creature(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner) override {
        server.quest_spawn_stand(creature, owner);
    }
    void remove_creature(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner) override {
        server.quest_spawn_remove(creature, owner);
    }
};
QuestSpawnRelay quest_spawn_relay_{*this};
/// Emplaced by `initialize_quest_objects`, native mode only: it reads the catalog the sites are made from.
std::optional<aoc::world::QuestSpawns> quest_spawns_;
/// The actor each creature a set stood is, by its owner, its t230 spawn record and the entry of its set (a set may hold one
/// instance at several entries), for the stand-once check, the removal and the gates that ask whose an actor is.
aoc::world::QuestSpawnActors quest_spawn_actors_;
uint64_t quest_spawn_serial_ = 0;
std::string quest_spawn_run(const aoc::world::StorySpawnRequest& request, bool creatures = true);
void quest_spawns_restore(const std::string& who, const std::string& character, const aoc::world::StoryQuestBook& book);
void quest_spawn_object(const aoc::world::QuestObjectPlacement& object, bool stands, const std::string& owner);
void quest_spawn_stand(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner);
void quest_spawn_remove(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner);
void quest_spawns_forget_character(const std::string& character);
std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant&>> creatures_near_for(const std::string& character, double x, double y,
                                                                                      double reach_cm, double body_scale = 1.0);
const std::vector<aoc::world::Contender>& quest_spawn_contenders(uint64_t actor, const std::vector<aoc::world::Contender>& everyone,
                                                                 std::vector<aoc::world::Contender>& narrowed);
