# metrics

The game server's own numbers for Prometheus: `GET /metrics` on a port of its own (`AOC_METRICS_PORT`, off at `0`; `AOC_METRICS_BIND`, default `0.0.0.0`; docs/dev-settings.md). Prometheus scrapes it every 15 s; dashboards depend on the series names below, so a name is never changed here.

- data/server_metrics.h -- `ServerMetrics`, relaxed `std::atomic<uint64_t>`s, and the process-wide `g_metrics`. Header-only: `aoc_connection` (tunnel_io.h) counts without linking.
- data/metrics_text.{h,cpp} -- `render()` (Prometheus text 0.0.4, the 14 fixed series and `arise_suspect_events_total{kind}` (nine lines, from `features/anticheat/data/suspect.h`), each family with `# HELP` and `# TYPE`), `arise_tick_part_seconds_total{part}` (one line per `TickPart`), `parse_proc()`, `parse_udp_rcvbuf_errors()` and `read_process_stats()` (Linux: `/proc/self/stat` utime+stime, `statm` resident pages, `/proc/net/snmp` Udp RcvbufErrors).
- net/log_count_sink.h -- a spdlog sink that counts warnings and errors; always installed by main.cpp.
- data/tick_profile.{h,cpp} -- `TickProfile`: the combat loop's pass split into named parts (`TickPart`: spawns, lock, devtools, bots, deaths, population, gathering, world, abilities, ai, movement, respawns, players, network; and inbound, upkeep, the combat thread's work between two passes, counted by `ServerLoad::between` and never in a pass's window), the last 512 passes kept, read as p50 / p95 / max / mean. Pure.
- net/server_load.{h,cpp} -- `ServerLoad`: `GameServer`'s one member for it; `combat_loop` marks each part with `lap`, which adds the part's time to `arise_tick_part_seconds_total` on every server (one clock read per part and pass), and keeps the 512-pass window only where the dev tools run. `CreatureTally` counts the creatures by tier (dead, combat, returning, walking, idle, asleep). `ServerLoad::json` is the dev tools' status file's `load` block (see "Server load" below).
- net/tick_stage_guard.{h,cpp} -- `TickStageGuard`: `combat_loop` runs each part through `run`, which catches whatever the part throws (`std::exception` or not), adds one to `arise_tick_stage_failures_total{part}` (`render()` writes it like `arise_tick_part_seconds_total`, one line per `TickPart`) and logs `[Combat] <part> failed: <what>` at most once every 5 s per part (the failures in between counted into the next line), so the rest of the pass still runs (#1225). The loop's own `try` around the pass stays as the last backstop. `inject_fault` is a test seam only.
- net/metrics_endpoint.{h,cpp} -- `MetricsEndpoint`: one cpp-httplib server on its own accept thread, a one-thread pool, 5 s read/write timeouts, `GET /metrics` only (other methods 405 with `Allow: GET`, other paths 404). httplib.h is compiled in this one .cpp.

Library: `aoc_metrics`. Test: `test_server_metrics`, `test_metrics_endpoint`, `test_tick_profile`, `test_tick_stage_guard` (the real loop: `test_combat_delivery_combat_stage_guard`); the UDP-out count is pinned in `test_udp_tunnel_loopback`.

## No lock on the scrape

The scrape thread takes no game lock; it only loads atomics. The writers:

| Series | Written by |
|---|---|
| `arise_players_online`, `arise_connections`, `arise_npc_actors` | `GameServer::combat_loop`, once a tick, while it already holds `client_mu_` |
| `arise_tick_seconds_bucket/_sum/_count` | `combat_loop`, one sample per pass of the 16 ms world tick (a pass that threw counts too); a histogram with bounds 2 ms to 250 ms (`kTickBucketsS`), so p99 and the share over 8 ms are readable: `histogram_quantile(0.99, rate(arise_tick_seconds_bucket[5m]))` |
| `arise_tick_part_seconds_total{part}` | `ServerLoad::lap`, the same passes split by part; `rate(...{part="lock"}[5m])` is the share of each second the combat loop waits for `client_mu_` |
| `arise_tick_stage_failures_total{part}` | `TickStageGuard::failed`, on the combat thread: one per guarded group that threw and was cut short (the rest of the pass ran); `world` has two groups (the world group and sport fishing), `lock` and `network` none. A part throwing on every pass climbs at ~60 a second; the log says what it threw, once every 5 s |
| `arise_udp_packets_total{direction="in"}`, bytes | `GameServer::run_loop`, per received datagram, before `classify_ingress` |
| `arise_udp_packets_total{direction="out"}`, bytes | `aoc::net::send_datagram` (tunnel_io.h): a tunnel send counts the wire bytes (inner + tunnel overhead), a plain send the datagram length; only a send that succeeded |
| `arise_lobby_streams`, `arise_accounts_bound_total` | the XClient stream, where it binds an account |
| `arise_log_messages_total{level}` | `LogCountSink`; `error` is err + critical |
| `arise_suspect_events_total{kind}` | `aoc::anticheat::report` (features/anticheat/data/suspect.h), at every anti-cheat check that refuses or notices; the counter lives in that header and not in `ServerMetrics`, so editing it does not recompile `game_server.cpp` |
| `arise_rpc_handler_failures_total` | `aoc::net::rpc::actor_handler_failed` / `component_handler_failed` (net/rpc/rpc_handler_failure.h), from `dispatch_client_rpcs` on the thread that handles the packet: one per client RPC block whose handler threw |
| `arise_process_resident_memory_bytes`, `arise_process_cpu_seconds_total` | read per scrape; Linux only, absent (not 0) elsewhere |
| `arise_heap_bytes{state}` | read per scrape from glibc (`mallinfo2`): `in_use` the bytes the program holds, `free` the bytes freed but kept in the heap. One growing is data kept, the other fragmentation. glibc only |
| `arise_udp_receive_buffer_drops_total` | read per scrape from `/proc/net/snmp`: the network namespace's (the game container's) datagrams the kernel dropped on a full receive buffer, i.e. that the receive thread did not read in time. 2026-10-31, 67 players: 680 a second against 1 000 read |

