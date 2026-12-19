// ============================================================================
//  net/connection/connection_drivers.h
//
//  One NativeConnectSequencer per connected client, keyed by client_key, plus
//  each client's own map-loaded flag (native_connect_sequencer.h:179-189).
//  A reconnecting client B does not touch A's driver: each key's sequencer
//  runs, ticks and is retired independently of every other key.
//
//  Lock order: client_mu_ (GameServer) is always taken before mu_ (this
//  class), never the reverse. mu_ is never held across a join or a call into
//  IGameServerHost -- start()/stop() move the driver(s) to retire out of the
//  map while mu_ is held, then let them go out of scope (and join) only
//  after it is released. Callers must do the same: keep the Retired this
//  class hands back alive until any lock they're holding is released.
//
//  LAYER: net / connect-orchestration
// ============================================================================
#pragma once

#include "net/connection/driver_wake_schedule.h"
#include "net/connection/native_connect_sequencer.h"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct sockaddr_in;

namespace aoc { namespace net {

/// Whether a post-NMT client datagram signals that LoadMap() has finished and
/// SendBootstrap can open PlayerController (Fix #36). Before SendBootstrap
/// opens ch=3, the client has no open non-control channels (ch > 0), so its
/// first post-LoadMap packet is a keepalive/ACK carrying only the AoC sentinel
/// bit (bunch_bits == 1, no bunches). Packets carrying only ch=0 control
/// bunches (including reliable NMT retransmits dropped as repeats) or a client
/// close must not unblock bootstrap.
constexpr bool map_load_ready_packet(size_t bunch_bits, bool saw_control_bunch,
                                     bool saw_non_control_bunch,
                                     bool packet_closed = false) noexcept {
    return !packet_closed && bunch_bits > 0 && (saw_non_control_bunch || !saw_control_bunch);
}

class ConnectionDrivers {
public:
    /// Sequencers pulled out of the map, still running until this is
    /// destroyed -- each NativeConnectSequencer's destructor stops and joins
    /// it. Declare the variable that receives this BEFORE any lock scope so
    /// the join happens after that lock is released, not under it.
    using Retired = std::vector<std::unique_ptr<NativeConnectSequencer>>;

    /// `host` is passed straight through to each NativeConnectSequencer it
    /// starts.
    explicit ConnectionDrivers(IGameServerHost& host) : host_(host) {}

    ~ConnectionDrivers() { stop(); }

    /// Start a new sequencer for `client_key`. Under mu_, retires that key's
    /// existing driver (if any, told to stop but not joined) plus every other
    /// key whose sequencer has reached Done or Error, then starts the new one
    /// and clears its map-loaded flag. The caller owns the returned drivers
    /// and must let them outlive any lock it holds -- see Retired above.
    [[nodiscard]] Retired start(const std::string& client_key, const sockaddr_in& client_addr);

    /// True the first time it is called for this key after start(); false
    /// on every call after that, and false for a key with no driver.
    bool mark_map_loaded(const std::string& client_key);

    /// Read-only view of the same flag.
    bool map_loaded(const std::string& client_key) const;

    /// Takes drivers `start` retired, already told to stop, to be joined
    /// later instead of by the caller: for the combat thread, which handles
    /// the datagrams when the inbound queue is on (net/connection/
    /// inbound_queue.h) and must not wait the up to 500 ms a retired
    /// sequencer can still sleep before it sees the stop.
    void retire(Retired retired);

    /// Stops and removes `client_key`'s driver into the retiring queue without
    /// joining under lock, so a disconnected or restarted connection's old
    /// sequencer cannot keep ticking into a fresh handshake on the same key.
    void retire_key(const std::string& client_key);

    /// Joins the retired drivers whose thread has already ended, so it never
    /// waits; the rest wait for a later call or for stop().
    void join_finished();

    /// Retired drivers not joined yet.
    size_t retiring() const;

    /// Ticked mode, fixed before the first start(): sequencers get no thread
    /// (NativeConnectSequencer::start_ticked) and the owner drives them with
    /// tick_all. For the combat thread when the inbound queue is on; only
    /// that thread may then call start(), tick_all() and join_finished().
    void set_ticked(bool ticked) { ticked_ = ticked; }
    bool ticked() const { return ticked_; }

    /// One step of every driver at `now` (ticked mode). mu_ is held only to
    /// list them, never across a tick: a tick calls into the host, which
    /// takes client_mu_ (lock order: client_mu_ before mu_). A tick that
    /// throws is logged and the rest still run.
    void tick_all(std::chrono::steady_clock::time_point now);

    /// Stop and join every driver, the retired ones included. Safe to call
    /// more than once. Moves the drivers out under mu_ and joins after
    /// unlocking.
    void stop();

private:
    struct Driver {
        std::unique_ptr<NativeConnectSequencer> sequencer;
        bool map_loaded = false;
    };

    IGameServerHost& host_;
    mutable std::mutex mu_;
    std::unordered_map<std::string, Driver> drivers_;
    DriverWakeSchedule wake_schedule_;                   // earliest-due index for ticked mode
    Retired retiring_;   // handed over by retire(), joined by join_finished() or stop()
    std::vector<std::string> due_keys_scratch_;          // reused by tick_all on the combat thread
    std::vector<std::pair<std::string, NativeConnectSequencer*>> tick_scratch_;  // reused by tick_all on the combat thread
    bool ticked_ = false;
};

}} // namespace aoc::net
