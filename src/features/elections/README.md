# features/elections

Mayoral elections in Village+ settlements: retail's `EMayorElectionState` cycle, its calendar, the Register (397) and
Vote (763) RPCs and the election part of the 209 citizenship window. The evidence, the rules and persistence are in
`docs/mayor-elections.md`.

| Path | What |
|---|---|
| `data/mayor_election.h` | `MayorElection`: one node's election as the server keeps it (FMayorElectionData's server form) |
| `data/election_rules.{h,cpp}` | `ElectionRules` (design/mayor-elections.json + config/elections.json), `windows_for` (whose windows a cycle takes) and the pure UTC `calendar`; `ElectionSettings::calendar_only` puts every node's election on it |
| `wire/mayor_election_rpc_codec.{h,cpp}` | 397 / 763; `read_ranked_vote` never throws |
| `storage/mayor_election_repository.h` | `IMayorElectionRepository`; `InMemoryMayorElectionRepository` for the tests |
| `storage/mayor_election_store.{h,cpp}` | `MayorElectionStore`: the server's store, node.mayor_elections / mayor_candidates / mayor_ballots (migration 130) |
| `net/mayor_elections.{h,cpp}` | `MayorElections`: the transitions, nobody standing, a town with no mayor (no wait, `shrink_on_empty_seat`; with `calendar_only`, live, it joins the global calendar instead), 397 / 763 and the Sheriff's registration, `fill`, the count, a vacancy, the GM tools; `IMayorElectionSink` |

GameServer's side is `src/net/game_server/elections.inl` (the relay, the start, the dispatch, the 209 build); the Sheriff's
dialogue is `dialogue_context_for` (starter_npcs.inl), the Do::Send of `handle_dialogue_response` (dialogue.inl) and
`queue_story_sub_dialogue` (story_quests.inl); the GM
commands `!election`, `!candidate` and `!ballot` are in `node_commands.inl`. `NodeMayorService`'s vacancy listener
(`features/nodes/net/node_mayor_service.h`) calls `MayorElections::on_vacancy`.
