# relevancy

How far each connection is shown other players and creatures, and how that distance steps with the server's load:
retail's ReplicationGraph radii and its `ServerLoadBalancingSubsystem` (docs/world-partition-and-relevancy.md).

- data/relevancy_tiers.h -- `Tier` (Unrestrained, Balanced, Performance, UltraPerformance), `radii_of` (`player_cm`
  and `character_cm` matched per tier: 110 m, 80 m, 60 m) and `TierSwitch`,
  which steps one tier down when a 2 s window's passes average over 8 ms and one up when under 4 ms, waiting 10 s /
  30 s after a step. Header-only, pure.

The server's side is in net/game_server/monster_population.inl (`player_radius_cm`, `settle_relevancy_tier`): the
switch is fed the last pass's time at the start of each pass under `client_mu_`, and a step sets the creatures' radius
(`population_radius_cm_`) and the players' (RemotePlayers, other players' pets and zones). On with
`AOC_RELEVANCY_TIERS=1`; off, `AOC_PLAYER_RADIUS_CM` and `AOC_POPULATION_RADIUS_CM` fix them (docs/dev-settings.md).

Test: `test_relevancy_tiers`. Measured with the swarm load test (docs/load-test.md).
