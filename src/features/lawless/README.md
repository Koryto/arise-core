# lawless

The lawless zones of influence: what a ZOI gives a character that enters it (an alignment, Combatant) and what it applies to everyone inside
(Lawless_Buff). What is known, with the sources: docs/lawless-zones.md. The PvP flag's hold is in `features/pvp/net/pvp_flags.*`
(docs/lawless-zones.md section 5.1); the catalog and the pass are below; the server's side of them is `net/lawless_zone_sink.*` (section 5.3).

- data/lawless_tuning.{h,cpp} — LawlessTuning: config/lawless.json server-owned tuning override extending open-ocean lawless
  coverage (`Verra_Lawless_Ocean`) over unpainted ownerless sea water volumes where the retail ZOI voxel map stops at
  `X = -2,133,504 cm`. Missing file or `extend_open_ocean: false` restores strict retail; pure `resolve_zoi(painted, is_open_ocean)`
  keeps `aoc_lawless` decoupled from `WaterVolumes`. Library `aoc_lawless`

- data/lawless_zones.{h,cpp} — LawlessZoneCatalog: design/zoi-entry-rules.json (tools/re/zoi_entry_rules.py from CacheDB t363), 12 of the file's 13
  rows (Narrative_Benchmark_ZOI is not lawless), lookup by ZOI id for the alignments and the unconditional effects. A gated effect is not listed, and
  the file's extents are not read: a bounding box is not a zone (docs/lawless-zones.md section 3). Library `aoc_lawless`

- net/lawless_zones.{h,cpp} — LawlessZones: the pass, once a second (`tick(dt)`), level-triggered. For every character present (the dead included) it
  takes the ZOI the voxel map paints at its position (`creature_loot().zone_at(...).zoi_id`, never a box), and through an `ILawlessZoneSink` holds it
  while it stands in a zone that gives Combatant (`PvpFlags::zone_enter` with a fresh guid, `zone_leave` outside), puts the zone's unconditional effects
  on it and owns them until their removal is accepted (a refusal is asked again). Zone to zone keeps the hold and swaps the difference of the effects.
  `disconnected(client_key)` forgets a connection without a send. Same library `aoc_lawless`; it links nothing of the PvP flag or the effect engine
  (docs/lawless-zones.md section 5.2)

- net/lawless_zone_sink.{h,cpp} — LawlessZoneSink: the server's `ILawlessZoneSink`, with the server behind `Hooks` GameServer fills: the
  presence list (the dead included, the ZOI from the voxel map's `zone_at`), a guid that is never all zero, `put_on` (endless, an effect that
  stands is not put on again) and `take_off` (true when it no longer stands). GameServer loads the catalog from `LawlessZoneCatalog::kFile`, ticks
  the pass in the combat loop and calls `disconnected` from `forget_connection_locked` (docs/lawless-zones.md section 5.3)

Tests: test_lawless_zones, test_lawless_zone_pass (the pass against a fake sink; and which of the catalog's 12 zones the voxel map paints: 10, the
Anvils' tabletop mountains and the node playground's ocean never, docs/lawless-zones.md section 3.1), test_lawless_zone_sink (the sink against
hooks, and the relog cases), test_lawless_zone_pins (where GameServer calls the pass, by source text).
