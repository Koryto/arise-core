// ============================================================================
//  net/game_server/game_server_inbound.cpp
//
//  GameServer's inbound members, defined out of line: the walk over every
//  bunch the client sent (`try_parse_bunch`) and the one answer it can queue
//  (`send_client_ack_update_level_visibility`). The declarations are in
//  game_server_inbound.inl, which game_server_receive.inl includes inside the
//  class body. A translation unit of its own (SERVER_SOURCES) since 2026-10-17.
// ============================================================================
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "net/connection/bunch_ch_name_gate.h"
#include "net/connection/volume_question.h"

#include "features/accounts/net/game_token_resolver.h"
#include "features/accounts/wire/nmt_login.h"
#include "net/npc/actor_based_move.h"
#include "net/npc/player_body.h"
#include "net/npc/summoned_mount.h"

namespace {

/// The device an NMT_Login came from (docs/nmt-login-wire.md): the machine id at the end of its UniqueId goes to the session watch as
/// a hash (account.note_device, docs/accounts.md "Devices (migration 114)"). The host name in front of it is dropped here and neither
/// it nor the id is logged. A login from a real account whose UniqueId has no usable id is the [Suspect] device kind: the retail client
/// always sends one. `body` is the NMT payload after the type byte; `account` is ClientState::account (empty and the development account
/// have nothing to ban). A Login split over two bunches is not reassembled (only the first bunch arrives here), so it counts as missing.
void note_login_device(aoc::accounts::SessionWatch& watch, const std::string& who, const std::string& account,
                       const std::vector<uint8_t>& body) {
    if (account.empty() || account == aoc::accounts::kDevAccountId) return;
    const auto login = aoc::accounts::parse_nmt_login(body.data(), body.size());
    const auto id = login ? aoc::accounts::ue_machine_id_of(login->unique_id) : std::nullopt;
    if (!id) {
        aoc::anticheat::report(aoc::anticheat::Kind::device, who, "NMT_Login carries no machine id the device ban can use");
        return;
    }
    watch.note_device(account, aoc::accounts::DeviceKind::UeMachineId,
                      aoc::accounts::device_hash(aoc::accounts::DeviceKind::UeMachineId, *id));
}

/// A rider's own move on its carrier -- a mount, a boat, a wagon -- handed to the detection module's ride judge (module.h `on_ride`, docs/anticheat.md
/// "Vehicles"): the pawn's walk judge never sees these moves, so a client could name any place from the saddle. `ride` names the carrier, its channel and its
/// speeds; the rest is filled here. Called BEFORE anything of the move is written, so that `position_current` is still the place the last move left. True
/// when the move is refused: a mount's Speed finding far over its class's speed (`vehicles.enforce`, `vehicles.correct_ratio`) and the refusal after it; the
/// caller then answers it with the correction back to `ActiveMount::where` and follows nothing of it. Never for a boat or a wagon, nor without the module. `terms` is asked in
/// the build without the module too: it spends the walk's exemption budget (move_exemption.h).
bool judge_vehicle(ClientState& cs, const std::string& key, aoc::net::world_state::WorldState& characters,
                   const aoc::anticheat::AnticheatTuning::Movement& tuned, const aoc::anticheat::MoveTerms& terms, aoc::anticheat::RideMove ride,
                   const aoc::wire::PackedCharacterMove& move, double wall, uint64_t drop_epoch) {
    float stamp = 0;
    std::memcpy(&stamp, &move.timestamp_bits, sizeof(stamp));   // a float of seconds on the wire (MoveStream::take)
    ride.location = move.location;
    ride.mode = move.movement_mode;
    ride.client_ts = stamp;
    ride.wall_s = wall;
    ride.drop_epoch = drop_epoch;
    ride.teleporting = cs.teleport.has_value();
    ride.exempt = terms.exempt;
    ride.placed = cs.position_current;
    return aoc::anticheat::on_ride(cs.anticheat.watch, ride, tuned.gate, tuned.enforce,
                                   [&] { return characters.name_of(key).value_or(key); }, cs.account);
}

}  // namespace

aoc::anticheat::MoveTerms GameServer::move_terms(ClientState& cs, const std::string& key, std::chrono::steady_clock::time_point now) {
    // GM: a GM walking through the world (!noclip) or at a speed multiplier of its own (!setspeed) -- 58 % of the movement lines of the live log of
    // 2026-10-30. SCALE: the sheet's live MoveSpeedMult, which already holds every buff and debuff the effect engine put on the character (a
    // Sprint's +0.20-0.35, design/ability-effects.json:8019-8030; `Character::refresh_sheet` folds `effect_stats_` in) and the GM multiplier.
    struct Seat { bool free = false; float speed = 1.0f; };
    Seat seat;
    if (const auto& cached = cs.move_probe.packet_terms()) {
        seat = {cached->gm_free, cached->move_speed_mult};
    } else if (const auto read = character_states_.read(key, [](const aoc::world::Character& c) {
            return Seat{c.gm_no_clip() || c.gm_speed() != 1.0f, c.move_speed_mult()};
        })) {
        seat = *read;
    }
    // A movement ability: one whose design record has `speed_source` "move" (11 of the 2130) carries the pawn farther than a walk, from its trigger
    // to the later of its hold's end (`max_hold_seconds`) and its animation's end (`animation_seconds`). The server's `last_trigger_live` is not
    // that: a held Charge that the key lets go early ends there (`take_hold_end`) while the client charges on to the animation's end
    // (design/ability-gates.json:151662, AoCAnimEnd 1.8255 s; `BurstInCider`, live 2026-10-30). The slot keeps the ability's id after its end, so
    // the window is read from it. Only an ability that moves THIS character's pawn counts (`ability_moves_own_pawn`: not a pet's lunge, not a
    // creature's), and only for a share of the time (`ExemptBudget`), so pressing it again and again does not keep the judge off.
    bool window = false;
    constexpr auto kLongest = std::chrono::seconds(10);   // OURS: no movement ability runs longer; keeps the lookups to the seconds after a trigger
    if (!seat.free && cs.last_trigger_ability && now - cs.last_trigger_at <= kLongest) {
        const auto* definition = ability_catalog().find(cs.last_trigger_ability);
        if (definition && definition->speed_source == "move") {
            const bool own = character_states_.read(key, [&](const aoc::world::Character& c) {
                                 return aoc::anticheat::ability_moves_own_pawn(definition->class_name, definition->name,
                                                                                c.identity().class_name, cs.active_mount.has_value());
                             }).value_or(false);
            const double seconds = animation_seconds(key, definition, cs.last_trigger_animation);
            window = own && aoc::anticheat::ability_window_open(std::chrono::duration<double>(now - cs.last_trigger_at).count(),
                                                                definition->max_hold_seconds, seconds);
        }
    }
    return aoc::anticheat::make_terms(seat.free, seat.speed, window, cs.anticheat.ability_exempt, steady_seconds(now));
}

