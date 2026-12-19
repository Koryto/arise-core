# anticheat

What the server holds a client to, and how it says so. The register of exploits, the measure for each and what is left
open is docs/anticheat.md.

The proposed layer-4 EOS proxy challenge-response is dropped: repo launchers pass `-UseEOS=false`, the proxy,
the EAC codec and the probe are gone (docs/eos-plan.md; the RPC layouts stay in docs/anticheat.md).

- data/suspect.h — `report(Kind, who, detail)`: one counter per kind, stated as `arise_suspect_events_total{kind}`, and the report handed to whoever takes it
  (`g_suspect_sink`: the detection module, which writes the `[Suspect]` line; no one in a build without it); `escape_log_text` for any client text that reaches a log. Header-only.
- data/rules.h — `TokenBucket`, `within_reach`, `aim_in_reach`, `revive_in_place_allowed`, and the
  `ConnectionGuard` a `ClientState` holds. Header-only, pure.
- data/move_gate.h — the movement gate (speed, step, client clock, flying), judged on the client's own move time. Header-only, pure.
- data/move_exemption.h — which moves a movement ability exempts (its own class's, not a pet's or a creature's) and the share of time it may (`ExemptBudget`). Header-only, pure.
- data/move_judge.h — what a connection does with the gate's findings: a mode per signal (`movement.enforce`: off|log|correct) and the correction place. Counting and saying them is the module's (module.h `on_move`). Header-only, pure.
- data/anticheat_tuning.{h,cpp} — `config/anticheat.json` (`AOC_ANTICHEAT_TUNING`): every limit above, enforcing by default.
- data/tuning_json.h — how a section of that file is read (a wrong value is its default with one warning); the module's loader uses it too. Header-only.
- data/stealth_hide.h — layer 2: whether a stealthed player could be perceived by an observer; if not, his view is closed, not frozen (the client's own StealthDetection distance plus `stealth.margin_cm`, party and raid exempt). Applied by `RemotePlayers` (docs/anticheat.md "Layer 2"). Header-only, pure; `test_stealth_hide`.
- data/vehicle_rules.h — the bounds of a lift rider's offset from its platform (`lift_offset_in_bounds`, `clamp_lift_offset`). Header-only, pure.

Wave 2 reads: `kill_credit` in `config/anticheat.json` (anticheat_tuning.h); `vehicles`, `combo` and the position check (`movement.enforce.{inside,hover,under}`, `movement.position`) are the module's. Where the other checks of wave 2 live: the kill credit in
`features/combat`, the session watch in `features/accounts`, the parked cooldowns in `src/abilities/parked_cooldowns.h`; all in docs/anticheat.md entries 9-16.

The detection module (modules/anticheat/README.md): `aoc_anticheat` links `aoc_anticheat_module`, which is `modules/anticheat/` (CMake cache path `AOC_ANTICHEAT_MODULE_DIR`) or, with
that empty, net/no_module.cpp, where every hook does nothing. The core builds either way.
- net/module.h — the seam: the free functions the core calls and the module (or no_module.cpp) defines. `start_reports`/`stop_reports` (the module takes the reports: line, account, telemetry row), `bind_account`/`forget_account`/`take_account_counts` (a connection's key and its account's counts, docs/anticheat.md entry 21), `load_tuning` (the module's own keys of `config/anticheat.json`), `on_branch` (a cast's branch and the cast's end, for the early-branch report), `combo_refuses` (a weapon swing's press, for the combo judge; true = refuse it), `on_ride` (a rider's own move on a mount, a boat or a wagon, for the ride judge) and `install_dev_api`, which registers the module's dev API operations (GameServer::install_dev_api,
  features/gm_tools/net/game_server_gm_api.cpp) from the DevApi, the dev tools' hooks (`DevToolsHooks`), an `allows(account, capability)` and a `database()`.
- net/module_migrations.h — `private_migrations()`, the one seam function `storage/postgres/schema.h` reaches (a header of its own: schema.h is included everywhere). `migrations()` there is the core's
  list (`core_migrations()`) merged with these by version; the module's are 155, 157 and 159.
- net/module_watch.h — `WatchPtr`: the module's state of one connection, held by `ConnectionGuard::watch`; the core never looks inside.
- net/no_module.cpp — the public default; `test_no_module`.

The cases of the moderators' console (docs/anticheat.md "Cases"; the verdicts are SQL, migration 157) are the module's: modules/anticheat/{data/case_view.h, storage/cases_store.*, net/cases_ops.*, net/dev_api.cpp}.
Tests: `test_audit_cases` (the rules, in SQL) and `test_anticheat_cases_api` (the ops and the door's hook with a recording host) in modules/anticheat/tests/, `test_live_door` (an off-game op answered with no drain running).
