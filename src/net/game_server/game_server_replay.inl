// Replay and probe tooling of GameServer -- included inside the class body
// of src/net/game_server/game_server.h, under `#if AOC_REPLAY_TOOLS`.
//
// These are member functions of GameServer, textually, because they read and
// write the same ClientState and sockets the live path does. They are not the
// live path: the legacy replay driver plays a capture at the client, the
// generator and V3 probes inject synthetic bunches, and the verbose audit
// parses every replayed bunch for a human. The runtime runs
// `--native --no-replay-loop` and never enters them; a build with
// `-DAOC_REPLAY_TOOLS=OFF` leaves them out and the stubs in game_server.h
// answer instead.
//
// Not a class of its own yet: that needs the state they touch -- the replay
// data, the generators, the verbose-bunch counters, the outer packet state
// per client -- to move behind an interface first. This file is the boundary
// drawn ahead of that move, so the live server can be read without them.

// Verbose bunch logging — parses all bunches embedded in a replay
// packet and prints each one in human-readable form.  Guarded by
// config_.verbose_bunches and a per-session cap to avoid drowning
// the log on a full replay.  Uses the shared aoc::parse_sc_bunch
// parser from net/sc_bunch_parser.h.
//
// PHASE 2c — foundation for live-traffic visibility.
void log_replay_packet_bunches(const ReplayPacketInfo& rpkt,
                               uint16_t sent_seq);

// PHASE B: session statistics dump.  Called periodically (every 5000
// bunches) AND on clean shutdown (via stop()).  Emits an aggregate
// snapshot so the user gets usable stats even if the server is
// hard-killed.  `closing` means this is the final flush — after this
// returns, we close the dedicated stream.
void flush_verbose_bunch_summary(bool closing = true);

/// Phase D1: read generated_channels.json and instantiate one generator
/// per entry.  Unknown generator names are logged and skipped — an
/// unrecognised entry is never fatal.  Called once from the constructor.
void load_generator_config(const std::string& path);

/// Replay thread: sends captured S>C packets with adjusted headers.
/// Skips NMT/keepalive packets at the start since NMT was already
/// negotiated live.  Starts from the first real game data packet.
void replay_loop(const std::string& client_key, sockaddr_in client_addr);

/// Path X / V3 — inject a synthetic property-update bunch using the
/// CORRECT content-block-framed wire format (per RE 2026-04-26).
///
/// Wire format (vs. earlier V1/V2 which were wrong):
///   Bunch header (PropertyUpdateBunchBuilder writes)
///   [1 bit bOutermostEnd=0][1 bit bIsChannelActor=1]
///   [SIP NumPayloadBits][Inner bunch:]
///     for each prop: [SerializeInt(NumProps) cmd_handle][SIP NumBits][value bits]
///   [1 bit bOutermostEnd=1]   ← end marker
///
/// Knobs from config_.v3_*:
///   v3_target_channel       — which channel hosts our PC
///   v3_num_properties       — class NumReplicated (for cmd_handle bit width)
///   v3_reliable             — bunch reliability flag
///   v3_cmd_handle_*         — cmd_handle for each property
///
/// Returns true on successful send.
bool inject_v3_property_update(const std::string& client_key,
                                const sockaddr_in& client_addr);

/// Phase D2: Send a single generator-produced bunch to the client.
/// Framing mirrors send_client_ack_good_move (the minimal S>C data-
/// packet path we already trust):
///   outer header + FNetPacketNotify + AoC custom field + PacketInfo
///   + bunch header + payload + sentinel + byte termination.
///
/// D2 scope assumes unreliable, non-control, non-partial bunches only
/// (matches RecordedBunchGenerator).  Reliable / control / partial are
/// rejected with a warning so we don't put malformed bytes on the wire.
///
/// Returns true on successful sendto(); false on any validation or I/O
/// failure.  The caller must hold no locks beyond the ClientState lock
/// if any — this mirrors send_keepalive / send_client_ack_good_move.
bool send_generated_bunch(ClientState& cs, const sockaddr_in& client_addr,
                          const std::string& key,
                          const aoc::GeneratedBunch& gb,
                          std::string_view gen_name);
