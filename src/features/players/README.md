# players

Other players: a connected character drawn for the players near it, walking, turning, stopping, casting and holding its weapons, and what
they type reaching the ones standing close. Wire facts and live results: docs/remote-players.md.

- net/remote_players.{h,cpp} — RemotePlayers: opens and closes each character's PlayerPawn on every nearby viewer
  (relevancy close, reason 3), and sends its movement updates, ability casts (start, jump, end), weapon changes and the mount a character has out (opened before it, the rider seated on it, the mount carrying it); never registered with the combat engine
- net/move_stream.h — MoveStream: what the owner's own moves say about how it moves (velocity between neighbouring moves from the client's
  timestamps, acceleration, input bits, a dirty counter); ClientState keeps one, RemotePlayers reads it
- net/character_profile.{h,cpp} — ConnectionProfile / ProfileSlot: the name, class and customization JSON a connection shows, read once from the stored row of
  the character its entry ticket named (`cs.char_id`) and kept in `ClientState::profile`; never "the character somebody played last" (docs/account-identity.md, "Ownership")
- net/say_routing.h — say_listeners: who hears a SAY line (docs/remote-players.md, "Chat")
- net/chat_routing.h — route_chat: who is sent a SAY, SHOUT, GLOBAL, TRADE_CHAT, RECRUITING (LFG), GUILDSAY or TELL line and what the sender sees (docs/remote-players.md, "Chat"); with a `citizen_node_of` lookup (native mode only) also CITIZENSHIP; with a `party_members_of` lookup (native mode only) also the party categories 17-19 (docs/party-system.md)
- data/emote_commands.h — EmoteCommands: the word after an emote's slash and the ability it plays (design/emotes.json from CacheDB t104,
  tools/re/cachedb_emotes.py); GameServer::handle_play_emote presses it on ServerPlayEmote (docs/emotes.md)
- data/landscape_floor.{h,cpp} — LandscapeFloor: the collision component under a point (design/landscape-floor.json, cut by
  tools/pak --landscape-floor), as the chain retail names it for ReplicatedBasedMovement.MovementBase; Kal Torhum's town as an interim entry
- data/death_loss.{h,cpp} — plan_death_loss: what a death takes from the bags as a plan (docs/player-death-ashes.md, R3-R5): a quarter of each mat destroyed and a quarter put in the ash pile, Glint matching mats by default (25 % destroyed via `AOC_GLINT_DEATH_DESTROY_PERCENT`, 25 % split into glint tier stacks in the ash pile via `AOC_GLINT_DEATH_DROP_PERCENT`, 50 % kept in bags with change fallback), and a corrupted player's whole entries dropped to the pile; pure, the dice handed in. The pile it fills is world/loot_pile.h (kind Player), stored by storage/postgres/loot_pile_store.h
- data/env_hit_volumes.{h,cpp} — EnvHitVolumes: retail's 43 Env_Hit_Volume_C (lava, the kill floors under Befallen Forge; design/env-hit-volumes.json, cut by tools/pak --env-hit), a clock each as their ReceiveTick runs it, and whether a standing capsule touches a box; net/game_server_env_hits.cpp — GameServer::tick_env_hits / land_env_hit: the clocks once per combat pass and the hit priced and dealt as a fall is (docs/env-hit-volumes.md, `AOC_ENV_HIT_OFF`)
