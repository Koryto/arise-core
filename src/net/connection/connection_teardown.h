#pragma once
// A connection that has gone away, and what is taken down with it
// (docs/open-defects.md, "A client that goes away keeps its state").
//
// Two connections were live at once for twenty minutes, one from before a
// client restart and one after it, and every NPC health update went out
// twice on two reliable sequence ranges. Three things let that happen, and
// this file is the answer to two of them:
//
//   * The idle check only ran when `recvfrom` came back empty for 100 ms.
//     In the protocol observations (399 of them in `pcaps/*.zip`, 128 786 client
//     packets, scanned 2026-09-22) the median gap between two client packets
//     is 25 to 33 ms and only 0.16 % of the gaps reach 100 ms, so one client
//     playing starved the check for every other connection -- one capture
//     ("aoc action fishing catch fish") went 151 s without a single such gap.
//     `GameServer::run_loop` now runs it on a clock of its own.
//   * A connection that timed out kept its whole record; only its phase was
//     set back, and `ClientTable::erase` had no caller. It is now forgotten
//     the way a restart forgets it, and then erased (`forget_connection`).
//   * An in-world connection was given 1800 s (`idle_limit` says why that is
//     60 s now).
//
// A fourth thing, not from that incident: a client that sends its own close
// on ch 0 (`aoc::net::closes_connection`) used to be logged as a malformed
// bunch and then wait out whatever `idle_limit` gave its phase anyway --
// `try_parse_bunch` read the close and dropped it (game_server_inbound.inl),
// and the packet still refreshed `last_activity`. `ClientState::closed_by_client`
// and `idle_expired`'s first check are the fix: the record goes with the
// reaper's next pass, about a second later, instead of the idle limit
// (docs/open-defects.md, "The client's own close").
//
// What is taken down here that used to be left for later: the pawn's GUID
// block. `character_actor(key)`'s base goes with the record, through
// `NetGuidAllocator::release_player_block`, whenever `erase` is true -- a
// reap or the client's own close, never a same-port restart. Why the slot
// itself is never given to a second object, and why that's fine, is
// `protocol/net_guid_allocator.h`'s to say -- not repeated here. A thread
// racing the reaper for the same key can still mint a fresh block for it
// after this returns; nothing is sent on it, since a send for an erased key
// fails (`game_server_send.inl`).
//
// What is *not* taken down here, on purpose: the single process-wide
// sequencer and replay thread (they look the connection up again on every
// send and leave by themselves when it is gone), and everything kept by
// character id rather than by connection -- the granted abilities, the
// action bars, the lingering zones a character left behind, which burn out
// on their own clock.
//
// No Postgres and no sockets in here, so that `test_connection_teardown` can
// run the rules with a table, a `WorldState` and a hate map of its own. The
// position write and LiveWorld's goodbye are the caller's, after it has let
// go of `client_mu_`.
#include "net/character/character_effect_world.h"
#include "net/character/character_position.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_queue.h"
#include "net/world_state/world_state.h"
#include "protocol/net_guid_allocator.h"
#include "world/npc_aggro.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// Whether a bunch with these flags is the client's own close of the
/// connection: a control bunch, closing, on channel 0 -- the shape read by
/// `try_parse_bunch` (game_server_inbound.inl) for every one of the 20
/// client closes seen so far, 16 alone and 4 right after an NMT_CloseReason
/// bunch on the same channel (docs/open-defects.md, "The client's own
/// close"). `is_control`/`is_close`/`channel` reach `packet_parser.cpp`'s
/// `ParsedBunch` through the same `ue5::read_bits`/`read_serialize_int`/
/// `read_sip` calls `try_parse_bunch` makes, in the same order, so a
/// bit-level test against those three fields is a test of the live parser's
/// header, not a restatement of it. `ParsedBunch::bunch_data_bits` used to
/// be the one field read differently -- `MAX_PKT_BITS` was a plain `1024*8`
/// (a power of two, hence always 13 bits) where `try_parse_bunch` reads the
/// live connection's `kBunchDataBitsMax` (8224, not a power of two, hence 14
/// bits under 32 data bits -- ue5_primitives.h:170-183); they happened to
/// agree on the *value* for every close bunch (0, whatever the width), which
/// is why the fix above was still correct even then. `MAX_PKT_BITS` is
/// `kBunchDataBitsMax` now (packet_parser.h), so the two readers agree on
/// the width too; `test_connection_teardown` pins that agreement with
/// `ue5::read_bunch_data_bits` directly rather than assuming it.
inline bool closes_connection(bool ctrl, bool close, uint32_t channel) {
    return ctrl && close && channel == 0;
}

