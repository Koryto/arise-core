# world_props

Plain-Actor world prop replication for Verra_World_Master (#1497, #81): camp tents
(including the Winstead Logistics Clerk tent), cultist camp crates, and Second Sword watchtowers
that retail places via CacheDB population sets rather than cooked World Partition levels.

## Wire format and provenance

All three target population assets are direct `/Script/Engine.Actor` Blueprints (`bReplicates = true`,
0 added `CPF_Net` properties) carrying the plain `AActor` RepLayout checksum `2892960337`
(`0xac6f1251`), pinned bit-for-bit against `fixtures/reference trace` `CSQ_PROP_RedGoblinBanner`
(`pkt443` ch200, 184-bit actor block) and `src/protocol/tools/reference wire vector`
(1457-bit CDO + package export).

- Export section: CDO (`has_checksum = true`, `2892960337`) -> package (`has_checksum = true`, `0`),
  then `NpcEmitter::level_export()` (`PersistentLevel`). No `InteractableComponent` or other
  sub-objects.
- `SerializeNewActor`: dynamic actor GUID, archetype CDO GUID, `PersistentLevel` GUID, full
  pitch/yaw/roll `NpcEmitter::write_spawn_transform`.
- Actor block (184 bits for zero pitch/roll): `[cks 0][SIP 1 AuthServerIDReplicated=0][SIP 2
  bReplicateMovement=1][SIP 7 ReplicatedMovement via ActorMovementCodec::write RoundWholeNumber
  acceleration_bit=true][SIP 8 RemoteRole=1][SIP 16 Role=4][SIP 0]`.

## Placement height rule

All placements preserve exact retail `CacheDB.dbc` authored `z_cm` verbatim and are never
terrain-snapped: the crate Blueprint positions its `StaticMesh` at `RelativeLocation.Z = -86.68 cm`
below the actor root, and the Winstead tent spans a 155 cm slope whose authored `z_cm` (`13014.50`)
is the exact midpoint.

## Files

- `tools/re/world/make_world_props.py` -- extracts `design/world-props.json` from `CacheDB.dbc`
  and `design/population-assets.json` (`--check` verifies reproducibility).
- `data/world_prop_catalog.{h,cpp}` -- `WorldPropRecord` and `WorldPropCatalog` (JSON validation,
  open/close hysteresis `plan` mirroring `EmberspringSet::plan`).
- `wire/world_prop_emitter.{h,cpp}` -- `WorldPropActor` and `WorldPropEmitter` (plain-Actor
  export, `actor_state`, `build_payload`, `build_open`).
- `net/world_prop_service.{h,cpp}` -- `IWorldPropSink` and `WorldPropService` (startup GUID
  minting + dry-run validation, per-client hysteresis tick closing before traffic-window checks).
- `src/net/game_server/world_props.cpp` -- `GameServer::initialize_world_props()` and one-liner
  `WorldPropRelay` sink, gated by `AOC_WORLD_PROPS` (`1` by default).
- `src/tests/test_world_props.cpp` -- wire bit pins, shipped catalog checks, fake-sink lifecycle,
  and server call-site pins.
