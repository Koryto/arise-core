# duels

Duels between two players (#584): one asks by name, the other accepts, five seconds later the fight starts, and it ends when one is brought down to a tenth of its health,
forfeits, flees, dies or leaves. Nobody dies in a duel. What retail does is read off the one capture of a duel, and what this server does is in docs/duels.md ("The sequence",
"What this server does"); every constant says whether it is a client-constructor default, the capture, INFERRED or this server's own.

- data/duel_rules.h -- the numbers and texts: StartTimer 5 s, EndOfDuelHealthRecoveryPercentage 0.1, the request range, the flee radius and countdown, the request cooldown, the maximum duration, the
  Won callout's broadcast radius (all FGameCombatDuelSettings defaults, which retail never sends), the invite timeout and the centre's height (this server's own / INFERRED), the Duel
  alignment's record and the Won callout's table, key, arguments, type and category (captured)
- wire/duel_rpc_codec.{h,cpp} -- DuelRpcCodec: the four client RPCs on the pawn channel (176 ServerRequestDuel, 160 ServerForfeitDuel captured in frame 162; 149 accept and 154 decline derived), `request_name`
  and `guid`, which return nullopt for a block that does not decode and never throw
- wire/duel_center_emitter.{h,cpp} -- DuelCenterEmitter: BP_DuelCenter_C's open (with the export section of the cleric capture's frame 4991, or without it as frame 170), the actor's 1019-bit stream, and
  the two updates `sync_begin_time` and `active`; held bit for bit to the capture. Compiled with the server's emitters (it calls NpcEmitter), not in `aoc_duels`
- net/duel_service.{h,cpp} -- DuelService and IDuelSink: the duels by connection and character, each INVITED, in its COUNTDOWN or ACTIVE; `on_rpc`, `request`, `accept`, `decline`, `forfeit`, `tick`, `settle_health`, `forget`,
  `died`, and the questions the rest of the server asks (`in_duel`, `fighting`, `active`, `alignments`, `timers`). It sends nothing itself, the sink does (`on_duel_started` strips standing opponent/party buffs at activation)
- net/game_server_duels.cpp -- GameServer::DuelRelay, the IDuelSink (the DuelCenter's channel per duelist's connection, the DuelGuid on the characters and their views, the alignments, the health, the callout, duel-start party/opponent buff strip)
  and `GameServer::duel_health_floor`

What the rest of the tree does for a duel, and nothing more:

- src/net/game_server/game_server.cpp -- `duels_.on_rpc` in the RPC dispatch (the pawn channel, native mode), `duels_.tick` and `duel_relay_.pump` once per combat pass, `duels_.died` in the death settlement,
  `duels_.forget` in `forget_connection_locked`
- src/net/game_server/game_server.h -- the declarations, and `health_floor(key, striker)`: the opponent's blow on an active duelist stops at a tenth of its maximum, and the pass sees it brought down; any other blow kills as before
- src/net/game_server/pvp.inl -- `pawn_alignments`, `pawn_alignment_timers` and `event_alignments_of` carry the Duel alignment and its timer; `note_player_act` flags no one inside an active duel
- src/features/pvp/net/game_server_pair_permissions.cpp -- the level protection is not applied to the pair that is fighting
- src/protocol/emit/alignment_codec.h -- `AlignmentTimer::key`, `kDuelTimerKey` (0x34fb862d); src/protocol/emit/world_attunements_codec.h -- `duel_guid` (UPlayerInfo handles 62-65)
- src/world/npc.h, src/net/npc/player_body.cpp -- a `PlayerBodyGroup` may carry its alignment's timer; src/features/players/net/remote_players.{h,cpp} -- `duel_guid_changed`

Fixtures: src/protocol/tools/captured_duel_*.{bin,json}, written by tools/re/duels/extract_duel_fixtures.py (`python3 tools/re/duels/extract_duel_fixtures.py [PCAP_ROOT]`).

Tests (src/tests/): test_duel_wire, test_duel_service; extended: test_pvp_alignment (the pair rule for duelists), test_remote_players (the views), test_pvp_harm_flag_pins and test_breath_pins (the call sites).