/// Advance a client packet ordering reference. A client packet's 14-bit
/// sequence `seq` is newer than the last one `last_seq` saw -- true with
/// nothing seen yet, true for any forward step up to half the sequence
/// space (`(seq - last) & SEQ_MASK < 8192`), false for a reordered or
/// duplicate packet -- and when it is, `last_seq` moves to `seq`.
///
/// `game_server_receive.inl` calls this for its ordering reference
/// (`ClientState::position_last_seq`) on every client packet, not only ones
/// that carry and save a pawn-channel move. A ridden mount's moves never
/// reach `position_moves` -- `game_server_inbound.inl` only pushes ch=19
/// pawn-channel moves there, and the client sends only on the mount's
/// channel while riding (docs/mounts.md:354-356) -- so keying the advance to
/// a saved move left the reference stale for the whole ride: up to 8192
/// packets, several minutes at the retail send rate (connection_teardown.h's
/// own `idle_limit` doc, 30-34 pps measured from the retail mount pcaps).
/// Every move after the dismount then landed in the `[8192,16383)`
/// "reordered" half of the window and was silently dropped, along with
/// the move's position, until the sequence wrapped.
///
/// Pulled out from the receive path itself so a mount ride -- many packets
/// in a row that carry no pawn-channel move at all -- can be driven against
/// the real reference update instead of a re-implementation of it. Returns
/// whether the packet was in order, the same value the caller still needs
/// afterward to gate the pawn-move save block.
bool advance_position_reference(std::optional<uint16_t>& last_seq, uint16_t seq);

/// How long a connection may go without sending us anything before it is
/// taken to be gone. The first rule that fits wins -- ahead of all of them,
/// `idle_expired` reaps a connection that has told us with its own close
/// (`ClientState::closed_by_client`) whatever this function would have said.
///
/// * **Not yet through the handshake: 30 s.** An Initial that never comes
///   back with a Response was never reaped at all -- the old check skipped
///   everything before `HANDSHAKE_COMPLETE` -- so every stray or forged
///   Initial held a record for the life of the process. The Response
///   follows the Challenge within milliseconds.
/// * **Moving, with a node layout not yet acknowledged: 300 s**
///   (`ClientState::node_layout_unacknowledged`). The client takes a
///   layout's assets in the frame that receives it and sends nothing until
///   it comes out of that frame: 70 to 76 s in the four cases of
///   docs/node-layout-wire.md, "World load settle". A layout opens only
///   after the first move (`NodeLayoutReplicators::world_load_settled`), so
///   such a client meets this rule or the next. Under the next one's 60 s,
///   case D (a first login, 2026-10-13) was reaped 10 s before it came out
///   of its frame, read what had queued meanwhile and went on; every packet
///   it sent after that found no connection. 300 s is what the loading
///   phases below allow. What it costs: a client that dies with a layout
///   unacknowledged -- an open, or the Dormancy close the next layout tick
///   sends behind it -- is held 300 s, not 60 s.
/// * **In the world and moving: 60 s.** `position_current` is set by the
///   first move the client sends, so a connection that has one has its game
///   thread running -- not always past its loading screen: case D's first
///   move came 78 s before its loading screen closed. The retail client then
///   never goes quiet for long: the largest gap between two of its packets
///   in any in-world capture is 1.92 s (`aoc_tank_dying_20260203_172417`),
///   and a revive sent back to the home point, a teleport and the case most
///   likely to stall it, left 1.36 s ("aoc character EmberSpring Revive
///   Home"). 60 s is thirty times the larger of the two, and it is what the
///   client allows us in return: it dropped its own connection after 60 s
///   of silence when a spawn deadlocked the server (docs/mounts.md). This
///   is this server's reading, not a number read out of the game's server,
///   which is not ours to see. What it costs: a client stopped on purpose
///   for longer than a minute (the 100 s SIGSTOP of docs/wire-format.md
///   section 18) is reaped now and has to log in again.
/// * **Loading, while the bootstrap or a replay drives it: 300 s,** as
///   before. The game sits on a loading screen and sends nothing for two
///   to three minutes on that path.
/// * **The pawn is out but the client has not moved yet: 300 s.** This was
///   1800 s, set on 2026-06-12 (bba02ec) when the client hung for minutes on
///   "final touches" waiting for a possession this server could not yet
///   give it. Possession works now; what the client does today after the
///   ClientRestart is load the world for about ten seconds without sending
///   a packet (docs/wire-format.md section 18, measured 2026-09-16). 300 s
///   is what the other loading phases already allow, thirty times the
///   measured load.
/// * **Welcome sent, waiting for the client to finish loading the map:
///   120 s,** as before (Verra_World_Master takes 60 to 90 s).
/// * **Anything else: 30 s.**
///
/// `replay_active` is the server's one flag for a replay thread running;
/// it is process-wide, which is why a connection that has moved is asked
/// about first: a second player walking about is not loading because a
/// first one is.
std::chrono::seconds idle_limit(const ClientState& cs, bool replay_active);

