#pragma once
// ============================================================================
//  net/game_server/game_server_control.h -- what main() needs of the server.
//
//  GameServerConfig is the server's startup configuration, moved unchanged out
//  of GameServer (it is still spelled GameServer::Config there). GameServerControl is
//  the lifecycle surface main.cpp calls -- start, stop, relay, the three
//  providers -- and make_game_server() builds the real server behind it. The
//  class itself lives in game_server.h (10k lines, ~2.8 GB to compile); only
//  game_server.cpp includes that, so main.cpp no longer does.
// ============================================================================

#include "abilities/combat_settings.h"
#include "net/character/player_death.h"   // kDefaultPlayerReviveSeconds

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

namespace aoc::storage::pg { class Database; }
namespace aoc::net { class EntryTickets; class UdpTunnels; }
namespace aoc::gm_tools { class LogFeed; }

struct GameServerConfig {
    // The process logger's bounded, scrubbed feed for server.logs. Absent for an embedded server without that sink.
    std::shared_ptr<aoc::gm_tools::LogFeed> log_feed;
    std::filesystem::path data_directory = "data";
    // The item, stat and ability records read at startup. Resolved by
    // main() against the working directory and the binary's own
    // directory (docs/design-data-deployment.md); a server without it
    // keeps running on the starter catalog and the class rule table.
    std::filesystem::path design_directory = "design";
    // Everything the server writes — who exists, what they carry, where
    // they stand — goes to the operator's Postgres (docs/persistence.md).
    // main() opens it before the server is built; a server without one
    // cannot answer a single login, so it is required rather than
    // optional.
    aoc::storage::pg::Database* database = nullptr;
    // The entry tickets the lobby issues at PlayReply and the handshake redeems (net/connection/entry_tickets.h).
    // main() passes the lobby's own table. Null (a server built without a lobby) gives the server an empty table
    // of its own, so no Initial is ever answered: it fails closed.
    aoc::net::EntryTickets* entry_tickets = nullptr;
    // The UDP tunnel table (net/connection/udp_tunnel.h), main()'s; the game socket opens 0xA1 datagrams with it.
    // Null: no tunnel. require_tunnel refuses every datagram that is not a tunnel's (AOC_UDP_TUNNEL=require).
    aoc::net::UdpTunnels* tunnels = nullptr;
    bool require_tunnel = false;
    aoc::storage::pg::Database& require_database() const {
        if (!database) throw std::invalid_argument("The game server needs a database (--database-url)");
        return *database;
    }
    // Asks main() to end the process the way SIGTERM does, with this exit code (a scheduled `!restart`, features/operations).
    // Called from the server tick; must only set flags. Unset: the server cannot shut itself down.
    std::function<void(int exit_code)> request_shutdown;
    std::string npc_config;
    bool npc_roster_explicit = false;
    std::string monster_blueprints;
    bool monster_population_enabled = true; // default in native emulation mode
    std::string monster_population; // empty: the bundled world population
    // The Embersprings, config/world/embersprings.json; --no-embersprings
    // turns them off.
    bool embersprings_enabled = true;
    // What an operator may change about combat. Absent means the game's
    // own numbers (abilities/combat_settings.h).
    std::string combat_config;
    aoc::abilities::CombatSettings combat;
    // Deliver the persisted equipment container, appearance and held items
    // after world entry (CL439850, verified live 2026-09-09).
    bool restore_equipment_at_login = false;
    // How long a dead player lies before the server stands them back up
    // where they fell (net/character/player_death.h). Always on: every
    // other way back is an RPC, and without `--restore-equipment` no RPC
    // reaches the server at all. `--player-revive-seconds` sets it.
    double player_revive_seconds = aoc::net::kDefaultPlayerReviveSeconds;
    std::string bind_ip          = "0.0.0.0";
    int         port             = 7229;
    std::string relay_target     = "";   // "host:port" for relay mode
    std::string replay_file      = "";   // path to reference trace
    uint32_t    replay_max_packets = 0;  // 0 = all; else cap (bootstrap-only tests)
    // Phase 1 of Protocol module: when true, ignore replay_file and load
    // the bootstrap packets from embedded C++ data
    // (protocol/bootstrap/bootstrap_data.h).  The server binary no
    // longer needs reference trace on disk.  The 400 embedded packets
    // are the same bootstrap subset that already spawns a player into
    // the world; behaviour is bit-identical to --replay-max-packets 400.
    bool        use_embedded_bootstrap = false;
    std::string generator_config = "";   // path to generated_channels.json (Phase D1)
    // Verbose bunch logging — when true, every S>C packet is parsed with
    // aoc::parse_sc_bunch and each bunch is logged in human-readable form.
    // Off by default (very chatty; useful when debugging live traffic).
    bool        verbose_bunches  = false;
    // Limit: stop verbose bunch logging after this many bunches to avoid
    // drowning the log on a full replay.  0 means unlimited.
    uint32_t    verbose_bunch_limit = 200;
    // Skip the first N replay packets before logging starts — lets you
    // sample mid-session traffic instead of the always-same prefix.
    uint32_t    verbose_bunch_start = 0;
    // Optional dedicated output file for [SEND] lines.  Empty → go to
    // the main emu log via spdlog.  Non-empty → open this path and
    // write bunch summaries as plain lines (one per bunch).
    std::string verbose_bunch_log = "";

