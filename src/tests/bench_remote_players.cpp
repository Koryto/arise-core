// Cost of RemotePlayers' movement pass (src/features/players/net/remote_players.cpp), by hand -- NOT a test: it is
// not in AOC_TEST_TARGETS, ctest never runs it, and its target is EXCLUDE_FROM_ALL. docs/remote-players.md
// "Movement cost" holds the numbers it printed.
//
//   nice -n 19 cmake --build build --target bench_remote_players --parallel 2
//   nice -n 19 dist/Release/bench_remote_players     (about four minutes: 10 rows of 1000 passes; us/pass = mean, best = the best of ten chunks of 100)
//
// N players stand on a ring (r = 3 km, inside the open radius) and each is the viewer of the other N-1, so a pass
// that moves everyone is N x (N-1) updates; with G groups there are G rings 1 km apart and a player sees its own
// ring only (N x (N/G - 1) updates). Every pass the ring turns by 5 cm of arc, so every subject moves a
// little; the clock advances kStepMs (the 64 ms movement period) per pass. Opens are finished first (structure
// passes), then `kPasses` movement passes are timed with steady_clock. What is timed is RemotePlayers::tick only
// (and, in the `builder` rows, the TickBatchScope around it and its flush), not the bench's own repositioning.
//
// Two sinks: `count` adds up the bits of every update and stops there (the component's own cost); `builder` also
// does what GameServer::send_unreliable_block does -- CharacterReplicationCodec::unreliable_bunch, then
// ClientState::active_batch->append -- through a real TickBatchScope with a counting sender, so the bit copy and
// the chSeq scan of OutgoingPacketBuilder are in the number.
#include "features/players/net/remote_players.h"
#include "net/connection/client_state.h"
#include "net/connection/outgoing_packet.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/character_replication_codec.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using ::ClientState;
using ::ClientTable;
using aoc::net::IRemotePlayerSink;
using aoc::net::NpcEmitter;
using aoc::net::RemotePlayers;
namespace emit = aoc::protocol::emit;

namespace {

constexpr double kRadius = 10000.0;       // the open radius
constexpr double kRingCm = 3000.0;        // where the players stand
constexpr double kStepCm = 5.0;           // arc moved per pass
constexpr auto kStepMs = std::chrono::milliseconds(64);   // RemotePlayers::kMovementPeriod
constexpr double kPi = 3.14159265358979323846;
constexpr int kPasses = 1000, kChunks = 10;
constexpr int kWarmup = 5;

struct Sink final : IRemotePlayerSink {
    std::map<std::string, aoc::world::CharacterSnapshot> states;
    std::map<std::string, uint64_t> blocks;
    uint64_t next_base = 0x3000000;
    bool real_builder = false;
    uint64_t updates = 0, bits = 0, packets = 0;

