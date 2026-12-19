// Proof for aoc::net::ConnectionDrivers (#29): one NativeConnectSequencer
// thread per connected client, keyed by client_key, so a reconnecting or
// second client no longer stops another client's driver
// (src/net/connection/connection_drivers.h, connection_drivers.cpp).
//
// This links the real NativeConnectSequencer (net/connection/
// native_connect_sequencer.cpp), unmodified, so the timing below follows
// its actual cadence:
//   * AwaitNmtJoin sends a keepalive then sleeps 500 ms, in a loop, until
//     IGameServerHost::has_client_finished_map_load(client_key) is true
//     (native_connect_sequencer.cpp:158-188).
//   * SendBootstrap constructs a WorldBootstrapEmitter and calls emit_all()
//     once (immediately, no delay) before moving to Maintain
//     (native_connect_sequencer.cpp:198-232).
//   * Maintain sends a keepalive on every other 100 ms run() tick, i.e.
//     about every 200 ms (native_connect_sequencer.cpp:256-283).
// WorldBootstrapEmitter itself is stubbed below: its real .cpp
// (net/emitters/world_bootstrap_emitter.cpp:24) includes
// net/game_server/game_server.h, which this test does not link. The stub
// is the only definition of WorldBootstrapEmitter's two members in this
// binary and just records which client_key reached SendBootstrap.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "platform/win_sock_compat.h"
#include "net/connection/connection_drivers.h"
#include "net/connection/native_connect_sequencer.h"
#include "net/emitters/world_bootstrap_emitter.h"
#include "protocol/net_guid_allocator.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <netinet/in.h>
#endif

using namespace aoc;
using aoc::net::ConnectionDrivers;

namespace {

// Every client_key that reached SendBootstrap, in order. Filled by the
// WorldBootstrapEmitter stub below.
std::mutex g_emit_mu;
std::vector<std::string> g_emit_all_calls;

// Poll `pred` until it is true or `timeout` elapses; returns the last
// observed result. Used everywhere a background thread's progress -- not a
// fixed wall-clock duration -- is the real condition being waited on.
template <typename Pred>
bool poll_until(Pred pred, std::chrono::milliseconds timeout,
                 std::chrono::milliseconds interval = std::chrono::milliseconds(25)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (pred()) return true;
        if (std::chrono::steady_clock::now() >= deadline) return pred();
        std::this_thread::sleep_for(interval);
    }
}

/// Fake host, copied from test_npc_emitter.cpp's TestNpcHost and extended
/// with per-key keepalive counters. send_keepalive_for counts under
/// host_mu (public so check 3 can hold it from another thread to simulate
/// a host busy elsewhere) and can be told to fail for one key. It also
/// bumps a per-key "entered" counter, under a separate small mutex, BEFORE
/// taking host_mu -- check 3 uses that to know a caller is actually
/// attempting the call (and therefore blocked on host_mu), not merely
/// sleeping between attempts.
/// has_client_finished_map_load forwards to ConnectionDrivers::map_loaded,
/// exactly like GameServer::has_client_finished_map_load
/// (game_server_send.inl, has_client_finished_map_load) forwards to drivers_.map_loaded(client_key).
class TestDriverHost final : public net::IGameServerHost {
public:
    net::ConnectionDrivers* drivers = nullptr; // set once, right after construction

    int send_to_client(const uint8_t*, size_t, const sockaddr_in&) override { return 1; }
    const std::string& custom_name() const override { return name_; }

    bool send_keepalive_for(const std::string& client_key, const sockaddr_in&) override {
        {
            std::lock_guard<std::mutex> lk(entered_mu_);
            ++entered_counts_[client_key];
        }
        std::lock_guard<std::mutex> lk(host_mu);
        ++keepalive_counts_[client_key];
        ++total_keepalives_;
        return client_key != fail_keepalive_key_;
    }

    bool send_bunch_packet(const std::string&, const sockaddr_in&, const uint8_t*, size_t) override { return true; }
    bool has_client_finished_map_load(const std::string& client_key) const override {
        return drivers && drivers->map_loaded(client_key);
    }
    bool send_ch0_reliable_payload(const std::string&, const sockaddr_in&, const uint8_t*, size_t) override { return true; }
    protocol::PlayerNetGuidBlock allocate_player_block(const std::string&) override { return {}; }
    std::string current_character_customization_json(const std::string&) override { return {}; }
    std::string current_character_name(const std::string&) override { return {}; }
    bool emit_client_initialize_character(const std::string&, const sockaddr_in&) override { return true; }
    bool send_captured_packet(const std::string&, const sockaddr_in&, uint32_t) override { return true; }
    uint32_t loaded_replay_packet_count() const override { return 0; }
    bool send_client_restart_native(const std::string&, const sockaddr_in&, uint64_t, uint32_t, uint32_t) override { return true; }