    // ── Path B: authoritative-server mode ──────────────────────────
    // When true, GameServer starts NativeConnectSequencer after NMT
    // instead of spawning the replay thread.  The sequencer walks a
    // state machine (AwaitNmtJoin → SendBootstrap → SendPcOpen →
    // SendPcProps → Maintain) emitting every packet natively from
    // server-side state.  No captured bytes are played.
    //
    // M1.0 (2026-04-24) wires the scaffolding; handlers are stubs.
    // M1.1-M1.4 progressively fill in real emission.
    bool        native_mode = false;

    // ── Road A — Phase B.0 (2026-04-26) ────────────────────────────
    // When true (and --native is set), GameServer does NOT launch the
    // legacy replay_loop thread.  The replay file is still loaded
    // (so WorldBootstrapEmitter's Splice plan rows can pull captured
    // bytes from it via send_captured_packet), but no parallel thread
    // emits packets — the NativeConnectSequencer is the SOLE driver
    // of the post-NMT bootstrap stream.
    //
    // Why a separate flag (and not just `--replay-max-packets 0`):
    // legacy semantics treat replay_max_packets=0 as "unlimited" (all
    // 29010 captured packets), not "send zero".  Repurposing 0 would
    // break callers that already use the legacy meaning.
    //
    // Pure-native = `--native --replay <file> --no-replay-loop`.
    bool        disable_replay_loop = false;

    // Whether a character's position is checkpointed to the database as
    // it walks and restored at its next spawn (docs/character-position-
    // persistence.md). On by default: the store is Postgres like every
    // other piece of character state, and a checkpoint that turns out
    // implausible is dropped at load rather than spawned into.
    // `--no-position-persistence` turns it off for a session.
    bool        position_persistence = true;

    // The character name the server uses when emitting the
    // PlayerController's Name property in native mode.  Ignored in
    // replay mode (replay sends the captured name verbatim).
    std::string custom_name = "";

    // ── Path X / V3 — synthetic property update emit (2026-04-26) ───
    // After the captured replay finishes (~100 packets), optionally
    // emit a synthetic property-update bunch to override OUR character's
    // in-game properties (level, HP, name, etc.).  Uses V3 content-block
    // wire format from PropertyUpdateBunchBuilder.
    //
    // Multiple unknowns (controlled by these knobs) — find correct
    // values via in-game iteration:
    //   - which channel hosts our PC (probably 3, may differ)
    //   - NumProperties for the actor's class (try 256 first)
    //   - cmd_handle per property (try common values like 28, 0x6A,
    //     iterate 0..30 if those don't work)
    //
    // Set v3_emit_enabled=true to fire the synthetic bunch after replay.
    bool      v3_emit_enabled        = false;

    // V3 can use a DIFFERENT name than custom_name. Empty = use custom_name.
    std::string v3_custom_name        = "";

    uint32_t  v3_target_channel       = 3;        // PC's actor channel
    // Subobject targeting (bIsChannelActor=0 + SIP NetGUID) was deleted.
    // The header this config used to steer PropertyUpdateBunchBuilder
    // into never matched the client's 128-bit-GUID + stably-named-bit
    // framing for that case (client_routine.txt:199-205, :372-376). V3
    // now always targets the channel's main actor.
    uint32_t  v3_num_properties       = 256;      // ceil(log2) for cmd_handle width
    bool      v3_reliable             = false;    // last attempt: false=client applied (wrong prop)
    bool      v3_has_mbg              = true;     // bHasMustBeMappedGUIDs (empirical: capture always sets)
    // bIsReplicationPaused override (matches captured root-actor
    // bunches, which set it 0 nearly always). This used to be a 3-way
    // -1/0/1 "auto" int, but auto's -1 case resolved to the same false
    // as 0 once subobject targeting was removed (rp=1 was only ever
    // derived from a subobject GUID being set). Collapsed to a bool:
    // false=always 0, true=always 1.
    bool      v3_rep_paused_override  = false;