    uint32_t acquire_channel(ClientState& cs, uint64_t actor) override { return cs.population_channels.acquire(actor); }
    uint32_t open_sequence(ClientState&, uint32_t) override { return 1; }
    bool deliver(ClientState&, const std::string&, uint32_t, aoc::net::PopulationDelivery& view) override {
        return view.deliver([](const emit::BunchWriter&) { return true; });
    }
    size_t reclaim_channels(ClientState& cs) override { return cs.population_channels.reclaim(cs.reliable_resend); }
    bool close_and_release(ClientState& cs, const std::string&, uint32_t, uint64_t actor, uint32_t) override {
        cs.population_channels.release(actor);
        return true;
    }
    aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override {
        auto& base = blocks[key];
        if (!base) { base = next_base; next_base += 256; }
        aoc::protocol::PlayerNetGuidBlock block;
        block.base = base;
        return block;
    }
    std::optional<aoc::world::CharacterSnapshot> snapshot(const std::string& key) override {
        const auto at = states.find(key);
        if (at == states.end()) return std::nullopt;
        return at->second;
    }
    bool send_unreliable(ClientState& cs, const std::string&, uint32_t channel, const emit::BunchWriter& body) override {
        ++updates;
        bits += body.bit_pos();
        if (real_builder && cs.active_batch) {
            // GameServer::send_unreliable_block (game_server.h) through send_bunch_packet_locked's batched branch.
            static emit::BunchWriter bunch;   // its scratch writer, `thread_local` there
            emit::CharacterReplicationCodec::unreliable_bunch(bunch, channel, body);
            cs.active_batch->append(bunch.data(), bunch.bit_pos(), /*track_chseq=*/false);   // read_back=false: unreliable
        }
        return true;
    }
    double world_seconds() override { return 1000.0; }
    bool send_export(ClientState&, const std::string&, uint32_t, const emit::BunchWriter&) override { return true; }
    std::optional<double> ground(double, double) override { return std::nullopt; }
    bool send_reliable(ClientState&, const std::string&, uint32_t, const emit::BunchWriter&) override { return true; }
    emit::ObjectReference montage(ClientState&, const std::string&, const std::string&, int32_t) override { return {}; }
    bool observes(const ClientState&, uint64_t) override { return false; }
};

// An FGuid string (CharacterGuidCodec::parse): 32 hex digits, not all zero. Any n.
std::string guid_of(int n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", static_cast<unsigned>(n) + 1u);
    return text;
}

struct Run {
    double us_per_pass = 0, best_us_per_pass = 0, bunches_per_pass = 0, bits_per_pass = 0, packets_per_pass = 0;
};

Run run(int players, int groups, bool floor_set, bool real_builder) {
    Sink sink;
    sink.real_builder = real_builder;
    RemotePlayers remote(sink);
    // Kal Torhum's interim floor circle (r 10 km): every player on the ring stands on it.
    aoc::players::LandscapeFloor floor;
    aoc::world::CityNodeRecord kal;
    kal.guid = aoc::players::LandscapeFloor::kKalTorhumGuid;
    kal.location = {-1271772.0, -462821.0, 5066.0};
    kal.radius = 10000.0;
    floor.add_interim_node(kal);
    if (floor_set) remote.set_floor(&floor);

    ClientTable clients;
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    std::vector<ClientState*> all;
    for (int n = 0; n < players; ++n) {
        const std::string key = "p" + std::to_string(n);
        auto& cs = clients.open(key);
        cs.phase = ClientState::CONNECTED;
        cs.world_bootstrap_complete = true;
        cs.char_id = guid_of(n);
        cs.last_activity = now;
        cs.facing_deg = 90;
        aoc::world::CharacterSnapshot state;
        state.identity.id = cs.char_id;
        state.identity.world_id = "w";
        state.identity.name = "P" + std::to_string(n);
        state.identity.class_name = "Fighter";
        state.identity.level = 10;
        state.health = {900.f, 1000.f};
        state.appearance = {{0x24502fcc58c5ce35ULL, 0x5429e8a1ffe70269ULL, 0, 6}};
        sink.states[key] = state;
        all.push_back(&cs);
    }
    int pass = 0;
    const auto place = [&] {
        for (int n = 0; n < players; ++n) {
            // `groups` rings 1 km apart (far beyond the close radius): a player sees only its own ring.
            const int group = n % groups, in_group = n / groups, size = players / groups;
            const double angle = 2.0 * kPi * in_group / size + pass * kStepCm / kRingCm;
            all[n]->position_current = aoc::net::CharacterPosition{
                kal.location[0] + kRingCm * std::cos(angle) + group * 100000.0,
                kal.location[1] + kRingCm * std::sin(angle), kal.location[2]};
            {
                // The owner's move of this pass: one per player per pass, as a client sends about every 64-78 ms.
                aoc::wire::PackedCharacterMove move;
                const float stamp = static_cast<float>(1000.0 + pass * 0.0625);
                std::memcpy(&move.timestamp_bits, &stamp, sizeof(stamp));
                move.location = *all[n]->position_current;
                move.input = 1;
                move.acceleration = {8192.0, 0, 0};
                move.movement_mode = 1;
                all[n]->moves.take(move);
            }
        }
    };
    const auto step = [&](int structure_ms, bool timed, std::chrono::nanoseconds& spent) {
        ++pass;
        now += kStepMs;
        place();
        const auto begin = std::chrono::steady_clock::now();
        {
            std::optional<aoc::net::TickBatchScope> scope;
            if (real_builder) scope.emplace(clients, true, [&](const ClientState&, const uint8_t*, size_t) { ++sink.packets; return 1; });
            remote.tick(clients, now, kRadius, /*opens_per_tick=*/players, structure_ms);
        }
        if (timed) spent += std::chrono::steady_clock::now() - begin;
        for (auto* cs : all) cs->out_ack_seq = cs->out_seq;   // nobody falls behind: the traffic window stays open
    };
    std::chrono::nanoseconds ignored{};
    // Structure passes until every pair is open (structure_ms 0: due every tick), then one that moves the next one a
    // long way off, then a few movement-only passes so every subject has a sample and nothing is owed.
    for (int i = 0; i < 4; ++i) step(0, false, ignored);
    step(3600000, false, ignored);
    for (int i = 0; i < kWarmup; ++i) step(3600000, false, ignored);
    size_t open = 0;
    for (auto* cs : all)
        for (const auto& [actor, view] : cs->remote_player_views) open += view.opened;
    const size_t want_open = static_cast<size_t>(players) * (players / groups - 1);
    if (open != want_open) {
        std::fprintf(stderr, "bench: only %zu of %zu views are open\n", open, want_open);
        std::abort();
    }

    sink.updates = sink.bits = sink.packets = 0;
    // kPasses passes in kChunks chunks: the mean, and the best chunk (a player is running a game on this machine, so
    // the mean carries its bursts; the best chunk is the cost with the least of them).
    std::chrono::nanoseconds spent{}, best{std::chrono::nanoseconds::max()};
    for (int chunk = 0; chunk < kChunks; ++chunk) {
        std::chrono::nanoseconds in_chunk{};
        for (int i = 0; i < kPasses / kChunks; ++i) step(3600000, true, in_chunk);
        spent += in_chunk;
        best = std::min(best, in_chunk);
    }
    Run result;
    result.us_per_pass = std::chrono::duration<double, std::micro>(spent).count() / kPasses;
    result.best_us_per_pass = std::chrono::duration<double, std::micro>(best).count() / (kPasses / kChunks);
    result.bunches_per_pass = static_cast<double>(sink.updates) / kPasses;
    result.bits_per_pass = static_cast<double>(sink.bits) / kPasses;
    result.packets_per_pass = static_cast<double>(sink.packets) / kPasses;
    return result;
}

}  // namespace

