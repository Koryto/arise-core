// What GameServer does with the caravan event (src/net/game_server/caravans.inl "The caravan event"; features/caravans/net/caravan_event.h). GameServer needs a live database, so the call sites are pinned like
// test_class_pass_pins does, and what is not source text is checked for real:
//
//   * source pins -- GameServer is a THIN RELAY for the component: CaravanEventRelay holds forwards and no rule; the one CaravanEvent is a member of the server and CaravanRelay::events() hands it to the service;
//     the service, never GameServer, starts and ends events; field 8 goes through the quest component's one writer (`send_quest_fields`), never a block of its own; an alignment the component adds or removes
//     reaches the connection's own list, which `pawn_alignments` appends, and the views of the body; 950 and 951 reach CaravanEvent::join and ::leave before the GM-RPC branch; a dropped connection is handed to
//     `CaravanEvent::disconnected` after its own list is emptied; an ended event is told to the members in the toast with the commission catalog's ToastRecordID;
//   * the owner's drop and relog (the user's rule, docs/caravans-master.md:568-569: an owner must not be able to log out to save a wagon from an attack): the drop ends nothing and tells nobody; the tick that
//     shows a wagon to its owner is where a relog rebinds it, by the character, in the service and before the mode is looked at; a re-handshake on the same key is a drop first (on_connection_restarting runs
//     before init_sequences), then the same rebind;
//   * ClientState: field 8's array key lives in `QuestReplication`, so a new handshake (`quests.reset()`) takes it back to 0 with every other quest key;
//   * the toast is the shape retail sent, bit for bit: `CalloutCodec::added` with the callout GameServer builds (`send_quest_toast`: title "Caravan!", string table NCS, the key, ECalloutType 15, EChatCategory 6, the
//     catalog's ToastRecordID) against the three captured blocks -- the launch's Event_Toast_Started (A pkt259), the turn-in's Event_Toast_Completed (L pkt84) and the kill's Event_Toast_Failed (L pkt395). The
//     ArrayReplicationKey, BaseReplicationKey, ReplicationID, CreationTime and the Key guid are not constants of a toast: they are found by building it twice with different values and leaving out the bits that moved.
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing; CHECK aborts in every build.
#include "features/caravans/net/caravan_event.h"
#include "features/caravans/wire/caravan_event_codec.h"
#include "net/connection/client_state.h"
#include "protocol/emit/callout_codec.h"
#include "tests/source_pins.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::Callout;
using aoc::protocol::emit::CalloutCodec;
using aoc::protocol::emit::CaravanEventCodec;
using Bits = std::string;   // '0' and '1', in stream order

const std::filesystem::path kRoot = AOC_REPO_ROOT;

using source_pins::between;
using source_pins::has;
using source_pins::read_source;