    // V3 test mode — when non-empty, OVERRIDES the per-property emit
    // logic to send a single specific test property.  Used to isolate
    // whether V3 wire format works at all, separate from the question
    // of whether Name updates trigger visible HUD change.
    //   ""          (default) — use existing v3_cmd_*/custom_* emit logic
    //   "spectator" — send bIsSpectator=true at cmd_handle=3 (1-bit bool).
    //                 If V3 works, HUD vanishes and player switches to
    //                 spectator mode.  HIGHLY VISIBLE.
    //   "score"     — send Score=999 at cmd_handle=1 (32-bit int32).
    //                 May or may not be visible in AOC HUD.
    // "pvpoptin" (bRemovePVPOptInProtection on UAoCStatsComponent, GUID
    // 7193) was removed here. It depended on subobject targeting, which
    // was deleted because the client reads a 128-bit
    // FIntrepidNetworkGUID + stably-named bit for a subobject block, not
    // the SIP NetGUID this class wrote. Without subobject targeting
    // there is no way to address the stats component; the mode could
    // only write into the channel actor's root, so it is gone rather
    // than silently wrong.
    std::string v3_test_mode = "";

    uint32_t  v3_cmd_handle_name      = 0x6A;     // observed in pkt#104 (Name slot)
    uint32_t  v3_cmd_handle_level     = 28;       // catalog guess — iterate
    uint32_t  v3_cmd_handle_health    = 0;         // unknown — iterate
    uint32_t  v3_cmd_handle_max_health= 0;
    uint32_t  v3_cmd_handle_gold      = 0;

    // Which V3 properties to actually emit (use -1 in custom_* to skip).
    // E.g. setting v3_emit_enabled=true with custom_level=25 will emit
    // a Level=25 update; if custom_level=-1, level is skipped.

    // ── Tier-1 property patches (2026-04-25) ───────────────────────
    // Fixed-width property overrides applied to replay packets at load
    // time.  Each field below has a "captured value" we observed in
    // reference trace when the capture was recorded.  Setting a
    // non-default value here causes the patcher to find those bytes
    // in replay packets and overwrite them with the new value.
    //
    // ZERO RISK: fixed-width overwrites don't change packet size or
    // bit alignment, so the client's parser is unaffected.
    //
    // Captured values below come from the Cleric (class_id=17748)
    // character that was used to record reference trace.
    //
    // Leave as the sentinel (see defaults) to skip patching that field.
    // Set to a new value to apply the patch.
    int32_t  custom_level         = -1;   // -1 = skip; set 1-60 to patch
    int32_t  custom_hp_current    = -1;   // -1 = skip
    int32_t  custom_hp_max        = -1;   // -1 = skip
    int32_t  custom_mp_current    = -1;   // -1 = skip
    int32_t  custom_mp_max        = -1;   // -1 = skip
    int32_t  custom_stamina_max   = -1;   // -1 = skip
    int32_t  custom_gold          = -1;   // -1 = skip
    int32_t  custom_xp_current    = -1;   // -1 = skip
    int32_t  custom_str           = -1;   // -1 = skip
    int32_t  custom_dex           = -1;   // -1 = skip
    int32_t  custom_int_stat      = -1;   // -1 = skip (renamed to avoid 'int' keyword)
    int32_t  custom_vit           = -1;   // -1 = skip
    int32_t  custom_class_id      = -1;   // -1 = skip (visible Cleric=17748 captured)
    int32_t  custom_race_id       = -1;   // -1 = skip

