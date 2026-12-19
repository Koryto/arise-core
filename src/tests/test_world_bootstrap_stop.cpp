// Proof that WorldBootstrapEmitter::emit_all honours a stop request
// (docs/open-defects.md, "A reconnect during the bootstrap ..."): a retired
// native driver must stop sending at once instead of walking the whole plan
// under a key that now belongs to the new session.
//
// Links the real walk (net/emitters/world_bootstrap_walk.cpp). dispatch_one
// is stubbed here because its real .cpp includes game_server.h; the stub
// records which row reached it, so "sent" below means "dispatched".
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "platform/win_sock_compat.h"
#include "net/connection/native_connect_sequencer.h"
#include "net/emitters/world_bootstrap_emitter.h"
#include "protocol/net_guid_allocator.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>


using namespace aoc;
using net::EmissionMode;
using net::PacketEmissionSpec;

namespace {

std::vector<uint32_t> g_dispatched;                       // replay_idx per row
std::function<void(uint32_t)> g_on_dispatch;              // runs inside dispatch_one

class WalkHost final : public net::IGameServerHost {
public:
    int completes = 0;

    int send_to_client(const uint8_t*, size_t, const sockaddr_in&) override { return 1; }
    const std::string& custom_name() const override { return name_; }
    bool send_keepalive_for(const std::string&, const sockaddr_in&) override { return true; }
    bool send_bunch_packet(const std::string&, const sockaddr_in&, const uint8_t*, size_t) override { return true; }
    bool has_client_finished_map_load(const std::string&) const override { return true; }
    bool send_ch0_reliable_payload(const std::string&, const sockaddr_in&, const uint8_t*, size_t) override { return true; }
    protocol::PlayerNetGuidBlock allocate_player_block(const std::string&) override { return {}; }
    std::string current_character_customization_json(const std::string&) override { return {}; }
    std::string current_character_name(const std::string&) override { return {}; }
    bool emit_client_initialize_character(const std::string&, const sockaddr_in&) override { return true; }
    bool send_captured_packet(const std::string&, const sockaddr_in&, uint32_t) override { return true; }
    uint32_t loaded_replay_packet_count() const override { return 0; }
    bool send_client_restart_native(const std::string&, const sockaddr_in&, uint64_t, uint32_t, uint32_t) override { return true; }
    void on_world_bootstrap_complete(const std::string&, const sockaddr_in&) override { ++completes; }

private:
    std::string name_;
};

std::vector<PacketEmissionSpec> make_plan(size_t rows, uint32_t delay_ms) {
    std::vector<PacketEmissionSpec> plan;
    for (size_t i = 0; i < rows; ++i)
        plan.push_back({static_cast<uint32_t>(i), EmissionMode::Splice, "row", delay_ms});
    return plan;
}

std::vector<uint32_t> indices(size_t n) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i < n; ++i) v.push_back(static_cast<uint32_t>(i));
    return v;
}

} // namespace

namespace aoc { namespace net {

bool WorldBootstrapEmitter::dispatch_one(const sockaddr_in&, const PacketEmissionSpec& spec,
                                          const StopCheck&) {
    g_dispatched.push_back(spec.replay_idx);
    if (g_on_dispatch) g_on_dispatch(spec.replay_idx);
    return true;
}

// The roster row's two halves live in world_bootstrap_emitter.cpp too (game_server.h); no plan here has a
// NativeNpcs row, so they are never reached.
bool WorldBootstrapEmitter::roster_begin(Cursor&) { return false; }
bool WorldBootstrapEmitter::roster_next(const sockaddr_in&, Cursor&, bool& done) { done = true; return true; }

}} // namespace aoc::net

