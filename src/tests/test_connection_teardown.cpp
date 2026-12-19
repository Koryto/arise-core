// A connection that has gone away, with no server and no socket
// (net/connection/connection_teardown.h; docs/open-defects.md, "A client
// that goes away keeps its state").
//
// Pinned here: how long each kind of connection may stay silent, that the
// ones past it are found without the table being touched, and what a
// teardown leaves behind -- nothing under the key, and nothing taken from a
// newer session that has the same character. The last is the case the
// defect was reported as: a client restarted through character select comes
// back on a new port, and the old one timing out afterwards must not take
// the player's character out of the world with it.
//
// What this cannot show is the server around it: that the reaper really
// runs while another client is sending, and that a relogged client is sent
// each NPC health update once. That is a live test, written down in the
// defect.
#undef NDEBUG
#include "net/connection/connection_teardown.h"
#include "protocol/wire/packet_parser.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace aoc;
// Not `wire`: `using namespace aoc;` above also pulls in the pre-existing
// `aoc::wire` namespace (protocol/wire/stat_int32_delta.h, reached through
// connection_teardown.h -> client_state.h -> character_replicator.h ->
// protocol/emit/character_replication_codec.h), and an alias of the same
// name is ambiguous against it.
namespace proto_wire = aoc::protocol::wire;
using Clock = std::chrono::steady_clock;
using std::chrono::seconds;

namespace {
std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return std::nullopt; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<world::CharacterIdentity> find(const std::string& id) const override {
        if (id == "bard") return world::CharacterIdentity{id, "world", "LegaBard", "Bard", 17747, 1};
        if (id == "fighter") return world::CharacterIdentity{id, "world", "LegatumRE", "Fighter", 17749, 1};
        return std::nullopt;
    }
};

// A connection as the receive path leaves it once the player is in the
// world and walking.
ClientState& in_world(ClientTable& clients, const std::string& key, const std::string& character,
                      Clock::time_point heard) {
    auto& cs = clients.open(key);
    cs.phase = ClientState::CONNECTED;
    cs.nmt_state = 4;
    cs.pkt78_emitted = true;
    cs.char_id = character;
    cs.position_world = "Verra";
    cs.position_current = net::CharacterPosition{100, 200, 300};
    cs.last_activity = heard;
    return cs;
}

struct Queued {
    std::string client_key;
    int id = 0;
};
}  // namespace