int GameServer::try_parse_bunch(const uint8_t* data, size_t data_len,
                    size_t eff_bits, size_t& b,
                    uint64_t* sm_ts_out,
                    const std::string* client_key,
                    const sockaddr_in* client_addr_for_reactive,
                    std::vector<aoc::wire::PackedCharacterMove>* position_moves,
                    bool* client_closed,
                    uint32_t* sm_channel_out,
                    std::vector<aoc::wire::PackedCharacterMove>* elevator_rides,
                    std::vector<aoc::wire::PackedCharacterMove>* ridden_moves,
                    bool accept_movement) {
    int nmt_result = -1;
    // Whether the ride is held (`ride_holds`), asked once for the bunch's mount moves rather than once a move, as the
    // walker's lock is asked once a packet (game_server_receive.cpp).
    std::optional<bool> ride_held;
    if (b + 20 > eff_bits) return -1; // too few bits

    bool b_ctrl = ue5::read_bits(data, data_len, b, 1) != 0;
    bool b_open = false, b_close = false;
    if (b_ctrl) {
        b_open  = ue5::read_bits(data, data_len, b, 1) != 0;
        b_close = ue5::read_bits(data, data_len, b, 1) != 0;
        if (b_close) {
            // ── PM14 (2026-04-28) — variable-length CloseReason ──
            // Per RE of client_routine line 330: AOC reads
            //   (*a2->vtable[50])(a2, &v167, 15)
            // i.e. SerializeInt(MAX=15) which is variable 1-4 bits
            // (typically 4 bits for values 0-7, 3 bits for 7-14).
            // Prior fixed 3-bit read mis-aligned by 1 bit when bClose=1
            // appeared in spliced bunches, cascading into CNSF.
            (void)ue5::read_serialize_int(data, data_len, b, 15);
        }
    }
    // bIsReplicationPaused — always present in C>S; just a flag on the
    // bunch. Per RE of client_routine (UIntrepidNetConnection's bunch
    // parser), this flag is read into v188 bit 2 and used as state, but
    // it does NOT change subsequent bit positions. The 2026-04-27
    // hypothesis that "paused triggers ChSeq" (Round-1) and "paused
    // skips partial sub-flags" (Round-2) were both empirical pattern-
    // matches that happened to fit math but contradict the binary.
    // Reverted on 2026-04-28 after F5 of client_routine / client_routine /
    // client_routine confirmed the bit reads.
    bool b_paused      = ue5::read_bits(data, data_len, b, 1) != 0;
    bool b_reliable    = ue5::read_bits(data, data_len, b, 1) != 0;

    // ChIndex (SerializeIntPacked)
    uint32_t ch_idx = static_cast<uint32_t>(
        ue5::read_sip(data, data_len, b));

    bool b_exports = ue5::read_bits(data, data_len, b, 1) != 0;
    bool b_guids   = ue5::read_bits(data, data_len, b, 1) != 0;
    bool b_partial = ue5::read_bits(data, data_len, b, 1) != 0;

    // ChSequence: 10 bits when bReliable. Confirmed via F5 of
    // client_routine line 590: `if ((v54 & 8) != 0)` where v54 bit 3 IS
    // bReliable. bIsReplicationPaused (v188 bit 2) is NOT in this check.
    uint16_t ch_seq = 0;
    if (b_reliable && b + 10 <= eff_bits)
        ch_seq = static_cast<uint16_t>(ue5::read_bits(data, data_len, b, 10));

    // Partial sub-fields: 3 bits when bPartial (when modern engine
    // version). Confirmed via F5: lines 596-663 of client_routine read
    // bPartialInitial, bPartialCustomExportsFinal (gated by v168 = engine
    // version >= 36), and bPartialFinal. bIsReplicationPaused does NOT
    // gate this read.
    bool b_partial_init = false;
    bool b_partial_final = false;
    if (b_partial && b + 3 <= eff_bits) {
        b_partial_init = ue5::read_bits(data, data_len, b, 1) != 0;
        ue5::read_bits(data, data_len, b, 1); // bPartialCEF
        b_partial_final = ue5::read_bits(data, data_len, b, 1) != 0; // bPartialFinal
    }
    // A reliable partial bunch that is not the first fragment: its
    // payload continues an earlier bunch's content-block/property
    // stream, so it must not be re-parsed as a fresh set of content
    // blocks below (the ch=3 RPC walk and dispatch_client_rpcs both
    // expect a block header at the start of the payload).
    const bool continuation = b_partial && !b_partial_init;
    const bool split_partial = b_partial && !(b_partial_init && b_partial_final);

    spdlog::trace("[GameServer]   Bunch: ctrl={} open={} close={} reliable={} paused={} ch={} exp={} guid={} partial={} chSeq={}",
                 b_ctrl, b_open, b_close, b_reliable, b_paused,
                 ch_idx, b_exports, b_guids, b_partial, ch_seq);

    // ChName — C>S format: bHardcoded flag + packed int, sent whenever
    // (bReliable || bOpen), including a reliable partial continuation.
    // `aoc::net::bunch_carries_ch_name` (net/connection/bunch_ch_name_gate.h)
    // is the one gate this reader and `packet_parser.cpp:88` share, and
    // the one a test can call directly rather than a restatement of it.
    // The prior `(!b_partial || b_partial_init)` term dropped ChName on
    // every reliable continuation bunch, which then misread
    // BunchDataBits from the name's own bits (409+512k instead of the
    // real length).
    //
    // Seen live, C>S: this server's own log of the retail client,
    // 20260924-140430-749364-aoc_server.out:83816, logged
    // "BunchDataBits=2457 looks wrong" with bunch_hex_near_hdr
    // `0d 48 11 33 93 91 a8 cc`. Decoded LSB-first from the reliable
    // bit: reliable=1, ch SIP 0x06=3, exports=0, guids=0, partial=1,
    // chSeq, pinit=0, CEF=0, pfinal=1, bHardcoded=1, name SIP 0xCC (102,
    // NAME_Actor) -- a reliable continuation carrying ChName, exactly
    // as this fix now reads it. 2457 = 1 + (0xCC<<1) + 512*4, the old
    // gate's misread of the name's own bits; the real BunchDataBits at
    // that offset is 1124.
    if (aoc::net::bunch_carries_ch_name(b_reliable, b_open) && b + 1 <= eff_bits) {
        bool b_hardcoded = ue5::read_bits(data, data_len, b, 1) != 0;
        if (b_hardcoded) {
            uint32_t name_idx = static_cast<uint32_t>(
                ue5::read_sip(data, data_len, b));
            spdlog::trace("[GameServer]   ChName: hardcoded index={}", name_idx);
        } else {
            if (b + 32 <= eff_bits) {
                int32_t str_len = static_cast<int32_t>(ue5::read_bits(data, data_len, b, 32));
                if (str_len > 0 && str_len < 256 && b + str_len * 8 <= eff_bits) {
                    std::string ch_name;
                    for (int32_t ci = 0; ci < str_len; ++ci) {
                        char c = static_cast<char>(ue5::read_bits(data, data_len, b, 8));
                        if (c) ch_name += c;
                    }
                    spdlog::info("[GameServer]   ChName: '{}' (FString len={})", ch_name, str_len);
                } else {
                    spdlog::info("[GameServer]   ChName str_len={} (unexpected)", str_len);
                }
            }
        }
    }

    // BunchDataBits: SerializeInt(bits, MaxPacket * 8 = 8224), so 14 bits
    // for bunches under 32 data bits and 13 bits otherwise (ue5_primitives.h).
    if (b + 13 <= eff_bits) {
        const size_t bdb_start = b;
        uint16_t bunch_data_bits = static_cast<uint16_t>(ue5::read_bunch_data_bits(data, data_len, b));
        spdlog::trace("[GameServer]   BunchDataBits={} ({}-bit read)", bunch_data_bits, b - bdb_start);

        size_t bunch_data_start = b; // save position before reading data

        if (bunch_data_bits > 0 && bunch_data_bits <= 16383 && b + bunch_data_bits <= eff_bits) {
            // Classify channel before reliable_receipts drops repeats so a retransmitted ch=0 NMT
            // bunch still counts as control traffic and cannot prematurely unblock SendBootstrap.
            if (client_key) {
                if (ch_idx == 0) saw_control_bunch_ = true;
                else saw_non_control_bunch_ = true;
            }
            // A reliable bunch whose channel sequence ran already is the client's resend of one this server took:
            // it answered a NAK for a packet that arrived after all (net/connection/incoming_receipts.h). Stepped
            // over whole, as UE's receiver drops `ChSequence <= InReliable`. The native receive path only: the
            // relay parses an upstream server's packets and passes no key.
            if (b_reliable && client_key && client_addr_for_reactive) {
                bool repeat = false;
                {
                    std::lock_guard<std::mutex> lk(client_mu_);
                    if (auto* it = clients_.find(*client_key)) repeat = !it->reliable_receipts.take(ch_idx, ch_seq);
                }
                if (repeat) {
                    spdlog::info("[C>S-PARSE] ch={} chSeq={} came again ({} bits): already run, dropped", ch_idx,
                                 ch_seq, bunch_data_bits);
                    b = bunch_data_start + bunch_data_bits;
                    return nmt_result;
                }
            }
            // First byte of bunch payload = NMT message type (for control channel)
            if (ch_idx == 0 && bunch_data_bits >= 8) {
                uint8_t nmt_type = static_cast<uint8_t>(ue5::read_bits(data, data_len, b, 8));
                nmt_result = nmt_type;
                spdlog::info("[GameServer]   >>> NMT Type: {} ({})",
                             nmt_type, aoc::net::nmt_name(nmt_type));

                // Dump NMT payload
                size_t nmt_rem = bunch_data_bits - 8;
                std::vector<uint8_t> nmt_bytes;
                if (nmt_rem > 0) {
                    size_t nmt_end = bunch_data_start + bunch_data_bits;
                    size_t save_b = b;
                    while (save_b + 8 <= nmt_end) {
                        nmt_bytes.push_back(static_cast<uint8_t>(ue5::read_bits(data, data_len, save_b, 8)));
                    }
                    // NMT_Login carries the host name and the machine id (docs/nmt-login-wire.md): its length only, never its bytes.
                    if (nmt_type == aoc::net::nmt::Login)
                        spdlog::info("[GameServer]   NMT payload ({}B): (Login, not logged)", nmt_bytes.size());
                    else
                        spdlog::info("[GameServer]   NMT payload ({}B): {}",
                                     nmt_bytes.size(), ue5::hex_dump(nmt_bytes.data(), nmt_bytes.size(), 128));
                }

                // What the account system is told of this connection (native mode only; the replay path reads nothing). Each part is off without the grant on its
                // function: the device ban's signal (account.note_device), the account behind the connection's [Suspect] reports (they count per account for
                // account.note_suspects, anticheat/suspect.h), and the probation facts, asked for ahead of the first trade or sale (account.probation_of).
                if (client_key && config_.native_mode && nmt_type == aoc::net::nmt::Login && session_watch_) {
                    std::string account;
                    {
                        std::lock_guard<std::mutex> lk(client_mu_);
                        if (const auto* it = clients_.find(*client_key)) account = it->account;
                    }
                    if (account != aoc::accounts::kDevAccountId) aoc::anticheat::bind_account(*client_key, account);
                    session_watch_->note_probation(account);
                    if (session_watch_->devices_enabled()) note_login_device(*session_watch_, *client_key, account, nmt_bytes);
                }

                // ── Session H.1: route this NMT to LiveWorld's dispatcher ──
                // The legacy reply path (HandshakeService, state machine
                // in the outer scope) still runs; this is additive
                // observation only. `client_key` is optional (nullptr
                // when called outside recv context).
                if (client_key) {
                    maybe_dispatch_nmt_to_live_world(*client_key, nmt_type, nmt_bytes);
                }
                // The client could not build a mount this server opened: without
                // recovery the player stays possessed by an actor that does not
                // exist -- "LoadingScreen: ... No valid pawn", for good (the
                // Horse, live 2026-09-22). Give the character back and put the
                // mount away.
                if (client_key && nmt_type == aoc::net::nmt::ActorChannelFailure && nmt_bytes.size() >= 4) {
                    const uint32_t failed = static_cast<uint32_t>(nmt_bytes[0]) |
                                            static_cast<uint32_t>(nmt_bytes[1]) << 8 |
                                            static_cast<uint32_t>(nmt_bytes[2]) << 16 |
                                            static_cast<uint32_t>(nmt_bytes[3]) << 24;
                    if (aoc::net::is_mount_channel(failed)) {
                        std::lock_guard<std::mutex> lk(client_mu_);
                        auto* it = clients_.find(*client_key);
                        if (it && it->active_mount && it->active_mount->channel == failed) {
                            spdlog::warn("[Mount] The client could not spawn {} on channel {}",
                                         it->active_mount->name, failed);
                            desummon_mount(*it, *client_key, "the client could not spawn it");
                        }
                    } else if (aoc::net::is_boat_channel(failed)) {
                        std::lock_guard<std::mutex> lk(client_mu_);
                        if (auto* it = clients_.find(*client_key)) boat_channel_failed(*it, *client_key, failed);  // boats.inl
                    }
                }
            } else {
                // ── Game channel payload — extract and log bytes ──────
                // This is where ServerMove, chat RPCs, and all client
                // game data live.  Dumping it lets us reverse the RPC
                // format without a separate protocol observations tool.
                inbound_scratch_.reset_bunch();
                auto& payload_bytes = inbound_scratch_.payload_bytes;
                const size_t payload_end = bunch_data_start + bunch_data_bits;
                aoc::net::SulvScanner::extract_bunch_bytes(
                    data, data_len, bunch_data_start, bunch_data_bits, payload_bytes);

                // Reliable control-channel bunches carry client RPC requests
                // (storage events, possession); keep them complete for decoding.
                if (spdlog::should_log(spdlog::level::trace)) {
                    const size_t dump_limit = (ch_idx == 3 && b_reliable) ? 2048 : 128;
                    spdlog::trace("[C>S] ch={} bits={} bytes={} open={} close={} reliable={} chSeq={} | {}",
                                 ch_idx, bunch_data_bits, payload_bytes.size(),
                                 b_open, b_close, b_reliable, ch_seq,
                                 ue5::hex_dump(payload_bytes.data(), payload_bytes.size(), dump_limit));
                }

                using DecodedRpcContentBlock = aoc::net::InboundRpcContentBlock;
                auto& rpc_content_blocks = inbound_scratch_.rpc_content_blocks;
                if (ch_idx == 3 && b_reliable && bunch_data_bits >= 18 && !continuation) {
                    size_t cb = bunch_data_start;
                    while (cb + 18 <= payload_end && rpc_content_blocks.size() < 8) {
                        const size_t block_start = cb;
                        const bool has_rep_layout =
                            ue5::read_bits(data, data_len, cb, 1) != 0;
                        const bool is_actor =
                            ue5::read_bits(data, data_len, cb, 1) != 0;
                        if (has_rep_layout || !is_actor) break;

                        const uint64_t cb_payload_bits =
                            ue5::read_sip(data, data_len, cb);
                        const size_t payload_start = cb;
                        if (cb_payload_bits == 0
                            || payload_start + cb_payload_bits > payload_end) {
                            break;
                        }

                        // Field header: WriteIntWrapped(FieldNetIndex, MaxIndex + 1)
                        // against the live PlayerController cache (docs/storage-events-wire.md).
                        size_t inner = payload_start;
                        const uint32_t field_index =
                            ue5::read_serialize_int(data, data_len, inner, kControllerFieldMax + 1);

                        rpc_content_blocks.push_back(DecodedRpcContentBlock{
                            field_index, cb_payload_bits, block_start, payload_start });
                        cb = payload_start + cb_payload_bits;
                        if (cb <= block_start) break;
                    }

                    if (!rpc_content_blocks.empty()) {
                        std::string handles;
                        for (size_t i = 0; i < rpc_content_blocks.size(); ++i) {
                            if (i) handles += ", ";
                            handles += spdlog::fmt_lib::format(
                                "field {} ({}) payload_bits={} block@{} payload@{}",
                                rpc_content_blocks[i].handle,
                                aoc::net::rpc::NetFunctionTable::describe(rpc_content_blocks[i].handle),
                                rpc_content_blocks[i].payload_bits,
                                rpc_content_blocks[i].block_bit_start,
                                rpc_content_blocks[i].payload_bit_start);
                        }
                        spdlog::info("[C>S-RPC] ch=3 reliable content-blocks: {}",
                                     handles);
                    }
                }
                // Reactive path, like the ClientRestart trigger below: the
                // parser runs without client_mu_, so take it here.
                // Channels 3 and 19 carry the RPCs this server answers.
                // A mount's own channel is looked at as well, reliable or
                // not: what the client says about the actor it drives is
                // the only way to see why it will not move (docs/mounts.md).
                // A pet's channel carries the pet bar's presses (a reliable
                // ServerSendPetCommand called on the pet).
                const bool mount_channel = aoc::net::is_mount_channel(ch_idx) || aoc::net::is_boat_channel(ch_idx);
                // A trade wagon's channel is looked at the same way while its driver drives it (docs/caravans.md
                // M7.2): the ability triggers on its AbilityComponent are what it says there besides its moves.
                // Only the channel of the wagon the connection drives -- `drives` is asked under the lock, and the
                // rest of the population range is every other creature's, which the client never speaks on.
                const bool population_channel = ch_idx >= aoc::net::kPopulationFirstChannel;
                if ((b_reliable || mount_channel || population_channel) &&
                    (ch_idx == 3 || ch_idx == kPawnChannel || mount_channel || population_channel ||
                     aoc::net::is_pet_channel(ch_idx))
                    && client_key && client_addr_for_reactive) {
                    std::lock_guard<std::mutex> lk(client_mu_);
                    auto cit = clients_.find(*client_key);
                    if (cit && (!population_channel || caravans_.drives(*client_key, ch_idx))) {
                        if (!split_partial) {
                            cit->inbound_partials.drop(ch_idx);
                            dispatch_client_rpcs((*cit), *client_addr_for_reactive, *client_key, ch_idx,
                                                 data, data_len, bunch_data_start, payload_end);
                        } else if (!b_guids) {
                            if (auto full = cit->inbound_partials.feed(
                                    ch_idx, b_reliable, ch_seq, b_partial_init, b_partial_final,
                                    data, data_len, bunch_data_start, bunch_data_bits)) {
                                dispatch_client_rpcs((*cit), *client_addr_for_reactive, *client_key, ch_idx,
                                                     full->bytes.data(), full->bytes.size(), 0, full->bits);
                            }
                        }
                    }
                }

                // ── GUID-resolve sniffer ─────────────────────────────
                // When the client sees an S>C bunch referencing a
                // NetGUID it hasn't cached, UE's UPackageMapClient
                // replies with a C>S bunch carrying bGuids=true (and
                // usually bPartial=true for multi-segment path tables)
                // containing one or more unresolved package paths as
                // FStrings.  We can't decode the full Intrepid GUID
                // framing yet, but we CAN scan the payload for
                // printable-ASCII runs that look like UE asset paths
                // ("/Game/...", "/Script/...", "/Engine/...", etc.)
                // and dedupe them across the session.  The resulting
                // list is the exact set of references the client
                // cannot resolve — i.e., the shopping list for
                // whichever GUID-resolution path we build next.
                if (b_guids) {
                    // Per-process dedup set for UE asset paths observed
                    // in unresolved-GUID bunches — used only by the
                    // diagnostic logging below.  Bounded at 2048 entries
                    // so a long-lived multi-client server can't grow it
                    // without limit; at cap we stop inserting (keeps
                    // previous observations, drops new ones).  Not a
                    // per-client structure on purpose: duplicate paths
                    // across clients aren't interesting.
                    static constexpr size_t kSeenPathsCap = 2048;
                    static std::unordered_set<std::string> seen_paths;
                    static std::mutex seen_paths_mu;
                    // Sweep the payload for ASCII runs of length >=6
                    // starting with '/' and consisting of path chars.
                    auto is_path_char = [](uint8_t c) {
                        return (c >= 'A' && c <= 'Z')
                            || (c >= 'a' && c <= 'z')
                            || (c >= '0' && c <= '9')
                            || c == '/' || c == '_' || c == '.'
                            || c == '-' || c == '+' || c == ':';
                    };
                    size_t i = 0;
                    while (i < payload_bytes.size()) {
                        if (payload_bytes[i] != '/') { ++i; continue; }
                        size_t j = i;
                        while (j < payload_bytes.size()
                               && is_path_char(payload_bytes[j])) ++j;
                        size_t run_len = j - i;
                        if (run_len >= 6) {
                            std::string p(reinterpret_cast<const char*>(&payload_bytes[i]), run_len);
                            bool is_new = false;
                            {
                                std::lock_guard<std::mutex> lk(seen_paths_mu);
                                if (seen_paths.size() < kSeenPathsCap) {
                                    is_new = seen_paths.insert(p).second;
                                }
                            }
                            if (is_new) {
                                // Context bytes before the string help
                                // documented the GUID framing
                                // (packed int id, flags, FString len).
                                size_t ctx_start = (i >= 11) ? (i - 11) : 0;
                                std::vector<uint8_t> ctx(payload_bytes.begin() + ctx_start,
                                                         payload_bytes.begin() + i);
                                spdlog::warn("[GUID-SNIFF] NEW path (ch={} bits={}): "
                                             "'{}'  prefix_hex=[{}]  ({} unique so far)",
                                             ch_idx, bunch_data_bits, p,
                                             ue5::hex_dump(ctx.data(), ctx.size(), 32),
                                             (int)seen_paths.size());
                            } else {
                                spdlog::debug("[GUID-SNIFF] dup path (ch={}): '{}'",
                                              ch_idx, p);
                            }
                        }
                        i = (j > i) ? j : (i + 1);
                    }
                }

                // ── Road A — Phase B.0d (2026-04-26) ────────────────
                // Recognizer: ServerNotifyLoadedWorld (post-streaming
                // RPC the client sends once World Partition Streaming
                // hits 100%).  Without our reply (ClientRestart) the
                // client gets stuck on the loading screen.
                //
                // RPC name "ServerNotifyLoadedWorld" was confirmed via
                // wire-spec decomp (client_routine — UFunction registrar) and
                // its parameter "WorldPackageName" (FName).  The client
                // emits this as a reliable bunch on the PC channel
                // (ch=3) carrying the FName as an FString payload that
                // expands to "/Game/Levels/Verra_World_Master/Verra_World_Master".
                //
                // The FString is bit-packed inside the bunch and lands
                // at a non-byte-aligned offset, so when payload_bytes[]
                // reads it byte-aligned each character ends up shifted
                // 1 bit.  Hence the signature `5E 8E C2 DA CA` =
                // ('/'<<1) ('G'<<1) ('a'<<1) ('m'<<1) ('e'<<1).
                //
                // We also try the unshifted signature in case alignment
                // happens to land byte-aligned for any reason.
                //
                // This is OBSERVABILITY ONLY — it logs a loud line to
                // help us correlate timing with the WorldBootstrap
                // emission.  Reactive emission of ClientRestart will be
                // wired in a follow-up commit once we know exactly when
                // the client expects it.
                if (b_reliable && payload_bytes.size() >= 32) {
                    // Signatures for "/Game/Levels" — first 12 bytes is
                    // enough to be unique.  Each entry is 12 bytes.
                    static constexpr uint8_t kSigShifted[12] = {
                        0x5E, 0x8E, 0xC2, 0xDA, 0xCA,  // "/Game"
                        0x5E, 0x98, 0xCA, 0xEC, 0xCA, 0xD8, 0xE6  // "/Levels"
                    };
                    static constexpr uint8_t kSigDirect[12] = {
                        '/', 'G', 'a', 'm', 'e',
                        '/', 'L', 'e', 'v', 'e', 'l', 's'
                    };
                    bool found_shifted = false, found_direct = false;
                    size_t found_offset = 0;
                    if (payload_bytes.size() >= sizeof(kSigShifted)) {
                        for (size_t s = 0; s + sizeof(kSigShifted) <= payload_bytes.size(); ++s) {
                            if (std::memcmp(&payload_bytes[s], kSigShifted, sizeof(kSigShifted)) == 0) {
                                found_shifted = true; found_offset = s; break;
                            }
                            if (std::memcmp(&payload_bytes[s], kSigDirect, sizeof(kSigDirect)) == 0) {
                                found_direct = true; found_offset = s; break;
                            }
                        }
                    }
                    size_t snlw_block_count = 0;
                    for (const auto& block : rpc_content_blocks) {
                        // Live 2026-06-11 SNLW-class requests decode as an
                        // 816-bit RPC content block.  The inner handle has
                        // shifted across hypotheses, so require the
                        // ServerNotifyLoadedWorld path signature plus the
                        // structural block size rather than a stale handle.
                        if (block.payload_bits == 816u)
                            ++snlw_block_count;
                    }
                    if ((found_shifted || found_direct) && snlw_block_count > 0) {
                        // Hex-dump first 16 bytes (function ID + FName
                        // header — useful for further RE).
                        std::string hdr_hex;
                        for (size_t k = 0; k < std::min<size_t>(16, payload_bytes.size()); ++k) {
                            if (k) hdr_hex += ' ';
                            hdr_hex += spdlog::fmt_lib::format("{:02x}", payload_bytes[k]);
                        }
                        // Debug, not a warning: every level load of every client sends one (4 058 of the
                        // 5 000 warnings in Loki on 2026-10-11, docs/metrics.md "Logs").
                        spdlog::debug("[NMT-DETECT] ★ ServerNotifyLoadedWorld DETECTED "
                                      "(ch={} chSeq={} bytes={} bits={} sig={} offset={} "
                                      "blocks={}) "
                                      "hdr=[{}]",
                                      ch_idx, ch_seq, payload_bytes.size(), bunch_data_bits,
                                      found_shifted ? "shifted" : "direct", found_offset,
                                      snlw_block_count,
                                      hdr_hex);

                        // ── Road A — Phase B.0e (2026-04-26) ─────────────
                        // REACTIVE EMIT: re-send the captured ClientRestart
                        // bunch.  Per replay scan, captured pkt #134 is a
                        // ch=3 reliable bunch with bdb=128 bits = 16 bytes
                        // = exactly one FIntrepidNetGUID — the canonical
                        // shape of `ClientRestart(NewPawn)` from wire analysis decomp
                        // of client_routine (APlayerController::ClientRestart
                        // calls ProcessRemoteFunction with one Pawn param).
                        //
                        // Idempotent: only fire once per client (suppress
                        // re-emission if the client retries the request
                        // before the previous emit has had time to apply).
                        // Tracked per-client-key in a static set under a
                        // mutex.
                        //
                        // Empirically the client sends ServerNotifyLoadedWorld
                        // ~4s into our bootstrap.  WorldBootstrap also emits
                        // pkt #134 around t=3.4s as part of its plan walk —
                        // but that's BEFORE the client requests it.  Re-
                        // emitting on detection ensures the client gets it
                        // exactly when expected.
                        // ── Road A — Phase B.0f ─────────────────────────
                        // Native ClientRestart emit using RE'd wire index.
                        // Hypothesis from wire protocol analysis:
                        //   ClientRestart wire index = 31 (RPC table pos 26 + 5 reserved)
                        // Validated against ServerNotifyLoadedWorld (table pos 62 + 5 = 67,
                        // matches captured byte 0x86 = (67<<1)|0).
                        //
                        // Pawn parameter: use the captured PC NetGUID 10341530
                        // as a placeholder.  For best results we'd use the
                        // actual captured Pawn NetGUID extracted from the
                        // spliced pkt#78, but that requires bit-level decode
                        // we haven't done yet.  If function index 31 is right,
                        // the client will at least process the bunch.
                        // ── Phase B.0p4 (2026-04-28 PM) ──────────────
                        // REACTIVE EMIT RE-ENABLED.
                        //
                        // Splice-only test (B.0p3) confirmed the
                        // captured pkt#134 splice does NOT trigger
                        // AcknowledgePossession on the client — the
                        // client receives the Pawn (it sends
                        // ServerMove on ch=3) but its
                        // AcknowledgedPawn pointer stays null,
                        // causing the "AAoCPlayerController - No
                        // valid pawn" loading-screen loop.
                        //
                        // The pkt#78 v3 fix (skip ch=0 bunch[1])
                        // means NetGUID 88 is now correctly
                        // registered on the client.  Once we've
                        // shipped pkt#78 (cs.pkt78_emitted=true) it's
                        // safe to fire a fresh native ClientRestart
                        // referencing NetGUID 88 — the client's
                        // PackageMap can resolve it and
                        // AcknowledgePossession() will fire,
                        // populating AcknowledgedPawn.
                        //
                        // Idempotent per-client via
                        // cs.reactive_clientrestart_sent so we don't
                        // re-emit on every SNLW retry.
                        if (client_key && client_addr_for_reactive) {
                            bool should_emit = false;
                            {
                                std::lock_guard<std::mutex> lk(client_mu_);
                                auto cit = clients_.find(*client_key);
                                if (cit) {
                                    ClientState& cs = (*cit);
                                    if (cs.pkt78_emitted &&
                                        !cs.reactive_clientrestart_sent) {
                                        should_emit = true;
                                        cs.reactive_clientrestart_sent = true;
                                    } else if (!cs.pkt78_emitted) {
                                        spdlog::info("[NMT-DETECT] reactive "
                                            "ClientRestart deferred — pkt#78 "
                                            "not yet emitted (NetGUID 88 not "
                                            "registered on client)");
                                    } else {
                                        spdlog::debug("[NMT-DETECT] reactive "
                                            "ClientRestart already sent — "
                                            "ignoring SNLW retry");
                                    }
                                }
                            }
                            if (should_emit) {
                                // ── PM26 (2026-04-29) — DEFER to post-bootstrap ──
                                // Native CR now fires from on_world_bootstrap_complete
                                // where tracker is stable.  See PM26 notes there.
                                // Reset the flag so the post-bootstrap handler can fire.
                                {
                                    std::lock_guard<std::mutex> lk(client_mu_);
                                    auto cit = clients_.find(*client_key);
                                    if (cit)
                                        cit->reactive_clientrestart_sent = false;
                                }
                                spdlog::info("[NMT-DETECT] reactive emit DEFERRED "
                                    "(PM26) — native CR will fire post-bootstrap");
                                (void)client_addr_for_reactive;
                                goto pm26_skip_old_fire;
                            }
                            if (false) {
                                // ── PM25 (legacy, never reached after PM26) — kept for ref ──
                                //
                                // The pawn_idx fuzz in send_client_restart_native cycles
                                // through 6 NetGUID candidates from scan_actor_opens_pm24.py.
                                // PM24 single-fire test #1 (pkt62 ch=14) didn't trigger
                                // possession.  Rather than restart server 5 more times,
                                // fire all 6 in rapid succession from this single SNLW
                                // detection.  The right NetGUID will trigger
                                // ServerAcknowledgePossession; wrong ones are silently
                                // dropped by the client.
                                //
                                // KNOWN CONCERN — replay vs native chSeq conflict:
                                //   PM11 used kMinChSeqForCR=1000 to skip past PC chain
                                //   (chSeq 954-985).  But UE5 reliable channels need
                                //   STRICTLY contiguous chSeq.  If our 1000 jumps over
                                //   986-999, the client queues our bunch waiting for the
                                //   missing chSeq values that never arrive → never processed.
                                //
                                //   This may be why ALL native CR attempts in PM7-PM24
                                //   silently failed (queued, not processed).
                                //
                                //   The send_client_restart_native function still uses
                                //   the floor; for now we assume the client tolerates the
                                //   gap (or that we're past 1000 anyway by SNLW time).
                                //   If this fuzz fails, next step is to revise chSeq logic
                                //   to use exact tracker+1 with all-bunches walking.
                                //
                                // Fire all 6 candidates (loop in send_client_restart_native
                                // wraps via pawn_idx % count; each call advances pawn_idx).
                                spdlog::warn("[NMT-DETECT] → reactive emit ENABLED "
                                    "(PM25) — firing ALL 6 Pawn NetGUID candidates rapidly");
                                bool any_sent = false;
                                for (int i = 0; i < 6; ++i) {
                                    bool ok = send_client_restart_native(
                                        *client_key,
                                        *client_addr_for_reactive,
                                        /*pawn_obj_id=*/0,    // overridden by pawn_idx fuzz
                                        /*pawn_server_id=*/0,
                                        /*pawn_randomizer=*/0);
                                    if (ok) any_sent = true;
                                    // Small spdlog buffer flush between sends
                                }
                                if (!any_sent) {
                                    spdlog::warn("[NMT-DETECT] reactive "
                                        "ClientRestart all sends FAILED");
                                    std::lock_guard<std::mutex> lk(client_mu_);
                                    auto cit = clients_.find(*client_key);
                                    if (cit)
                                        cit->reactive_clientrestart_sent = false;
                                }
                            }
                            pm26_skip_old_fire:;
                        }
                    }
                }

                // ── Road A — Phase B.0h (2026-04-26) ────────────────
                // Recognizer: ServerCheckClientPossession.
                //
                // from wire analysis decomp of client_routine
                // (APlayerController::ClientRestart_Implementation),
                // when ClientRestart is invoked with a NULL Pawn
                // parameter (because the NetGUID we sent doesn't
                // resolve client-side), the client immediately fires
                // `ServerCheckClientPossession` RPC back to the server.
                //
                // This gives us a UNIQUE OBSERVABLE: if our fuzz
                // burst includes a ClientRestart with the right
                // function index but wrong Pawn NetGUID, the client
                // sends ServerCheckClientPossession.  Detecting this
                // confirms our function index is correct — we just
                // need a valid Pawn NetGUID.
                //
                // The RPC is very small: ch=3 reliable, no parameters.
                // Per our table, ServerCheckClientPossession is at
                // RPC#58 (table pos 116 alphabetically, +5 reserved)
                // = wire index 63 → varint byte (63 << 1) = 0x7E.
                //
                // We detect it by signature: a small ch=3 reliable
                // bunch with the function index byte 0x7E early in
                // payload.  Conservative match: bunch_data_bits in
                // 8-50 range AND first byte == 0x7E.
                if (b_reliable && ch_idx == 3 && !b_partial && !b_exports
                    && rpc_content_blocks.empty()
                    && bunch_data_bits >= 8 && bunch_data_bits <= 16384
                    && payload_bytes.size() >= 1) {
                    const uint8_t fb = payload_bytes[0];
                    // SerializeIntPacked carries seven payload bits per byte
                    // with bit0 as the continuation flag, so `fb >> 1` is the
                    // whole index only while it stays below 128. Every index
                    // in AAoCPlayerController's block is larger than that --
                    // including all 134 ServerGM* commands -- and used to be
                    // truncated to its low seven bits here, which is why GM
                    // clicks arrived looking like small stock indices.
                    // docs/classnetcache-field-index.md has the derivation.
                    size_t sip_off = 0;
                    const uint32_t wire_idx = static_cast<uint32_t>(
                        ue5::read_sip(payload_bytes.data(), payload_bytes.size(), sip_off));
                    const std::string rpc_field =
                        aoc::net::rpc::NetFunctionTable::describe(wire_idx);
                    const char* rpc_name = nullptr;
                    bool is_success = false, is_fail = false;
                    bool is_request_init_char = false;  // PM28
                    switch (wire_idx) {
                    // PM107 (2026-05-04) — wire_idx=111 confirmed from wire analysis RE of
                    // AOC PlayerController function table at protocol-ref (16-byte
                    // stride): index 111 = ServerAcknowledgePossession.  Original
                    // guess at case 59 was unverified.  Empirical confirmation:
                    // captured logs show wire_idx=111 firing chSeq immediately after
                    // ClientRestart RPC (handle=45) reaches the client, which is the
                    // exact UE5 possession-handshake response.
                    // CONTRADICTED (2026-09-08): the anchored table puts 111 in
                    // AAoCPlayerController's block as ClientDeliverQuestJoinRequests,
                    // a client-bound RPC the client would never send. 111 was read
                    // with the truncating decoder above, so the real index was
                    // 111 + 128k. Kept only so the old log line still appears;
                    // trust the named field, not this case.
                    case 111: rpc_name = "ServerAcknowledgePossession (★ SUCCESS — ClientRestart worked!)"; is_success = true; break;
                    // 59 is ServerAcknowledgePossession under the four captured
                    // client->server bunches (0x76/0x7E/0x80/0x86 = 59/63/64/67),
                    // which is the anchor the table is built on -- not a guess.
                    case 59: rpc_name = "ServerAcknowledgePossession (anchored table; supersedes the 111 case)"; is_success = true; break;
                    case 60: rpc_name = "?? wire_idx=60 (was: ServerBlockPlayer guess)"; break;
                    case 61: rpc_name = "?? wire_idx=61 (was: ServerCamera guess)"; break;
                    case 62: rpc_name = "?? wire_idx=62 (was: ServerChangeName guess)"; break;
                    case 63: rpc_name = "?? wire_idx=63 (was: ServerCheckClientPossession guess)"; break;
                    case 64: rpc_name = "?? wire_idx=64 (was: ServerCheckClientPossessionReliable guess)"; break;
                    case 65: rpc_name = "?? wire_idx=65 (was: ServerExecRPC guess)"; break;
                    case 66: rpc_name = "?? wire_idx=66 (was: ServerMutePlayer guess)"; break;
                    case 67: rpc_name = "ServerNotifyLoadedWorld (empirical — chSeq pattern + 834-bit shape)"; break;
                    case 68: rpc_name = "?? wire_idx=68 (was: ServerPause guess)"; break;
                    case 69: rpc_name = "?? wire_idx=69 (was: ServerRestartPlayer guess)"; break;
                    // Neighbouring slots from the empirically-correct table at
                    // protocol-ref (1-indexed entry 112, 113, 114 for these):
                    case 112: rpc_name = "ServerBlockPlayer"; break;
                    case 113: rpc_name = "ServerCamera"; break;
                    case 110: rpc_name = "SendToConsole"; break;
                    // PM28 (2026-04-29) — recognize potential RequestInitializeCharacter
                    // candidates.  Exact wire_idx unknown; we fuzz a small range.
                    // Strong candidates based on alphabetical position + 5_reserved offset:
                    //   ServerRequestInitializeCharacter expected to be a server RPC
                    //   somewhere in 70-90 wire_idx range (alphabetical R-).
                    case 75: rpc_name = "?? wire_idx=75 (large RPC — possibly ServerRequestInitializeCharacter)"; is_request_init_char = true; break;
                    case 70: case 71: case 72: case 73: case 74:
                    case 76: case 77: case 78: case 79: case 80:
                    case 81: case 82: case 83: case 84: case 85:
                        rpc_name = "?? possible Server* character RPC"; is_request_init_char = (bunch_data_bits > 200); break;
                    default: break;
                    }
                    if (is_success) {
                        spdlog::warn("[NMT-DETECT] 🎉🎉🎉 {} (ch=3 chSeq={} bdb={} byte=0x{:02x})",
                                      rpc_name, ch_seq, bunch_data_bits, fb);
                    } else if (is_fail) {
                        spdlog::warn("[NMT-DETECT] ★★★ {} (ch=3 chSeq={} bdb={} byte=0x{:02x}) — "
                                      "DIAGNOSTIC: function index RIGHT for ClientRestart but "
                                      "Pawn NetGUID we sent doesn't resolve. Need captured Pawn GUID.",
                                      rpc_name, ch_seq, bunch_data_bits, fb);
                    } else if (rpc_name) {
                        spdlog::warn("[NMT-DETECT] {} (chSeq={} bdb={} byte=0x{:02x} wire_idx={})",
                                      rpc_name, ch_seq, bunch_data_bits, fb, wire_idx);
                    } else {
                        spdlog::info("[NMT-DETECT] unrecognized ch=3 RPC (chSeq={} bdb={} "
                                      "first_byte=0x{:02x} → wire_idx={}) — {}",
                                      ch_seq, bunch_data_bits, fb, wire_idx, rpc_field);
                    }
                    if (aoc::net::rpc::NetFunctionTable::is_gm_command(wire_idx)) {
                        spdlog::warn("[NMT-DETECT] ★ GM command inbound: {} "
                                      "(chSeq={} bdb={} wire_idx={})",
                                      rpc_field, ch_seq, bunch_data_bits, wire_idx);
                    }

                    // ── PM28 (2026-04-29) — extract FName CharacterName for response ──
                    if (is_request_init_char && client_key && client_addr_for_reactive
                        && payload_bytes.size() >= 8) {
                        // Try to extract the FName parameter that follows the dispatch byte.
                        // Wire format (CALV-style soft FName):
                        //   [8 bits] dispatch byte
                        //   [1 bit]  bHardcoded
                        //   if !bHardcoded:
                        //     [32 bits] FString length (incl NUL)
                        //     [N×8] ASCII chars
                        //     [8 bits] NUL
                        //     [32 bits] FName Number suffix
                        //   else:
                        //     [SIP] EName index
                        std::string extracted_name;
                        bool extracted = false;
                        // Read after dispatch byte at bit-offset 8 of payload
                        size_t pp = bunch_data_start + 8;
                        const size_t pend = bunch_data_start + bunch_data_bits;
                        if (pp + 1 <= pend) {
                            bool b_hard = ::ue5::read_bits(data, data_len, pp, 1) != 0;
                            if (!b_hard && pp + 32 <= pend) {
                                int32_t slen = static_cast<int32_t>(
                                    ::ue5::read_bits(data, data_len, pp, 32));
                                if (slen > 0 && slen <= 64 && pp + (size_t)slen * 8 <= pend) {
                                    for (int i = 0; i < slen - 1; ++i) {  // skip trailing NUL
                                        char c = static_cast<char>(
                                            ::ue5::read_bits(data, data_len, pp, 8));
                                        if (c >= 0x20 && c <= 0x7e) extracted_name += c;
                                    }
                                    if (!extracted_name.empty()) extracted = true;
                                }
                            }
                        }
                        if (extracted) {
                            spdlog::warn("[PM28] ★★ Recognized RequestInitializeCharacter — "
                                         "CharacterName='{}' (from C>S wire_idx={})",
                                         extracted_name, wire_idx);
                            // Fire ClientInitializeCharacter response with the extracted name
                            std::string keystr = *client_key;
                            sockaddr_in addr_copy = *client_addr_for_reactive;
                            std::string name_copy = extracted_name;
                            // Don't hold any locks — release will be done in caller path
                            send_client_initialize_character_native(
                                keystr, addr_copy, name_copy);
                        } else {
                            spdlog::info("[PM28] possible RequestInitializeCharacter "
                                         "(wire_idx={} bdb={}) but couldn't extract FName",
                                         wire_idx, bunch_data_bits);
                        }
                    }
                }

                // ── Road A — Phase B.0d ─────────────────────────────
                // Recognizer: ServerUpdateLevelVisibility — client
                // tells us about each streaming chunk it has loaded.
                // Sent as unreliable partial bunches on synthetic-channel
                // numbers (ch=5377+) carrying a plain-ASCII "_Generated_/..."
                // path payload.  Without our ACK
                // (ClientAckUpdateLevelVisibility) the client may NOT
                // consider the chunk "ready" from the server's view,
                // which can block ClientRestart fully taking effect.
                //
                bool structured_sulv_found = false;
                const bool may_have_sulv = rpc_content_blocks.empty()
                    && bunch_data_bits >= 160
                    && payload_bytes.size() >= 32
                    && aoc::net::SulvScanner::may_contain_generated_marker(
                        data, data_len, bunch_data_start, payload_end);
                if (may_have_sulv) {
                    struct DecodedSulvEntry : aoc::wire::LevelVisibility {
                        size_t entry_bit_start = 0;
                        size_t entry_bit_end = 0;
                    };
                    auto try_sulv_entry_at = [&](size_t start,
                                                 DecodedSulvEntry& entry,
                                                 size_t& next) -> bool {
                        size_t p = start;
                        if (!aoc::wire::read_level_visibility(
                                data, data_len, payload_end, p, entry))
                            return false;
                        entry.entry_bit_start = start;
                        entry.entry_bit_end = p;
                        next = p;
                        return true;
                    };

                    std::vector<DecodedSulvEntry> sulv_entries;
                    DecodedSulvEntry entry;
                    for (size_t start = bunch_data_start;
                         start + 120 < payload_end; ++start) {
                        size_t next = start;
                        if (!try_sulv_entry_at(start, entry, next))
                            continue;
                        bool duplicate = false;
                        for (const auto& existing : sulv_entries) {
                            if (existing.package_name == entry.package_name
                                && existing.visibility_request_id
                                       == entry.visibility_request_id) {
                                duplicate = true;
                                break;
                            }
                        }
                        if (!duplicate) {
                            sulv_entries.push_back(std::move(entry));
                            entry = DecodedSulvEntry{};
                        }
                        if (next > start) start = next - 1;
                    }

                    if (!sulv_entries.empty()) {
                        structured_sulv_found = true;
                        static std::atomic<int> structured_sulv_count{0};
                        for (const auto& entry : sulv_entries) {
                            const int n = ++structured_sulv_count;
                            spdlog::warn("[SULV-STRUCT] ServerUpdateLevelVisibility #{}: "
                                         "ch={} reliable={} bytes={} pkg='{}' "
                                         "VisReqId={} visible={} tryMakeVisible={} "
                                         "filenameIsPackage={} bits(entry={} end={})",
                                         n, ch_idx, b_reliable,
                                         payload_bytes.size(),
                                         entry.package_name,
                                         entry.visibility_request_id,
                                         entry.b_is_visible,
                                         entry.b_try_make_visible,
                                         entry.filename_is_package,
                                         entry.entry_bit_start,
                                         entry.entry_bit_end);

                            if (streaming_keepalive_enabled()
                                && client_key) {
                                std::lock_guard<std::mutex> lk(client_mu_);
                                auto it = clients_.find(*client_key);
                                if (it) {
                                    auto& cells =
                                        it->streaming_relevant_cells;
                                    auto cit = cells.find(entry.package_name);
                                    if (cit == cells.end()) {
                                        cells.emplace(entry.package_name,
                                                      entry.visibility_request_id);
                                        spdlog::info("[NMT-DETECT]   PM150 recorded "
                                                      "structured relevant cell '{}' "
                                                      "VisReqId={} (set size {})",
                                                      entry.package_name,
                                                      entry.visibility_request_id,
                                                      cells.size());
                                    } else {
                                        cit->second = entry.visibility_request_id;
                                    }
                                }
                            }

                            constexpr bool kSendSulvAckStub = true;
                            constexpr size_t kSulvAckMaxQueue = 50;
                            if (kSendSulvAckStub && entry.needs_ack()
                                && client_key && client_addr_for_reactive) {
                                std::lock_guard<std::mutex> lk(client_mu_);
                                auto it = clients_.find(*client_key);
                                if (it
                                    && it->phase >= ClientState::HANDSHAKE_COMPLETE
                                    && it->pending_sulv_acks.size() < kSulvAckMaxQueue) {
                                    ClientState& cs = *it;
                                    cs.pending_sulv_acks.push_back(
                                        ClientState::PendingSulvAck{
                                            entry.package_name, ch_idx,
                                            entry.visibility_request_id });
                                    spdlog::info("[NMT-DETECT]   queued structured "
                                                  "SULV ACK #{} (pkg='{}' "
                                                  "VisReqId={} triggering_ch={}); "
                                                  "queue depth now {}",
                                                  n, entry.package_name,
                                                  entry.visibility_request_id,
                                                  ch_idx,
                                                  cs.pending_sulv_acks.size());

                                    if (cs.world_bootstrap_complete) {
                                        spdlog::info("[NMT-DETECT]   bootstrap "
                                                      "already complete — draining "
                                                      "{} structured ack(s) inline",
                                                      cs.pending_sulv_acks.size());
                                        auto queue = std::move(cs.pending_sulv_acks);
                                        cs.pending_sulv_acks.clear();
                                        for (const auto& ack : queue) {
                                            (void)send_client_ack_update_level_visibility(
                                                cs, *client_addr_for_reactive,
                                                *client_key, ack.package_name,
                                                ack.triggering_ch_idx,
                                                ack.visibility_request_id);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Detect via plain-ASCII signature of "_Generated_/"
                // (12 bytes) anywhere in the payload.  This is retained
                // only as a fallback when the structured SULV entry reader
                // above cannot decode a paired PackageName/VisibilityRequestId.
                if (rpc_content_blocks.empty()
                    && !structured_sulv_found
                    && payload_bytes.size() >= 32
                    && may_have_sulv) {
                    const auto hit_gen = aoc::net::SulvScanner::find_ascii_generated(
                        payload_bytes.data(), payload_bytes.size());
                    const bool found = hit_gen.has_value();
                    const size_t off_gen = hit_gen.value_or(0);
                    if (found) {
                        // Throttle these: they're very chatty (one per
                        // streaming chunk × multiple loads).  Only log
                        // first 5 then count silently.
                        static std::atomic<int> sulv_count{0};
                        int n = ++sulv_count;
                        std::string pkg_name;
                        {
                            size_t tend = std::min(off_gen + 64, payload_bytes.size());
                            for (size_t k = off_gen; k < tend; ++k) {
                                char c = static_cast<char>(payload_bytes[k]);
                                if (c == 0 || c < 32 || c >= 127) break;
                                pkg_name += c;
                            }
                        }
                        // ── STREAMING rank-2 probe (2026-06-09) ──────────────
                        // Locate the uint32 VisibilityRequestId the client put
                        // in this SULV so the CALV can echo it (it currently
                        // echoes 0 at send_client_ack_update_level_visibility).
                        // payload_bytes is byte-aligned at the cell name, so the
                        // struct tail (NUL + FName Number + optional FileName +
                        // uint32 VisibilityRequestId + bits) sits right after the
                        // ASCII.  Dump the surrounding bytes + candidate uint32s.
                        // LOG-ONLY — does NOT change the CALV (preserves the
                        // working make-visible bar movement we just unlocked).
                        if (n <= 6) {
                            static const char* HX = "0123456789abcdef";
                            size_t hs = (off_gen >= 6) ? off_gen - 6 : 0;
                            size_t he = std::min(off_gen + pkg_name.size() + 32,
                                                 payload_bytes.size());
                            std::string hx;
                            for (size_t k = hs; k < he; ++k) {
                                uint8_t bb = payload_bytes[k];
                                hx += HX[bb >> 4]; hx += HX[bb & 0xF]; hx += ' ';
                            }
                            size_t a = off_gen + pkg_name.size();
                            auto rd32 = [&](size_t p) -> uint32_t {
                                uint32_t v = 0;
                                if (p + 4 <= payload_bytes.size())
                                    std::memcpy(&v, &payload_bytes[p], 4);
                                return v;
                            };
                            spdlog::warn("[SULV-PROBE] pkg='{}' off_gen={} "
                                          "aftASCII={} sz={} hex[off-6..]={}",
                                          pkg_name, off_gen, a,
                                          payload_bytes.size(), hx);
                            spdlog::warn("[SULV-PROBE]   u32 @+0={} @+1={} "
                                          "@+5={} @+9={} @+13={}",
                                          rd32(a), rd32(a+1), rd32(a+5),
                                          rd32(a+9), rd32(a+13));
                        }
                        // ── STREAMING rank-2 (2026-06-09) — extract the live
                        // VisibilityRequestId.  It is the uint32 sitting right
                        // after the PackageName FName tail (NUL string-term +
                        // Number=0 padding, all zero bytes).  Skip the zero
                        // padding then read the uint32 LSB-first (UE5 FBitReader
                        // byte order).  Empirically at aftASCII+6 (=0x0B26 in the
                        // 2026-06-09 10:21 capture).  The CALV must echo this so
                        // the client correlates the make-visible transaction.
                        uint32_t vis_req_id = 0;
                        {
                            size_t a2 = off_gen + pkg_name.size();
                            size_t end2 = std::min(a2 + 12, payload_bytes.size());
                            size_t p = a2;
                            while (p < end2 && payload_bytes[p] == 0) ++p;
                            if (p + 4 <= payload_bytes.size())
                                std::memcpy(&vis_req_id, &payload_bytes[p], 4);
                        }
                        // ── PM150 (2026-06-09) — record this cell as relevant ──
                        // Harvest the _Generated_/ cell name the client just
                        // reported into cs.streaming_relevant_cells so the
                        // periodic refresh (NativeConnectSequencer::do_maintain
                        // → GameServer::drive_streaming_keepalive) re-pins it
                        // at ~1 Hz.  This is the authoritative cell list — the
                        // exact set the client says it loaded; we do NOT guess
                        // cell names.  We only RECORD here (no inline send) so
                        // the recv path stays lock-clean and off the send path
                        // (avoids re-entrancy / head-of-line stalls — §6 risk 5).
                        // VisibilityRequestId echo is a follow-up; store 0 for
                        // now (the documented "no transaction" sentinel).
                        // Gated on the default-on probe (kill-switch parity).
                        if (streaming_keepalive_enabled()
                            && !pkg_name.empty() && client_key) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it) {
                                auto& cells = it->streaming_relevant_cells;
                                auto cit = cells.find(pkg_name);
                                if (cit == cells.end()) {
                                    cells.emplace(pkg_name, vis_req_id);
                                    spdlog::info("[NMT-DETECT]   PM150 recorded "
                                                  "relevant cell '{}' VisReqId={} "
                                                  "(set size {})",
                                                  pkg_name, vis_req_id, cells.size());
                                } else {
                                    cit->second = vis_req_id;  // refresh latest id
                                }
                            }
                        }

                        if (n <= 5) {
                            std::string tail;
                            size_t tend = std::min(off_gen + 64, payload_bytes.size());
                            for (size_t k = off_gen; k < tend; ++k) {
                                char c = static_cast<char>(payload_bytes[k]);
                                tail += (c >= 32 && c < 127) ? c : '.';
                            }
                            spdlog::warn("[NMT-DETECT] ServerUpdateLevelVisibility #{}: "
                                          "ch={} reliable={} bytes={} payload@{}: '{}'",
                                          n, ch_idx, b_reliable, payload_bytes.size(),
                                          off_gen, tail);
                        } else if ((n % 50) == 0) {
                            spdlog::info("[NMT-DETECT] ServerUpdateLevelVisibility "
                                          "received: {} total so far", n);
                        }

                        // ── Phase B.0e3 (Option B-lite, 2026-04-27) ──────
                        // QUEUE the ACK instead of sending immediately.
                        // Reason: SULVs arrive DURING the WorldBootstrap
                        // splice phase.  The splice ships captured ch=3
                        // reliable bunches with specific chSeq values
                        // (e.g., 413..~440 for the PC ActorOpen chain).
                        // If we send a native ACK on ch=3 mid-splice, we
                        // either collide with a future captured chSeq or
                        // overshoot the 1024-bunch reliable window
                        // (caused NMT_Close in the 09:32 test).
                        //
                        // Proper fix: push to cs.pending_sulv_acks here,
                        // drain in maybe_drain_sulv_ack_queue() once
                        // WorldBootstrap === complete fires.  At drain
                        // time we use cs.last_outgoing_reliable_chseq[3] + 1
                        // (which the post-build scanner has updated based
                        // on every spliced ch=3 reliable bunch).
                        //
                        // Limit to first N to bound queue size while we
                        // iterate on the wire format correctness.
                        // ── Phase B.0e4 (2026-04-27 11:45) — RE-ENABLED ──
                        // After wire-spec F5 of client_routine (the exec thunk)
                        // and client_routine (FFrame stepper), confirmed:
                        //   - Locals layout: PackageName(8) + TxnId(4) + bool(4) = 16B
                        //   - Param order matches our PropertyArray decode
                        //   - Exec thunk reads from Locals — wire→Locals
                        //     conversion happens in the bunch parser before
                        //     the exec runs (so wire format = whatever the
                        //     parser expects)
                        //
                        // Scanner alignment bug FIXED (has_srv_frame now
                        // read UNCONDITIONALLY).  Stub payload has
                        // bClientAckCanMakeVisible=true (the critical flag).
                        //
                        // Re-enabling for empirical iteration.  Two unknowns
                        // remain — funcId dispatch (currently 0 placeholder)
                        // and exact wire encoding.  Each test iteration
                        // narrows this.  See triage matrix in the
                        // [S>C] STUB log line for what to look for.
                        // ── Phase B.0e8 (2026-04-27 16:05) — DISABLED AGAIN ──
                        // Re-enabling CALV stub at 15:55 BROKE the timeout
                        // fix from 15:38.  Test result: "Connection to the
                        // Realm timed out" dialog returned.  Hypothesis:
                        // byte 0x0E (wire_idx 7) does NOT dispatch to
                        // ClientAckUpdateLevelVisibility — it dispatches
                        // to a different RPC (likely ClientAckTimeDilation
                        // at pos 1 with NumParms=2 ParmsSize=8) which
                        // mis-parses our 16-byte param payload, corrupting
                        // internal state, setting *(a2+88) → timeout.
                        //
                        // Re-enabled 2026-04-28 after wire protocol notes confirmed:
                        //   - client_routine emits soft-close (recoverable),
                        //     so a wrong wire_idx won't kill the connection
                        //   - wire_idx 7 (= dispatch byte 0x0E) is the
                        //     correct CALV index per alphabetical position
                        //     in Client* RPC table + 5 reserved
                        //   - parser is bit-accurate vs UIntrepidNetConnection
                        // Bumped queue cap to 50 to allow more in-flight
                        // ACKs (was 10) — the WP streaming needs an ACK per
                        // tile, and the client sends ~10-20 tiles per session.
                        // ── 2026-05-05 (post-iter4-success) — DISABLED ──
                        //
                        // Iter4 (PC.PlayerState link) finally landed cleanly
                        // and possession completed (★ ServerAcknowledgePossession
                        // fired in the log).  But the CALV stub fires AFTER
                        // bootstrap-complete with chSeq=cs.reliable_seq=1981
                        // (because the per-channel tracker
                        // last_outgoing_reliable_chseq[3] was never updated by
                        // our PC ActorOpen / iter4 sends — they bypass
                        // scan_outgoing_packet_chseq).  Sending chSeq=1981 on
                        // ch=3 when the client's InReliable[3] is at ~957
                        // immediately triggers NMT_Close "ContentBlockFail".
                        //
                        // The proper fix is to either:
                        //   a) update last_outgoing_reliable_chseq[3] in PC
                        //      ActorOpen + iter4 emit paths, OR
                        //   b) RE the AOC server-side CALV format (unproven
                        //      — current "stub" guesses at the dispatch byte
                        //      but the client clearly rejects whatever shape
                        //      we're emitting), OR
                        //   c) accept the warning and move on — the client
                        //      retransmits SULV which we silently ignore;
                        //      the connection stays alive on movement +
                        //      keepalives.
                        //
                        // Option (c) chosen for now because it isolates
                        // the iter4-success milestone and lets us measure
                        // how long the connection survives WITHOUT this
                        // stub interfering.  Re-enable when the proper
                        // wire format is known.
                        // STREAMING FIX (2026-06-09): re-enabled per
                        // docs/re-plan/WORLD-ENTRY-FIX.md — the client hangs at
                        // "Waiting for World Partition Streaming" because no CALV
                        // (ClientAckUpdateLevelVisibility) ever ships to finalize the
                        // per-cell make-visible transaction. The encoder is byte-
                        // verified and chSeq now comes from the ch=3 reliable tracker,
                        // so the old 2026-05-05 chSeq=1981 collision no longer applies.
                        constexpr bool kSendSulvAckStub = true;
                        constexpr size_t kSulvAckMaxQueue = 50;
                        if (kSendSulvAckStub && client_key && client_addr_for_reactive) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it
                                && it->phase >= ClientState::HANDSHAKE_COMPLETE
                                && it->pending_sulv_acks.size() < kSulvAckMaxQueue) {
                                ClientState& cs = *it;
                                cs.pending_sulv_acks.push_back(
                                    ClientState::PendingSulvAck{ pkg_name, ch_idx, vis_req_id });
                                spdlog::info("[NMT-DETECT]   queued SULV ACK #{} "
                                              "(pkg='{}' triggering_ch={}); queue depth now {}",
                                              n, pkg_name, ch_idx,
                                              cs.pending_sulv_acks.size());

                                // Phase B.0e5 (2026-04-27 14:45) — drain
                                // immediately if WorldBootstrap already
                                // completed.  The on_world_bootstrap_complete
                                // hook fires once at end of bootstrap, so any
                                // SULVs queued AFTER that point would otherwise
                                // sit unacked.  Test 14:39 logs show 5+ such
                                // SULVs queued post-bootstrap with no drain.
                                if (cs.world_bootstrap_complete) {
                                    spdlog::info("[NMT-DETECT]   bootstrap "
                                                  "already complete — draining "
                                                  "{} ack(s) inline",
                                                  cs.pending_sulv_acks.size());
                                    auto queue = std::move(cs.pending_sulv_acks);
                                    cs.pending_sulv_acks.clear();
                                    for (const auto& ack : queue) {
                                        (void)send_client_ack_update_level_visibility(
                                            cs, *client_addr_for_reactive,
                                            *client_key, ack.package_name,
                                            ack.triggering_ch_idx,
                                            ack.visibility_request_id);
                                    }
                                }
                            }
                        }
                    }
                }

                // Fully decode the observed packed-move envelope before
                // exposing a position or authorizing its timestamp ACK.
                //
                // A mounted player drives the mount, so its moves arrive on
                // the mount's channel, and the mount's own movement
                // component keeps each one until it is answered there: the
                // channel goes out with the timestamp, and the receive path
                // answers on it (protocol/emit/mount_move_ack_codec.h). The
                // mount is a different class, so its field index is read
                // with an unknown bound.
                const bool mount_move_channel = aoc::net::is_mount_channel(ch_idx) || aoc::net::is_boat_channel(ch_idx);
                // A trade wagon's driver drives it as a rider drives a mount: its moves arrive on the wagon's own
                // channel, in the population range (docs/caravans.md M7.2). Read only while this connection is the
                // one that drives the wagon on that channel -- which is asked under the lock.
                bool wagon_move_channel = false;
                bool boat_rider_move_channel = false;
                if (sm_ts_out && client_key && ch_idx >= aoc::net::kPopulationFirstChannel
                    && !b_reliable && !b_ctrl && !b_exports && !b_guids && !b_partial) {
                    std::lock_guard<std::mutex> lk(client_mu_);
                    wagon_move_channel = caravans_.drives(*client_key, ch_idx);
                    auto cs = clients_.find(*client_key);
                    if (cs && cs->riding_boat && cs->riding_boat->channel == ch_idx) {
                        boat_rider_move_channel = true;
                    }
                    // A party member's radar station (docs/boats.md 4.16) is a population channel too: its moves are answered,
                    // and nothing follows them (the sail below asks `riding_boat`).
                    if (cs && cs->manning && cs->manning->channel == ch_idx) boat_rider_move_channel = true;
                }
                const bool vehicle_move_channel = mount_move_channel || wagon_move_channel || boat_rider_move_channel;
                if (sm_ts_out && (ch_idx == kPawnChannel || vehicle_move_channel)
                    && !b_reliable && !b_ctrl && !b_exports && !b_guids && !b_partial) {
                    const auto move = vehicle_move_channel
                        ? aoc::wire::read_packed_character_move_any_class(
                              payload_bytes.data(), payload_bytes.size(), bunch_data_bits)
                        : aoc::wire::read_packed_character_move(
                              payload_bytes.data(), payload_bytes.size(), bunch_data_bits);
                    if (move) {
                        *sm_ts_out = (uint64_t{1} << 63) | move->timestamp_bits;
                        if (sm_channel_out) *sm_channel_out = ch_idx;
                        // Only the character's own channel feeds position
                        // persistence; a mount's coordinates are the
                        // mount's, and the rider rides along. Where the
                        // player is follows both: the character's own moves
                        // in the receive path, a ridden mount's below.
                        if (position_moves && !vehicle_move_channel) position_moves->push_back(*move);
                        if (mount_move_channel)
                            spdlog::debug("[Mount] Move on channel {} read", ch_idx);
                        // A restricted volume (docs/restricted-volumes.md, "Who is asked"): a ridden move into a box, or across it, is refused as a walked one
                        // is. The vehicle stays where the last accepted move left it and so does its rider: nothing of the move is followed, shown to the
                        // players who watch, judged or written for the saved position. It is answered all the same (the ack, as a place outside the world
                        // is: the client's saved moves would pile up). A mount's refused move is also CORRECTED on the mount's channel, as a held ride's is
                        // (`ActiveMount::refused_moves`, merged into the held ride's answers in the receive path: put back where the last accepted move left
                        // the mount, `MoveResponseCodec` on the mount's channel -- docs/restricted-volumes.md "Who is asked"); none is captured for a boat's
                        // or a wagon's, so those stay dropped, and what keeps their rider from getting past the box is the player's `VolumeHold`: while a
                        // refusal stands, no move lands farther than one step from the held place -- ridden or on foot, and the first step after getting off
                        // is put back there by `judge_movement`. Under client_mu_.
                        // The question the walk asks (`GameServer::judge_movement`), of the same player's `VolumeHold` and the same place -- where the server last
                        // accepted the rider, `position_current`, which every kind of move follows -- and its refusal said in the log once (net/connection/volume_question.h).
                        const auto volume_refuses = [&](ClientState& rider) {
                            const auto answer =
                                aoc::net::ask_volumes(restricted_volumes_, rider, *client_key, character_states_, move->location, inbound_drop_epoch_, "ride");
                            return answer.refused;
                        };
                        // A move on a boat's channel: the boat goes where it says, and to the players who see it, move by
                        // move (`tick_ship_relays`, ship_views.inl). `mover` is the helmsman who sent it -- the boat's owner,
                        // or a guest at its helm -- and is judged and followed with it. Under client_mu_.
                        const auto sail_boat = [&](ClientState& mover, aoc::net::ActiveBoat& boat) {
                            if (volume_refuses(mover)) return;
                            boat.where = move->location;
                            boat.facing = move->yaw_deg;
                            boat.moves.take(*move);
                            if (config_.native_mode && !mover.bot) {
                                const auto now = std::chrono::steady_clock::now();
                                judge_vehicle(mover, *client_key, character_states_, anticheat_tuning_.movement, move_terms(mover, *client_key, handling_time(now)),
                                              {.carrier = aoc::anticheat::Carrier::boat, .channel = ch_idx}, *move, movement_wall(now), inbound_drop_epoch_);
                            }
                            aoc::abilities::follow_move(mover.position_current, mover.last_moved_at,
                                                        move->location, std::chrono::steady_clock::now());
                        };
                        // The mount's own place is kept apart, on the ride
                        // (`where` and `facing`), for the dismount to put
                        // the rider down there and stop the mount where it
                        // was left, and for a dismissed one to walk away
                        // from there. It is where the player is as well:
                        // the rider goes where the mount goes, and
                        // everything that asks where the player is asks
                        // `position_current` -- the population and the
                        // Embersprings around them, creature aggro and
                        // leash, ability reach, zones, `IsMoving`, and the
                        // next summon, which appears beside the mount and
                        // not where the rider first got on. Moves on the
                        // mount's channel are still kept out of
                        // `position_moves`, so the one place `IsMoving`
                        // learns of a step is `follow_move` -- here for a
                        // rider, in the receive path for a walker -- and
                        // not both. Kept out of it, a rider stayed where
                        // they got on for the whole ride, and a flight
                        // opened no creature on the way (live 2026-09-23,
                        // docs/open-defects.md). A move on a mount channel
                        // that is not the ride's -- one still in flight
                        // after a dismount -- moves nothing.
                        if (accept_movement && mount_move_channel && client_key
                            && aoc::net::valid_character_position(move->location)) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            // A stun or root on the mount itself holds it, and its seated rider, where the server
                            // last put them (`ride_holds`, game_server_mount_effects.cpp): the move turns the
                            // mount but does not carry it, and the receive path corrects it back on the mount's
                            // channel (`ActiveMount::ride_hold`) as a locked walker's move is.
                            if (it && it->active_mount && it->active_mount->channel == ch_idx && !ride_held)
                                ride_held = ride_holds(*it->active_mount, std::chrono::steady_clock::now());
                            if (it && it->active_mount && it->active_mount->channel == ch_idx && *ride_held) {
                                it->active_mount->facing = move->yaw_deg;
                                // Held on its floor (`ride_holds` holds only a grounded mount): its footing stays
                                // there, so a creature still notices the held rider (`contender_floor`).
                                it->active_mount->footing.observe(aoc::world::MountFooting::kWalking,
                                                                  it->active_mount->where[2],
                                                                  steady_seconds(std::chrono::steady_clock::now()));
                                if (ridden_moves && it->active_mount->ridden) ridden_moves->push_back(*move);
                            } else if (it && it->active_mount && it->active_mount->channel == ch_idx && volume_refuses(*it)) {
                                // A restricted volume: the mount stays where the last accepted move left it, and its rider with it (`volume_refuses`), and
                                // the move is answered with a correction there (`refused_moves`; the receive path sends it).
                                it->active_mount->refused_moves.push_back(move->timestamp_bits);
                            } else if (it && it->active_mount && it->active_mount->channel == ch_idx) {
                                const auto now = std::chrono::steady_clock::now();
                                // Judged before anything of the move is written (`judge_vehicle`), at the speed it was sent: a T4 road and a Dash make it
                                // 1.755x as fast (GameServer::mount_speed, docs/mounts.md "Roads"), which the class's own run speed is not. A Speed finding far
                                // over it is refused as a restricted volume's move is: nothing of it is followed, and the receive path answers it with the
                                // correction back to `where` on the mount's channel (`ActiveMount::refused_moves`).
                                bool refused = false;
                                if (config_.native_mode && !it->bot)
                                    refused = judge_vehicle(*it, *client_key, character_states_, anticheat_tuning_.movement, move_terms(*it, *client_key, handling_time(now)),
                                                            {.carrier = aoc::anticheat::Carrier::mount, .channel = ch_idx, .speed_factor = std::max(1.0f, mount_speed(*it->active_mount)),
                                                             .run_cm_s = it->active_mount->run_cm_s, .swim_cm_s = it->active_mount->swim_cm_s,
                                                             .grounded = it->active_mount->grounded},
                                                            *move, movement_wall(now), inbound_drop_epoch_);
                                if (refused) {
                                    it->active_mount->refused_moves.push_back(move->timestamp_bits);
                                } else {
                                    it->active_mount->where = move->location;
                                    it->active_mount->facing = move->yaw_deg;
                                    it->active_mount->moves.take(*move);   // for the players watching the ride
                                    // Whether the ride is on a floor: what a
                                    // creature asks before it notices the rider
                                    // (`contender_floor`; Discord bug #16).
                                    it->active_mount->footing.observe(move->movement_mode, move->location[2],
                                                                      steady_seconds(now));
                                    // And its own fall (`feed_mount_fall`), taken in the receive path once the packet
                                    // is known to be in order, as a lift's ride is.
                                    if (ridden_moves && it->active_mount->ridden) ridden_moves->push_back(*move);
                                    aoc::abilities::follow_move(it->position_current, it->last_moved_at,
                                                                move->location, now);
                                    // Off a ship's deck: its next deck move passes the boarding gate again (`deck_move`, boats.inl).
                                    it->deck_stepped_off = true;
                                    // The ride is the rider's walking for the saved position too. Only a grounded step
                                    // of the character's own went to the position writer, so a logout in the saddle
                                    // came back at the last step on foot: Elythra rode a Lionhold Charger for nine
                                    // minutes and relogged where she had got on (live 2026-10-22, docs/persistence.md
                                    // "Positions"). A grounded move of the mount is handed over as the seat the
                                    // dismount would put the rider on, the mount's place and the capsule above it; a
                                    // jump or a flight is not, as a walker's is not, and the teardown flushes it.
                                    // A dead rider's is not: its respawn point is what is stored while it lies
                                    // dead (`position_held_for_death`, R15-4).
                                    if (move->movement_mode == 1 && !it->position_held_for_death()) {
                                        const aoc::net::CharacterPosition seat{
                                            move->location[0], move->location[1],
                                            move->location[2] + aoc::protocol::emit::MountLinkCodec::kRiderSeatHeightCm};
                                        if (aoc::net::position_moved_on(seat, it->position_last_saved)
                                            && position_writer_.submit(it->char_id, it->position_world, seat))
                                            it->position_last_saved = seat;
                                    }
                                }
                            } else if (it && it->active_boat && it->active_boat->ship &&
                                       it->active_boat->ship->channel == ch_idx) {
                                // The boat goes where its helmsman sails it,
                                // and the helmsman with it (docs/boats.md 5.6).
                                sail_boat(*it, *it->active_boat);
                            }
                        }
                        if (boat_rider_move_channel && client_key && accept_movement
                            && aoc::net::valid_character_position(move->location)) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it && it->riding_boat && it->riding_boat->channel == ch_idx) {
                                auto owner = clients_.find(it->riding_boat->owner_key);
                                if (owner && owner->active_boat && owner->active_boat->ship)
                                    sail_boat(*it, *owner->active_boat);
                            }
                        }
                        // A trade wagon's driver is a rider as well: the wagon is where the move says and faces where
                        // its input has turned it, every second move is answered on the wagon's channel, and where
                        // the player is follows it (CaravanService::drove, docs/caravans.md M7.2).
                        if (wagon_move_channel && client_key) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it && caravans_.drives(*client_key, ch_idx)) {
                                const bool placeable = accept_movement && aoc::net::valid_character_position(move->location);
                                // A wagon driven into a restricted volume is not followed (`drove` answers it all the same, as a place outside the world).
                                const bool refused = placeable && volume_refuses(*it);
                                caravans_.drove(*it, *client_key, ch_idx, *move, accept_movement && !refused);
                                if (placeable && !refused) {
                                    if (config_.native_mode && !it->bot) {
                                        // The boosted wagon is its top speed (docs/caravans.md:769, 501 cm/s); installed wheels can raise it.
                                        const auto now = std::chrono::steady_clock::now();
                                        judge_vehicle(*it, *client_key, character_states_, anticheat_tuning_.movement, move_terms(*it, *client_key, handling_time(now)),
                                                      {.carrier = aoc::anticheat::Carrier::wagon, .channel = ch_idx, .wagon_cm_s = caravans_.max_move_speed(*client_key)},
                                                      *move, movement_wall(now), inbound_drop_epoch_);
                                    }
                                    aoc::abilities::follow_move(it->position_current, it->last_moved_at,
                                                                move->location, std::chrono::steady_clock::now());
                                    it->deck_stepped_off = true;   // off a ship's deck too (`deck_move`, boats.inl)
                                }
                            }
                        }
                    } else if (mount_move_channel && client_key) {
                        // A ridden mount on a movement base -- a ship's deck, a lift's platform: its location is the
                        // base's to place, so it never reaches the mount's fall. A fall that ends there is dropped, as a
                        // based pawn move drops the character's (below; docs/fall-damage.md A10), so its start is never
                        // priced at a later landing off the base.
                        std::optional<aoc::wire::PackedCharacterMove> based;
                        for (const uint32_t bound : {198u, 64u, 48u, 96u, 128u, 256u})
                            if ((based = aoc::wire::read_based_character_move(payload_bytes.data(), payload_bytes.size(),
                                                                              bunch_data_bits, bound)))
                                break;
                        if (based && accept_movement) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it && it->active_mount && it->active_mount->channel == ch_idx) it->active_mount->fall.reset();
                        }
                        // On a part of a ship that is out and that this connection holds, it is put in the world and
                        // answered on the mount's channel (`deck_move`, boats.inl; docs/boats.md 4.6): the mount is
                        // there for the dismount, the players who watch the ride are told its place on the deck
                        // (`moves`, RemotePlayers::mount_pass), and the rider is where it is. Unlike a ride in the
                        // world it is not judged (its speed holds the ship's), saved, nor fed to the mount's fall.
                        if (based) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            auto it = clients_.find(*client_key);
                            if (it && it->active_mount && it->active_mount->channel == ch_idx) {
                                const auto deck = deck_move(*it, *client_key, *based, accept_movement, "'s mount");
                                if (deck.answer) {
                                    *sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;
                                    if (sm_channel_out) *sm_channel_out = ch_idx;
                                }
                                if (deck.in_world) {
                                    const auto now = std::chrono::steady_clock::now();
                                    auto& ride = *it->active_mount;
                                    const auto& on_deck = *deck.in_world;
                                    ride.where = on_deck.location;
                                    // Native protocol-ref clears an omitted yaw to zero; the bit is not an update mask.
                                    ride.facing = on_deck.yaw_deg;
                                    ride.moves.take(on_deck);   // for the players watching the ride
                                    ride.footing.observe(on_deck.movement_mode, on_deck.location[2], steady_seconds(now));
                                    aoc::abilities::follow_move(it->position_current, it->last_moved_at, on_deck.location, now);
                                    if (accept_movement && aoc::net::valid_character_position(on_deck.location)) {
                                        if (auto* breath = breath_service()) {
                                            if (ride.allows_underwater_breathing) breath->clear(it->breath, *client_key);
                                            else breath->observe(it->breath, on_deck.movement_mode, on_deck.location);
                                        }
                                    }
                                }
                            }
                        }
                    } else if (ch_idx == kPawnChannel && client_key) {
                        // Walking on a ship's or a boat's deck: the move
                        // names the deck as its movement base and its
                        // location is relative to it. Its input says the
                        // player presses to move, and `IsMoving` asks no
                        // more: a cast that cancels on a step (the sport
                        // cast, Cast Fishing Pole), a Sprint's drain, a
                        // cast-while-moving rule. Live 2026-10-03: 4339 of
                        // 4506 moves on the Rowboat's deck were based, and a
                        // sport cast ran on through a walk and a Sprint
                        // there (docs/sport-fishing.md 7.6).
                        //
                        // Two bases are resolved here, and a move on either
                        // is put in the world and answered like a move on the
                        // ground: a PlatformBottom this server opened
                        // (`ride_elevator`, elevators.inl; docs/elevators.md
                        // "The lifts"), and a part of a ship that is out and
                        // that this connection holds (`ride_deck`, boats.inl;
                        // docs/boats.md 4.6). Where the player is follows it
                        // in the receive path, only from a packet in order
                        // (`take_elevator_rides`). Any other base is still
                        // neither taken nor answered.
                        const auto based = aoc::wire::read_based_character_move(
                            payload_bytes.data(), payload_bytes.size(), bunch_data_bits);
                        if (based) {
                            std::lock_guard<std::mutex> lk(client_mu_);
                            if (auto it = clients_.find(*client_key)) {
                                if (accept_movement && aoc::wire::has_move_input(*based))
                                    it->last_moved_at = std::chrono::steady_clock::now();
                                // A move on a base is the base's to place, and no based move reaches the fall
                                // tracker (`feed_fall` sees `position_moves` only): a fall that ends on a deck or a
                                // lift's platform is dropped here, so its start is never priced at a later landing
                                // off the base (docs/fall-damage.md A10).
                                if (accept_movement) it->fall.reset();
                                if (ride_elevator(*it, *client_key, *based, position_moves, elevator_rides, accept_movement)) {
                                    *sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;
                                    if (sm_channel_out) *sm_channel_out = ch_idx;
                                } else if (ride_actor_base(*it, *client_key, *based, position_moves, accept_movement)) {
                                    *sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;
                                    if (sm_channel_out) *sm_channel_out = ch_idx;
                                } else if (ride_deck(*it, *client_key, *based, position_moves, elevator_rides, accept_movement)) {
                                    *sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;
                                    if (sm_channel_out) *sm_channel_out = ch_idx;
                                }
                            }
                        }
                    }
                }

                // Detect ServerMove: unreliable, non-ctrl, 230-bit payload.
                // Timestamp is a 36-bit monotonic counter:
                //   low 32 bits = payload bytes 7-10 (LE uint32)
                //   high 4 bits = payload byte 11 low nibble
                // Confirmed by replay rollover: bytes 7-10 wrap 0xffffffff → 0,
                // and at the exact same moment byte 11 increments 0x09 → 0x0a.
                // The ClientAckGoodMove reply must echo the full 36-bit value
                // (low 32 in its bytes 4-7, high 4 as its trailing nibble).
                if (sm_ts_out && *sm_ts_out == 0 && !b_reliable && !b_ctrl
                    && bunch_data_bits == 230 && payload_bytes.size() >= 12) {
                    uint32_t lo =
                        static_cast<uint32_t>(payload_bytes[7])
                      | (static_cast<uint32_t>(payload_bytes[8])  <<  8)
                      | (static_cast<uint32_t>(payload_bytes[9])  << 16)
                      | (static_cast<uint32_t>(payload_bytes[10]) << 24);
                    uint8_t hi_nib = payload_bytes[11] & 0x0F;
                    // Pack into a single uint64 so we can carry both halves
                    // through to send_client_ack_good_move in one value.
                    *sm_ts_out = lo | (static_cast<uint64_t>(hi_nib) << 32);
                    spdlog::info("[C>S]   >> ServerMove detected: ts36={:#09x} (hi={:x} lo={:#010x})",
                                 *sm_ts_out, hi_nib, lo);

                    // ── Stage-2 telemetry: dump the post-timestamp tail ─
                    // Bits 0..91 are prefix+timestamp (92 bits).  Bits
                    // 92..229 (138 bits) carry movement state: typically
                    // acceleration, client-predicted location, move
                    // flags, rotation, and movement mode.  We just log
                    // it here — correlate with known user actions
                    // (stand/walk-N/jump) to reverse the layout.
                    {
                        // Tail bytes (byte 11 onward): first byte's low
                        // nibble is the ts_hi we already consumed, so we
                        // mask it off to make diffs easier to read.
                        std::string tail_hex = spdlog::fmt_lib::format("{:02x}", payload_bytes[11] & 0xF0);
                        for (size_t i = 12; i < payload_bytes.size(); ++i)
                            tail_hex += spdlog::fmt_lib::format(" {:02x}", payload_bytes[i]);

                        // Tail bit string: bits 92..min(229, eff) read
                        // LSB-first like the rest of the stream.
                        std::string tail_bits;
                        size_t tail_start = bunch_data_start + 92;
                        size_t tail_end   = bunch_data_start + bunch_data_bits;
                        size_t tb = tail_start;
                        size_t taken = 0;
                        while (tb < tail_end && taken < 160) {
                            size_t bidx = tb / 8;
                            int    boff = tb % 8;
                            if (bidx < data_len)
                                tail_bits += ((data[bidx] >> boff) & 1) ? '1' : '0';
                            ++tb; ++taken;
                            if (taken % 8 == 0) tail_bits += ' ';
                        }
                        spdlog::info("[C>S]   >> SM-tail hex: {}", tail_hex);
                        spdlog::info("[C>S]   >> SM-tail bit: {}", tail_bits);
                    }
                }
            }

            // Advance b past the entire bunch data (critical for multi-bunch)
            b = bunch_data_start + bunch_data_bits;
        } else if (bunch_data_bits == 0 && client_closed && !b_open && b_reliable && !b_partial
                   && aoc::net::closes_connection(b_ctrl, b_close, ch_idx)) {
            // The client's own close: a validated reliable non-open non-partial control/close bunch on ch 0 with
            // 0 payload bits. Setting `*client_closed` only after header + bunch_data_bits validation prevents a
            // misaligned or truncated multi-bunch packet from silently deleting ClientState and causing a 60 s timeout.
            *client_closed = true;
            spdlog::info("[C>S-PARSE] client closed the connection (ch={} chSeq={} reliable={})",
                         ch_idx, ch_seq, b_reliable);
            b = eff_bits;
            return nmt_result;
        } else {
            // Parse went off the rails for this bunch.  We don't know
            // where the next bunch boundary is, so we can't recover
            // within this packet — advance `b` to eff_bits so the
            // caller's outer loop breaks cleanly and we don't pretend
            // to find further bunches in bit-misaligned garbage.
            //
            // Dump bunch hex for offline inspection: if the client is
            // sending a header shape we don't understand (e.g., a new
            // UE5 bunch flag we're not parsing), the hex + bit position
            // here is the only record of what actually went wrong.
            size_t dump_start = (bunch_data_start >= 38) ? (bunch_data_start - 38) : 0;
            size_t dump_end   = std::min(eff_bits, bunch_data_start + 32);
            std::vector<uint8_t> fail_bytes;
            size_t tb = dump_start;
            while (tb + 8 <= dump_end)
                fail_bytes.push_back(static_cast<uint8_t>(ue5::read_bits(data, data_len, tb, 8)));
            spdlog::warn("[C>S-PARSE] BunchDataBits={} looks wrong (remaining={}) — "
                         "ch={} reliable={} partial={} guid={} bOpen={} bCtrl={} "
                         "bunch_hex_near_hdr: {}",
                         bunch_data_bits, eff_bits - b,
                         ch_idx, b_reliable, b_partial, b_guids, b_open, b_ctrl,
                         ue5::hex_dump(fail_bytes.data(), fail_bytes.size(), 64));
            b = eff_bits;  // stop further bunch scanning in this packet
            return nmt_result;
        }
    }
    return nmt_result;
}