int main() {
    sockaddr_in addr{};
    const auto plan = make_plan(10, 1);

    // Check 1: no predicate and a never-stop predicate walk the plan exactly
    // as before the change: every row once, in order, completion hook once.
    for (int variant = 0; variant < 2; ++variant) {
        WalkHost host;
        g_dispatched.clear();
        g_on_dispatch = nullptr;
        net::WorldBootstrapEmitter em(host, "k");
        const bool ok = variant == 0 ? em.emit_all(addr, plan)
                                     : em.emit_all(addr, plan, [] { return false; });
        assert(ok);
        assert(g_dispatched == indices(plan.size()));
        assert(host.completes == 1);
    }
    std::cout << "check1: empty and never-stop predicate send every row in order, completion once\n";

    // Check 2: a stop requested while row 3 is in flight sends no row after 3
    // and skips the completion hook (it would fire ClientRestart on the new
    // session).
    {
        WalkHost host;
        g_dispatched.clear();
        std::atomic<bool> stop{false};
        g_on_dispatch = [&](uint32_t idx) { if (idx == 3) stop = true; };
        net::WorldBootstrapEmitter em(host, "k");
        const bool ok = em.emit_all(addr, plan, [&] { return stop.load(); });
        assert(!ok);
        assert(g_dispatched == indices(4));
        assert(host.completes == 0);
    }
    std::cout << "check2: stop during row 3 -> rows 0..3 only, no completion hook\n";

    // Check 3: a stop requested before the first row sends nothing.
    {
        WalkHost host;
        g_dispatched.clear();
        g_on_dispatch = nullptr;
        net::WorldBootstrapEmitter em(host, "k");
        assert(!em.emit_all(addr, plan, [] { return true; }));
        assert(g_dispatched.empty());
        assert(host.completes == 0);
    }
    std::cout << "check3: stop before the first row sends nothing\n";

    // Check 4: a stop that arrives during a long pacing wait is honoured
    // within a pacing step, and the row being waited for is not sent.
    {
        WalkHost host;
        g_dispatched.clear();
        g_on_dispatch = nullptr;
        const auto slow = make_plan(3, 3000);
        std::atomic<bool> stop{false};
        std::thread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            stop = true;
        });
        net::WorldBootstrapEmitter em(host, "k");
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = em.emit_all(addr, slow, [&] { return stop.load(); });
        const auto took = std::chrono::steady_clock::now() - t0;
        stopper.join();
        assert(!ok);
        assert(g_dispatched.empty());
        assert(host.completes == 0);
        assert(took < std::chrono::milliseconds(1000));
    }
    std::cout << "check4: stop during a 3 s pacing wait returns in well under 1 s, row not sent\n";

    // Check 5: emit_due, the walk the combat thread drives, never sleeps: a
    // row goes once its delay has run out on the clock it is given, every
    // row already due goes in the same call, and the completion hook fires
    // once, at the end.
    {
        WalkHost host;
        g_dispatched.clear();
        g_on_dispatch = nullptr;
        std::vector<PacketEmissionSpec> paced{{0, EmissionMode::Splice, "a", 0},
                                              {1, EmissionMode::Splice, "b", 50},
                                              {2, EmissionMode::Splice, "c", 0},
                                              {3, EmissionMode::Splice, "d", 100}};
        net::WorldBootstrapEmitter em(host, "k");
        net::WorldBootstrapEmitter::Cursor cursor;
        const auto t = std::chrono::steady_clock::now();
        const auto wall = std::chrono::steady_clock::now();
        assert(!em.emit_due(addr, paced, cursor, t));                      // row 0 now, row 1 waits 50 ms
        assert(g_dispatched == indices(1));
        assert(!em.emit_due(addr, paced, cursor, t + std::chrono::milliseconds(49)));
        assert(g_dispatched == indices(1));
        assert(!em.emit_due(addr, paced, cursor, t + std::chrono::milliseconds(50)));   // rows 1 and 2; row 3 waits
        assert(g_dispatched == indices(3));
        assert(host.completes == 0);
        assert(!em.emit_due(addr, paced, cursor, t + std::chrono::milliseconds(149)));
        assert(em.emit_due(addr, paced, cursor, t + std::chrono::milliseconds(150)));
        assert(g_dispatched == indices(4));
        assert(host.completes == 1);
        assert(em.emit_due(addr, paced, cursor, t + std::chrono::seconds(9)));   // done stays done
        assert(host.completes == 1 && g_dispatched.size() == 4);
        assert(std::chrono::steady_clock::now() - wall < std::chrono::seconds(1));   // nothing slept
    }
    std::cout << "check5: emit_due sends what is due by the given clock, paced as emit_all, without sleeping\n";

    std::cout << "test_world_bootstrap_stop: all checks passed\n";
    return 0;
}