Bits bits_of(const BunchWriter& writer) {
    Bits out;
    for (size_t i = 0; i < writer.bit_pos(); ++i) out.push_back(((writer.data()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return out;
}

/// The toast GameServer::send_quest_toast builds (commissions.inl:694), with the values that are not constants of it handed in.
Bits toast_bits(const char* key, uint64_t record, uint32_t array_key, int32_t base_key, uint32_t item_id, uint64_t ticks, const std::array<uint32_t, 4>& guid) {
    Callout callout;
    callout.title = CaravanEventCodec::kToastTitle;
    callout.localized_table = "NCS";
    callout.localized_key = key;
    callout.type = 15;
    callout.chat_category = 6;
    callout.toast_record = record;
    callout.creation_ticks = ticks;
    callout.key = guid;
    return bits_of(CalloutCodec::added(array_key, base_key, item_id, callout));
}

/// Block `name` of design generator/<file>.json: its bits, header and payload.
Bits fixture_block(const std::string& file, const std::string& name) {
    std::ifstream in(kRoot / "tools" / "re" / "caravans" / "fixtures" / (file + ".json"));
    CHECK(in, "fixture missing: " + file);
    const auto json = nlohmann::json::parse(in);
    for (const auto& entry : json.at("blocks"))
        if (entry.at("name").get<std::string>() == name) return entry.at("bits").get<std::string>();
    CHECK(false, "fixture " + file + " has no block " + name);
    return {};
}

/// The toast against its captured block: 18 bits of block header and 26 of the field's RPC header come first, the parameters follow (docs/caravans-rpcs.md:133, :424, :437, :451).
void toast_matches_retail(const std::string& file, const std::string& block, const char* key, uint64_t record) {
    constexpr size_t kParametersFrom = 44;   // 18 + 26
    const Bits retail = fixture_block(file, block);
    CHECK(retail.size() > kParametersFrom, block + ": shorter than its headers");
    const Bits parameters = retail.substr(kParametersFrom);
    const Bits one = toast_bits(key, record, 0x2AAAAAAAu, 0x15555555, 0x2AAAAAAAu, 0x0123456789ABCDEFULL, {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u});
    const Bits other = toast_bits(key, record, 0x55555555u, 0x2AAAAAAA, 0x55555555u, 0x7EDCBA9876543210ULL, {0xEEEEEEEEu, 0xDDDDDDDDu, 0xCCCCCCCCu, 0xBBBBBBBBu});
    CHECK(one.size() == other.size(), block + ": the toast's length does not depend on its keys");
    CHECK(one.size() == parameters.size(), block + ": built " + std::to_string(one.size()) + " bits, retail " + std::to_string(parameters.size()));
    size_t moved = 0, first_wrong = parameters.size();
    for (size_t i = 0; i < one.size(); ++i) {
        if (one[i] != other[i]) { ++moved; continue; }   // a bit of the array keys, the ReplicationID, the time or the Key guid
        if (one[i] != parameters[i] && first_wrong == parameters.size()) first_wrong = i;
    }
    CHECK(first_wrong == parameters.size(), block + ": first bit that differs from retail's: " + std::to_string(first_wrong));
    // 32 + 32 + 32 + 64 + 128: what may move, and nothing more (a comparison that leaves everything out proves nothing).
    CHECK(moved > 0 && moved <= 288, block + ": " + std::to_string(moved) + " bits left out of the comparison");
}

std::string all_sources(const std::filesystem::path& dir) {
    std::string out;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const auto extension = entry.path().extension().string();
        if (extension == ".inl" || extension == ".cpp" || extension == ".h") out += read_source(entry.path());
    }
    return out;
}

}  // namespace

int main() {
    const auto server_h = read_source(kRoot / "src/net/game_server/game_server.h");
    const auto server_cpp = read_source(kRoot / "src/net/game_server/game_server.cpp");
    const auto caravans = read_source(kRoot / "src/net/game_server/caravans.cpp");
    const auto pvp = read_source(kRoot / "src/net/game_server/pvp.cpp");
    const auto client_state = read_source(kRoot / "src/net/connection/client_state.h");
    const auto service = read_source(kRoot / "src/features/caravans/net/caravan_service.cpp");

    // GameServer owns the one CaravanEvent and is its sink as a thin relay: a forward per virtual, no rule in it.
    {
        const auto relay = between(server_h, "struct CaravanEventRelay final", "CaravanEventRelay caravan_event_relay_{*this};", "the CaravanEventRelay struct");
        CHECK(has(relay, "server.caravan_event_guid()"), "random_guid forwards");
        CHECK(has(relay, "server.caravan_event_groups(client_key)"), "groups_of forwards");
        CHECK(has(relay, "server.send_caravan_participation_groups(client_key, array, row)"), "send_participation_groups forwards, with the row that goes in its block");
        CHECK(has(relay, "server.send_caravan_event_row(client_key, row)") && has(relay, "server.remove_caravan_event_row(client_key, instance)"), "the HUD row's send and delete forward");
        CHECK(has(relay, "server.caravan_event_toast(client_key, toast)"), "event_toast forwards");
        CHECK(has(relay, "server.caravan_event_alignment_added(client_key, alignment)"), "alignment_added forwards");
        CHECK(has(relay, "server.caravan_event_alignment_removed(client_key, alignment)"), "alignment_removed forwards");
        CHECK(!has(relay, "if (") && !has(relay, "for (") && !has(relay, "while ("), "the relay holds no rule: no branch, no loop");
        CHECK(has(server_h, "aoc::net::CaravanEvent caravan_event_{caravan_event_relay_};"), "the server owns the one CaravanEvent, on its relay");
        CHECK(server_h.find("CaravanEventRelay caravan_event_relay_{*this};") < server_h.find("aoc::net::CaravanEvent caravan_event_{caravan_event_relay_};"),
              "the relay is declared before the event it is handed to");
        const auto caravan_relay = between(server_h, "struct CaravanRelay final", "CaravanRelay caravan_relay_{*this};", "the CaravanRelay struct");
        CHECK(has(caravan_relay, "aoc::net::CaravanEvent* events() override { return &server.caravan_event_; }"), "the service is handed the server's event");
        CHECK(!has(caravan_relay, "event_ended"), "the service tells nobody what an end returns: the component tells its members itself (toast, row's delete, alignment), through its own sink");
        const auto players = between(server_h, "std::vector<aoc::world::PlayerBodyGroup> event_alignments(const std::string& char_id) override", "gm_hidden(", "the relay's event_alignments");
        CHECK(has(players, "server.event_alignments_of(char_id)"), "a new open of a body draws the events it is in");
    }

    // The service starts and ends events and hands the component the quest its rows are made of; GameServer does neither.
    {
        CHECK(has(service, "events->end(event_key(wagon.params.actor.ObjectId), outcome);") && !has(service, "event_ended"), "CaravanService ends the event on the component, which tells the members");
        CHECK(has(between(service, "void CaravanService::start_event(", "\n}", "CaravanService::start_event"), "events->start(event_key(actor), owner, wagon.params.caravan_guid, wagon.params.quest ? nullptr : &made)"),
              "and starts it with the quest the open will carry, so the owner's row is made of it");
        const auto sources = all_sources(kRoot / "src/net/game_server");
        CHECK(!has(sources, "caravan_event_.start(") && !has(sources, "caravan_event_.end("), "GameServer neither starts nor ends a caravan event");
        CHECK(!has(sources, "rebind_owner("), "nor does it seat an owner again: that is the service's, at the tick that shows the wagon");
    }

    // ClientState: field 8's keys are the quest consumer's, reset with the others; the character's event alignments are the connection's.
    {
        const auto quests = between(client_state, "struct QuestReplication", "QuestReplication quests;", "ClientState's QuestReplication");
        CHECK(has(quests, "aoc::net::ParticipationGroupsReplication participation_groups;"), "field 8's array key is in QuestReplication");
        CHECK(has(client_state, "std::vector<aoc::protocol::emit::Alignment> event_alignments;"), "ClientState holds the event alignments");
        ClientState cs;
        const aoc::protocol::emit::QuestGuid instance{1u, 2u, 3u, 4u};
        const auto array = cs.quests.participation_groups.set(instance, {CaravanEventCodec::kAttackerGroup});
        cs.quests.participation_groups.sent(array);
        CHECK(cs.quests.participation_groups.key() != 0 && cs.quests.participation_groups.holds(instance), "field 8 was sent");
        cs.quests.reset();
        CHECK(cs.quests.participation_groups.key() == 0 && !cs.quests.participation_groups.holds(instance), "a new handshake takes field 8's keys back with the other quest keys");
    }

    // Field 8 goes through the one writer; the alignments reach the connection's own list and the views of its body.
    {
        const auto event = between(caravans, "// ---- The caravan event", "// ---- Turn In", "caravans.inl's caravan event section");
        const auto field = between(event, "bool GameServer::send_caravan_participation_groups(", "void GameServer::caravan_event_alignment_added(", "send_caravan_participation_groups");
        CHECK(has(field, "CaravanEventCodec::participation_groups(array)"), "field 8 is the codec's");
        CHECK(has(field, "fields.push_back({CaravanEventCodec::kParticipationGroupsField, &*field});") && has(field, "send_quest_fields(*cs, client_key, fields, bits)"), "through the quest component's one writer");
        CHECK(!has(field, "send_reliable_blocks("), "never a block of its own, which would number its reliables beside the others'");
        // The HUD row (fields 2 + 4): the codec's writers, the connection's own keys and ReplicationID, the same one writer; the keys move on once the block went; the delete forgets the id.
        const auto rows = between(event, "std::optional<GameServer::CaravanRowFields> GameServer::caravan_row_fields(", "void GameServer::caravan_event_alignment_added(", "the HUD row's fields and senders");
        CHECK(has(rows, "CaravanEventCodec::row_cache(*row.quest, row.copy, player->guid, cache)") && has(rows, "CaravanEventCodec::row_variables(*row.quest, variables)"), "the row is the codec's");
        CHECK(has(rows, "quest_replication_id(cs, row.quest->instance)") && has(rows, "cs.quests.cache_key + 1, static_cast<int32_t>(cs.quests.cache_key)") && has(rows, "cs.quests.variables_key + 1, static_cast<int32_t>(cs.quests.variables_key)"),
              "against the connection's own array keys and the instance's ReplicationID in its quest fields");
        CHECK(has(field, "{{QuestCodec::kQuestCacheField, &held->cache}, {QuestCodec::kVariablesField, &held->variables}}, bits)"), "fields 2 and 4 through the same writer");
        CHECK(has(field, "if (sent && held) caravan_row_sent(*cs);") && has(field, "if (sent) caravan_row_sent(*cs);"), "the keys move on for a block that went");
        const auto row_delete = between(rows, "bool GameServer::remove_caravan_event_row(", "\n}", "remove_caravan_event_row");
        CHECK(has(row_delete, "CaravanEventCodec::row_cache_removed(") && has(row_delete, "CaravanEventCodec::row_variables_removed(") && has(row_delete, "cs->quests.ids.erase(name)"),
              "a row's delete is the codec's, and the connection forgets its ReplicationID once it went");
        CHECK(field.find("fields.push_back({QuestCodec::kQuestCacheField") < field.find("fields.push_back({CaravanEventCodec::kParticipationGroupsField"), "in a merged block fields 2 and 4 come before field 8 (A__SPAWN_caravan_start pkt259)");

        const auto added = between(event, "void GameServer::caravan_event_alignment_added(", "void GameServer::caravan_event_alignment_removed(", "caravan_event_alignment_added");
        CHECK(has(added, "cs->event_alignments.push_back(alignment)") && has(added, "refresh_event_alignments(client_key)"), "an added alignment joins the connection's list and is sent");
        const auto removed = between(event, "void GameServer::caravan_event_alignment_removed(", "bool GameServer::send_caravan_event_toast(", "caravan_event_alignment_removed");
        CHECK(has(removed, "held.erase(") && has(removed, "refresh_event_alignments(client_key)"), "a removed alignment leaves the list and is sent");

        CHECK(has(between(pvp, "std::vector<aoc::protocol::emit::Alignment> GameServer::pawn_alignments(", "event_alignments_of(", "pawn_alignments"), "cs->event_alignments.begin()"),
              "the pawn's list, which the login, the guild, every resend and the pair permissions read, carries the events");
        const auto refresh = between(pvp, "void GameServer::refresh_event_alignments(", "/// The instance timers", "refresh_event_alignments");
        CHECK(has(refresh, "pvp_send_own(client_key)"), "the own AlignmentComponent goes again");
        CHECK(has(refresh, "remote_players_.events_changed(clients_, char_id, event_alignments_of(char_id))"), "and the views of the body");
    }

    // 950 and 951 reach join and leave; the toasts, the rows and the alignments are the component's calls on its sink; a drop is handed to the component.
    {
        const auto event = between(caravans, "// ---- The caravan event", "// ---- Turn In", "caravans.inl's caravan event section");
        const auto join = between(event, "bool GameServer::handle_caravan_event_join(", "bool GameServer::handle_caravan_event_leave(", "handle_caravan_event_join");
        CHECK(has(join, "CaravanEventCodec::read_join_requests(data, data_len, pos, payload_bits)"), "the parameter is read within its bits");
        CHECK(has(join, "caravan_event_.join(client_key, request)"), "950 is CaravanEvent::join");
        CHECK(!has(join, "send_caravan_event_toast") && !has(join, "toasts()"), "the toast is the component's to send, in retail's order (after field 8, before the alignment), not the handler's");
        const auto leave = between(event, "bool GameServer::handle_caravan_event_leave(", "void GameServer::caravan_event_toast(", "handle_caravan_event_leave");
        CHECK(has(leave, "CaravanEventCodec::read_leave_requests(data, data_len, pos, payload_bits)"), "the parameter is read within its bits");
        CHECK(has(leave, "caravan_event_.leave(client_key, instance)"), "951 is CaravanEvent::leave");
        const auto toast = between(event, "void GameServer::caravan_event_toast(", "void GameServer::caravan_event_disconnected(", "caravan_event_toast");
        CHECK(has(toast, "CaravanEventCodec::kToastStartedKey, commission_catalog().toasts().started"), "a joiner is sent Event_Toast_Started, the catalog's record");
        CHECK(!has(toast, "except_key") && !has(toast, "continue;"), "an end tells every member there is and skips none: an owner who is away is no member, so no stale key is addressed (CaravanEvent::disconnected)");
        CHECK(has(toast, "CaravanEventCodec::kToastCompletedKey") && has(toast, "CaravanEventCodec::kToastFailedKey") && has(toast, "commission_catalog().toasts().completed"),
              "Completed or Failed, the catalog's record");
        CHECK(!has(event, "void caravan_event_ended("), "no end is handed to the server any more: the component tells its members");
        const auto dropped = between(event, "void GameServer::caravan_event_disconnected(", "\n}", "caravan_event_disconnected");
        CHECK(dropped.find("cs->event_alignments.clear()") < dropped.find("caravan_event_.disconnected(client_key)"), "the list is emptied before the component sends anything to a leaving connection");
        CHECK(!has(dropped, "caravan_event_toast(") && !has(dropped, "for (") && has(dropped, "caravan_event_.disconnected(client_key);"),
              "the owner's drop ends nothing and tells nobody: the component keeps the event, GameServer has no loop over what it returns");

        const auto join_at = server_cpp.find("handle_caravan_event_join(client_key, data, data_len, pos, payload_bits)");
        const auto leave_at = server_cpp.find("handle_caravan_event_leave(client_key, data, data_len, pos, payload_bits)");
        const auto gm_at = server_cpp.find("else if (channel == 3 && is_gm_rpc(field))");
        CHECK(join_at != std::string::npos && leave_at != std::string::npos && gm_at != std::string::npos, "the dispatch has the 950, the 951 and the GM branch");
        CHECK(join_at < gm_at && leave_at < gm_at, "950 and 951 are answered before the GM-RPC branch");
        CHECK(has(server_cpp, "CaravanEventCodec::kServerSubmitAcceptedQuestJoinRequests") && has(server_cpp, "CaravanEventCodec::kServerSubmitAcceptedQuestLeaveRequests"),
              "by the codec's field numbers");
        const auto drop = between(server_cpp, "caravans_.forget_connection(key);", "aoc::net::forget_connection(", "the drop of a connection in game_server.cpp");
        CHECK(has(drop, "caravan_event_disconnected(key);"), "a dropped connection is handed to the event");
        CHECK(!has(drop, "erase"), "on every departure, a restart of the handshake (erase false) as much as a reap");
    }

    // The relog: the tick that shows a wagon to its owner seats them again, by the character, in the service; a re-handshake on the same key is a drop first and then the same road.
    {
        const auto start = between(service, "void CaravanService::start_event(", "\n}", "CaravanService::start_event");
        const auto owner_at = start.find("const std::string owner = owner_connection(wagon, preferred_owner);");
        const auto rebind_at = start.find("events->rebind_owner(event_key(actor), owner)");
        const auto mode_at = start.find("wagon.mode != VehicleMode::Ground");
        CHECK(owner_at != std::string_view::npos && rebind_at != std::string_view::npos && mode_at != std::string_view::npos, "start_event finds the owner's connection and rebinds the wagon's event to it");
        CHECK(owner_at < rebind_at && rebind_at < mode_at, "the rebind comes after the connection is found and before the mode is looked at: a raft keeps its event across the conversion and is rebound too");
        CHECK(has(start, "if (!owner.empty() && events->rebind_owner("), "and only for a connection that is there");
        const auto finder = between(service, "std::string CaravanService::owner_connection(", "\n}", "CaravanService::owner_connection");
        CHECK(has(finder, "player->guid == wagon.params.owner_guid"), "the connection is found by the character it plays, never by a key a connection once had");
        const auto tick = between(service, "void CaravanService::tick(", "\n}", "CaravanService::tick");
        CHECK(has(tick, "if (owner) start_event(wagon, client_key);"), "the tick that shows a wagon to its owner is where a relog rebinds it");
        CHECK(has(between(tick, "// Pass 2: wagons newly in reach.", "if (owner) start_event(", "the tick's second pass"), "if (views.count(actor)) continue;"), "for a wagon this connection has no view of: a new key and a restarted handshake have none");

        // A re-handshake on the same key: the host is asked to drop the old connection (the same teardown as a reap, record kept) before the sequences, and with them the quest keys and the wagon views, are reset.
        const auto receive = read_source(kRoot / "src/net/game_server/game_server_receive.cpp");
        const auto restarting = between(receive, "void GameServer::on_connection_restarting(const std::string& key)", "\n}", "on_connection_restarting");
        CHECK(has(restarting, "forget_connection_locked(key, false)"), "a re-handshake on a known key is forget_connection_locked with the record kept, which hands the connection to the event");
        const auto handshake = read_source(kRoot / "src/net/connection/handshake_service.h");
        const auto restart_at = handshake.find("host_.on_connection_restarting(key_string);");
        const auto sequences_at = handshake.find("cs.init_sequences(server_seq, client_seq);");
        CHECK(restart_at != std::string::npos && sequences_at != std::string::npos && restart_at < sequences_at, "the drop comes before init_sequences: an owner is never bound to a record whose quest keys are about to be reset");
        const auto sequences = between(client_state, "void init_sequences(int16_t server_seq, int16_t client_seq) {", "crowd_control_sent.clear();", "ClientState::init_sequences");
        CHECK(has(sequences, "quests.reset();") && has(sequences, "caravan_views.reset();"), "init_sequences takes field 8's keys and the wagon views back, so the tick shows the wagon again and field 8 goes as a first send");
    }

    // The toast is retail's, bit for bit.
    toast_matches_retail("launch_a_pkt190", "event_callout_115", CaravanEventCodec::kToastStartedKey, 0x5429e5f2d8620003ULL);
    toast_matches_retail("turnin_event_lance", "event_toast", CaravanEventCodec::kToastCompletedKey, 0x5429e5f2d84d0002ULL);
    toast_matches_retail("kill_failure_lance_pkt391", "failed_toast", CaravanEventCodec::kToastFailedKey, 0x5429e5f2d84d0002ULL);

    std::printf("caravan event wiring: all checks passed\n");
    return 0;
}