int main() {
    spdlog::set_level(spdlog::level::warn);   // the opens log a line each
    std::printf("%-8s %-7s %-6s %-8s %10s %10s %14s %14s %13s\n", "players", "groups", "floor", "sink", "us/pass", "best",
                "bunches/pass", "bits/pass", "packets/pass");
    struct Row { int players, groups; bool floor_set; };
    // One crowd of 50 or 200, floor or none; and 200 players in 10 crowds of 20 that do not see each other.
    // Every player is told from a move per pass (the owner's own moves, ClientState::moves). The rows of docs/remote-players.md
    // "Movement cost" up to ec325750 were measured with the server's own samples, which only bots and riders use now.
    for (const Row row : {Row{50, 1, false}, Row{50, 1, true}, Row{200, 1, false}, Row{200, 1, true}, Row{200, 10, false}})
        for (const bool real_builder : {false, true}) {
            const auto r = run(row.players, row.groups, row.floor_set, real_builder);
            std::printf("%-8d %-7d %-6s %-8s %10.0f %10.0f %14.0f %14.0f %13.1f\n", row.players, row.groups,
                        row.floor_set ? "set" : "null", real_builder ? "builder" : "count", r.us_per_pass,
                        r.best_us_per_pass, r.bunches_per_pass, r.bits_per_pass, r.packets_per_pass);
            std::fflush(stdout);
        }
    return 0;
}