bool GameServer::send_client_ack_update_level_visibility(
        ClientState& cs, const sockaddr_in& client_addr,
        const std::string& key, std::string_view package_name,
        uint32_t triggering_ch_idx,
        uint32_t visibility_request_id) {
    // The client is still loading levels around where it stands; a
    // teleport holds the player until it stops (net/character/player_teleport.h).
    cs.level_visibility_at = std::chrono::steady_clock::now();
    // Throttle to avoid flooding if detector misfires
    static std::atomic<int> ack_sent_count{0};
    int n = ++ack_sent_count;

    uint8_t buf[256] = {};
    size_t off = 0;

    // ── Packet prefix (outer header + notify + history + custom field)
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);

    // ── PacketInfo ─────────────────────────────────────────────────
    ue5::write_bits(buf, sizeof(buf), off, 1,    1);  // bHasPacketInfoPayload=1
    ue5::write_bits(buf, sizeof(buf), off, 1023, 10); // JitterClockTimeMS=1023
    ue5::write_bits(buf, sizeof(buf), off, 0,    1);  // bHasServerFrameTime=0

    // ── S>C bunch header: ch=3 PC channel, RELIABLE ───────────────
    ue5::write_bits(buf, sizeof(buf), off, 0, 1); // bControl=0
    ue5::write_bits(buf, sizeof(buf), off, 0, 1); // bIsReplicationPaused=0
    ue5::write_bits(buf, sizeof(buf), off, 1, 1); // bReliable=1 ← REQUIRED

    // ChIndex=3 as SerializeIntPacked: single byte = (3<<1)|0 = 0x06
    ue5::write_bits(buf, sizeof(buf), off, 0x06, 8); // ChIndex=3

    ue5::write_bits(buf, sizeof(buf), off, 0, 1); // bExports=0
    ue5::write_bits(buf, sizeof(buf), off, 0, 1); // bGuids=0
    ue5::write_bits(buf, sizeof(buf), off, 0, 1); // bPartial=0

    // ── ChSequence (10 bits, reliable on non-control channel) ─────
    // PM20 (2026-04-28): FIX — ChSeq is 10 bits via SerializeInt(MAX=1024),
    // not 12. PM14 confirmed this from client_routine line 1441. The 12-bit
    // write here was leftover from before the 12→10 fix in PM9 (which
    // updated send_client_restart_native and scan_outgoing_packet_chseq
    // but missed this CALV STUB). Each CALV STUB had a 2-bit overshoot
    // that cascaded into CNSF on the client (Size=0x68000000 / 0x13038334
    // garbage FString lengths from misaligned ChName reads).
    //
    // Phase B.0e2 (2026-04-27): use the per-channel tracker instead of
    // cs.reliable_seq (which is the ch=0 control channel counter).
    constexpr uint32_t kPcChannel = 3;
    uint16_t ch_seq;
    auto trk_it = cs.last_outgoing_reliable_chseq.find(kPcChannel);
    if (trk_it != cs.last_outgoing_reliable_chseq.end()) {
        ch_seq = (trk_it->second + 1) & 0x3FF;  // 10-bit mask; 0 is valid after 1023
        trk_it->second = ch_seq;
    } else {
        spdlog::warn("[S>C] ClientAckUpdateLevelVisibility: no chSeq "
                      "tracker entry for ch=3 — falling back to "
                      "cs.reliable_seq (likely WRONG)");
        ch_seq = cs.reliable_seq;
        cs.reliable_seq = ((cs.reliable_seq + 1) & 0x3FF);
    }
    ue5::write_bits(buf, sizeof(buf), off, ch_seq, 10);  // 10-bit ChSeq

    // ── PM21 (2026-04-28) — MISSING ChName FIELD FIX ──
    //
    // Per PM14 RE of client_routine (UNetConnection::ReceivedRawPacket),
    // when bReliable=1, the bunch header MUST include ChName immediately
    // after ChSeq (and before BunchDataBits).  This was missing from the
    // CALV STUB encoder — the client read 13 bits of "ChName" from what
    // we wrote as BunchDataBits, then read garbage as the actual length,
    // resulting in CNSF (BunchChannelNameFail).
    //
    // PM20 fix (12→10 ChSeq) shifted the alignment, changing the
    // garbage value from 0x13038334 → 0x04C0040D, but the CNSF
    // continued.  PM21 fix adds the missing ChName field:
    //   [1 bit]  bIsHardcoded = 1
    //   [SIP]    EName index = 102 (NAME_Actor)
    // = 9 bits total.
    //
    // Compare to send_client_restart_native @ ~2370 which has this
    // already.  The CALV STUB was assembled later (Phase B.0e2) and
    // did not pick up the canonical bunch-header pattern.
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);  // ChName.bIsHardcoded=1
    ue5::write_sip (buf, sizeof(buf), off, 102);   // EName=102 (NAME_Actor)

    // BunchDataBits = 8 (dispatch byte) + 128 (16-byte params) = 136 bits
    //
    // The dispatch byte is 0x0E: AoC selects an RPC with a single
    // SerializeIntPacked byte, `(wire_idx << 1) | 0`, and this one's index
    // is 7. The three parameters are an FName package path, an
    // FNetLevelVisibilityTransactionId and a bool that must be true.
    //
    // How each of those is encoded, which part of it is read from the
    // binary and which is still inferred, and the open question of
    // whether retail ever sends this RPC at all:
    // **docs/client-ack-level-visibility.md**. That page was this comment
    // block, and moving it out is how the vtable offsets in it stopped
    // being re-derived from scratch by whoever needs them next.
    //
    // The package path is written in the soft form -- these are dynamic
    // `_Generated_/HASH` tiles, in no EName table -- which costs
    // 73 + 8N bits for a name of length N.
    static constexpr std::string_view kVerraWorldPartitionRoot =
        "/Game/Levels/Verra_World_Master/Verra_World_Master/";
    std::string pkg_str(package_name);
    if (pkg_str.rfind("_Generated_/", 0) == 0) {
        pkg_str.insert(0, kVerraWorldPartitionRoot);
    }
    const uint32_t name_len_with_nul =
        static_cast<uint32_t>(pkg_str.size()) + 1;
    // Raw param bits are computed after probe_calv_bool_bits is read below.

    // ── Probe knobs (no rebuild; files read from the server's working
    //    directory, absent meaning the default). What each one selects,
    //    and which framing is which, is tabulated in
    //    docs/client-ack-level-visibility.md. None of them exists in the
    //    test runtime, so the defaults below are what actually runs.
    auto read_calv_probe = [](const char* path, uint32_t default_val,
                              bool* found = nullptr) -> uint32_t {
        std::FILE* fp = std::fopen(path, "r");
        if (found) *found = (fp != nullptr);
        if (!fp) return default_val;
        uint32_t v = default_val;
        std::fscanf(fp, "%u", &v);
        std::fclose(fp);
        return v;
    };
    bool calv_mode_from_file = false;
    bool calv_handle_from_file = false;
    bool calv_max_from_file = false;
    bool calv_param_mode_from_file = false;
    bool calv_bool_bits_from_file = false;
    const uint32_t use_serializeint =
        read_calv_probe("probe_calv_serializeint.txt", 1u, &calv_mode_from_file);
    const uint32_t calv_handle =
        read_calv_probe("probe_calv_handle.txt", 21u, &calv_handle_from_file);
    const uint32_t calv_max =
        read_calv_probe("probe_calv_max.txt", 1035u, &calv_max_from_file);
    const uint32_t calv_param_mode =
        read_calv_probe("probe_calv_param_mode.txt", 0u, &calv_param_mode_from_file);
    const uint32_t calv_fname_handle =
        read_calv_probe("probe_calv_fname_handle.txt", 1u);
    const uint32_t calv_tx_handle =
        read_calv_probe("probe_calv_tx_handle.txt", 2u);
    const uint32_t calv_bool_handle =
        read_calv_probe("probe_calv_bool_handle.txt", 3u);
    const uint32_t calv_single_handle =
        read_calv_probe("probe_calv_single_handle.txt", 1u);
    const uint32_t calv_fname_index =
        read_calv_probe("probe_calv_fname_index.txt", 0u);
    const uint32_t calv_bool_bits =
        read_calv_probe("probe_calv_bool_bits.txt", 1u, &calv_bool_bits_from_file);

    // local SIP bit-width helper (matches ue5::write_sip's byte count)
    auto calv_sip_bits = [](uint32_t v) -> uint32_t {
        uint32_t bits = 8;
        while (v >= 128u) { v >>= 7; bits += 8; }
        return bits;
    };

    // The transaction id is neither raw 32 bits nor a bare packed int:
    // its struct declares a native net serializer, and that serializer
    // writes one bit and then a packed index. Writing 32 raw bits instead
    // leaves exactly 16 bits unread and produces the `Mismatch read`
    // verdict that every earlier probe ended in -- it was the one field
    // the whole probe matrix never varied. The protocol analysis behind that,
    // and the reusable archive vtable offsets it established, are in
    // docs/client-ack-level-visibility.md.
    //
    //     [1 bit] bIsClientInstigator   (= Data >> 31)
    //     [SIP]   TransactionIndex      (= Data & 0x7FFFFFFF)
    //
    // The structured inbound reader uses the same packed encoding and
    // only queues acknowledgements for nonzero try-make-visible requests
    // (protocol/wire/level_visibility.h).
    bool calv_tx_mode_from_file = false;
    const uint32_t calv_tx_mode =
        read_calv_probe("probe_calv_tx_mode.txt", 1u, &calv_tx_mode_from_file);

    // Data layout inside the uint32 (from the recombine in the loading
    // branch: `btr $0x1f,index` + `flag ? 0x80000000 : 0`):
    //   bit31    = bIsClientInstigator
    //   bits0-30 = TransactionIndex
    const uint32_t calv_tx_index = visibility_request_id & 0x7FFFFFFFu;
    const uint32_t calv_tx_client_instigator =
        (visibility_request_id >> 31) & 1u;

    const uint32_t calv_tx_bits =
        (calv_tx_mode != 0u) ? (1u + calv_sip_bits(calv_tx_index)) : 32u;

    auto write_calv_tx = [&]() {
        if (calv_tx_mode != 0u) {
            // FNetLevelVisibilityTransactionId::NetSerialize, verbatim:
            //   Ar.SerializeBits(&bIsClientInstigator, 1)   [vtable+0x188]
            //   Ar.SerializeIntPacked(TransactionIndex)     [vtable+0x198]
            ue5::write_bits(buf, sizeof(buf), off,
                            calv_tx_client_instigator, 1);
            ue5::write_sip(buf, sizeof(buf), off, calv_tx_index);
        } else {
            ue5::write_bits(buf, sizeof(buf), off,
                            visibility_request_id, 32);
        }
    };

    const uint32_t calv_fname_bits =
        73u + 8u * static_cast<uint32_t>(pkg_str.size());
    const uint32_t calv_fstring_bits =
        32u + 8u * name_len_with_nul;
    const uint32_t calv_soft_name_no_number_bits =
        1u + calv_fstring_bits;
    const uint32_t calv_raw_param_bits =
        calv_fname_bits + calv_tx_bits + calv_bool_bits;
    const uint32_t calv_raw_fstring_param_bits =
        calv_fstring_bits + calv_tx_bits + calv_bool_bits;
    const uint32_t calv_raw_soft_name_no_number_param_bits =
        calv_soft_name_no_number_bits + calv_tx_bits + calv_bool_bits;

    auto write_calv_fname = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);  // bHardcoded=0
        ue5::write_bits(buf, sizeof(buf), off, name_len_with_nul, 32);
        for (char c : pkg_str)
            ue5::write_bits(buf, sizeof(buf), off,
                            static_cast<uint8_t>(c), 8);
        ue5::write_bits(buf, sizeof(buf), off, 0u, 8);   // NUL terminator
        ue5::write_bits(buf, sizeof(buf), off, 0u, 32);  // FName Number=0
    };

    auto write_calv_fstring = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, name_len_with_nul, 32);
        for (char c : pkg_str)
            ue5::write_bits(buf, sizeof(buf), off,
                            static_cast<uint8_t>(c), 8);
        ue5::write_bits(buf, sizeof(buf), off, 0u, 8);  // NUL terminator
    };

    auto write_calv_soft_name_no_number = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);  // bHardcoded=0
        write_calv_fstring();
    };

    auto write_calv_raw_params = [&]() {
        write_calv_fname();
        write_calv_tx();
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
    };

    auto write_calv_raw_fstring_params = [&]() {
        write_calv_fstring();
        write_calv_tx();
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
    };

    auto write_calv_raw_soft_name_no_number_params = [&]() {
        write_calv_soft_name_no_number();
        write_calv_tx();
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
    };

    auto write_calv_field_loop_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_bits);
        write_calv_fname();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_field_loop_fstring_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_fstring_bits);
        write_calv_fstring();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_field_loop_soft_no_number_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_soft_name_no_number_bits);
        write_calv_soft_name_no_number();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_field_loop_fname_index_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, 16u);
        ue5::write_bits(buf, sizeof(buf), off, calv_fname_index, 16);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_nested_tx_fname_index_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, 16u);
        ue5::write_bits(buf, sizeof(buf), off, calv_fname_index, 16);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        const uint32_t kNestedTxBits = 8u + 8u + calv_tx_bits + 8u;
        ue5::write_sip(buf, sizeof(buf), off, kNestedTxBits);
        ue5::write_sip(buf, sizeof(buf), off, 1u);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_prefixed_fname_index_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_field_loop_fname_index_params();
    };

    auto write_calv_prefixed_nested_tx_fname_index_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_nested_tx_fname_index_params();
    };

    auto write_calv_prefixed_field_loop_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_field_loop_params();
    };

    auto write_calv_field_loop_sip_fname_index_params = [&]() {
        const uint32_t fname_index_bits = calv_sip_bits(calv_fname_index);
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, fname_index_bits);
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_index);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_prefixed_field_loop_sip_fname_index_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_field_loop_sip_fname_index_params();
    };

    auto write_calv_field_loop_empty_fname_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_field_loop_no_fname_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_only_tx_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_only_bool_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_only_fname_index_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, 16u);
        ue5::write_bits(buf, sizeof(buf), off, calv_fname_index, 16);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_empty_field_loop_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_prefixed_only_tx_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_only_tx_params();
    };

    auto write_calv_prefixed_only_bool_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_only_bool_params();
    };

    auto write_calv_prefixed_only_fname_index_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_only_fname_index_params();
    };

    auto write_calv_prefixed_empty_field_loop_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        write_calv_empty_field_loop_params();
    };

    auto write_calv_present_params = [&]() {
        ue5::write_bits(buf, sizeof(buf), off, 1u, 1);
        write_calv_fname();
        ue5::write_bits(buf, sizeof(buf), off, 1u, 1);
        write_calv_tx();
        ue5::write_bits(buf, sizeof(buf), off, 1u, 1);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
    };

    auto write_calv_single_field_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_single_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_raw_param_bits);
        write_calv_raw_params();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_nested_tx_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_bits);
        write_calv_fname();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        const uint32_t kNestedTxBits = 8u + 8u + calv_tx_bits + 8u;
        ue5::write_sip(buf, sizeof(buf), off, kNestedTxBits);
        ue5::write_sip(buf, sizeof(buf), off, 1u);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_nested_tx_fstring_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_fstring_bits);
        write_calv_fstring();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        const uint32_t kNestedTxBits = 8u + 8u + calv_tx_bits + 8u;
        ue5::write_sip(buf, sizeof(buf), off, kNestedTxBits);
        ue5::write_sip(buf, sizeof(buf), off, 1u);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    auto write_calv_nested_tx_soft_no_number_params = [&]() {
        ue5::write_sip(buf, sizeof(buf), off, calv_fname_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_soft_name_no_number_bits);
        write_calv_soft_name_no_number();
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_handle);
        const uint32_t kNestedTxBits = 8u + 8u + calv_tx_bits + 8u;
        ue5::write_sip(buf, sizeof(buf), off, kNestedTxBits);
        ue5::write_sip(buf, sizeof(buf), off, 1u);
        ue5::write_sip(buf, sizeof(buf), off, calv_tx_bits);
        write_calv_tx();
        ue5::write_sip(buf, sizeof(buf), off, 0u);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_handle);
        ue5::write_sip(buf, sizeof(buf), off, calv_bool_bits);
        ue5::write_bits(buf, sizeof(buf), off, 1u, calv_bool_bits);
        ue5::write_sip(buf, sizeof(buf), off, 0u);
    };

    constexpr uint8_t kWireIdx_CALV = 7;
    constexpr uint8_t kDispatchByte = (kWireIdx_CALV << 1) | 0;  // = 0x0E

    if (use_serializeint != 0u) {
        // ── SerializeInt field-record framing (probe ON) ──────────────
        // BunchDataBits = 2 (content-block flags) + SIP(outer_payload_bits)
        //                 + outer_payload_bits, where
        //   outer_payload_bits = SerializeInt(handle,max) bits
        //                      + SIP(param_bits)            (NumPayloadBits)
        //                      + param_bits                 (3 CALV params)
        // All sizes derived from the ACTUAL serialized lengths — the
        // package name is variable, so nothing is hardcoded.  (Compare
        // send_client_restart_native @ ~2985.)
        const uint32_t field_loop_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_fname_bits) + calv_fname_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t field_loop_fstring_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_fstring_bits) + calv_fstring_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t field_loop_soft_no_number_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_soft_name_no_number_bits) +
            calv_soft_name_no_number_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t field_loop_fname_index_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(16u) + 16u +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t field_loop_sip_fname_index_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_sip_bits(calv_fname_index)) +
            calv_sip_bits(calv_fname_index) +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t kNestedTxBits = 8u + 8u + calv_tx_bits + 8u;
        const uint32_t nested_tx_fname_index_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(16u) + 16u +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(kNestedTxBits) + kNestedTxBits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t prefixed_fname_index_param_bits =
            1u + field_loop_fname_index_param_bits;
        const uint32_t prefixed_nested_tx_fname_index_param_bits =
            1u + nested_tx_fname_index_param_bits;
        const uint32_t prefixed_field_loop_param_bits =
            1u + field_loop_param_bits;
        const uint32_t prefixed_field_loop_sip_fname_index_param_bits =
            1u + field_loop_sip_fname_index_param_bits;
        const uint32_t field_loop_empty_fname_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(0u) +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t field_loop_no_fname_param_bits =
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t only_tx_param_bits =
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(calv_tx_bits) + calv_tx_bits +
            calv_sip_bits(0u);
        const uint32_t only_bool_param_bits =
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t only_fname_index_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(16u) + 16u +
            calv_sip_bits(0u);
        const uint32_t empty_field_loop_param_bits = calv_sip_bits(0u);
        const uint32_t prefixed_only_tx_param_bits = 1u + only_tx_param_bits;
        const uint32_t prefixed_only_bool_param_bits = 1u + only_bool_param_bits;
        const uint32_t prefixed_only_fname_index_param_bits =
            1u + only_fname_index_param_bits;
        const uint32_t prefixed_empty_field_loop_param_bits =
            1u + empty_field_loop_param_bits;
        const uint32_t present_param_bits =
            1u + calv_fname_bits + 1u + calv_tx_bits + 1u + calv_bool_bits;
        const uint32_t single_field_param_bits =
            calv_sip_bits(calv_single_handle) + calv_sip_bits(calv_raw_param_bits) +
            calv_raw_param_bits +
            calv_sip_bits(0u);
        const uint32_t nested_tx_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_fname_bits) + calv_fname_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(kNestedTxBits) + kNestedTxBits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t nested_tx_fstring_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_fstring_bits) + calv_fstring_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(kNestedTxBits) + kNestedTxBits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        const uint32_t nested_tx_soft_no_number_param_bits =
            calv_sip_bits(calv_fname_handle) + calv_sip_bits(calv_soft_name_no_number_bits) +
            calv_soft_name_no_number_bits +
            calv_sip_bits(calv_tx_handle) + calv_sip_bits(kNestedTxBits) + kNestedTxBits +
            calv_sip_bits(calv_bool_handle) + calv_sip_bits(calv_bool_bits) + calv_bool_bits +
            calv_sip_bits(0u);
        uint32_t rpc_param_bits = calv_raw_param_bits;
        if (calv_param_mode == 1u) {
            rpc_param_bits = field_loop_param_bits;
        } else if (calv_param_mode == 2u) {
            rpc_param_bits = present_param_bits;
        } else if (calv_param_mode == 3u) {
            rpc_param_bits = single_field_param_bits;
        } else if (calv_param_mode == 4u) {
            rpc_param_bits = nested_tx_param_bits;
        } else if (calv_param_mode == 5u) {
            rpc_param_bits = calv_raw_fstring_param_bits;
        } else if (calv_param_mode == 6u) {
            rpc_param_bits = calv_raw_soft_name_no_number_param_bits;
        } else if (calv_param_mode == 7u) {
            rpc_param_bits = field_loop_fstring_param_bits;
        } else if (calv_param_mode == 8u) {
            rpc_param_bits = nested_tx_fstring_param_bits;
        } else if (calv_param_mode == 9u) {
            rpc_param_bits = field_loop_soft_no_number_param_bits;
        } else if (calv_param_mode == 10u) {
            rpc_param_bits = nested_tx_soft_no_number_param_bits;
        } else if (calv_param_mode == 11u) {
            rpc_param_bits = field_loop_fname_index_param_bits;
        } else if (calv_param_mode == 12u) {
            rpc_param_bits = field_loop_empty_fname_param_bits;
        } else if (calv_param_mode == 13u) {
            rpc_param_bits = field_loop_no_fname_param_bits;
        } else if (calv_param_mode == 14u) {
            rpc_param_bits = nested_tx_fname_index_param_bits;
        } else if (calv_param_mode == 15u) {
            rpc_param_bits = prefixed_fname_index_param_bits;
        } else if (calv_param_mode == 16u) {
            rpc_param_bits = prefixed_nested_tx_fname_index_param_bits;
        } else if (calv_param_mode == 17u) {
            rpc_param_bits = only_tx_param_bits;
        } else if (calv_param_mode == 18u) {
            rpc_param_bits = only_bool_param_bits;
        } else if (calv_param_mode == 19u) {
            rpc_param_bits = only_fname_index_param_bits;
        } else if (calv_param_mode == 20u) {
            rpc_param_bits = empty_field_loop_param_bits;
        } else if (calv_param_mode == 21u) {
            rpc_param_bits = prefixed_only_tx_param_bits;
        } else if (calv_param_mode == 22u) {
            rpc_param_bits = prefixed_only_bool_param_bits;
        } else if (calv_param_mode == 23u) {
            rpc_param_bits = prefixed_only_fname_index_param_bits;
        } else if (calv_param_mode == 24u) {
            rpc_param_bits = prefixed_empty_field_loop_param_bits;
        } else if (calv_param_mode == 25u) {
            rpc_param_bits = prefixed_field_loop_sip_fname_index_param_bits;
        } else if (calv_param_mode == 26u) {
            rpc_param_bits = prefixed_field_loop_param_bits;
        } else if (calv_param_mode == 27u) {
            rpc_param_bits = field_loop_sip_fname_index_param_bits;
        } else if (calv_param_mode == 28u) {
            rpc_param_bits = field_loop_param_bits;
        }
        const bool calv_prefix_before_npb =
            calv_param_mode == 27u || calv_param_mode == 28u;
        const uint32_t repindex_bits = static_cast<uint32_t>(
            ue5::serialize_int_bit_count(calv_handle, calv_max));
        const uint32_t numpayload_sip_bits = calv_sip_bits(rpc_param_bits);
        const uint32_t outer_payload_bits =
            repindex_bits + (calv_prefix_before_npb ? 1u : 0u) +
            numpayload_sip_bits + rpc_param_bits;
        const uint32_t outer_size_varint_bits =
            calv_sip_bits(outer_payload_bits);
        const uint32_t bunch_data_bits =
            2u + outer_size_varint_bits + outer_payload_bits;
        ue5::write_bits(buf, sizeof(buf), off, bunch_data_bits, 13);

        // content block: [bHasRepLayout=0][bIsActor=1][SIP(payload_bits)]
        ue5::write_bits(buf, sizeof(buf), off, 0u, 1);  // bHasRepLayout=0
        ue5::write_bits(buf, sizeof(buf), off, 1u, 1);  // bIsActor=1
        ue5::write_sip (buf, sizeof(buf), off, outer_payload_bits);

        // field record: [SerializeInt(handle,max)][SIP(param_bits)]
        ue5::write_serialize_int(buf, sizeof(buf), off, calv_handle, calv_max);
        if (calv_prefix_before_npb) {
            ue5::write_bits(buf, sizeof(buf), off, 0u, 1);
        }
        ue5::write_sip (buf, sizeof(buf), off, rpc_param_bits);

        if (calv_param_mode == 1u) {
            write_calv_field_loop_params();
        } else if (calv_param_mode == 2u) {
            write_calv_present_params();
        } else if (calv_param_mode == 3u) {
            write_calv_single_field_params();
        } else if (calv_param_mode == 4u) {
            write_calv_nested_tx_params();
        } else if (calv_param_mode == 5u) {
            write_calv_raw_fstring_params();
        } else if (calv_param_mode == 6u) {
            write_calv_raw_soft_name_no_number_params();
        } else if (calv_param_mode == 7u) {
            write_calv_field_loop_fstring_params();
        } else if (calv_param_mode == 8u) {
            write_calv_nested_tx_fstring_params();
        } else if (calv_param_mode == 9u) {
            write_calv_field_loop_soft_no_number_params();
        } else if (calv_param_mode == 10u) {
            write_calv_nested_tx_soft_no_number_params();
        } else if (calv_param_mode == 11u) {
            write_calv_field_loop_fname_index_params();
        } else if (calv_param_mode == 12u) {
            write_calv_field_loop_empty_fname_params();
        } else if (calv_param_mode == 13u) {
            write_calv_field_loop_no_fname_params();
        } else if (calv_param_mode == 14u) {
            write_calv_nested_tx_fname_index_params();
        } else if (calv_param_mode == 15u) {
            write_calv_prefixed_fname_index_params();
        } else if (calv_param_mode == 16u) {
            write_calv_prefixed_nested_tx_fname_index_params();
        } else if (calv_param_mode == 17u) {
            write_calv_only_tx_params();
        } else if (calv_param_mode == 18u) {
            write_calv_only_bool_params();
        } else if (calv_param_mode == 19u) {
            write_calv_only_fname_index_params();
        } else if (calv_param_mode == 20u) {
            write_calv_empty_field_loop_params();
        } else if (calv_param_mode == 21u) {
            write_calv_prefixed_only_tx_params();
        } else if (calv_param_mode == 22u) {
            write_calv_prefixed_only_bool_params();
        } else if (calv_param_mode == 23u) {
            write_calv_prefixed_only_fname_index_params();
        } else if (calv_param_mode == 24u) {
            write_calv_prefixed_empty_field_loop_params();
        } else if (calv_param_mode == 25u) {
            write_calv_prefixed_field_loop_sip_fname_index_params();
        } else if (calv_param_mode == 26u) {
            write_calv_prefixed_field_loop_params();
        } else if (calv_param_mode == 27u) {
            write_calv_field_loop_sip_fname_index_params();
        } else if (calv_param_mode == 28u) {
            write_calv_field_loop_params();
        } else {
            write_calv_raw_params();
        }

        spdlog::info("[S>C] CALV framing=SerializeInt handle={} (max={} -> "
                     "{} bits) mode-source={} handle-source={} max-source={} "
                     "param_mode={} param-mode-source={} raw_param_bits={} "
                     "raw_fstring_param_bits={} raw_soft_nonum_param_bits={} "
                     "rpc_param_bits={} bool_bits={} bool-bits-source={} "
                     "tx_mode={} tx-mode-source={} tx_bits={} "
                     "handles={}/{}/{} fname_index={} bdb={}",
                     calv_handle, calv_max, repindex_bits,
                     calv_mode_from_file ? "probe-file" : "default(on)",
                     calv_handle_from_file ? "probe-file" : "default(21)",
                     calv_max_from_file ? "probe-file" : "default(1035)",
                     calv_param_mode,
                     calv_param_mode_from_file ? "probe-file" : "default(raw)",
                     calv_raw_param_bits, calv_raw_fstring_param_bits,
                     calv_raw_soft_name_no_number_param_bits,
                     rpc_param_bits, calv_bool_bits,
                     calv_bool_bits_from_file ? "probe-file" : "default(1)",
                     calv_tx_mode,
                     calv_tx_mode_from_file ? "probe-file" : "default(sip)",
                     calv_tx_bits,
                     calv_fname_handle, calv_tx_handle, calv_bool_handle,
                     calv_fname_index,
                     bunch_data_bits);
    } else {
        // ── Legacy SIP(7) framing (probe OFF — byte-identical to before) ─
        // Total bunch_data_bits (incl. dispatch byte)
        //   = 8 + calv_fname_bits + calv_tx_bits + calv_bool_bits
        //   = 114 + 8N with the raw-32 TransactionId (probe_calv_tx_mode=0);
        //     the SIP TransactionId (default) makes this width-dependent.
        const uint32_t bunch_data_bits = 8u + calv_raw_param_bits;
        ue5::write_bits(buf, sizeof(buf), off, bunch_data_bits, 13);

        // ── Payload: dispatch byte + 3 params per the exec thunk ───────
        // wire_idx 7 verified 2026-04-28 via direct wire protocol notes:
        //   Client* dispatch table base = protocol-ref (offset from observed
        //   protocol-ref calibrated against ClientRestart at idx 31 verified
        //   wire_idx 31).  Entry [7] @ protocol-ref first qword points to
        //   string "ClientAckUpdateLevelVisibility".
        ue5::write_bits(buf, sizeof(buf), off, kDispatchByte, 8);

        // ── Param 1: FName PackageName (soft form) ─────────────────────
        write_calv_fname();

        // ── Param 2: uint32 TransactionId (= VisibilityRequestId echo) ──
        // RANK 2 (2026-06-09): echo the live VisibilityRequestId the client
        // sent in the triggering SULV (decoded at aftASCII+6 in the SULV
        // recognizer) so the client correlates this ACK to its pending
        // make-visible transaction and finalizes World Partition streaming.
        // Falls back to 0 when not decoded (preserves prior behavior).
        write_calv_tx();

        // ── Param 3: bool bClientAckCanMakeVisible (1 BIT, not 8) ──────
        // CRITICAL: must be TRUE to grant permission to make level visible.
        // FBoolProperty::NetSerializeItem reads exactly 1 bit (per binary
        // RE — different from the in-memory C++ struct which uses 1 byte).
        ue5::write_bits(buf, sizeof(buf), off, 1u, 1);

        spdlog::info("[S>C] CALV framing=legacy-SIP selector=0x{:02X} "
                     "(SIP(7)) param_bits={} bdb={}",
                     kDispatchByte, calv_raw_param_bits, bunch_data_bits);
    }

    // ── Termination ────────────────────────────────────────────────
    ue5::write_bits(buf, sizeof(buf), off, 1, 1); // sentinel
    size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);
    if (pkt_len == 0) {
        // The package name came from the client and does not fit the 256-byte packet: add_termination
        // refuses it (it used to hand sendto a length past the buffer). Nothing is sent, so the ch=3
        // chSeq taken above must go back to whichever tracker supplied it, or that channel stalls
        // forever on a sequence that was never sent.
        if (trk_it != cs.last_outgoing_reliable_chseq.end()) {
            trk_it->second = (trk_it->second - 1) & 0x3FF;
        } else {
            cs.reliable_seq = (cs.reliable_seq - 1) & 0x3FF;
        }
        spdlog::warn("[S>C] ClientAckUpdateLevelVisibility #{} to {}: a {}-character package name does "
                     "not fit one {}-byte packet, not sent", n, key, pkg_str.size(), sizeof(buf));
        return false;
    }

    uint16_t sent_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;

    int sent = send_to_client(buf, pkt_len, client_addr);
    if (sent > 0) {
        if (use_serializeint != 0u) {
            spdlog::warn("[S>C] >> ClientAckUpdateLevelVisibility #{} to {} "
                         "({}B selector_mode=SerializeInt handle={} max={} "
                         "seq={} chSeq={} triggered_by_ch={} VisReqId={} pkg='{}')",
                         n, key, pkt_len, calv_handle, calv_max, sent_seq,
                         ch_seq, triggering_ch_idx, visibility_request_id,
                         pkg_str);
        } else {
            spdlog::warn("[S>C] >> ClientAckUpdateLevelVisibility #{} to {} "
                         "({}B selector_mode=legacy-SIP selector=0x{:02X} "
                         "handle=disabled max=disabled seq={} chSeq={} "
                         "triggered_by_ch={} VisReqId={} pkg='{}')",
                         n, key, pkt_len, kDispatchByte, sent_seq, ch_seq,
                         triggering_ch_idx, visibility_request_id, pkg_str);
        }
    } else {
        spdlog::warn("[GameServer]    ClientAckUpdateLevelVisibility STUB send FAILED");
        return false;
    }

    if (ProxyLogger::instance().enabled())
        ProxyLogger::instance().log_udp("S>C", key, buf, pkt_len,
                                         "ClientAckUpdateLevelVisibility-STUB");
    return true;
}