    // Captured values observed in reference trace, in-game HUD 2026-04-25:
    //   Level=1, HP=90/90, MP=90/90, Stamina=100, Class=Cleric(17748).
    // The patcher uses these as the "needle" to find the live value slots.
    // Override these if you recorded a fresh replay with different state.
    //
    // NOTE: Level=1 and stat=10 are generic values — the patcher will
    // SAFETY ABORT any rule matching more than max_safe_hits=10 times.
    // Required fix: anchored patterns (Tier-1.5 — see SESSION-END-STATE.md).
    int32_t  captured_level       = 1;       // HUD confirmed
    int32_t  captured_hp_current  = 90;      // HUD confirmed (not 100)
    int32_t  captured_hp_max      = 90;      // HUD confirmed (not 100)
    int32_t  captured_mp_current  = 90;      // HUD confirmed (not 100)
    int32_t  captured_mp_max      = 90;      // HUD confirmed (not 100)
    int32_t  captured_stamina_max = 100;     // HUD confirmed
    int32_t  captured_gold        = 0;       // guess — needs verification
    int32_t  captured_xp_current  = 0;       // guess — needs verification
    int32_t  captured_str         = 10;      // guess — needs verification
    int32_t  captured_dex         = 10;      // guess — needs verification
    int32_t  captured_int_stat    = 10;      // guess — needs verification
    int32_t  captured_vit         = 10;      // guess — needs verification
    int32_t  captured_class_id    = 17748;   // Cleric (confirmed from existing logs)
    int32_t  captured_race_id     = -1;      // unknown — disable by default

    // ── Session F: live-world integration ─────────────────────────
    // When true, GameServer spins up a LiveWorld alongside the legacy
    // handshake/replay path.  LiveWorld owns the Session/World/Emit
    // layers end-to-end: every post-handshake packet is ALSO fed to
    // the OpcodeDispatcher, and every connected client appears in the
    // SessionRegistry.  The legacy replay loop still runs — it's the
    // source of byte-perfect captured bunches — but the new pipeline
    // is live and observable, ready to take over in Session G.
    bool        enable_live_world = false;
    // Replication-tick frequency for the LiveWorld broadcast manager.
    // Independent of simulation_hz per architectural correction 3.
    uint32_t    live_world_replication_hz = 20;

    // ── Session G: active byte-level emission ─────────────────────
    // When enable_live_world is true, Session G's UdpPacketEmitter
    // always PRODUCES complete UE5 bytes per emit.  `session_g_send`
    // controls whether those bytes actually hit the socket:
    //   false (default, safe):  LOG bytes + hex preview, drop them.
    //                            Client is unaffected; you can inspect
    //                            the output for structural correctness.
    //   true  (active):          sendto() the bytes alongside legacy
    //                            replay traffic.  Use with caution —
    //                            may collide with replay seq/ack until
    //                            Session H retires the replay path.
    bool        session_g_send = false;

    // When enable_live_world is true and a client finishes handshake,
    // spawn the player's PC/Pawn/PlayerState actors in LiveWorld's
    // ActorRegistry.  Default: on.  Turn off to keep LiveWorld in pure
    // Session F observer mode even with --enable-live-world.
    bool        session_g_spawn_actors = true;

    // (Session H.1 `allow_variable_name` was removed — patcher gone.)
    // (Phase II mutate_disable_pkt* fields were removed 2026-04-23 —
    //  ReplayMutator itself was never activated in the live path.)

    // ── Session H.4: live PC spawn via our emitter ─────────────────
    // When true, after the replay is loaded we OVERWRITE the PC ActorOpen
    // bunch bits in replay_data_->packets[22] with output from our own
    // ActorBuilder + PackageMapExporter (with spliced RepLayout tail from
    // the captured bunch itself).
    //
    // Our emitter produces bit-identical output to captured through the
    // full 4859-bit bunch, verified by test_pc_spawn_diff (100.0% match).
    // The splice pulls the 848-bit RepLayout tail directly from the
    // captured bunch so final bits stay byte-identical.
    //
    // Removed: live_pc_spawn / live_pawn_spawn.
    // Their attempt to re-emit single fragments of multi-packet
    // logical bunches was conceptually flawed.  Phase II replaces
    // them with spawn_player_controller_for_client() which builds
    // the FULL logical ActorOpen from scratch.
};

/// The server as main() drives it. Implemented by GameServer (game_server.h).
class GameServerControl {
public:
    virtual ~GameServerControl() = default;

    /// Dynamically enable relay mode (called by proxy when PlayReply is intercepted).
    virtual bool enable_relay(const std::string& target) = 0;

    /// The lobby is deleting `character_id`: returns the work to run once the
    /// deletion is stored (empty when the character has no citizen node).
    virtual std::function<void()> character_deleting(const std::string& character_id) = 0;

    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual bool is_relay_mode() const = 0;
};

/// Builds the real GameServer (defined in game_server.cpp).
std::unique_ptr<GameServerControl> make_game_server(GameServerConfig config);