## What the numbers are not

- `arise_npc_actors` is `population_actors_.size()`, fixed after startup: the number spawned, not the number alive.
- `arise_players_online` counts characters in the world and excludes bots. `arise_connections` is every UDP session, bots with a socket or not.
- Relay-mode sends (`game_server_relay.inl`, the relay branch of `run_loop`) are not in the UDP-out series.
- Under `AOC_AUTH=allow` a development-account stream is bound too, so it counts in `arise_lobby_streams`.
- The lobby gauge is a plain counter: a stream that ends by an exception still decrements it (the guard in xclient_service.h).

## Deployment

The endpoint has no authentication. In production, bind `AOC_METRICS_BIND` to a private interface or loopback and restrict access via host firewall rules so only the metrics scraper can reach it. A bind failure is logged and the game keeps running without the endpoint.

## Server load (dev servers only)

Not a Prometheus series: on an instance started with `AOC_DEV_TOOLS=1` the dev tools' status file (`server_status.json`, once a second; `features` lists `load`) carries a `load` block:

- `ticks`, `tick_ms`: passes in the window (at most 512, about eight seconds) and the tick they run on (16 ms);
- `tick`: the whole pass's work after the tick's sleep, `p50` / `p95` / `max` / `mean` in ms; `parts`: the same for each part;
- `creatures`: `total`, `alive`, `dead`, `asleep`, `idle` (one the notice scan asks: `npc_scan_candidates`, `activity.near_players_only`), `combat`, `returning`, `walking`, and `population` (as `arise_npc_actors`);
- `warning`: a sentence when the p95 pass works more than half the tick, null otherwise.

A live build (`AOC_DEV_TOOLS=OFF`) and a dev build without the switch keep no window; their laps go to `arise_tick_part_seconds_total` only.