bool GameServer::ride_actor_base(ClientState& cs, const std::string& client_key,
                                 const aoc::wire::PackedCharacterMove& based,
                                 std::vector<aoc::wire::PackedCharacterMove>* position_moves,
                                 bool accept_movement) {
    if (!based.based || based.has_base_bone) return false;
    std::optional<aoc::wire::PackedCharacterMove> resolved;
    for (const auto& [other_key, other] : clients_) {
        if (other.active_mount) {
            const auto& mount = *other.active_mount;
            const auto capsule = aoc::net::MountLayout::at(mount.actor, aoc::net::MountLayout::kCapsule);
            if (aoc::net::actor_base_matches(mount.actor, capsule, based)) {
                resolved = aoc::net::actor_based_move(based, mount.where, mount.facing);
                break;
            }
        }
        if (other_key != client_key && other.position_current) {
            if (const auto* body = remote_players_.body_of(other.char_id); body && body->is_valid()) {
                const auto capsule = aoc::net::PlayerBody::at(*body, aoc::net::PlayerBody::kCollisionCylinder);
                if (aoc::net::actor_base_matches(*body, capsule, based)) {
                    resolved = aoc::net::actor_based_move(based, *other.position_current, other.facing_deg);
                    break;
                }
            }
        }
    }
    if (!resolved) {
        const auto try_npc = [&](const aoc::world::NpcCombatant& npc) -> bool {
            const aoc::protocol::emit::FIntrepidNetworkGUID actor{npc.actor_guid, npc.server_id, npc.randomizer};
            const aoc::protocol::emit::FIntrepidNetworkGUID capsule{npc.capsule_guid, npc.server_id, npc.randomizer};
            if (!aoc::net::actor_base_matches(actor, capsule, based)) return false;
            resolved = aoc::net::actor_based_move(based, {npc.x, npc.y, npc.z}, npc_facing(npc));
            return true;
        };
        if (const auto* npc = npc_combat_.find(based.base_object); npc && try_npc(*npc)) {
        } else if (!based.base_inline && based.base_object > 22) {
            if (const auto* by_cap = npc_combat_.find(based.base_object - 22); by_cap && try_npc(*by_cap)) {
            }
        }
        if (!resolved && cs.position_current) {
            for (const auto& [actor_id, npc] :
                 npc_combat_.nearby((*cs.position_current)[0], (*cs.position_current)[1], 1000.0)) {
                if (try_npc(npc)) break;
            }
        }
    }
    if (!resolved || !aoc::net::valid_character_position(resolved->location)) return false;
    if (!accept_movement) return true;
    // Keep based=true so judge_movement reanchors and feed_fall resets on dynamic-actor bases (#1548, #1550).
    resolved->based = true;
    cs.pawn_move_at = std::chrono::steady_clock::now();
    if (position_moves) position_moves->push_back(*resolved);
    return true;
}