int main() {
    const auto now = Clock::now();

    {
        // The limits, one per kind of connection, and the order they are
        // asked in.
        ClientState cs;
        assert(net::idle_limit(cs, false) == seconds(30));           // a record that has not completed the handshake
        cs.phase = ClientState::AWAITING_INITIAL;
        assert(net::idle_limit(cs, true) == seconds(30));            // never reaped before
        cs.phase = ClientState::HANDSHAKE_COMPLETE;
        assert(net::idle_limit(cs, false) == seconds(30));
        cs.nmt_state = 2;                                            // Welcome sent
        assert(net::idle_limit(cs, false) == seconds(120));
        cs.phase = ClientState::CONNECTED;
        cs.nmt_state = 4;
        cs.bootstrap_active = true;                                  // loading on the bootstrap path
        assert(net::idle_limit(cs, false) == seconds(300));
        cs.bootstrap_active = false;
        assert(net::idle_limit(cs, true) == seconds(300));           // or while a replay runs
        cs.pkt78_emitted = true;                                     // pawn out, not moved yet
        assert(net::idle_limit(cs, false) == seconds(300));          // was 1800
        cs.position_current = net::CharacterPosition{1, 2, 3};       // has moved: in the world
        assert(net::idle_limit(cs, false) == seconds(60));           // was 1800
        // A player walking about is not loading because somebody else's
        // replay is running, nor because the bootstrap thread that brought
        // them in is still keeping its flag up.
        assert(net::idle_limit(cs, true) == seconds(60));
        cs.bootstrap_active = true;
        assert(net::idle_limit(cs, false) == seconds(60));

        // Past the limit, not at it.
        cs.last_activity = now - seconds(60);
        assert(!net::idle_expired(cs, false, now));
        cs.last_activity = now - seconds(61);
        assert(net::idle_expired(cs, false, now));

        // A restart on the same ip:port reuses its record
        // (`HandshakeService::handle_response` opens it again) and, until
        // that Response's `init_from`/`init_sequences` have run, it still
        // carries the last session's state: `position_current` stays and
        // nothing clears `pkt78_emitted`. That runs under `client_mu_`, so the
        // reaper cannot see it today; the handshake rule is still asked first,
        // or such a record would be given 60 s or 300 s.
        cs.phase = ClientState::AWAITING_INITIAL;
        assert(cs.pkt78_emitted && cs.position_current);
        assert(net::idle_limit(cs, false) == seconds(30));
        cs.position_current.reset();
        assert(net::idle_limit(cs, true) == seconds(30));
    }

    {
        // In the world, with a node layout the client has not yet
        // acknowledged (docs/node-layout-wire.md, "World load settle", case
        // D). The first login of 2026-10-13: the first move at 14:22:13.341,
        // the town's open 7 ms later on ch 8192, and the client's OnRep of it
        // held it in one frame for 70.26 s ("Took too long to receive
        // packets", AOC.log, 21:23:23.638). The server reaped it at 60 s, 10 s
        // before it came out, and its packets then found no connection.
        ClientState cs;
        cs.phase = ClientState::CONNECTED;
        cs.nmt_state = 4;
        cs.pkt78_emitted = true;
        cs.position_current = net::CharacterPosition{-1010115, 512554, 14407};
        assert(net::idle_limit(cs, false) == seconds(60));

        // The open (11 fragments on ch 8192 in the log; one stands for them).
        const int64_t town = 0x62d025765679;   // its node guid in the server log
        auto& view = cs.node_layout_views[town];
        view.delivery.opened = true;
        const uint32_t channel = cs.population_channels.acquire(static_cast<uint64_t>(town));
        assert(channel != 0);
        const uint8_t bunch[] = {0x5a, 0x03};
        cs.reliable_resend.sent(14400, net::ReliableFragment::of(channel, bunch, 10));
        assert(net::idle_limit(cs, false) == seconds(300));

        // One layout tick later the view is dormant, as NodeLayoutReplicators::
        // tick leaves it: its Dormancy close out behind the open, its channel
        // kept (a layout's is never released), and the client, in its frame,
        // has acknowledged neither. Case D's state for the 70 s.
        view.delivery = {};
        view.dormant = true;
        cs.reliable_resend.sent(14401, net::ReliableFragment::of(channel, bunch, 10));
        assert(cs.population_channels.channel_of(static_cast<uint64_t>(town)) == channel);
        assert(net::idle_limit(cs, false) == seconds(300));
        cs.last_activity = now;
        assert(!net::idle_expired(cs, false, now + std::chrono::milliseconds(70710)));   // case D's frame
        assert(net::idle_expired(cs, false, now + seconds(301)));                          // one that never comes back

        // The open acknowledged, the close not yet: still the layout's 300 s.
        cs.reliable_resend.lost(14399, 14400, {1u});
        assert(cs.reliable_resend.pending_on(channel) == 1);
        assert(net::idle_limit(cs, false) == seconds(300));
        // Both: a walking player's limit again.
        cs.reliable_resend.lost(14400, 14401, {1u});
        assert(cs.reliable_resend.pending_on(channel) == 0);
        assert(net::idle_limit(cs, false) == seconds(60));

        // A monster's bunch is not a layout's: only the views' channels count.
        const uint32_t monster = cs.population_channels.acquire(0x1e34b00);
        assert(monster != 0 && monster != channel);
        cs.reliable_resend.sent(14402, net::ReliableFragment::of(monster, bunch, 10));
        assert(net::idle_limit(cs, false) == seconds(60));
    }

    {
        // A test bot (net/test_player.h, `ClientState::bot`) sends nothing,
        // ever: `idle_expired` leaves it alone regardless of phase,
        // `last_activity` or even `closed_by_client` -- it goes only through
        // `!bot logout`, never the reaper. Asked first, ahead of the close
        // rule below, the same way `closed_by_client` is asked ahead of
        // `idle_limit`.
        ClientState bot;
        bot.bot = true;
        bot.phase = ClientState::CONNECTED;
        bot.last_activity = now - seconds(100000);
        assert(!net::idle_expired(bot, false, now));
        assert(!net::idle_expired(bot, true, now));
        bot.closed_by_client = true;
        assert(!net::idle_expired(bot, false, now));
    }

    {
        // Logged-in GM characters are exempt from inactivity idle disconnects,
        // while explicit close, GM kick, and init_from reset still behave normally.
        ClientState gm;
        gm.phase = ClientState::CONNECTED;
        gm.nmt_state = 4;
        gm.position_current = net::CharacterPosition{1, 2, 3};
        gm.last_activity = now - seconds(100000);
        gm.gm_idle_exempt = true;
        assert(!net::idle_expired(gm, false, now));
        assert(!net::idle_expired(gm, true, now));
        gm.closed_by_client = true;
        assert(net::idle_expired(gm, false, now));
        gm.closed_by_client = false;
        gm.gm_disconnect_requested = true;
        assert(net::idle_expired(gm, false, now));
        gm.init_from(ue5_hs::HandshakePacket{});
        assert(!gm.gm_idle_exempt);
    }

    {
        // A close ends the wait outright: `closed_by_client` expires a
        // connection the moment it is set, whatever its phase or its
        // `last_activity` says (net/connection/connection_teardown.h, "A
        // fourth thing"). Heard `now`, not a minute ago -- the whole point
        // is that this does not wait for `idle_limit`.
        ClientState in_game;
        in_game.phase = ClientState::CONNECTED;
        in_game.nmt_state = 4;
        in_game.position_current = net::CharacterPosition{1, 2, 3};
        in_game.last_activity = now;
        assert(!net::idle_expired(in_game, false, now));   // not yet -- no close seen
        in_game.closed_by_client = true;
        assert(net::idle_expired(in_game, false, now));

        // Same for a record that never completed the handshake.
        ClientState stray;
        stray.phase = ClientState::AWAITING_INITIAL;
        stray.last_activity = now;
        stray.closed_by_client = true;
        assert(net::idle_expired(stray, false, now));

        // A restart on the same ip:port clears it: `init_from` is what
        // `HandshakeService::handle_response` calls on the reused record
        // before it sets `last_activity` again.
        in_game.init_from(ue5_hs::HandshakePacket{});
        in_game.last_activity = now;
        assert(!net::idle_expired(in_game, false, now));
        in_game.gm_disconnect_requested = true;
        assert(net::idle_expired(in_game, false, now));
        assert(!in_game.closed_by_client);  // a GM kick does not pretend the player closed its own connection
        in_game.init_from(ue5_hs::HandshakePacket{});
        in_game.last_activity = now;
        assert(!in_game.gm_disconnect_requested && !net::idle_expired(in_game, false, now));
    }

    {
        // The quiet ones are found, and finding them changes nothing: the
        // teardown comes after, outside the walk over the table.
        ClientTable clients;
        in_world(clients, "gone", "bard", now - seconds(61));
        in_world(clients, "here", "fighter", now - seconds(1));
        auto& loading = clients.open("loading");
        loading.phase = ClientState::CONNECTED;
        loading.nmt_state = 4;
        loading.pkt78_emitted = true;
        loading.last_activity = now - seconds(200);                  // the world still loading
        auto& stray = clients.open("stray");
        stray.phase = ClientState::AWAITING_INITIAL;                   // never completed the handshake
        stray.last_activity = now - seconds(31);
        auto found = net::expired_connections(clients, false, now);
        std::sort(found.begin(), found.end());
        assert((found == std::vector<std::string>{"gone", "stray"}));
        assert(clients.size() == 4);
    }

    {
        // A teardown leaves nothing under the key: no record, no character,
        // no pawn in the effect world, no entry on any hate map, no target,
        // and no blow still falling on it. The other connection keeps all
        // of its own, and the reference the tick holds to its record is
        // still good after the erase.
        Repository repository;
        net::world_state::WorldState characters(repository);
        net::CharacterEffectWorld effects(characters);
        world::NpcAggro aggro;
        ClientTable clients;
        protocol::NetGuidAllocator guids;
        constexpr uint64_t kGoblin = 0x1000, kWolf = 0x1001;
        constexpr uint64_t kBardPawn = 0x2000, kFighterPawn = 0x3000;

        auto& gone = in_world(clients, "A", "bard", now - seconds(61));
        in_world(clients, "B", "fighter", now);
        assert(characters.login("A", "bard") && characters.login("B", "fighter"));
        effects.bind(kBardPawn, "bard");
        effects.bind(kFighterPawn, "fighter");
        aggro.add_hate(kGoblin, "A", 10, 10);
        aggro.add_hate(kGoblin, "B", 1, 1);
        aggro.add_hate(kWolf, "A", 5, 5);
        aggro.fight(kGoblin).target = "A";
        assert(aggro.begin_swing(kGoblin, "A", {0.3336}, 0.4696, now));
        const ClientState* other = clients.find("B");
        // A pawn's GUID block, one per key, ahead of the reap that is about
        // to take "A" down.
        const auto block_a = guids.allocate_player_block("A");
        const auto block_b = guids.allocate_player_block("B");
        assert(block_a.is_valid() && block_b.is_valid() && block_a.base != block_b.base);
        assert(guids.total_slots_issued() == 2);

        const auto leaving = net::forget_connection(clients, characters, effects, aggro, guids, "A", true);
        assert(leaving.had_record && leaving.key == "A" && leaving.character_id == "bard");

        assert(!clients.find("A"));
        assert(!characters.snapshot("A") && !characters.find("bard"));
        assert(!effects.actor_of("bard") && !effects.character_of(kBardPawn));
        assert(!aggro.find(kGoblin)->hate.count("A") && !aggro.find(kWolf)->hate.count("A"));
        assert(aggro.find(kGoblin)->target.empty());
        assert(aggro.find(kGoblin)->struck.empty());
        assert(!aggro.blow_falls(kGoblin, now + std::chrono::milliseconds(340)));

        assert(clients.find("B") == other && other->char_id == "fighter");
        assert(characters.snapshot("B") && effects.actor_of("fighter") == kFighterPawn);
        assert(aggro.find(kGoblin)->hate.count("B"));

        // The reap released "A"'s GUID block: a lookup under the old key
        // now fails, "B"'s block is untouched, and no new slot was spent
        // releasing it -- `next_slot_` only ever climbs on allocation.
        assert(!guids.get_block("A").is_valid());
        assert(guids.get_block("B").base == block_b.base);
        assert(guids.total_slots_issued() == 2);

        // Twice is harmless: a restart and a timeout can both come for the
        // same key.
        const auto again = net::forget_connection(clients, characters, effects, aggro, guids, "A", true);
        assert(!again.had_record && again.character_id.empty());
        assert(!guids.get_block("A").is_valid() && guids.total_slots_issued() == 2);
    }

    {
        // No reuse: once a block is released, its slot is never handed out
        // again -- not even to the very key that gave it up. `next_slot_`
        // only climbs on allocation (`protocol::net_guid_allocator.h`
        // says why: what a client does with a NetGUID it once held on a
        // live actor is in no dump or capture).
        Repository repository;
        net::world_state::WorldState characters(repository);
        net::CharacterEffectWorld effects(characters);
        world::NpcAggro aggro;
        ClientTable clients;
        protocol::NetGuidAllocator guids;

        // `allocate_player_block`/`release_player_block` read and write
        // only the allocator's own map (`protocol/net_guid_allocator.h`);
        // no client or character record is needed to exercise them.
        const auto first = guids.allocate_player_block("A");
        net::forget_connection(clients, characters, effects, aggro, guids, "A", true);
        assert(!guids.get_block("A").is_valid());

        const auto other = guids.allocate_player_block("Z");
        assert(other.base > first.base);

        // "A" reconnects, on a fresh record; its new block is never the
        // released one, nor "Z"'s.
        const auto second = guids.allocate_player_block("A");
        assert(second.base > first.base && second.base > other.base);
    }

    {
        // Relog, then the late timeout: the character logs in again from a
        // new port ("C") while the old connection ("A") is still in the
        // table, and "A" runs out a minute later. The new session keeps its
        // character, its pawn binding and its place on the hate map, and
        // the old connection does not take the new session's character with it.
        Repository repository;
        net::world_state::WorldState characters(repository);
        net::CharacterEffectWorld effects(characters);
        world::NpcAggro aggro;
        ClientTable clients;
        protocol::NetGuidAllocator guids;
        constexpr uint64_t kGoblin = 0x1000, kPawnA = 0x2000, kPawnC = 0x4000;

        auto& old = in_world(clients, "A", "bard", now - seconds(61));
        assert(characters.login("A", "bard"));
        effects.bind(kPawnA, "bard");
        aggro.add_hate(kGoblin, "A", 3, 3);
        const auto block_a = guids.allocate_player_block("A");
        in_world(clients, "C", "bard", now);
        assert(characters.login("C", "bard"));
        effects.bind(kPawnC, "bard");
        aggro.add_hate(kGoblin, "C", 1, 1);
        const auto block_c = guids.allocate_player_block("C");

        const auto leaving = net::forget_connection(clients, characters, effects, aggro, guids, "A", true);
        assert(leaving.had_record && leaving.character_id.empty());
        assert(!clients.find("A") && clients.find("C"));
        assert(characters.snapshot("C") && characters.snapshot("C")->identity.id == "bard");
        assert(effects.actor_of("bard") == kPawnC);
        assert(!aggro.find(kGoblin)->hate.count("A") && aggro.find(kGoblin)->hate.count("C"));

        // "A"'s late reap takes only its own block; "C"'s, on the new
        // port, is untouched.
        assert(!guids.get_block("A").is_valid());
        assert(guids.get_block("C").base == block_c.base && block_c.base != block_a.base);
    }

    {
        // A restart on the same port keeps the record -- the handshake is
        // holding it -- and takes the rest down all the same.
        Repository repository;
        net::world_state::WorldState characters(repository);
        net::CharacterEffectWorld effects(characters);
        world::NpcAggro aggro;
        ClientTable clients;
        protocol::NetGuidAllocator guids;
        auto& held = in_world(clients, "A", "bard", now);
        assert(characters.login("A", "bard"));
        effects.bind(0x2000, "bard");
        aggro.add_hate(0x1000, "A", 1, 1);
        const auto block_a = guids.allocate_player_block("A");
        const auto leaving = net::forget_connection(clients, characters, effects, aggro, guids, "A", false);
        assert(leaving.character_id == "bard");
        assert(clients.find("A") == &held);
        assert(!characters.snapshot("A") && !effects.actor_of("bard"));
        assert(!aggro.find(0x1000)->hate.count("A"));
        // The handshake is about to reuse this key's record; its GUID block
        // stays with it too -- `erase` false never reaches
        // `release_player_block`.
        assert(guids.get_block("A").base == block_a.base);

        // Then its Response, which starts the channel sequences over. A
        // lingering field's close is kept for resending on the strength of
        // two things this must not undo (GameServer::send_channel_close):
        // the field count goes on past the last client's fields, so no field
        // index is opened twice on one record, and the close kept for the
        // last client is forgotten rather than sent to this one.
        const uint32_t wall = held.lingering_next_channel++;
        assert(wall == net::kLingeringFirstChannel);
        const uint8_t close[1] = {0x05};
        held.reliable_resend.sent(40, net::ReliableFragment::of(wall, close, 3));
        assert(held.reliable_resend.pending_on(wall) == 1);
        // The last session's reliable counts. The restart forgets the key's
        // GM spawner, so the next session's first spawn opens channel 150
        // again at the fixed first sequence: 150's old count has to go, or
        // the spawn's health goes out ahead of the fresh client's InReliable
        // and waits for good (review of branch 28). The roster bootstrap
        // (100 up to 150) and the controller's PlayerState/GameState
        // channels (21, 23) reopen at the same fixed sequence on the same
        // terms, and the mount ring's and the population's counts go the
        // same way; only the lingering zones' count goes on, and their
        // channels keep theirs.
        auto& counts = held.last_outgoing_reliable_chseq;
        for (const uint32_t channel : {3u, 21u, 23u, 100u, 149u, net::kGmSpawnFirstChannel, 200u, 4095u, wall,
                                       net::kPopulationFirstChannel})
            counts[channel] = 956;
        // A montage this server exported to the last session on this
        // endpoint (`GameServer::montage_reference`) is a NetGUID the next
        // client, with its own empty cache, was never given. Left standing,
        // the next ground-placed cast on the reused record would name that
        // stale id and the client would resolve it to null (defect fixed
        // alongside `resource_bag_class_exported` below).
        held.montages_exported.insert("Mage_MagmaField_Montage");
        // The Bard Music the last session had playing belongs to its logged-out character; left standing, the first
        // press of that Music in the new session is read as pressing it again, which turns it off.
        held.music_ability = 0x5429e5f4a7590207ULL;
        held.music_effects = {7, 8};
        // What the last session had been shown of a still-standing field
        // (`lingering_shown`) is the last session's alone. Left standing,
        // `show_lingering_zones` would think the new client already has it
        // and never send the actor, while `close_finished_zones` would still
        // find the entry when the field expires and close a channel the new
        // client never opened -- the same connection loss the field comment
        // on `lingering_shown` already logs.
        held.lingering_shown.emplace(0x9000, wall);
        // A once-per-connection latch left true would leave the native
        // ClientRestart chain never firing for the new session at all
        // (`game_server_world_entry.inl`, `game_server_inbound.inl`).
        held.reactive_clientrestart_sent = true;
        // The C>S field captured from the last session's first data packet
        // is not this session's: `ext_data` was redrawn for this Challenge
        // already, and the old 6 bytes must not go on being echoed into
        // every S>C packet (game_server_receive.inl, sc_packet_prefix.h).
        held.custom_field_captured = true;
        held.custom_field[0] = 0xAA; held.custom_field[5] = 0xBB;
        // The release a lock's walk hold owes (net/character/walk_hold.h) is the last pawn's too: a stun that ended, and the first
        // correction into MOVE_Falling already sent, as the receive path drives it. Left standing, the new session's first
        // MOVE_None move (a player standing still) would be answered from a release of a spot this connection has left.
        const net::CharacterPosition held_at{100, 200, 300};
        const auto stunned_at = net::PlayerTeleport::Clock::time_point{} + seconds(1000);
        const auto hold_move = [&](uint32_t timestamp, uint8_t mode) {
            aoc::wire::PackedCharacterMove move;
            move.timestamp_bits = timestamp;
            move.location = held_at;
            move.movement_mode = mode;
            return move;
        };
        constexpr uint8_t kMoveNone = protocol::emit::MoveResponseCodec::kMoveNone;
        held.walk_hold.answer({hold_move(1, net::PlayerTeleport::kMoveWalking)}, true, held_at, false, true, "LegaBard", stunned_at);
        held.walk_hold.answer({hold_move(2, kMoveNone)}, false, held_at, false, true, "LegaBard", stunned_at + seconds(2));
        assert(held.walk_hold.owes_release() && held.walk_hold.releasing());
        held.init_sequences(14265, 1171);
        assert(held.lingering_next_channel == wall + 1);
        assert(held.reliable_resend.pending_on(wall) == 0 && held.reliable_resend.pending() == 0);
        assert(!counts.count(net::kGmSpawnFirstChannel) && !counts.count(200) && !counts.count(4095));
        assert(!counts.count(net::kPopulationFirstChannel));
        // Below the lingering zones' range, every count is gone: the pawn
        // and controller channels reassign on their own next open, the
        // roster and the controller's PlayerState/GameState reopen at the
        // fixed first sequence and must not find a stale count ahead of it,
        // and the GM range and the mount ring inside it go the same way.
        assert(!counts.count(3) && !counts.count(21) && !counts.count(23));
        assert(!counts.count(100) && !counts.count(149));
        assert(counts.count(wall));
        assert(held.montages_exported.empty());
        assert(held.music_ability == 0 && held.music_effects.empty());
        assert(held.lingering_shown.empty());
        assert(!held.reactive_clientrestart_sent);
        assert(!held.custom_field_captured);
        for (const uint8_t b : held.custom_field) assert(b == 0);
        // Nothing is owed and nothing is under way, and the new session's first MOVE_None move is only acknowledged.
        assert(!held.walk_hold.owes_release() && !held.walk_hold.releasing());
        const auto after = held.walk_hold.answer({hold_move(3, kMoveNone)}, false, held_at, false, true, "LegaBard", stunned_at + seconds(4));
        assert(after.corrections.empty());
    }

    {
        // What a position still to be handed to the position writer is
        // (net/character/character_position.h): any position while nothing
        // has been written, then a centimetre or more on some axis, either way.
        const net::CharacterPosition saved{100, 200, 300};
        assert(net::position_moved_on(saved, std::nullopt));
        assert(!net::position_moved_on(saved, saved));
        assert(!net::position_moved_on({100.99, 199.01, 300.5}, saved));   // under a centimetre on each
        assert(net::position_moved_on({101, 200, 300}, saved));             // a centimetre is enough
        assert(net::position_moved_on({100, 199, 300}, saved));             // back as well as forward
        assert(net::position_moved_on({100, 200, 310}, saved));             // on the third axis too
    }

    {
        // The work queues: the key's own entries come out, in order, and
        // everyone else's stay, in order.
        std::vector<Queued> queue{{"A", 1}, {"B", 2}, {"A", 3}, {"C", 4}};
        const auto taken = net::take_connection(queue, "A");
        assert(taken.size() == 2 && taken[0].id == 1 && taken[1].id == 3);
        assert(queue.size() == 2 && queue[0].id == 2 && queue[1].id == 4);
        assert(net::take_connection(queue, "A").empty() && queue.size() == 2);
    }

    {
        // `aoc::net::closes_connection` at the bit level, on 52216's close --
        // decoded from this server's own ProxyLogger log of the retail
        // client (remote 127.0.0.1:52216, 2026-09-24T16:30:43.235,
        // capture-20260924-160852.jsonl:21203), not a protocol observations: the
        // retail server's own handling of a client close is in no capture
        // and no protocol notes (protocol notes, 1989, strings only).
        const auto close_pkt = bytes(
            "96760c5008a0c1dbe8ffffffbff6505ea993c67d140400bfff05008001");
        assert(close_pkt.size() == 29);
        const auto parsed = proto_wire::parse_packet(close_pkt.data(), close_pkt.size(),
                                               proto_wire::Direction::ClientToServer);
        assert(parsed && parsed->seq == 10459 && parsed->ack_seq == 12392);
        assert(parsed->bunches.size() == 1);
        const auto& close_bunch = parsed->bunches[0];
        assert(close_bunch.is_control && !close_bunch.is_open && close_bunch.is_close);
        assert(close_bunch.close_reason == 0 && close_bunch.is_reliable);
        assert(close_bunch.channel == 0 && close_bunch.ch_sequence == 764);
        assert(close_bunch.channel_name == "EName[255]");
        assert(close_bunch.bunch_data_bits == 0);
        assert(net::closes_connection(close_bunch.is_control, close_bunch.is_close, close_bunch.channel));
        assert(!net::closes_connection(close_bunch.is_control, close_bunch.is_close, 3));

        // Everything above -- is_control, is_close, close_reason, channel,
        // ch_sequence -- is read by `PacketReader::read_bits`/
        // `read_serialize_int`/`read_sip`, which call the same
        // `ue5::read_bits`/`read_serialize_int`/`read_sip` `try_parse_bunch`
        // calls, in the same order (packet_reader.h:52,77,84 vs.
        // game_server_inbound.inl:39-68), so this is a bit-level proof of the
        // live parser's header, not a separate implementation of it.
        // `bunch_data_bits`'s width used to be the one field that wasn't
        // shared: `parse_bunch_header` read it against a plain `1024*8`
        // (always 13 bits, a power of two) where `try_parse_bunch` reads the
        // live connection's `kBunchDataBitsMax` (8224, not a power of two,
        // 14 bits for a bunch under 32 data bits, ue5_primitives.h:179).
        // `MAX_PKT_BITS` is `kBunchDataBitsMax` now (packet_parser.h), so
        // `close_bunch.data_start_bit` already reflects the 14-bit read;
        // re-read BunchDataBits with the live parser's own primitive, from
        // the same start bit, to confirm that agreement rather than assume
        // it.
        size_t prod_bdb_off = close_bunch.data_start_bit - 14;
        const size_t prod_bdb_start = prod_bdb_off;
        assert(ue5::read_bunch_data_bits(close_pkt.data(), close_pkt.size(), prod_bdb_off) == 0);
        assert(prod_bdb_off - prod_bdb_start == 14);
    }

    {
        // 51668's close arrives behind an NMT_CloseReason bunch in the same
        // packet -- "ObjectReplicatorReceivedBunchFail" -- and the client's
        // own trailing ack-only packet 4 ms later
        // (capture-20260923-094513.jsonl:1289-1290; same caveat: this
        // server's own log of the retail client, not a protocol observations).
        const auto close_after_reason = bytes(
            "96760c5040d4e264f7ffffffffffffffffdd69529fd348ad10000dff17c00"
            "917220000004f626a6563745265706c696361746f72526563656976656442"
            "756e63684661696c000501e0f07f010060");
        assert(close_after_reason.size() == 78);
        const auto parsed = proto_wire::parse_packet(close_after_reason.data(), close_after_reason.size(),
                                               proto_wire::Direction::ClientToServer);
        assert(parsed && parsed->seq == 14180);
        assert(parsed->bunches.size() == 2);
        const auto& reason_bunch = parsed->bunches[0];
        assert(!reason_bunch.is_control && reason_bunch.channel == 0);
        assert(reason_bunch.ch_sequence == 781 && reason_bunch.bunch_data_bits == 312);
        assert(!net::closes_connection(reason_bunch.is_control, reason_bunch.is_close, reason_bunch.channel));
        const auto& close_bunch = parsed->bunches[1];
        assert(close_bunch.is_control && close_bunch.is_close && close_bunch.channel == 0);
        assert(close_bunch.ch_sequence == 782 && close_bunch.bunch_data_bits == 0);
        assert(net::closes_connection(close_bunch.is_control, close_bunch.is_close, close_bunch.channel));

        // The live parser's own `bunch_data_bits` width, adaptive the same
        // way `parse_bunch_header` reads it now (see the 52216 case above):
        // 13 bits for bunch 1's 312 data bits (`>= 32`), 14 for bunch 2's
        // close, still reading 0.
        size_t reason_bdb_off = reason_bunch.data_start_bit - 13;
        const size_t reason_bdb_start = reason_bdb_off;
        assert(ue5::read_bunch_data_bits(close_after_reason.data(), close_after_reason.size(),
                                         reason_bdb_off) == 312);
        assert(reason_bdb_off - reason_bdb_start == 13);
        size_t close2_bdb_off = close_bunch.data_start_bit - 14;
        const size_t close2_bdb_start = close2_bdb_off;
        assert(ue5::read_bunch_data_bits(close_after_reason.data(), close_after_reason.size(),
                                         close2_bdb_off) == 0);
        assert(close2_bdb_off - close2_bdb_start == 14);

        // The 28-byte packet right after it: no bunches at all.
        const auto ack_only = bytes(
            "96760c508064e365f7ffffffffffffffffffffffffdd69529fd38801");
        assert(ack_only.size() == 28);
        const auto ack_parsed = proto_wire::parse_packet(ack_only.data(), ack_only.size(),
                                                   proto_wire::Direction::ClientToServer);
        assert(ack_parsed && ack_parsed->seq == 14181 && ack_parsed->bunches.empty());
    }

    {
        // `net::advance_position_reference` (connection_teardown.h) is the
        // actual update `game_server_receive.inl` performs on
        // `ClientState::position_last_seq` -- not a re-implementation of
        // it, the same call the receive path makes. The ordering reference
        // has to move on every in-order client packet, not only ones that
        // carry and save a pawn-channel move, or a mount ride ages it past
        // the reorder window (docs/mounts.md).
        std::optional<uint16_t> last_seq;
        // A fresh connection: nothing seen yet accepts the first packet.
        assert(net::advance_position_reference(last_seq, uint16_t(100)));
        assert(last_seq == 100);

        // A ride: none of the client's packets carry a pawn-channel move
        // (a mount's moves never reach `position_moves` -- only its own
        // channel does, and `game_server_inbound.inl` only pushes ch=19).
        // With the OLD rule -- the reference moved only inside the
        // pawn-move save block -- `last_seq` would still read 100 after
        // 8200 such packets, and the delta to the dismount's first
        // pawn-channel move would land in the reordered half of the
        // window and be dropped. This loop calls the real update on every
        // packet, exactly as the receive path does regardless of whether
        // that packet turns out to carry a pawn move, so a regression that
        // moves the assignment back inside the save block fails here.
        for (uint16_t i = 1; i <= 8200; ++i) {
            const uint16_t seq = static_cast<uint16_t>((100 + i) & ClientState::SEQ_MASK);
            assert(net::advance_position_reference(last_seq, seq));
            assert(last_seq == seq);
        }
        const uint16_t dismount_move = static_cast<uint16_t>((100 + 8201) & ClientState::SEQ_MASK);
        assert(net::advance_position_reference(last_seq, dismount_move));
        assert(last_seq == dismount_move);

        // A reordered or duplicate packet is refused, and does not move
        // the reference.
        std::optional<uint16_t> steady = uint16_t(500);
        assert(!net::advance_position_reference(steady, uint16_t(500)));
        assert(steady == 500);
        assert(!net::advance_position_reference(steady, uint16_t(499)));
        assert(steady == 500);
    }

    {
        // #1907: Combat-logout linger keeps a disconnecting Corrupted (Red PK), Combatant, or
        // in-PvP-combat character standing in the world so they cannot dodge death and loot drops.
        const pvp::CombatLogoutLingerPolicy policy{};
        assert(policy.enabled && policy.pvp_linger == seconds(30) && policy.corrupted_linger == seconds(60));

        // Peaceful NonCombatant out of PvP combat does not linger and reaps immediately on close.
        ClientState peaceful;
        peaceful.phase = ClientState::CONNECTED;
        peaceful.position_current = net::CharacterPosition{1, 2, 3};
        peaceful.last_activity = now;
        peaceful.closed_by_client = true;
        assert(peaceful.logout_linger.begin(now, pvp::CombatLogoutTrigger{}, policy) == seconds(0));
        assert(!peaceful.logout_linger.active());
        assert(net::idle_expired(peaceful, false, now));

        // Already dead character does not linger.
        ClientState already_dead;
        already_dead.closed_by_client = true;
        assert(already_dead.logout_linger.begin(
                   now, pvp::CombatLogoutTrigger{.corrupted = true, .dead = true}, policy) == seconds(0));
        assert(net::idle_expired(already_dead, false, now));

        // Disabled policy does not linger.
        auto disabled = policy;
        disabled.enabled = false;
        ClientState off;
        off.closed_by_client = true;
        assert(off.logout_linger.begin(now, pvp::CombatLogoutTrigger{.corrupted = true}, disabled) == seconds(0));
        assert(net::idle_expired(off, false, now));

        // Corrupted (Red PK) player disconnecting mid-PvP lingers for 60 s despite closed_by_client.
        ClientState red_pk;
        red_pk.phase = ClientState::CONNECTED;
        red_pk.position_current = net::CharacterPosition{1, 2, 3};
        red_pk.last_activity = now;
        red_pk.closed_by_client = true;
        assert(red_pk.logout_linger.begin(
                   now, pvp::CombatLogoutTrigger{.in_pvp_combat = true, .corrupted = true}, policy) == seconds(60));
        assert(red_pk.logout_linger.active());
        assert(red_pk.logout_linger.reason() == "Corrupted");
        assert(!net::idle_expired(red_pk, false, now));
        assert(!net::idle_expired(red_pk, false, now + seconds(59)));
        assert(net::idle_expired(red_pk, false, now + seconds(60)));

        // Taking PvP damage while lingering extends the deadline up to max_linger (120 s cap).
        assert(red_pk.logout_linger.extend_on_pvp_damage(now + seconds(50), policy));
        assert(!net::idle_expired(red_pk, false, now + seconds(79)));
        assert(net::idle_expired(red_pk, false, now + seconds(80)));
        assert(red_pk.logout_linger.extend_on_pvp_damage(now + seconds(110), policy));
        assert(!net::idle_expired(red_pk, false, now + seconds(119)));
        assert(net::idle_expired(red_pk, false, now + seconds(120)));
        assert(!red_pk.logout_linger.extend_on_pvp_damage(now + seconds(115), policy));  // capped at 120 s

        // Dying while lingering shortens the remaining window to dead_grace (2 s) so attackers see the death.
        red_pk.logout_linger.shorten_on_death(now + seconds(10), policy);
        assert(!net::idle_expired(red_pk, false, now + seconds(11)));
        assert(net::idle_expired(red_pk, false, now + seconds(12)));

        // A GM kick still overrides an active combat-logout linger immediately.
        ClientState kicked;
        kicked.closed_by_client = true;
        assert(kicked.logout_linger.begin(now, pvp::CombatLogoutTrigger{.corrupted = true}, policy) == seconds(60));
        assert(!net::idle_expired(kicked, false, now));
        kicked.gm_disconnect_requested = true;
        assert(net::idle_expired(kicked, false, now));

        // Active PvP combat (NonCombatant victim) and Combatant flag each linger for 30 s.
        ClientState pvp_victim;
        pvp_victim.closed_by_client = true;
        assert(pvp_victim.logout_linger.begin(now, pvp::CombatLogoutTrigger{.in_pvp_combat = true}, policy)
               == seconds(30));
        assert(!net::idle_expired(pvp_victim, false, now + seconds(29)));
        assert(net::idle_expired(pvp_victim, false, now + seconds(30)));

        ClientState purple;
        purple.closed_by_client = true;
        assert(purple.logout_linger.begin(now, pvp::CombatLogoutTrigger{.combatant = true}, policy) == seconds(30));
        assert(!net::idle_expired(purple, false, now + seconds(29)));
        assert(net::idle_expired(purple, false, now + seconds(30)));

        // init_from clears logout_linger when a slot is reused on the same endpoint.
        ue5_hs::HandshakePacket fresh{};
        purple.init_from(fresh);
        assert(!purple.logout_linger.active() && !purple.closed_by_client);
    }

    // ---- Receive-loop stall credits active connections (#2031) ---------------
    {
        ClientTable table;
        const auto t0 = Clock::now();
        auto& active = in_world(table, "10.0.0.1:1001", "active", t0);

        auto& closed = in_world(table, "10.0.0.2:1002", "closed", t0);
        closed.closed_by_client = true;

        auto& bot = table.open("bot:1");
        bot.bot = true;
        bot.last_activity = t0;

        // Below threshold (4 s): nothing credited.
        assert(net::credit_stall_activity(table, seconds(4), t0 + seconds(4)) == 0);
        assert(active.last_activity == t0);

        // 90 s server/DB stall: active player is credited and NOT falsely idle-reaped; closed client still reaps.
        const auto after_stall = t0 + seconds(90);
        assert(net::credit_stall_activity(table, seconds(90), after_stall) == 1);
        assert(active.last_activity == after_stall);
        assert(closed.last_activity == t0);
        assert(bot.last_activity == t0);
        assert(!net::idle_expired(active, false, after_stall));
        assert(net::idle_expired(closed, false, after_stall));

        // Shifting never advances last_activity into the future past `now`.
        active.last_activity = after_stall - seconds(10);
        assert(net::credit_stall_activity(table, seconds(30), after_stall) == 1);
        assert(active.last_activity == after_stall);
    }

    std::puts("test_connection_teardown: all passed");
    return 0;
}
