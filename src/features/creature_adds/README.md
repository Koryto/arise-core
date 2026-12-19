# creature_adds

The creatures an effect stands: a creature's effect that lists SpawnNPC records (FEffectRecordBase::SpawnNPCsIds, FSpawnNPCRecordBase)
stands a creature per record -- the oozling of the magma ooze, the Summoner's wolves, the Ocular of the Ancient lord. What is known and
what is inferred, with the sources: docs/creature-ai.md "Adds: effects that stand creatures".

- data/spawn_npc_catalog.{h,cpp} -- SpawnNpcCatalog: design/spawn-npcs.json (tools/re/cachedb_spawn_npcs.py from CacheDB), 94 records,
  64 effects, lookup of an effect's records by id. Library `aoc_creature_adds`

- data/spawn_location.{h,cpp} -- `evaluate_location`, a small recursive-descent evaluator of the records' location expressions over
  scalars and 3-vectors (the corpus is 34 texts), and `spawn_point`: where a record stands its creature by its location type, its radius
  and its yaw. Same library

- net/creature_adds.{h,cpp} -- CreatureAdds: `landed` (queued) and `tick`: stands the records of what landed, at the level and with the
  threat the record says, keeps the live adds (at most 8 per chain, counted from its root instigator) and retires them when their instigator is gone, dead or out of
  combat (unless the record persists) or when they are out of combat 5 s after they stood. Every touch of the world is
  `ICreatureAddsSink`. Same library

GameServer implements the sink and feeds the tracker in net/game_server/creature_adds.inl: `IEffectSink::effect_landed` (net/effect_engine.h)
in, `stand_placed_creature` out (as the world events' creatures stand), the deaths from `tick_population_slots`, the tick beside
`tick_dynamic_events`. The catalog is read at start-up in native mode; a missing file means no effect stands a creature.

Tests: test_spawn_location (every expression of the file, exact values, the spawn point of each location type), test_creature_adds (the
tracker against a fake sink).