    unsigned keepalive_count(const std::string& client_key) const {
        std::lock_guard<std::mutex> lk(host_mu);
        const auto it = keepalive_counts_.find(client_key);
        return it == keepalive_counts_.end() ? 0u : it->second;
    }
    uint64_t total_keepalive_calls() const {
        std::lock_guard<std::mutex> lk(host_mu);
        return total_keepalives_;
    }
    void set_fail_keepalive_key(const std::string& client_key) {
        std::lock_guard<std::mutex> lk(host_mu);
        fail_keepalive_key_ = client_key;
    }

    // How many times send_keepalive_for has been entered for `client_key`,
    // counted before the host_mu lock_guard above -- rises the moment a
    // caller attempts the call, even while it then blocks on host_mu.
    unsigned entered_count(const std::string& client_key) const {
        std::lock_guard<std::mutex> lk(entered_mu_);
        const auto it = entered_counts_.find(client_key);
        return it == entered_counts_.end() ? 0u : it->second;
    }

    // Public: check 3 locks this from a second thread to simulate a host
    // busy elsewhere -- it is the same lock send_keepalive_for takes above.
    mutable std::mutex host_mu;

private:
    std::string name_;
    std::unordered_map<std::string, unsigned> keepalive_counts_;
    uint64_t total_keepalives_ = 0;
    std::string fail_keepalive_key_;

    mutable std::mutex entered_mu_;
    std::unordered_map<std::string, unsigned> entered_counts_;
};

} // namespace

// The real WorldBootstrapEmitter (net/emitters/world_bootstrap_emitter.cpp)
// includes game_server.h, so this test does not link it -- these are the
// only definitions of these two members in this binary. dispatch_one is
// declared but never called by emit_all here, so it needs no definition.
namespace aoc { namespace net {

WorldBootstrapEmitter::WorldBootstrapEmitter(IGameServerHost& host, const std::string& client_key)
    : host_(host), client_key_(client_key) {}

bool WorldBootstrapEmitter::emit_all(const sockaddr_in&, const std::vector<PacketEmissionSpec>&,
                                      const StopCheck&) {
    std::lock_guard<std::mutex> lk(g_emit_mu);
    g_emit_all_calls.push_back(client_key_);
    return true;
}

bool WorldBootstrapEmitter::emit_due(const sockaddr_in&, const std::vector<PacketEmissionSpec>&, Cursor& cursor,
                                     std::chrono::steady_clock::time_point) {
    std::lock_guard<std::mutex> lk(g_emit_mu);
    g_emit_all_calls.push_back(client_key_);
    cursor.done = true;
    return true;
}

}} // namespace aoc::net

