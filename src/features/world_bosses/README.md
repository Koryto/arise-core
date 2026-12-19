# world_bosses

The world bosses' encounter logic and hand-authored StateTree kits where a boss's tree or Blueprint scripts exceed
what `design/creature-ai-records.json` carries (`docs/world-bosses.md`).

- `data/firebrand_kit.{h,cpp}` -- Firebrand (`ElderDragon_Fire_C`): `ST_ElderDragon_Fire` written out as a pure kit
  (21 roles, opener, four phases at 85/40/5%, T1/T2 accumulators, leverages, White Noise, AOE and air gambits with
  return-to-takeoff, Basic Attacks and Tail Swipe) on `NpcFight::dragon` (`world/npc_aggro.h` `NpcDragonState`).
- `net/firebrand_encounter.{h,cpp}` -- `FirebrandEncounterService` and `IFirebrandSink`: server-authoritative runtime
  for Firebrand's retail Blueprint scripts (`FlameBarrage` staggered Living Bombs, `MinionSummon` / `FlamePillarSummon`,
  `RainofFire` 8-wave meteor grid + `FireBallDrop` expiry into paused `FlamePatch` + linked `FlameMinion`,
  `FlameAbsorption` mark -> absorb -> `+1 Enrage_Buff`, minion death patch fade, boss death/leash cleanup, and flight
  invulnerability/untargetability + `AirMobileStraightBreath` travel & return-to-takeoff). Pure against `IFirebrandSink`
  with zero `GameServer` coupling.

Tests:
- `test_firebrand_kit`: pure StateTree kit rules + real design-data role resolution.
- `test_firebrand_encounter`: full end-to-end Firebrand encounter mechanics over a fake `IFirebrandSink`.