/// Whether a connection last heard from at `cs.last_activity` has been
/// silent past its limit at `now` -- or has already told us it is done.
/// `closed_by_client` is asked first and unconditionally: a trailing
/// ack-only packet after the close still refreshes `last_activity`
/// (capture-20260923-094513.jsonl:1290), and without this the record would
/// sit until whatever `idle_limit` gives its phase instead of going with
/// the reaper's next pass.
inline bool idle_expired(const ClientState& cs, bool replay_active,
                         std::chrono::steady_clock::time_point now) {
    // A test bot (net/test_player.h) sends nothing, ever -- `last_activity`
    // is whatever it was set to at login and never refreshed -- so every
    // rule above would take it after its phase's `idle_limit`. It leaves the
    // same way every other login ends, through `!bot logout`, never through
    // the reaper.
    if (cs.bot) return false;
    if (cs.gm_disconnect_requested) return true;
    if (cs.logout_linger.lingering(now)) return false;
    if (cs.closed_by_client) return true;
    if (cs.gm_idle_exempt) return false;
    return now - cs.last_activity > idle_limit(cs, replay_active);
}

/// The connections that have gone quiet, collected before any of them is
/// taken down: erasing from `clients_` inside the range-for that walks it
/// would pull the loop's own iterator out from under it.
std::vector<std::string> expired_connections(const ClientTable& clients, bool replay_active,
                                                    std::chrono::steady_clock::time_point now);

/// Minimum receive-loop gap treated as a server stall rather than normal tick jitter.
inline constexpr std::chrono::seconds kStallCreditThreshold{5};

/// Credit a receive-loop stall (`stall >= kStallCreditThreshold`) onto every active connection's
/// `last_activity` (clamped at `now`) so a temporary server or DB freeze does not falsely idle-reap
/// online players and forcibly drop their carried or mule crates (#2031). Connections that already
/// sent a client close or GM disconnect still reap normally. Returns the number of connections credited.
size_t credit_stall_activity(ClientTable& clients, std::chrono::steady_clock::duration stall,
                             std::chrono::steady_clock::time_point now);

/// What the caller still has to do once `client_mu_` is released.
struct Departure {
    std::string key;
    /// The character this connection still had in the world, if any. Empty
    /// when it had none, or when a newer connection had already taken it
    /// over -- a relog through character select comes back on a new port,
    /// and `WorldState::login` hands the character to the new key.
    std::string character_id;
    /// Whether there was a record under the key at all.
    bool had_record = false;
};

/// One connection forgotten, in the order a restart already took it down
/// (steps 2 to 4 are what `on_connection_restarting` did before this file
/// existed), with the record erased at the end. Called with `client_mu_`
/// held and never from inside a loop over `clients`: the receive thread
/// (a real disconnect, the idle reaper) and, since a `TestPlayer` bot's own
/// `!bot logout` can reach it (net/test_player.h, `GameServer::
/// forget_connection_locked`), the combat thread too -- but only from
/// `combat_loop`'s `dev_->tick(...)` call, which runs before that same
/// pass opens its own `for (auto& [key, cs] : clients_)` (and before
/// `TickBatchScope` opens a batch per connection), so an erasure there
/// still never happens mid-iteration.
///
///  1. What the position write needs is copied off the record first,
///     because step 5 frees it.
///  2. The character comes off the effect world -- only when this connection
///     still owns it. Unbinding by character id after a relog would take the
///     *new* session's pawn out of every effect in flight.
///  3. `WorldState::logout(key)` drops the character, again only if this key
///     still holds it (test_character_state pins that a late logout of an
///     old key leaves the new session alone).
///  4. Off every hate map, and any swing in flight at it dropped -- what the
///     game's `RemoveCharacterFromHateMap` is for.
///  5. With `erase`, the record goes: sequence numbers, the reliable resend
///     record, pending hits and deaths, the population views and channels,
///     the zones it was shown -- and then the pawn's GUID block, so its slot
///     is never handed to a second object. The client is gone, so there is
///     nobody to send a channel close to.
///
/// The GM spawn and zone actor queues are the caller's, after this returns
/// and under their own locks, which rank below `client_mu_`
/// (`GameServer::forget_connection_locked`).
///
/// A restart on the same `ip:port` calls this with `erase` false: the
/// handshake still holds the record it has just opened
/// (`HandshakeService::handle_response`), and erasing it would leave that
/// reference dangling -- and its GUID block too, for the same reason:
/// `guids.release_player_block` is only reached with `erase` true.
Departure forget_connection(ClientTable& clients, world_state::WorldState& characters,
                                   CharacterEffectWorld& effects, world::NpcAggro& aggro,
                                   protocol::NetGuidAllocator& guids,
                                   const std::string& key, bool erase);

}  // namespace aoc::net