int main() {
    const std::string kA = "client-a";
    const std::string kB = "client-b";
    const std::string kC = "client-c";

    TestDriverHost host;
    ConnectionDrivers drivers(host);
    host.drivers = &drivers;

    sockaddr_in addr{};

    // ── Check 1 ──────────────────────────────────────────────────────────
    // A keeps ticking after B starts: each key's sequencer runs independently,
    // so starting B must not stop or join A's driver.
    auto retired_a1 = drivers.start(kA, addr);
    assert(retired_a1.empty());
    assert(poll_until([&] { return host.keepalive_count(kA) >= 1; }, std::chrono::milliseconds(3000)));

    auto retired_b1 = drivers.start(kB, addr);
    assert(retired_b1.empty());

    const unsigned baseline_a = host.keepalive_count(kA);
    if (!poll_until([&] { return host.keepalive_count(kA) >= baseline_a + 2; },
                     std::chrono::milliseconds(1500))) {
        std::cerr << "check1 FAILED: A's keepalive count did not rise by >= 2 within 1.5s "
                     "after B started (baseline=" << baseline_a
                  << ", now=" << host.keepalive_count(kA) << ")\n";
        assert(false);
    }
    std::cout << "check1: A kept ticking after B started -- independent per-key drivers\n";

    // ── Check 2 ──────────────────────────────────────────────────────────
    // mark_map_loaded is one-shot per key, map_loaded is per key, and only
    // the sequencer whose key was marked ever reaches SendBootstrap.
    assert(drivers.mark_map_loaded(kB) == true);
    assert(drivers.mark_map_loaded(kB) == false);
    assert(drivers.map_loaded(kA) == false);

    const auto b_reached_bootstrap = [&] {
        std::lock_guard<std::mutex> lk(g_emit_mu);
        return std::find(g_emit_all_calls.begin(), g_emit_all_calls.end(), kB) != g_emit_all_calls.end();
    };
    if (!poll_until(b_reached_bootstrap, std::chrono::milliseconds(3000))) {
        std::cerr << "check2 FAILED: emit_all never ran for B after mark_map_loaded(B)\n";
        assert(false);
    }
    {
        std::lock_guard<std::mutex> lk(g_emit_mu);
        const bool a_ran = std::find(g_emit_all_calls.begin(), g_emit_all_calls.end(), kA) != g_emit_all_calls.end();
        if (a_ran) {
            std::cerr << "check2 FAILED: emit_all ran for A, whose map-load flag was never set\n";
        }
        assert(!a_ran);
    }
    std::cout << "check2: mark_map_loaded is one-shot per key; only B's sequencer reached SendBootstrap\n";

    // ── Check 3 ──────────────────────────────────────────────────────────
    // start(A) again while host_mu is held elsewhere returns at once
    // (start() never calls into the host) and hands back the old A driver.
    // The join of that old driver happens only after we release host_mu
    // (locker.join() below) -- joining under a lock the retiring thread
    // needs is the #29 deadlock this class was built to avoid; the ctest
    // TIMEOUT on this binary is the backstop if that regresses.
    //
    // Old A spends most of AwaitNmtJoin's loop asleep (500 ms,
    // native_connect_sequencer.cpp:167), not inside the host call, so
    // merely holding host_mu doesn't reliably catch a join-under-mu_
    // regression -- A could just exit on running_ without ever touching
    // the host. So: wait for A's entered-count (bumped before host_mu is
    // taken) to rise past its value at lock time, proving A is currently
    // blocked trying to acquire host_mu, and only then time start(A). The
    // locker holds host_mu for 600 ms past that confirmation, long enough
    // for the timed start(A) call below to run entirely while it's held.
    std::atomic<bool> holding{false};
    std::atomic<bool> a_confirmed_blocked{false};
    std::thread locker([&] {
        std::lock_guard<std::mutex> lk(host.host_mu);
        holding.store(true, std::memory_order_release);
        const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!a_confirmed_blocked.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < wait_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
    });
    if (!poll_until([&] { return holding.load(std::memory_order_acquire); }, std::chrono::milliseconds(3000))) {
        std::cerr << "check3 FAILED: locker thread never acquired host_mu\n";
        assert(false);
    }

    const unsigned a_entered_at_lock = host.entered_count(kA);
    if (!poll_until([&] { return host.entered_count(kA) > a_entered_at_lock; },
                     std::chrono::milliseconds(3000))) {
        std::cerr << "check3 FAILED: A never attempted a keepalive while host_mu was "
                     "held elsewhere -- can't confirm it is blocked inside the host\n";
        assert(false);
    }
    a_confirmed_blocked.store(true, std::memory_order_release);

    const auto t0 = std::chrono::steady_clock::now();
    auto retired_a2 = drivers.start(kA, addr);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    if (elapsed_ms >= 300) {
        std::cerr << "check3 FAILED: start(A) took " << elapsed_ms
                  << "ms while host_mu was held elsewhere -- start() must never "
                     "block on a call into the host\n";
        assert(false);
    }
    if (retired_a2.size() != 1) {
        std::cerr << "check3 FAILED: expected exactly the superseded A driver back, got "
                  << retired_a2.size() << "\n";
        assert(false);
    }
    std::cout << "check3: start(A) returned in " << elapsed_ms
              << "ms while A was confirmed blocked on host_mu held elsewhere, and "
                 "handed back the old driver\n";

    locker.join(); // host_mu is free now -- safe to let the old A driver join.
    retired_a2.clear();

    // ── Check 4 ──────────────────────────────────────────────────────────
    // A key whose keepalive returns false ends itself (AwaitNmtJoin ->
    // Error, native_connect_sequencer.cpp:161-166); a later start() for any
    // key sweeps it into Retired (ConnectionDrivers::start).
    host.set_fail_keepalive_key(kC);
    auto retired_c0 = drivers.start(kC, addr);
    assert(retired_c0.empty());
    if (!poll_until([&] { return host.keepalive_count(kC) >= 1; }, std::chrono::milliseconds(3000))) {
        std::cerr << "check4 FAILED: C's sequencer never attempted its first keepalive\n";
        assert(false);
    }

    bool swept = false;
    const auto sweep_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (unsigned i = 0; !swept && std::chrono::steady_clock::now() < sweep_deadline; ++i) {
        // A fresh key each attempt: is_target never matches, so a non-empty
        // Retired here can only be C, swept for having reached Error.
        auto retired = drivers.start("throwaway-" + std::to_string(i), addr);
        if (!retired.empty()) swept = true;
        else std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!swept) {
        std::cerr << "check4 FAILED: C's driver, ended by a false keepalive, was never "
                     "swept up by a later start()\n";
        assert(false);
    }
    std::cout << "check4: C ended itself after a failed keepalive and a later start() "
                 "returned it in Retired\n";

    // ── Check 4b ─────────────────────────────────────────────────────────
    // retire() takes a reconnect's old driver, still in AwaitNmtJoin's
    // 500 ms sleep, without joining it; join_finished() never waits for it
    // and joins it once its thread has returned (the combat thread's path
    // when the inbound queue is on, net/connection/inbound_queue.h).
    const std::string kD = "10.0.0.4:7004";
    auto retired_d0 = drivers.start(kD, addr);
    if (!poll_until([&] { return host.keepalive_count(kD) >= 1; }, std::chrono::milliseconds(3000))) {
        std::cerr << "check4b FAILED: D's sequencer never attempted its first keepalive\n";
        assert(false);
    }
    auto retired_d1 = drivers.start(kD, addr);   // the reconnect: the first D, told to stop
    assert(retired_d1.size() == 1);
    drivers.retire(std::move(retired_d1));
    assert(drivers.retiring() == 1);
    const auto join_started = std::chrono::steady_clock::now();
    drivers.join_finished();
    const auto join_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - join_started).count();
    if (join_ms > 250) {
        std::cerr << "check4b FAILED: join_finished() waited " << join_ms << " ms for a driver still sleeping\n";
        assert(false);
    }
    if (!poll_until([&] { drivers.join_finished(); return drivers.retiring() == 0; }, std::chrono::milliseconds(3000))) {
        std::cerr << "check4b FAILED: the retired D was never joined once its thread ended\n";
        assert(false);
    }
    std::cout << "check4b: retire() + join_finished() let a reconnect's old driver go without waiting for it\n";

    // ── Check 5 ──────────────────────────────────────────────────────────
    // After stop(), every driver is joined -- no keepalive fires again.
    drivers.stop();
    const uint64_t snapshot = host.total_keepalive_calls();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const uint64_t after = host.total_keepalive_calls();
    if (after != snapshot) {
        std::cerr << "check5 FAILED: " << (after - snapshot)
                  << " keepalive(s) fired in the 600ms after stop()\n";
        assert(false);
    }
    std::cout << "check5: stop() joined every driver -- no counter moved in the following 600ms\n";

    // ── Check 6 ──────────────────────────────────────────────────────────
    // Ticked mode (the combat thread's, inbound queue on): no thread, so
    // nothing moves until tick_all(); each tick walks one step -- the
    // map-load keepalive, the bootstrap once the map is loaded, the 200 ms
    // heartbeat -- and a retired driver is joined at once.
    {
        ConnectionDrivers ticked(host);
        host.drivers = &ticked;
        ticked.set_ticked(true);
        const std::string kE = "10.0.0.5:7005";
        auto none = ticked.start(kE, addr);
        assert(none.empty());
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        assert(host.keepalive_count(kE) == 0);   // no thread of its own
        auto t = std::chrono::steady_clock::now();
        ticked.tick_all(t);
        assert(host.keepalive_count(kE) == 1);   // AwaitNmtJoin's keepalive
        ticked.tick_all(t + std::chrono::milliseconds(100));
        assert(host.keepalive_count(kE) == 1);   // the next is 500 ms later
        ticked.tick_all(t + std::chrono::milliseconds(600));
        assert(host.keepalive_count(kE) == 2);
        assert(ticked.mark_map_loaded(kE));
        ticked.tick_all(t + std::chrono::milliseconds(700));   // -> SendBootstrap
        ticked.tick_all(t + std::chrono::milliseconds(700));   // the walk, all due at once in the stub -> Maintain
        {
            std::lock_guard<std::mutex> lk(g_emit_mu);
            assert(std::count(g_emit_all_calls.begin(), g_emit_all_calls.end(), kE) == 1);
        }
        ticked.tick_all(t + std::chrono::milliseconds(700));   // the first heartbeat
        assert(host.keepalive_count(kE) == 3);
        ticked.tick_all(t + std::chrono::milliseconds(800));
        assert(host.keepalive_count(kE) == 3);                 // 200 ms between heartbeats
        ticked.tick_all(t + std::chrono::milliseconds(900));
        assert(host.keepalive_count(kE) == 4);
        // The phase is the connection's own: a heartbeat run late (here 50 ms) leaves the next where it was due, 200 ms
        // after the one before, so connections a slow pass once lumped together part again.
        ticked.tick_all(t + std::chrono::milliseconds(1150));
        assert(host.keepalive_count(kE) == 5);
        ticked.tick_all(t + std::chrono::milliseconds(1299));
        assert(host.keepalive_count(kE) == 5);
        ticked.tick_all(t + std::chrono::milliseconds(1300));
        assert(host.keepalive_count(kE) == 6);
        // A stall skips the heartbeats it missed rather than sending them in a burst, and keeps the phase.
        ticked.tick_all(t + std::chrono::milliseconds(2050));
        assert(host.keepalive_count(kE) == 7);
        ticked.tick_all(t + std::chrono::milliseconds(2050));
        assert(host.keepalive_count(kE) == 7);
        ticked.tick_all(t + std::chrono::milliseconds(2100));
        assert(host.keepalive_count(kE) == 8);
        auto old = ticked.start(kE, addr);   // a reconnect
        assert(old.size() == 1);
        ticked.retire(std::move(old));
        ticked.join_finished();
        assert(ticked.retiring() == 0);      // nothing to wait for without a thread
        // #1567: retire_key stops and removes a disconnected/restarting key without joining under lock.
        assert(ticked.mark_map_loaded(kE));
        ticked.retire_key(kE);
        assert(!ticked.map_loaded(kE));
        assert(ticked.retiring() == 1);
        const unsigned ka_before = host.keepalive_count(kE);
        ticked.tick_all(t + std::chrono::milliseconds(5000));
        assert(host.keepalive_count(kE) == ka_before);
        ticked.join_finished();
        assert(ticked.retiring() == 0);
        ticked.stop();
        host.drivers = &drivers;
    }
    std::cout << "check6: ticked drivers step only when ticked, paced as the thread was, and retire at once\n";

    // ── Check 7 ──────────────────────────────────────────────────────────
    // Fix #36 regression guard: before SendBootstrap opens PlayerController
    // (ch=3), the client has no open non-control channels (ch > 0), so its
    // first post-LoadMap packet is a keepalive/ACK carrying only the AoC
    // sentinel bit (bunch_bits == 1, no bunches). Gating mark_map_loaded on
    // bare saw_non_control_bunch_ (ch > 0) deadlocks every login for 120 s
    // while the client drops the loading screen under the world at 24 s.
    {
        // Behavioral checks for map_load_ready_packet (Fix #36):
        assert(aoc::net::map_load_ready_packet(/*bunch_bits=*/1, false, false, false));   // post-LoadMap sentinel ACK
        assert(!aoc::net::map_load_ready_packet(/*bunch_bits=*/120, true, false, false)); // ch=0 NMT or ch=0 repeat
        assert(aoc::net::map_load_ready_packet(/*bunch_bits=*/80, false, true, false));   // ch > 0 game bunch
        assert(aoc::net::map_load_ready_packet(/*bunch_bits=*/200, true, true, false));   // mixed ch=0 + ch > 0
        assert(!aoc::net::map_load_ready_packet(/*bunch_bits=*/1, false, false, true));   // client close
        assert(!aoc::net::map_load_ready_packet(/*bunch_bits=*/0, false, false, false));  // no bunch/sentinel bits

        auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
        if (root.empty()) root = ".";
        const auto read_text = [&](const char* rel) {
            std::ifstream in(root / rel, std::ios::binary);
            assert(in.good());
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        };
        const std::string receive = read_text("src/net/game_server/game_server_receive.cpp");
        const std::string inbound = read_text("src/net/game_server/game_server_inbound.cpp");
        assert(receive.find("cs.nmt_state >= 4 && saw_non_control_bunch_") == std::string::npos);
        assert(receive.find("aoc::net::map_load_ready_packet(") != std::string::npos);
        assert(receive.find("cs.nmt_state >= 4 && map_load_ready") != std::string::npos);
        const auto mark_control = inbound.find("if (ch_idx == 0) saw_control_bunch_ = true;");
        const auto repeat_drop = inbound.find("if (repeat) {");
        assert(mark_control != std::string::npos && repeat_drop != std::string::npos && mark_control < repeat_drop);
    }
    std::cout << "check7: map_loaded gate unblocks on post-LoadMap sentinel keepalive and rejects ch=0 NMT repeats\n";

    std::cout << "ConnectionDrivers: one sequencer per client key, independent lifetimes, "
                 "no lock held across a host call\n";
}
