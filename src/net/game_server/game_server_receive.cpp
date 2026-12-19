// Out-of-line GameServer members split from game_server_receive.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "net/connection/volume_question.h"

// Included inside GameServer (net/game_server/game_server.h). Packets
// coming in, and the one function that puts them out.
//
// `handle_packet` parses the outer header and decides what a datagram is: a
// handshake goes to HandshakeService, anything else is game data.
// `handle_game_data` is the 570-line walk over what a client sends -- the
// NMT control messages that follow the handshake, the RPCs it calls on its
// PlayerController and its pawn, its movement, and the acknowledgements
// that tell us which of our packets arrived.
//
// `send_to_client_impl` sits here because it is the other half of the same
// socket: it is named `_impl` because `IGameServerHost::send_to_client` is
// virtual and calling it from inside the class would recurse.
//
// A file split, not a class split -- see game_server_combat.inl.


/// Send UDP packet to a client (original implementation, renamed so
/// the IGameServerHost virtual above can call into it without
/// creating a recursive cycle).
int GameServer::send_to_client_impl(const uint8_t* data, size_t len, const sockaddr_in& dest) {
    // The last line before the socket: a datagram past the client's
    // MaxPacket (1028 bytes, aoc::net::fits_client_datagram) is dropped
    // by its receive unread and never acknowledged, so sending it does
    // nothing but make the client log "Received Packet with bytes > max
    // MTU". Until 2026-10-01 two Aven's End trainers' opens went out as
    // such datagrams and the resend sent them again on every ack report
    // for the rest of the session. Every builder now cuts what it sends
    // to fit (NpcEmitter::open_fragments, open_pieces), so this only
    // fires on a bug: said loudly, with the bunches it carried, and not
    // sent. The caller sees it as gone out, the way a packet lost on the
    // way looks, so its sequence and resend record stay as they are; a
    // reliable bunch in it is then reported lost and given up rather
    // than sent again (resend_lost_bunches, kMaxAppendBits).
    if (!aoc::net::fits_client_datagram(len)) {
        const uint64_t n = ++oversize_datagrams_;
        if (n <= 20 || n % 1000 == 0) {
            char addr_buf[32] = {};
            inet_ntop(AF_INET, &dest.sin_addr, addr_buf, sizeof(addr_buf));
            spdlog::error("[Net] BUG: a {}-byte datagram to {}:{} is past the client's {}-byte MaxPacket, "
                          "which drops it unread; not sent ({} such this run). It carries: {}",
                          len, addr_buf, ntohs(dest.sin_port), ue5::kMaxPacketBytes, n,
                          aoc::net::describe_outgoing_bunches(data, len));
        }
        return static_cast<int>(len);
    }
    // A test bot's connection (net/test_player.h, ClientState::bot):
    // `dest` is a zeroed `sockaddr_in`, and `sendto` to it would fail
    // with a return below zero -- which `send_kept` and the use path
    // both read as the send having failed. There is no socket to fail
    // on; the bunch is simply not carried anywhere, and the caller sees
    // the same "went out" `len` a real send would have returned, so its
    // sequence tracker and resend record stay exactly as they would for
    // a client that received it (aoc::net::has_socket,
    // net/connection/client_state.h).
    if (!aoc::net::has_socket(dest)) {
        // Kept for `!bot seen` (net/bot_outbox.h): the port is the bot's tag.
        if (dest.sin_port != 0) {
            // Only what carries a bunch is kept; a keepalive or an acknowledgement is counted.
            if (aoc::net::scan_outgoing_packet(data, len).empty())
                bot_outbox_.quiet(ntohs(dest.sin_port));
            else
                bot_outbox_.record(ntohs(dest.sin_port),
                                   std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
                                   len, aoc::net::describe_outgoing_bunches(data, len));
        }
        spdlog::trace("[GameServer] SND dropped for a bot connection (len={})", len);
        return static_cast<int>(len);
    }
    // Diagnostic: every outgoing packet logs last4 so we can correlate
    // with client's "0's in last byte" warnings.
    if (len > 0) {
        spdlog::trace("[GameServer] SND len={} last4=[{:02x} {:02x} {:02x} {:02x}]",
                      len,
                      len >= 4 ? data[len-4] : 0, len >= 3 ? data[len-3] : 0,
                      len >= 2 ? data[len-2] : 0, data[len-1]);
    }
    if (len > 0 && data[len - 1] == 0) {
        spdlog::error("[GameServer] BUG: ZERO LAST BYTE in outgoing packet! len={} last8=[{:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x}]",
                      len,
                      len >= 8 ? data[len-8] : 0, len >= 7 ? data[len-7] : 0,
                      len >= 6 ? data[len-6] : 0, len >= 5 ? data[len-5] : 0,
                      len >= 4 ? data[len-4] : 0, len >= 3 ? data[len-3] : 0,
                      len >= 2 ? data[len-2] : 0, data[len-1]);
        spdlog::error("[GameServer]   full hex: {}", ue5::hex_dump(data, len, 128));
    }
    // A virtual 240.0.x.y address leaves sealed in the tunnel, any other as a plain datagram; the guards above ran
    // on the inner datagram (net/connection/tunnel_io.h). In native mode the outbox's thread seals and sends it, in
    // the order of these calls, and it counts as gone out here (net/connection/udp_outbox.h).
    const int sent = outbox_ && outbox_->send(data, len, dest) ? static_cast<int>(len)
                                                               : aoc::net::send_datagram(tunnels_, sock_, data, len, dest);

    // ── S>C counter (symmetric with << C>S #N logging) ──────────────
    // Every outgoing UDP packet gets a sequence-independent monotonic
    // counter so users can see the full S>C stream alongside C>S.
    // The line is trace; the address is formatted only when it is going to
    // be written, since this runs once per datagram sent.
    if (sent > 0) {
        const uint32_t n = ++sc_pkt_counter_;
        if (!spdlog::should_log(spdlog::level::trace)) return sent;
        char addr_buf[32] = {};
        inet_ntop(AF_INET, &dest.sin_addr, addr_buf, sizeof(addr_buf));
        spdlog::trace("[GameServer] >> S>C #{} to {}:{} {}B "
                     "first8=[{:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x}] "
                     "last4=[{:02x} {:02x} {:02x} {:02x}]",
                     n, addr_buf, ntohs(dest.sin_port), sent,
                     len >= 1 ? data[0] : 0, len >= 2 ? data[1] : 0,
                     len >= 3 ? data[2] : 0, len >= 4 ? data[3] : 0,
                     len >= 5 ? data[4] : 0, len >= 6 ? data[5] : 0,
                     len >= 7 ? data[6] : 0, len >= 8 ? data[7] : 0,
                     len >= 4 ? data[len-4] : 0, len >= 3 ? data[len-3] : 0,
                     len >= 2 ? data[len-2] : 0, data[len-1]);
    } else if (sent < 0) {
        spdlog::warn("[GameServer] >> S>C SEND FAILED (len={}, WSAGetLastError={})",
                     len,
#ifdef _WIN32
                     WSAGetLastError()
#else
                     errno
#endif
                     );
    }
    return sent;
}


// ── Handshake handling (emulation mode) ─────────────────────────────


// ── What the handshake asks of the rest of the server ───────────────
//  (net/handshake_service.h). Each one is what the two handlers used to
//  reach across for directly.

/// A new handshake on a key the server already knows: the connection
/// before it is forgotten the same way a timed-out one is
/// (`forget_connection`), except that the record stays -- the handshake
/// is holding it, and `init_sequences` resets it after the Response.
/// Called with `client_mu_` held, before `init_from` overwrites the
/// record's character id with the new one, so a relog of the same
/// character on the same port writes the last grounded position of the
/// session it ends. That write is under the lock, as the receive path's
/// own once-a-second write already is.
void GameServer::on_connection_restarting(const std::string& key)  {
    const auto leaving = forget_connection_locked(key, false);
    if (!leaving.character_id.empty())
        spdlog::info("[GameServer] {} restarted: {} taken out of the world", key,
                     leaving.character_id);
    write_departing_position(leaving);
}

bool GameServer::character_logout_lingering(const std::string& /*key*/, std::string_view char_id) {
    if (!config_.native_mode || is_relay_mode() || char_id.empty()) return false;
    const auto now = std::chrono::steady_clock::now();
    for (auto& [other_key, other] : clients_) {
        if (other.bot || other.char_id != char_id) continue;
        if (other.logout_linger.lingering(now)) return true;
        // A player who hard-killed their client (no ch0 close) while Corrupted, Combatant, or in active PvP
        // combat must not pull their vulnerable body off the battlefield onto a loading screen by relogging
        // immediately (#1907). Live connections send ~30-34 pps, so >=3s silence means the old client is gone.
        if (!other.closed_by_client && other.position_current &&
            other.last_activity.time_since_epoch().count() != 0 &&
            now - other.last_activity >= std::chrono::seconds(3) &&
            arm_combat_logout_linger(other, other_key, now)) {
            other.closed_by_client = true;
            return true;
        }
    }
    return false;
}


/// A ticket for `character_id` was redeemed for `key` (the first time; net/connection/handshake_service.h): every other connection that
/// still holds the character is taken out of the world first. `WorldState::seat` hands a character to the newest key, so an older
/// connection that lingered until the idle reap kept acting on it through `cs.char_id`, and the character ping-ponged between the two
/// (docs/anticheat.md). A legitimate relog loses its old connection a few seconds early. Called with `client_mu_` held, before `key`'s
/// record opens; its cooldowns are parked on the way out (`forget_connection_locked`) for the login that follows.
void GameServer::on_character_redeemed(const std::string& key, const std::string& character_id)  {
    if (!config_.native_mode || character_id.empty()) return;
    std::vector<std::string> older;
    for (const auto& [other, client] : clients_)
        if (other != key && client.char_id == character_id) older.push_back(other);
    for (const auto& other : older) {
        const auto leaving = forget_connection_locked(other, true);
        spdlog::info("[GameServer] {} is superseded by {}: {} taken out of the world", other, key, character_id);
        write_departing_position(leaving);
        if (live_world_) live_world_->on_client_disconnected(leaving.key);
    }
}

void GameServer::on_connection_established(const std::string& key)  {
    // Subsequent data packets get routed through LiveWorld's dispatcher
    // (see maybe_feed_live_world()). No-op without --enable-live-world.
    if (!live_world_) return;
    live_world_->on_client_connected(key);
    // Session G: populate the live world with the player's actors so
    // BroadcastManager has something to fan out to UdpPacketEmitter.
    if (config_.session_g_spawn_actors) spawn_session_g_actors_for(key);
}

int GameServer::send(const uint8_t* data, size_t len, const sockaddr_in& to)  {
    return send_to_client(data, len, to);
}

void GameServer::handle_packet(const uint8_t* data, size_t len,
                   const sockaddr_in& client_addr) {
    // A handshake datagram is answered, or not, by HandshakeService, which keeps nothing until its cookie
    // returns and parses nothing before its per-source limiter has let the datagram through
    // (net/connection/handshake_service.h). The 240/4 refusal is not here: a tunnelled client's datagrams come
    // through this function with a virtual 240.0.x.y address; only the plaintext receive path refuses them
    // (run_loop).
    if (ue5_hs::is_handshake_datagram(data, len)) {
        handshake_.handle_datagram(data, len, client_addr);
        return;
    }

    // Everything else is the game's, and the game's parsing trusts what it reads: it goes on only from an address
    // with a connection record, carrying that connection's custom field (net/connection/datagram_gate.h).
    // ponytail: addr_key allocates and the gate takes client_mu_ for EVERY such datagram, unknown source or not
    // (net/connection/datagram_gate.h). Upgrade: allow_source first, or a lock-free known-address pre-filter.
    const std::string key = addr_key(client_addr);
    const auto admitted = aoc::net::admit_game_datagram(clients_, client_mu_, key, data, len, gate_stats_);
    if (admitted != aoc::net::Admit::Ok) {
        const uint64_t n = ++gate_log_count_;
        if (aoc::net::log_this_one(n))
            spdlog::info("[Gate] datagram from {} dropped before parsing: {} ({} such)", key,
                         admitted == aoc::net::Admit::Short ? "too short" :
                         admitted == aoc::net::Admit::UnknownSource ? "no connection" : "wrong custom field", n);
        return;
    }
    // The client's MaxPacket is 1028 bytes (docs/bunch-header-data-bits.md:10), but that it also bounds what it sends is not cited
    // anywhere: an oversize datagram is counted ([Suspect] malformed) and dropped only when AOC_ANTICHEAT_TUNING says
    // transport.drop_oversize. Native mode only, both the report and the drop: the replay path logs nothing new; the shipped file logs.
    if (config_.native_mode && len > anticheat_tuning_.transport.max_datagram_bytes) {
        aoc::anticheat::report(aoc::anticheat::Kind::malformed, key,
                               fmt::format("datagram of {} bytes, over {}", len, anticheat_tuning_.transport.max_datagram_bytes));
        if (anticheat_tuning_.transport.drop_oversize) return;
    }
    handle_game_data(data, len, client_addr, key);
}




/// A ridden mount's own moves onto its own fall (`ActiveMount::fall`; docs/fall-damage.md "Mounts"), each in order,
/// and a landing priced on the mount's sheet (`land_mount_fall`). Retail's fall tick (protocol-ref) has one caller,
/// UMountComponent::TickComponent (protocol-ref), which runs it on the mount: the rider has no MountComponent and takes
/// nothing (`feed_fall` stands aside while seated). The tick drops the fall while the mount's owner is invulnerable
/// (GetCreatureOwner's bInvulnerable, protocol-ref-protocol-ref), which `!god` stands for here. As `feed_fall`, only a
/// fall the mount made by itself counts: the tracker is reset, and nothing landed, on a teleport under way or its
/// corrections, a bot, a rider shown dead, a mount not ridden or not to be struck (summoning, dissolving, dead, the
/// old sheet), a move on a movement base (reset where it is read, game_server_inbound.cpp) or an invalid position.
/// `AOC_FALL_DAMAGE_OFF=1` or the switch `falls` off turns it off.
void GameServer::feed_mount_fall(ClientState& cs, const std::string& key, const std::vector<aoc::wire::PackedCharacterMove>& moves,
                     const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held, bool in_order) {
    if (!in_order || !cs.active_mount) return;   // a reordered or repeated packet: its moves are older than the tracker's
    static const bool off = aoc::config::dev_settings::flag("AOC_FALL_DAMAGE_OFF");   // read once per process
    auto& mount = *cs.active_mount;
    const bool placed = teleport_held || cs.teleport.has_value() || !teleport.corrections.empty();
    if (off || !mount_stats_catalog().switches().falls || cs.bot || !mount.ridden || placed || cs.invulnerable ||
        cs.player_death.shown_dead() || !mount_strikable(mount)) {
        mount.fall.reset();
        return;
    }
    for (const auto& move : moves) {
        // A landing before this one killed it, and its rider is on foot: the rest of the packet's moves are not its.
        if (!cs.active_mount || !cs.active_mount->ridden) break;
        if (!aoc::net::valid_character_position(move.location)) {
            cs.active_mount->fall.reset();
            continue;
        }
        if (const auto landing = cs.active_mount->fall.observe(move)) land_mount_fall(cs, key, *landing);
    }
}


/// The character's own moves onto its fall (features/players/net/fall_tracker.h, docs/fall-damage.md), each in order,
/// and a landing priced and taken off health (`land_fall`): retail's fall tick, which runs on the server's own movement
/// component, rebuilt from the moves the client sends. Only a fall the character made by itself counts, so the
/// tracker is reset, and nothing landed, whenever something else holds or puts the pawn somewhere: a teleport under
/// way or its corrections (a placement, a respawn's hold and its fall guard, a login's hold: player_teleport.h), a
/// lift's ride, a seat on a mount or a wagon, a move on a movement base (reset where it is read,
/// game_server_inbound.cpp: no based move is among `moves`), a bot, a death -- the same roads
/// `judge_movement` and `feed_ground_trail` stand aside for. `!god`'s invulnerability drops the fall too, as retail's
/// tick drops an invulnerable character's. AOC_FALL_DAMAGE_OFF=1 turns it all off.
void GameServer::feed_fall(ClientState& cs, const std::string& key, const std::vector<aoc::wire::PackedCharacterMove>& moves,
               const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held, bool lifted,
               bool in_order) {
    if (!in_order) return;   // a reordered or repeated packet: its moves are older than the tracker's
    static const bool off = aoc::config::dev_settings::flag("AOC_FALL_DAMAGE_OFF");   // read once per process
    const bool placed = teleport_held || cs.teleport.has_value() || !teleport.corrections.empty() || lifted;
    const bool seated = (cs.active_mount && cs.active_mount->ridden) || caravans_.drives_a_wagon(key);
    if (off || cs.bot || placed || seated || cs.invulnerable
        || cs.player_death.shown_dead()) {
        cs.fall.reset();
        return;
    }
    // A character dead and not yet shown so lands nothing either: `land_fall` asks its own snapshot.
    for (const auto& move : moves) {
        if (!aoc::net::valid_character_position(move.location) || move.based) {
            cs.fall.reset();
            continue;
        }
        if (const auto landing = cs.fall.observe(move)) land_fall(cs, key, *landing);
    }
}


/// The time of the datagram being handled, as a time point: its ARRIVAL, not the time the combat loop gets to it; `now` when the datagram was not queued.
/// Everything the movement judge compares in time runs on it -- the gates' wall clock (`movement_wall`), the ability exemption's window and the
/// trigger's own stamp (`last_trigger_at`) -- so that a trigger that arrived before a stall and the moves that arrived after it keep their order.
std::chrono::steady_clock::time_point GameServer::handling_time(std::chrono::steady_clock::time_point now) const {
    return handling_received_at_ == std::chrono::steady_clock::time_point{} ? now : handling_received_at_;
}


/// The wall clock the movement gates run on, in seconds: the datagram's ARRIVAL time (`handling_time`). The gate holds a client's move clock to the
/// wall clock (MoveGate Clock), and a stall of the loop makes the datagrams it held up arrive at once with the client time of a long while: prod
/// 2026-11-17 09:54-09:56 UTC, a 22 s DB wait in the combat loop, four players got "runs its move clock more than 1.05x" and were corrected.
/// Stamped on the receive thread, the datagrams keep the time they were really sent in, and the stall is invisible to the clock. The queue holds 2048
/// datagrams and drops the newest: after a stall longer than that the gap that is left is NOT a pause (the pawn may have walked all of it, 12 000+ cm
/// in 22 s, which would overdraw the speed budget), so it is an unknown path: `inbound_drop_epoch_` re-anchors every gate at its next move.
double GameServer::movement_wall(std::chrono::steady_clock::time_point now) const { return steady_seconds(handling_time(now)); }

std::optional<aoc::net::WalkHold::Answer> GameServer::judge_movement(ClientState& cs, const std::string& key, bool teleporting,
                                                         const aoc::wire::PackedCharacterMove& move) {
    float stamp = 0;
    std::memcpy(&stamp, &move.timestamp_bits, sizeof(stamp));   // a float of seconds on the wire (MoveStream::take)
    const double wall = movement_wall(std::chrono::steady_clock::now());
    auto& judge = cs.anticheat.move;
    const auto* anchor = judge.anchor();
    // An ability that moves the pawn is in flight (a lunge, a leap, a blink, a sprint: design/ability-gates.json, docs/re/teleport-records.json):
    // the server knows a use is live from its trigger to its end (`last_trigger_live`), and the smallest hook that is right is to take every
    // move of it as a new place and judge none -- the grace window after it covers the landing. A HELD ability (Guard, Sprint) stays "live" after
    // the key comes up -- nothing ends it (`expire_active_ability` returns early for a held one, `holding.ability_id` is never cleared) -- so
    // it only counts while its hold stands: the same lapse test as use_cancel.h `hold_live` (every repeated trigger renews `holding.until`
    // by at least kHoldGrace, 250 ms, so a released hold lapses within that of the last repeat).
    const auto now_tp = handling_time(std::chrono::steady_clock::now());   // the clock of `wall` and of `last_trigger_at`
    const bool hold_lapsed = aoc::abilities::held_by(cs.holding, cs.last_trigger_ability) && now_tp >= cs.holding.until;
    const bool ability_moves = cs.last_trigger_live && !hold_lapsed;
    auto& watch = cs.anticheat.watch;
    // Something else put the pawn where it is: the gate takes the move as a new place, the position check forgets what it knew.
    const bool lost_datagrams = cs.anticheat.drop_epoch != inbound_drop_epoch_;   // the inbound queue lost datagrams since this gate's last move
    cs.anticheat.drop_epoch = inbound_drop_epoch_;
    // A restricted volume (config/world/restricted-volumes.json, docs/restricted-volumes.md): a move into a box, or across it, is refused and
    // the pawn put back where the last accepted move left it -- before the exemptions below, so a leap or a blink does not carry it over the wall;
    // only a GM walking through the world (!noclip) is not held. A move that starts inside a box is never refused by it (the way out stays open).
    // Asked of EVERY move of the character's own, the ones the gate's early return below takes as a new place included, and measured from
    // `position_current` (the last accepted place), never from the gate's anchor: the anchor differs from it exactly when something else moved
    // the pawn -- a dismount's first step after a ride that `judge_vehicle` followed, or a move the position check put back, whose anchor is the
    // put-back place -- and a move taken as a new place there walked into a box unasked (the #1565/#1566 review). Not asked, as the
    // early return does not judge them: a move on a movement base, a teleport under way (the player is not placed yet either); a bot, and a
    // world with no volumes, are let by in `ask_volumes`, which every ask goes through.
    // The player's `VolumeHold` answers (world/volume_hold.h): the line from `position_current` where that is the path taken; only the
    // destination where the move's start is not known (datagrams were lost before it, a teleport's Place stage was never taken); and
    // a refusal that stands -- a ride's, which nothing corrected, ended by getting off -- keeps the first step on foot from jumping the box.
    if (!move.based && !teleporting) {
        const auto asked = aoc::net::ask_volumes(restricted_volumes_, cs, key, character_states_, move.location, inbound_drop_epoch_, "move");
        if (asked.refused) {
            const auto held_at = *cs.position_current;
            judge.reanchor(held_at, stamp, wall);
            aoc::anticheat::reset_position(watch, wall);
            return aoc::net::WalkHold::put_back(move.timestamp_bits, held_at);
        }
    }
    if (cs.bot || move.based || teleporting || lost_datagrams || !cs.position_current || !anchor || *anchor != *cs.position_current) {
        judge.reanchor(move.location, stamp, wall);
        aoc::anticheat::reset_position(watch, wall);
        return std::nullopt;
    }
    const auto terms = move_terms(cs, key, now_tp);
    if (terms.exempt) {   // a GM walking through the world, or a movement ability's budgeted window
        judge.reanchor(move.location, stamp, wall);
        aoc::anticheat::reset_position(watch, wall);
        return std::nullopt;
    }
    const auto name = [&] { return character_states_.name_of(key).value_or(key); };   // asked only when the module says a line
    // A live ability (every swing, a held Sprint or Guard, a fishing session) moves the gate's place, not the position check's: the world data
    // is as true under a swinging pawn as under a walking one, so the check goes on sampling.
    if (ability_moves) {
        judge.reanchor(move.location, stamp, wall);
    } else {
        const auto& config = anticheat_tuning_.movement.gate;
        const auto verdict = judge.feed(config, anticheat_tuning_.movement.enforce, move.location, move.movement_mode, stamp, wall,
                                        terms.speed_scale, 1.0);   // every Speed finding of the walk is corrected under `correct`
        aoc::anticheat::on_move(watch, verdict, config, wall, name, cs.account);   // the module counts and says it; the name is not bound: the account is given
        if (verdict.correct_at) return aoc::net::WalkHold::put_back(move.timestamp_bits, *verdict.correct_at);   // the move is refused: no place to hold against the world data
    }
    // The place against the world data. A seat or a death is a place something else holds the pawn at (as `feed_fall` reads them).
    if ((cs.active_mount && cs.active_mount->ridden) || caravans_.drives_a_wagon(key) || cs.player_death.shown_dead()) {
        aoc::anticheat::reset_position(watch, wall);
        return std::nullopt;
    }
    const auto put_back = aoc::anticheat::check_position(
        watch, move.location, move.movement_mode, wall,
        {.structures = [this]() -> const aoc::world::StructureCollision& { return structures(); },
         .terrain = [this]() -> const aoc::world::TerrainHeights& { return terrain(); },
         .exempt_area = [this](double x, double y) { return position_in_exempt_area(x, y); },
         .hole = [this](double x, double y) { return terrain_holes().hole(x, y); },
         .floors = [this](double x, double y) {
             std::vector<double> floors;   // the walkable faces of the landscapes laid over the main one
             if (!secondary_landscapes().empty())
                 for (const auto& s : secondary_landscapes().samples(x, y))
                     if (s.normal_z >= 0.615f) floors.push_back(s.z);
             return floors;
         },
         .water_surface = [this](double x, double y, double feet) -> std::optional<double> {
             const auto* water = water_volumes();
             if (!water || water->empty()) return std::nullopt;
             const aoc::world::WaterGroundAt ground = [this](double gx, double gy) { return terrain().ground(gx, gy); };
             const auto* ground_ptr = terrain_holes().hole(x, y) ? nullptr : &ground;
             constexpr double kInf = std::numeric_limits<double>::infinity();
             const auto hit = water->surface_at(x, y, feet, {kInf, kInf}, ground_ptr);
             return hit ? std::optional<double>(hit->surface_z) : std::nullopt;
         }},
        name, cs.account);
    if (!put_back) return std::nullopt;
    judge.reanchor(*put_back, stamp, wall);   // the gate stands at the place the pawn is put back at
    return aoc::net::WalkHold::put_back(move.timestamp_bits, *put_back);
}


/// Whether (x, y) is where the world data does not hold what is built: a node town's own landscape (`node_platforms`),
/// a freehold estate's box (features/freeholds/data/freehold_estate_catalog.h; 2D here), or a runtime-spawned
/// Emberspring shrine (`embersprings_`, config/world/embersprings.json) or crafting/trade/harbour station
/// (`station_sites_`, design/crafting-stations.json / design/trade-routes.json / design/harbours.json).
bool GameServer::position_in_exempt_area(double x, double y) {
    if (node_platforms().within(x, y)) return true;
    for (const auto& estate : catalogs_.freehold_estates(config_.design_directory).estates())
        if (estate.box && x >= static_cast<double>(estate.box->min[0]) && x < static_cast<double>(estate.box->max[0])
            && y >= static_cast<double>(estate.box->min[1]) && y < static_cast<double>(estate.box->max[1]))
            return true;
    if (embersprings_.within_footprint(x, y)) return true;
    if (!station_sites_.empty()) {
        const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
        station_grid_.ensure(station_sites_.data(), station_sites_.size(), close_radius, [&](size_t i) {
            return std::pair{station_sites_[i].placement.x_cm, station_sites_[i].placement.y_cm};
        });
        const double craft_r = crafting_catalog().interaction().reach_cm();
        const double trade_r = trade_catalog().crafting().reach_cm();
        bool near_station = false;
        station_grid_.for_each_near(x, y, (std::max)(craft_r, trade_r), [&](size_t i) {
            if (near_station) return;
            const auto& site = station_sites_[i];
            const double r = site.def ? craft_r : trade_r;
            const double dx = x - site.placement.x_cm, dy = y - site.placement.y_cm;
            if (dx * dx + dy * dy <= r * r) near_station = true;
        });
        if (near_station) return true;
    }
    return false;
}


// A compressed rotation's absent axis is zero, not "keep the prior aim".
// Native protocol-ref/protocol-ref; docs/character-position-persistence.md.
// Called only with moves accepted by this packet's movement/teleport gates.
void GameServer::take_move_aim(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& moves) {
    if (moves.empty()) return;
    cs.facing_deg = moves.back().yaw_deg;
    cs.pitch_deg = moves.back().pitch_deg;
    cs.facing_at = std::chrono::steady_clock::now();
}

void GameServer::handle_game_data(const uint8_t* data, size_t len,
                      const sockaddr_in& client_addr,
                      const std::string& key) {
    // ── Session F hook ───────────────────────────────────────────────
    // Observe every post-handshake data packet so LiveWorld's session
    // activity + stats reflect real traffic.  Real wire-format opcode
    // extraction → dispatch happens in Session G once the
    // ParsedBunch/ParsedPacket pipeline is wired into OpcodeDispatcher.
    if (live_world_) {
        live_world_->on_data_packet_observed(key);
    }

    // ── Strip termination and compute effective bits ────────────────
    size_t eff_bits = ue5::strip_termination(data, len);
    // Outer layer: MagicHeader(32) + SessionID(2) + ClientID(3) + HandshakeBit(1) = 38 bits
    constexpr size_t OUTER_BITS = 38;
    size_t off = OUTER_BITS;

    if (eff_bits < off + 64) { // need packed header (32) + 1 history word (32)
        spdlog::warn("[GameServer] Data packet too short from {}: {}B ({} eff bits)", key, len, eff_bits);
        return;
    }

    // ── FNetPacketNotify packed header ──────────────────────────────
    uint32_t packed = static_cast<uint32_t>(ue5::read_bits(data, len, off, 32));
    uint16_t seq        = (packed >> 18) & 0x3FFF;
    uint16_t acked_seq  = (packed >> 4)  & 0x3FFF;
    uint16_t hist_count = (packed & 0x0F) + 1; // stored as count-1

    // Read history words into reusable scratch (zero heap allocation after warm-up).
    inbound_scratch_.reset_packet();
    auto& hist = inbound_scratch_.hist;
    hist.resize(hist_count);
    for (uint16_t i = 0; i < hist_count; ++i)
        hist[i] = static_cast<uint32_t>(ue5::read_bits(data, len, off, 32));

    // ── AoC custom field (48 bits / 6 bytes, SAME both directions) ──
    // AoC inserts a custom field BEFORE the standard UE5 PacketInfo.
    // Both C>S and S>C use 6 constant bytes per session, the first six
    // bytes of the Challenge's extension. The gate in handle_packet has
    // already compared them with the connection's (datagram_gate.h); here
    // they are only stepped over.
    constexpr int CF_BITS = ClientState::CUSTOM_FIELD_BITS;
    if (off + CF_BITS <= eff_bits) off += CF_BITS;

    // ── PacketInfo (UE5's, AFTER the AoC custom field) ────────────
    // The frame-time flag is part of the payload, and a client never
    // writes the FrameTimeByte after it. Read by the rule the relay
    // shares (net/connection/packet_info.h, where the evidence is): this
    // read used to take the flag on every packet, so every bunch of a
    // packet without PacketInfo -- the second and later packets the
    // client sends in one frame -- was read one bit late.
    const auto packet_info = aoc::net::read_packet_info(data, len, off,
                                                        aoc::net::PacketDirection::ClientToServer);

    size_t bunch_start = off;
    size_t bunch_bits  = (eff_bits > off) ? (eff_bits - off) : 0;

    spdlog::trace("[GameServer] DATA {} — {}B Seq={} AckSeq={} Hist={} PktInfo={} SrvBit={} BunchBits={} off={}",
                 key, len, seq, acked_seq, hist_count, packet_info.present,
                 packet_info.has_server_frame_time, bunch_bits, bunch_start);

    int nmt_type = -1;
    auto& nmt_types = inbound_scratch_.nmt_types;
    // The ServerMoves this packet carried: the timestamp (its high bit
    // marks one the packed-move decoder validated) and the channel it
    // came on, which is the actor its answer goes to.
    auto& server_moves = inbound_scratch_.server_moves;
    auto& position_moves = inbound_scratch_.position_moves;
    // Moves on a lift's platform or a ship's deck, already put in the world
    // (`ride_elevator`, elevators.inl; `ride_deck`, boats.inl): taken below,
    // once the packet is known to be in order.
    auto& elevator_rides = inbound_scratch_.elevator_rides;
    // A ridden mount's own moves on its ride's channel, for its fall (`feed_mount_fall`): taken below the same way.
    auto& ridden_moves = inbound_scratch_.ridden_moves;
    // Set once by any bunch in this packet that is the client's own
    // close (`aoc::net::closes_connection`); `try_parse_bunch` only ever
    // writes it true, so it is safe to pass the same address into every
    // iteration of the loop below. 51668 sent NMT_CloseReason and its
    // close in the same packet (capture-20260923-094513.jsonl:1289), and
    // the loop keeps going past the first bunch either way.
    bool packet_closed = false;

    // Vehicle moves are followed inside the parser, so decide packet order before it runs.
    // Advance on every packet, including ACK-only traffic and long rides; movement timestamps
    // can reset independently (connection_teardown.h). Reliable RPCs and move ACKs still run
    // from older packets; only their movement state is rejected.
    bool lingering_closed = false;
    const bool position_in_order = [&] {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto* cs = clients_.find(key);
        if (cs && cs->logout_linger.active()) {
            lingering_closed = true;
            return false;
        }
        return cs && aoc::net::advance_position_reference(cs->position_last_seq, seq);
    }();
    // Ignore further packets from a connection already held in combat-logout linger so a modified client
    // cannot continue moving or casting after sending a channel-0 close (#1907).
    if (lingering_closed) return;
    const bool accept_movement = !config_.native_mode || position_in_order;

    // ── Dump bunch bits (binary + hex) for analysis ────────────────
    saw_control_bunch_ = false;
    saw_non_control_bunch_ = false;
    if (bunch_bits > 0) {
        // Built only when trace is on: a 400-bit string and a hex dump for
        // every packet of every player was a live cost with nothing logged.
        if (spdlog::should_log(spdlog::level::trace)) {
            // wire payload (first 400 bits)
            std::string bit_str;
            size_t show = std::min(bunch_bits, size_t(400));
            for (size_t i = 0; i < show; ++i) {
                size_t bidx = (bunch_start + i) / 8;
                int boff = (bunch_start + i) % 8;
                if (bidx < len)
                    bit_str += ((data[bidx] >> boff) & 1) ? '1' : '0';
                if ((i + 1) % 8 == 0) bit_str += ' ';
            }
            spdlog::trace("[GameServer]   Bunch bits: {}", bit_str);

            // Hex dump
            std::vector<uint8_t> bunch_hex;
            size_t tmp = bunch_start;
            while (tmp + 8 <= eff_bits)
                bunch_hex.push_back(static_cast<uint8_t>(ue5::read_bits(data, len, tmp, 8)));
            spdlog::trace("[GameServer]   Bunch hex ({}B): {}", bunch_hex.size(),
                         ue5::hex_dump(bunch_hex.data(), bunch_hex.size(), 256));
        }

        // ── Try parsing all bunch headers (multi-bunch support) ──────
        size_t bunch_off = bunch_start;
        while (bunch_off + 20 <= eff_bits) {
            uint64_t sm_ts = 0;
            uint32_t sm_channel = 0;
            size_t prev_off = bunch_off;
            int nmt = try_parse_bunch(data, len, eff_bits, bunch_off, &sm_ts, &key, &client_addr, &position_moves,
                                      &packet_closed, &sm_channel, &elevator_rides, &ridden_moves, accept_movement);
            // sm_ts is written when a ServerMove is detected, regardless of
            // whether try_parse_bunch returns an NMT type.  Push FIRST so
            // we don't lose the timestamp when the bunch is a non-control
            // game bunch (ServerMove lives on the pawn's or a mount's
            // channel, never ch=0, so nmt_result stays -1 even though
            // parsing succeeded).
            if (sm_ts != 0) server_moves.push_back({sm_ts, sm_channel});
            if (nmt >= 0) nmt_types.push_back(nmt);
            // Break only on genuine parse failure.  Non-NMT game bunches
            // return -1, but a successful parse still advances bunch_off;
            // those packets may contain more bunches after the first one.
            if (bunch_off == prev_off) break; // safety: no progress
            if (nmt < 0 && sm_ts == 0 && bunch_off <= prev_off) break;
        }
        if (!nmt_types.empty()) {
            nmt_type = nmt_types.back(); // last valid NMT type for compat
            if (nmt_types.size() > 1)
                spdlog::info("[GameServer]   Multi-bunch: found {} NMT types", nmt_types.size());
        }
    }

    // The drivers a new session replaces (its key's old one, and any that
    // ended on their own), joined when this goes out of scope -- declared
    // before the lock below so that is after it is released (the NMT_Join
    // branch says why).
    aoc::net::ConnectionDrivers::Retired retired_drivers;

    // Same shape, for the replay thread. A relaunch (the NMT_Join /
    // GameSpecific(18) branches below, replay mode) hands the old
    // thread off here instead of joining it under `client_mu_`: its
    // map-load wait, send loop and post-replay keepalive loop all take
    // that lock too, so a join taken while this thread holds it can
    // never return (docs/open-defects.md's entry on the native
    // sequencer's identical hazard, left unfixed here "because this
    // runtime does not use hybrid mode" — it does use replay mode,
    // where the same shape lives). Joined, and the new thread started,
    // only after the lock below is released.
    std::thread retired_replay_thread;
    bool relaunch_replay = false;
    std::string relaunch_replay_key;
    sockaddr_in relaunch_replay_addr{};

    // ── Update state & respond based on NMT type ────────────────────
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(key);
        if (it) {
            auto& cs = *it;
            // Riding a lift's platform or a ship's deck: the newest ride is
            // where the player is and what the players who see them are told
            // (a deck's with its place on the deck), only from a packet in order
            // (`take_elevator_rides`, elevators.inl). It goes first, so that a
            // move on the ground in the same packet -- stepping off -- has the
            // last word below.
            take_elevator_rides(cs, elevator_rides, position_in_order);
            // A teleport under way answers the character's own moves
            // itself, and the moves the character sent before taking it
            // report the place it has left; with none, the newest move is
            // where the player is and every move gets its ack
            // (net/emberspring_service.h).
            const bool teleport_held = cs.teleport.has_value();   // before the answer below can end it
            const bool teleport_holding_before = cs.teleport && cs.teleport->holds_movement();
            // An old move still gets its timestamp ACK below, but cannot advance a teleport,
            // finish a login hold, or supply trusted position/aim. Replay keeps its handling.
            const auto teleport = accept_movement ? answer_teleport_moves(cs, key, position_moves)
                                                  : aoc::net::EmberspringService::TeleportMoves{};
            // What the walk hold and movement judge ask of the character -- whether a lock stands on it, whether it is
            // dead, its name, and its GM/speed movement terms -- read under ONE `WorldState` lock only on packets that
            // actually carry movement or hold an active WalkHold, with revision-keyed CC lock caching so unrooted moves
            // skip scanning `status().effects` and copying `identity().name` (~11,000+ locks/s eliminated at 174 players).
            struct HeldNow {
                bool hold_walks = false;
                bool hold_rotation = false;
                bool dead = false;
                std::string name;
                bool gm_free = false;
                float move_speed_mult = 1.0f;
            };
            const bool walk_hold_pending = cs.walk_hold.owes_release() || cs.walk_hold.releasing();
            const bool need_move_probe = !position_moves.empty() || !ridden_moves.empty() || walk_hold_pending;
            std::optional<HeldNow> held_now;
            const auto probe_now = need_move_probe ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
            if (need_move_probe) {
                const auto& held_effect_records = effect_records();
                const auto& held_crowd_control_records = crowd_control_records();
                held_now = character_states_.read(key, [&](const aoc::world::Character& character) {
                    const uint64_t rev = character.revision();
                    bool movement_locked = false;
                    bool rotation_locked = false;
                    if (cs.move_probe.lock_cache_hit(rev, probe_now)) {
                        movement_locked = cs.move_probe.cached_movement_locked();
                        rotation_locked = cs.move_probe.cached_rotation_locked();
                    } else {
                        movement_locked = aoc::world::locks_movement(
                            character.status().effects, probe_now,
                            held_effect_records, held_crowd_control_records);
                        rotation_locked = aoc::world::locks_rotation(
                            character.status().effects, probe_now,
                            held_effect_records, held_crowd_control_records);
                        auto valid_until = std::chrono::steady_clock::time_point::max();
                        if (movement_locked || rotation_locked) {
                            valid_until = probe_now;
                            bool found_expiry = false;
                            for (const auto& effect : character.status().effects) {
                                if (!effect.expires.time_since_epoch().count() || effect.expires <= probe_now) continue;
                                if (!found_expiry || effect.expires < valid_until) {
                                    valid_until = effect.expires;
                                    found_expiry = true;
                                }
                            }
                        }
                        cs.move_probe.store_lock_probe(rev, movement_locked, valid_until, character.identity().name,
                                                       rotation_locked);
                    }
                    return HeldNow{static_cast<bool>(cs.position_current) && movement_locked,
                                   static_cast<bool>(cs.position_current) && rotation_locked,
                                   character.dead(),
                                   cs.move_probe.cached_name(),
                                   character.gm_no_clip() || character.gm_speed() != 1.0f,
                                   character.move_speed_mult()};
                });
            }
            const bool hold_walks = held_now && held_now->hold_walks;
            const bool hold_rotation = held_now && held_now->hold_rotation;
            // What a lock owes the client: each move under it is corrected
            // back into MOVE_None, and when it ends the client is let fall as a
            // teleport's is, or it stays frozen (net/character/walk_hold.h).
            // The corrections go out below, in the ack's place.
            // The correction the movement judge answers the newest move with, when its signal is set to `correct` (judge_movement).
            std::optional<aoc::net::WalkHold::Answer> judged;
            // The character's own moves as the rest of the receive path sees them: a packet the movement judge corrects is as if it never
            // arrived -- nothing of it is followed, persisted, priced as a fall, turned into facing or shown to the players who watch.
            static const std::vector<aoc::wire::PackedCharacterMove> no_moves;
            const auto own_moves = [&]() -> const std::vector<aoc::wire::PackedCharacterMove>& { return judged ? no_moves : position_moves; };
            // Only defer WalkHold's release while a teleport actively owns MOVE_None or its release
            // (`Place`, `Hold`, `Release`). During `Guard` or `Displaced` the teleport has already
            // released the pawn and will never emit MOVE_Falling again; passing `cs.teleport.has_value()`
            // deadlocked any CC/cast lock during the post-respawn drop for the full 20 s `kFallGuard`.
            const bool teleport_holding = teleport_holding_before || (cs.teleport && cs.teleport->holds_movement());
            const auto walk = accept_movement && (!position_moves.empty() || walk_hold_pending)
                ? cs.walk_hold.answer(position_moves, hold_walks, cs.position_current,
                                      teleport_holding,
                                      !(held_now && held_now->dead),
                                      held_now ? held_now->name : key,
                                      probe_now)
                : aoc::net::WalkHold::Moves{};
            // The same for a ridden mount under a stun or root of its own (`ride_holds`): its moves are corrected back to
            // where the hold found it, on the mount's channel below, and the rider stays seated on it.
            auto ride_answer = accept_movement && cs.active_mount && !ridden_moves.empty()
                ? cs.active_mount->ride_hold.answer(ridden_moves, ride_holds(*cs.active_mount, probe_now),
                                                    std::optional<aoc::net::CharacterPosition>(cs.active_mount->where),
                                                    teleport_holding,
                                                    !(held_now && held_now->dead),
                                                    (held_now ? held_now->name : key) + "'s mount",
                                                    probe_now)
                : aoc::net::WalkHold::Moves{};
            // A held ride's moves name places the mount was not let go to: its fall, its breath and its road do not
            // follow them, as nothing follows a held walker's corrected moves.
            if (!ride_answer.corrections.empty()) ridden_moves.clear();
            // A mount's move a restricted volume or the anti-cheat's ride judge refused (`volume_refuses`, `judge_vehicle`, game_server_inbound.cpp) is answered like a held ride's: the mount put back
            // where the last accepted move left it (`ActiveMount::where`), Falling and reliable as a walker's put-back (`WalkHold::put_back`, the one `judge_movement` answers with),
            // in the mount's field space on the mount's channel -- the block the send loop below builds for every correction of `ride_answer`
            // (retail answers a mount's moves there, corrections included: captures/movement_mounts, mount_move_ack_codec.h, docs/mounts.md "Retail
            // answers on the mount"). Their moves never reached `ridden_moves`, so nothing else of the ride follows them.
            if (cs.active_mount) {
                for (const uint32_t stamp : cs.active_mount->refused_moves)
                    ride_answer.corrections[stamp] = aoc::net::WalkHold::put_back(stamp, cs.active_mount->where);
                cs.active_mount->refused_moves.clear();
            }
            // A login's hold is over: the client has loaded the world it
            // was held for, and its character exists on its side. The
            // ability and weapon refresh timed from the spawn went out
            // while a slow client was still loading and was lost; it runs
            // again from here (`rearm_ability_refresh`).
            if (teleport.login_hold_over) rearm_ability_refresh(cs, key);
            // Where the player is right now. This is not the same
            // question as where to respawn them: it holds whether or not
            // position persistence is switched on, because a mount has to
            // be put down next to them either way (docs/mounts.md).
            if (teleport.trusted
                && aoc::net::valid_character_position(teleport.trusted->location)) {
                // Whether this is movement, for `IsMoving`: the position
                // went somewhere, by more than a centimetre -- chosen,
                // not measured, so that rounding in a standing
                // character's moves does not read as a step
                // (`abilities::follow_move`). The first position of a
                // login is where the character is, not a move. A rider's
                // moves arrive on the mount's channel and are followed
                // there by the same rule (game_server_inbound.inl); a
                // teleport under way answers on its own instead of the
                // character's own moves, `teleport.trusted` either way.
                if (held_now) cs.move_probe.set_packet_terms({held_now->gm_free, held_now->move_speed_mult});
                if (position_in_order) judged = judge_movement(cs, key, teleport_held || cs.teleport.has_value(), *teleport.trusted);
                cs.move_probe.clear_packet_terms();
                // A root holds the character where the server last put them.
                // Facing still updates below unless rotation is also locked;
                // the walk itself does not. Nor does a move the movement judge
                // corrects (`movement.enforce` `correct`): only an accepted
                // move is followed.
                if (!hold_walks && !judged) {
                    aoc::abilities::follow_move(cs.position_current, cs.last_moved_at,
                                                teleport.trusted->location, std::chrono::steady_clock::now());
                    // Off a ship's deck: its next deck move passes the boarding gate again (`deck_move`, boats.inl).
                    if (!teleport.trusted->on_deck) cs.deck_stepped_off = true;
                    // What the move says about how the character moves (velocity between neighbouring moves,
                    // acceleration, input bits), for the players who see it: only an in-order packet, only the
                    // character's own channel (`position_moves` holds no mount move).
                    if (position_in_order) cs.moves.take(*teleport.trusted);
                    // The floors the player walks, for a creature's chase
                    // (`feed_ground_trail`, npc_movement.inl;
                    // docs/creature-ai.md). Off with the trail chase.
                    if (creature_ai().trail_chase.enabled)
                        feed_ground_trail(cs, position_moves, teleport, position_in_order);
                } else if (position_in_order) {
                    cs.moves.stop();
                }
                // Same move, same braces. Added without them this read
                // `back()` on an empty vector for every packet that
                // carried no movement, which is every packet of a login.
                //
                // Every move carries a complete compressed rotation. Zero
                // axes omit their shorts; they still replace the old aim,
                // except while a standing crowd-control effect disables
                // rotation (`locks_rotation`, e.g. Status_OffBalance or Stun)
                // so PvP targets cannot overwrite `cs.facing_deg`.
                if (!hold_rotation) take_move_aim(cs, own_moves());
                // A track for tools/population_panel.py, which draws the
                // player against the monsters it has loaded. Movement
                // packets arrive several times a second and would drown the
                // log, so this is one line per second and only when the
                // player has actually moved a metre.
                const auto now = std::chrono::steady_clock::now();
                const auto& here = *cs.position_current;
                bool moved = !cs.position_logged;
                if (cs.position_logged) for (size_t axis = 0; axis < 3; ++axis)
                    moved |= std::abs(here[axis] - (*cs.position_logged)[axis]) >= 100.0;
                if (moved && now - cs.position_logged_at >= std::chrono::seconds(1)) {
                    cs.position_logged = here;
                    cs.position_logged_at = now;
                    spdlog::debug("[Player] {} at=({},{},{}) facing={}",
                                  key, here[0], here[1], here[2], cs.facing_deg);
                }
            }
            if (teleport.trusted && !hold_walks && !judged && !cs.position_world.empty()
                && position_in_order) {
                const auto& move = *teleport.trusted;
                const bool changed = aoc::net::position_moved_on(move.location, cs.position_last_saved);
                // A grounded checkpoint avoids respawning in the middle of
                // a jump. It is handed to the position writer, which keeps
                // the newest per character and stores them all off this
                // lock every AOC_POSITION_FLUSH_INTERVAL_S: a map write
                // here, no database (net/character/position_writer.h). A
                // move in the air is not handed over, so a client that
                // goes away mid-jump comes back at the last grounded one;
                // the teardown flushes it (`write_departing_position`).
                // Nor is a corpse's: while it lies dead its respawn point is
                // what is stored (`position_held_for_death`, R15-4).
                if (move.movement_mode == 1 && changed && !cs.position_held_for_death()
                    && position_writer_.submit(cs.char_id, cs.position_world, move.location))
                    cs.position_last_saved = move.location;
            }
            // A fall the character's own moves end on a floor costs what retail's FallDamageFormula says
            // (`feed_fall`, docs/fall-damage.md). After the position bookkeeping above, so a death by it lies where
            // the character landed.
            if (judged && position_in_order) cs.fall.reset();
            feed_fall(cs, key, own_moves(), teleport, teleport_held, !elevator_rides.empty(), position_in_order);
            // And where the character's head is for its air (`observe_breath`, game_server_breath.cpp, docs/breath.md),
            // from the same trusted move and under the same exceptions; the tick does the rest.
            observe_breath(cs, key, ridden_moves, elevator_rides, teleport, teleport_held, position_in_order, judged.has_value());
            // And a ridden mount's own fall, on the mount (`feed_mount_fall`, docs/fall-damage.md "Mounts").
            feed_mount_fall(cs, key, ridden_moves, teleport, teleport_held, position_in_order);
            // And whether the ride is on a road now (features/roads/net/game_server_roads.cpp, docs/mounts.md
            // "Roads"): retail's buff goes on or off at the mount's next update after the move that crossed the edge,
            // 13-91 ms later; this is the packet that carried it.
            if (!ridden_moves.empty()) update_mount_road(cs, key);
            cs.packet_receipts.record(seq);
            cs.in_ack_seq = cs.packet_receipts.newest();
            const uint16_t previous_ack = cs.out_ack_seq;
            aoc::net::ReliableResend::advance_ack(cs.out_ack_seq, cs.has_out_ack_seq, acked_seq);
            resend_lost_bunches(cs, client_addr, key, previous_ack, acked_seq, hist);
            cs.pkt_recv_count++;
            cs.last_activity = std::chrono::steady_clock::now();
            // Never cleared here: a trailing ack-only packet after the
            // close (the same 51668, 4 ms later) still runs this line,
            // and `idle_expired` needs the flag to survive it
            // (net/connection/connection_teardown.h).
            if (packet_closed) {
                cs.closed_by_client = true;
                arm_combat_logout_linger(cs, key, cs.last_activity);
            }
            // Projectiles in flight are checked here as well as on the
            // heartbeat: the heartbeat runs every 200 ms, which is wider
            // than the interval between two projectiles of a volley.
            if (!cs.pending_hits.empty() || !cs.pending_sweeps.empty() || !cs.use_receipts.empty())
                drain_pending_hits(cs, client_addr, key);

            // NMT game-level handshake state machine
            // In replay mode, we MUST complete the NMT negotiation
            // before launching the replay thread.  The replay data
            // contains NMT packets from a different session that the
            // client would reject.
            //
            // Fix #17: Process ALL NMT types from multi-bunch packets.
            // The client may send Hello+Login in one packet (C>S #4).
            if (nmt_types.empty() && nmt_type >= 0)
                nmt_types.push_back(nmt_type);

            const bool map_load_ready = aoc::net::map_load_ready_packet(
                bunch_bits, saw_control_bunch_, saw_non_control_bunch_, packet_closed);

            if (config_.native_mode) {
                // ── PATH B: NATIVE / AUTHORITATIVE-SERVER MODE ─────
                // M1.0: dispatch NMT handshake (same sequence as replay
                // mode), and once NMT completes, hand control to the
                // NativeConnectSequencer instead of a replay thread.
                for (int cur_nmt : nmt_types) {
                    if (cs.nmt_state < 4) {
                        if (cur_nmt == 0 && cs.nmt_state == 0) {
                            spdlog::info("[GameServer] ★ NMT_Hello → NMT_Challenge [NATIVE]");
                            handshake_.send_nmt_challenge(cs, client_addr, key);
                            cs.nmt_state = 1;
                        } else if (cur_nmt == 5 && cs.nmt_state == 1) {
                            spdlog::info("[GameServer] ★ NMT_Login → NMT_Welcome [NATIVE]");
                            handshake_.send_nmt_welcome(cs, client_addr, key);
                            cs.nmt_state = 2;
                        } else if (cur_nmt == 4 && cs.nmt_state >= 2) {
                            spdlog::info("[GameServer] ★ NMT_NetSpeed [NATIVE]");
                            send_keepalive(cs, client_addr, key);
                            cs.nmt_state = 3;
                        } else if ((cur_nmt == 9 || cur_nmt == 18) && cs.nmt_state >= 2) {
                            spdlog::info("[GameServer] ★★★ NMT_{} — NATIVE SEQUENCER READY ★★★",
                                         cur_nmt);
                            send_keepalive(cs, client_addr, key);
                            cs.nmt_state = 4;
                            cs.phase = ClientState::CONNECTED;

                            // The previous sequencer of this key
                            // (reconnect case) is told to stop by the
                            // drivers_.start() below and joined once
                            // `client_mu_` is released. Its thread takes
                            // that lock for every keepalive, so a join
                            // under it waits for ever if a relog catches
                            // the old one on its way into
                            // `send_keepalive_for`, and the whole server
                            // stops with it. Other clients' drivers are
                            // not touched. start() also resets this
                            // key's map-loaded flag (M1.4.d) so the new
                            // sequencer waits for this session's LoadMap
                            // signal, not a stale value from a previous
                            // reconnect.

                            // M1.4.e — HYBRID MODE: if --replay is ALSO
                            // provided alongside --native, start the
                            // proven replay_loop instead of the native
                            // sequencer for bootstrap.  This uses the
                            // existing replay infrastructure to emit
                            // the first N captured packets (#0..N-1)
                            // which empirically get the client into
                            // the world.  Native Maintain resumes after.
                            //
                            // Cap controlled by --replay-max-packets (CLI)
                            // or config_.replay_max_packets (default
                            // 29010 if unset; recommend 100 for
                            // minimum-world-entry per user test).
                            //
                            // Path B roadmap (see
                            // docs/NATIVE-EMISSION-ARCHITECTURE.md):
                            // progressive replacement — each pkt
                            // promoted from splice → native as its
                            // emitter class becomes byte-identical
                            // to captured fixture.
                            const bool replay_loaded =
                                replay_data_ && !replay_data_->packets.empty();
                            const bool start_replay_thread =
                                replay_loaded && !config_.disable_replay_loop;

                            if (start_replay_thread) {
                                spdlog::warn("[GameServer] ★ HYBRID MODE: "
                                             "replay_loop will emit first "
                                             "{} packets (native NMT + "
                                             "replay body)",
                                             config_.replay_max_packets > 0
                                                 ? config_.replay_max_packets
                                                 : replay_data_->packets.size());
                                // Kick off existing replay_loop — same
                                // thread model as pure replay mode.
                                replay_active_.store(false);
                                replay_map_loaded_.store(false);
                                if (replay_thread_.joinable())
                                    replay_thread_.join();
                                replay_active_.store(true);
                                {
                                    std::string rkey = key;
                                    sockaddr_in raddr = client_addr;
                                    replay_thread_ = std::thread(
                                        [this, rkey, raddr]() {
                                            replay_loop(rkey, raddr);
                                        });
                                }
                                spdlog::warn("[GameServer] replay_loop "
                                             "thread launched (hybrid mode)");

                                // ── HYBRID+NATIVE (2026-04-26): in --native
                                // mode, ALWAYS start the NativeConnectSequencer
                                // alongside replay.  Replay handles the world
                                // bootstrap (which our BootstrapEmitter doesn't
                                // yet implement); native sequencer handles
                                // ongoing emission (opcode-3, PC, props, pawn).
                                spdlog::warn("[GameServer] HYBRID+NATIVE: "
                                             "replay + native sequencer running "
                                             "in parallel (replay handles world "
                                             "bootstrap, native handles ongoing "
                                             "emission).");
                            } else if (replay_loaded && config_.disable_replay_loop) {
                                // ── PURE-NATIVE (Road A — Phase B.0) ──
                                // Replay file IS loaded (so the
                                // WorldBootstrapEmitter's Splice rows
                                // can pull captured bytes via
                                // send_captured_packet), but NO replay
                                // thread is launched.  The native
                                // sequencer is the sole driver of the
                                // post-NMT bootstrap stream.
                                spdlog::warn("[GameServer] ★ PURE-NATIVE MODE: "
                                             "replay loaded ({} packets) but "
                                             "thread DISABLED — sequencer drives "
                                             "bootstrap via WorldBootstrapEmitter",
                                             replay_data_->packets.size());
                            } else {
                                // No replay loaded at all — pure native,
                                // sequencer plan can only run NativeXxx
                                // rows; Splice rows will log a warning
                                // and skip.
                                spdlog::warn("[GameServer] NATIVE MODE: no "
                                             "replay loaded — Splice rows in "
                                             "the bootstrap plan will be skipped");
                            }
                            retired_drivers = drivers_.start(key, client_addr);
                        }
                    }
                }
                // Keepalive if state didn't advance
                if (cs.nmt_state < 4 && !nmt_types.empty()) {
                    bool any_advanced = false;
                    for (int t : nmt_types) {
                        if ((t == 0 && cs.nmt_state >= 1) || (t == 5 && cs.nmt_state >= 2) ||
                            (t == 4 && cs.nmt_state >= 3)) {
                            any_advanced = true;
                            break;
                        }
                    }
                    if (!any_advanced) send_keepalive(cs, client_addr, key);
                }

                // M1.4.d — Fix #36 equivalent: detect when the client
                // finishes LoadMap(). Once NMT is complete (state >= 4),
                // the client has no open ch > 0 channels until SendBootstrap
                // opens PlayerController (ch=3); its first post-LoadMap
                // keepalive/ACK (sentinel bit, bunch_bits == 1, no ch=0
                // control bunches) or any ch > 0 bunch is the "game thread
                // running" signal. Requiring ch > 0 alone deadlocks login
                // for 120 s while the client drops under the world at 24 s.
                if (cs.nmt_state >= 4 && map_load_ready
                    && drivers_.mark_map_loaded(key)) {
                    spdlog::warn("[GameServer] *** MAP LOADED [NATIVE] for {}: "
                                 "client sent post-LoadMap traffic "
                                 "— sequencer advancing to SendBootstrap", key);
                }
                // M1.4.e — Hybrid mode: the replay_loop (if started as
                // the hybrid bootstrap) waits on replay_map_loaded_,
                // not drivers_' map-loaded flag.  Set both so either path
                // unblocks the emission thread.
                if (cs.nmt_state >= 4 && map_load_ready
                    && replay_data_ && !replay_data_->packets.empty()
                    && !replay_map_loaded_.load()) {
                    replay_map_loaded_.store(true);
                    spdlog::warn("[GameServer] *** MAP LOADED [HYBRID]: "
                                 "replay_loop unblocked");
                }
            } else if (replay_data_ && !replay_data_->packets.empty()) {
                // ── REPLAY MODE ────────────────────────────────────
                for (int cur_nmt : nmt_types) {
                    // NMT_Join(9)/GameSpecific(18) below are the only
                    // legitimate way to (re)launch the replay for this
                    // connection: nmt_state stays >= 4 forever once set
                    // (only init_sequences, a brand-new handshake,
                    // resets it), so no other branch here should touch
                    // replay_thread_.
                    if (cs.nmt_state < 4) {
                        if (cur_nmt == 0 && cs.nmt_state == 0) {
                            spdlog::info("[GameServer] ★ NMT_Hello → NMT_Challenge [REPLAY]");
                            handshake_.send_nmt_challenge(cs, client_addr, key);
                            cs.nmt_state = 1;
                        } else if (cur_nmt == 5 && cs.nmt_state == 1) {
                            spdlog::info("[GameServer] ★ NMT_Login → NMT_Welcome [REPLAY]");
                            handshake_.send_nmt_welcome(cs, client_addr, key);
                            cs.nmt_state = 2;
                        } else if (cur_nmt == 4 && cs.nmt_state >= 2) {
                            spdlog::info("[GameServer] ★ NMT_NetSpeed [REPLAY]");
                            send_keepalive(cs, client_addr, key);
                            cs.nmt_state = 3;
                        } else if (cur_nmt == 9 && cs.nmt_state >= 2) {
                            spdlog::info("[GameServer] ★★★ NMT_Join — REPLAY READY ★★★");
                            send_keepalive(cs, client_addr, key);
                            cs.nmt_state = 4;
                            cs.phase = ClientState::CONNECTED;
                            // Signal any previous replay thread to stop
                            // and hand it off for a join once client_mu_
                            // is released below (see the comment on
                            // retired_replay_thread above) — do NOT join
                            // here, and do NOT start the new thread yet:
                            // it shares gen_tick_counter_/gen_session_start_
                            // with the old one, so both cannot run at once.
                            replay_stop_requested_.store(true);
                            replay_active_.store(false);
                            if (replay_thread_.joinable())
                                retired_replay_thread = std::move(replay_thread_);
                            relaunch_replay = true;
                            relaunch_replay_key = key;
                            relaunch_replay_addr = client_addr;
                        } else if (cur_nmt == 18 && cs.nmt_state >= 2) {
                            // Fix #33: AoC client sends GameSpecific(18) instead of Join(9)
                            spdlog::info("[GameServer] ★★★ NMT_GameSpecific(18) — REPLAY READY ★★★");
                            send_keepalive(cs, client_addr, key);
                            cs.nmt_state = 4;
                            cs.phase = ClientState::CONNECTED;
                            // Same hand-off as NMT_Join above.
                            replay_stop_requested_.store(true);
                            replay_active_.store(false);
                            if (replay_thread_.joinable())
                                retired_replay_thread = std::move(replay_thread_);
                            relaunch_replay = true;
                            relaunch_replay_key = key;
                            relaunch_replay_addr = client_addr;
                        }
                        // Don't send keepalive for unmatched NMTs — more types may follow
                    }
                }
                // Send a keepalive if no state advance happened
                if (cs.nmt_state < 4 && !nmt_types.empty()) {
                    bool any_advanced = false;
                    for (int t : nmt_types) {
                        if ((t == 0 && cs.nmt_state >= 1) || (t == 5 && cs.nmt_state >= 2) ||
                            (t == 4 && cs.nmt_state >= 3) || (t == 9 && cs.nmt_state >= 4) ||
                            (t == 18 && cs.nmt_state >= 4))
                            any_advanced = true;
                    }
                    if (!any_advanced) send_keepalive(cs, client_addr, key);
                }
                // Fix #36: Detect map load completion (same predicate as native mode).
                if (cs.nmt_state >= 4 && map_load_ready
                    && !replay_map_loaded_.load()) {
                    replay_map_loaded_.store(true);
                    spdlog::warn("[Replay] *** MAP LOADED: client sent post-LoadMap"
                                 " traffic — replay starting now");
                }
            } else {
                // ── NORMAL (non-replay) NMT STATE MACHINE ──────────
                for (int cur_nmt : nmt_types) {
                    // Skip NMT processing during active bootstrap — client
                    // retransmits NMT but responding wastes seq numbers and
                    // injects keepalives that break the bootstrap data flow.
                    if (cs.bootstrap_active && cs.nmt_state >= 4) {
                        // NMT 23 = UnknownChannelType error from the client —
                        // NOT a retransmit.  It means a channel open we sent had
                        // a corrupt/unrecognised channel type (usually caused by
                        // a bad ChSeq patch at a false-positive bit offset).
                        if (cur_nmt == 23) {
                            spdlog::error("[GameServer] *** NMT_UnknownChannelType (23) from client! "
                                          "pkt seq={} acked={} — bootstrap ChSeq corruption likely ***",
                                          seq, acked_seq);
                        } else {
                            spdlog::info("[GameServer] Bootstrap active: client pkt seq={} acked={} "
                                         "(NMT retransmit {} ignored)",
                                         seq, acked_seq, cur_nmt);
                        }
                        continue;
                    }
                    if (cur_nmt == 0 && cs.nmt_state == 0) {
                        spdlog::info("[GameServer] ★ NMT_Hello received → sending NMT_Challenge");
                        handshake_.send_nmt_challenge(cs, client_addr, key);
                        cs.nmt_state = 1;
                    } else if (cur_nmt == 5 && cs.nmt_state == 1) {
                        spdlog::info("[GameServer] ★ NMT_Login received → sending NMT_Welcome");
                        handshake_.send_nmt_welcome(cs, client_addr, key);
                        cs.nmt_state = 2;
                    } else if (cur_nmt == 4 && cs.nmt_state >= 2) {
                        spdlog::info("[GameServer] ★ NMT_NetSpeed received");
                        send_keepalive(cs, client_addr, key);
                        cs.nmt_state = 3;
                    } else if ((cur_nmt == 9 || cur_nmt == 18) && cs.nmt_state >= 2) {
                        spdlog::info("[GameServer] ★★★ NMT_{}({}) — LAUNCHING BOOTSTRAP ★★★",
                                     cur_nmt == 9 ? "Join" : "GameSpecific", cur_nmt);
                        send_keepalive(cs, client_addr, key);
                        cs.nmt_state = 4;
                        cs.phase = ClientState::CONNECTED;
                        // Launch per-client bootstrap thread to send world state.
                        // cs.bootstrap_active prevents double-launch for the same
                        // client (e.g. NMT retransmits).  The class-level
                        // bootstrap_thread_ is joined first so we never have two
                        // simultaneous bootstrap threads (single-client emulator).
                        if (!cs.bootstrap_active) {
                            cs.bootstrap_active = true;
                            std::string bkey = key;
                            sockaddr_in baddr = client_addr;
                            if (bootstrap_thread_.joinable()) bootstrap_thread_.join();
                            bootstrap_thread_ = std::thread(
                                [this, bkey, baddr]() { bootstrap_loop(bkey, baddr); });
                        }
                    }
                }
            }

            // ── ClientAckGoodMove: acknowledge every ServerMove ─────────
            // On the actor that moved: the pawn's own channel, or the
            // ridden mount's. Only respond once NMT negotiation is
            // complete (nmt_state>=4). Sending ACKs before that would
            // inject unexpected game-channel bunches that confuse the NMT
            // state machine.
            if (!server_moves.empty()) {
                spdlog::trace("[ACK-DBG] pending={} nmt_state={} cf_captured={}",
                             server_moves.size(), cs.nmt_state,
                             cs.custom_field_captured);
            }
            // The corrected CL439850 envelope is safe for the recognized
            // packed-move forms. Older guessed timestamp layouts must
            // never trigger an ACK; the decoder marks validated timestamps.
            constexpr bool kSendClientAckGoodMove = true;

            if (kSendClientAckGoodMove && cs.nmt_state >= 4) {
                // Whether a reliable correction into MOVE_None went out:
                // for a dead player that is the one that places it, and a
                // respawn it chose stands it up right behind it.
                bool placed = false;
                // One correction out, for the move it names: a reliable one
                // into MOVE_None is the placing, whoever sent it -- a
                // teleport, or a lock's hold.
                const auto correct_move = [&](const aoc::net::EmberspringService::TeleportMoves::Answer& answer) {
                    if (send_move_correction(cs, client_addr, key, answer) && answer.reliable &&
                        answer.correction.movement_mode == aoc::protocol::emit::MoveResponseCodec::kMoveNone)
                        placed = true;
                };
                for (const auto& move : server_moves) {
                    const uint64_t sm_ts = move.ts;
                    // Only the bounded CL439850 packed-move decoder below
                    // may authorize this response; never use legacy ts36 guesses.
                    if (!(sm_ts >> 63)) continue;
                    // A ridden mount's move is answered on the mount, whose
                    // own movement component keeps it until then. Sent to
                    // the rider's pawn instead, its timestamp named no move
                    // of the character's, and the mount's saved moves piled
                    // up to the client's limit of 96 (docs/mounts.md). A
                    // move still arriving on a channel the ride has left --
                    // sent before a dismount -- is not answered: that actor
                    // is gone.
                    if (move.channel != kPawnChannel) {
                        // A held ride's move gets the hold's correction instead of its ack, on the mount's channel:
                        // retail answers a mount's moves there, corrections included (two in captures/movement_mounts,
                        // mount_move_ack_codec.h), in the mount's own six-bit field space.
                        const auto ride_correction = ride_answer.corrections.find(static_cast<uint32_t>(sm_ts));
                        if (cs.active_mount && cs.active_mount->channel == move.channel &&
                            ride_correction != ride_answer.corrections.end()) {
                            // Reliable (76) or not (35) as the hold asks, like a walker's (walk_hold.h); both fields are
                            // ABaseCharacter's, inside the mount's net cache.
                            const auto& held_answer = ride_correction->second;
                            const auto ride_block = aoc::protocol::emit::MoveResponseCodec::block(
                                held_answer.reliable ? aoc::protocol::emit::MoveResponseCodec::kReliableClientMoveResponsePacked
                                                     : aoc::protocol::emit::MoveResponseCodec::kClientMoveResponsePacked,
                                aoc::protocol::emit::MoveResponseCodec::response(held_answer.correction),
                                aoc::protocol::emit::MountMoveAckCodec::kFieldMax);
                            if (held_answer.reliable ? send_reliable_blocks(cs, client_addr, key, move.channel, ride_block)
                                                     : send_unreliable_block(cs, client_addr, key, move.channel, ride_block))
                                ++cs.active_mount->answered_moves;
                            continue;
                        }
                        // The answer a ridden vehicle's move gets: a mount's, and a boat's (the owner's and a guest's alike).
                        const auto answer_ride_move = [&] {
                            return send_unreliable_block(cs, client_addr, key, move.channel,
                                                         aoc::protocol::emit::MountMoveAckCodec::block(
                                                             static_cast<uint32_t>(sm_ts)));
                        };
                        if (cs.active_mount && cs.active_mount->channel == move.channel && answer_ride_move())
                            ++cs.active_mount->answered_moves;
                        // A boat's moves are answered on the boat, as a
                        // mount's are: the same 56-bit block, bit for bit
                        // retail's (drive_ack_corsair_pkt209, docs/boats.md 5.6).
                        else if (cs.active_boat && cs.active_boat->ship &&
                                 cs.active_boat->ship->channel == move.channel && cs.active_boat->owner_at_helm() &&
                                 answer_ride_move())
                            ++cs.active_boat->answered_moves;
                        else if (cs.riding_boat && cs.riding_boat->channel == move.channel && answer_ride_move()) {
                            if (auto* owner = clients_.find(cs.riding_boat->owner_key)) {
                                if (owner->active_boat) ++owner->active_boat->answered_moves;
                            }
                        }
                        continue;
                    }
                    // A move is answered once, by its ack or by a
                    // correction that names it -- never both, or the ack
                    // would retire the move the correction is for.
                    const auto correction = teleport.corrections.find(static_cast<uint32_t>(sm_ts));
                    if (correction != teleport.corrections.end()) {
                        correct_move(correction->second);
                    } else if (const auto walk_correction = walk.corrections.find(static_cast<uint32_t>(sm_ts));
                               walk_correction != walk.corrections.end()) {
                        // A lock's hold on this move, or the release that
                        // ends it (net/character/walk_hold.h). A teleport's
                        // correction for the same move won above.
                        correct_move({walk_correction->second.correction, walk_correction->second.reliable});
                    } else if (judged && judged->correction.timestamp_bits == static_cast<uint32_t>(sm_ts)) {
                        // The movement judge refused this move (`movement.enforce` `correct`): the place it names is not followed, and
                        // the client is put back where the gate last accepted it. The lock and the teleport above outrank it.
                        correct_move({judged->correction, judged->reliable});
                    } else {
                        send_client_ack_good_move(cs, client_addr, key, sm_ts);
                    }
                }
                if (placed) stand_up_after_placing(cs, client_addr, key);
            }
        }
    }

    // The retired replay thread (if a relaunch happened above) is
    // joined here, once client_mu_ is released — its map-load wait,
    // send loop and post-replay keepalive loop all take that lock, so
    // joining it earlier, under the lock, could wait forever. The new
    // thread (if any) only starts after that join returns: it is not
    // safe to run alongside the one it replaces (see the comment on
    // retired_replay_thread above).
    if (retired_replay_thread.joinable()) retired_replay_thread.join();
    // On the combat thread (the inbound queue on), a reconnect's old driver is not joined here: it can still sleep up
    // to 500 ms before it sees its stop. `drain_inbound_until` joins it once it has ended (ConnectionDrivers::retire).
    if (inbound_queued_) drivers_.retire(std::move(retired_drivers));
    if (relaunch_replay) {
        replay_stop_requested_.store(false);
        replay_map_loaded_.store(false); // reset for new session (Fix #36)
        replay_active_.store(true);
        std::string rkey = relaunch_replay_key;
        sockaddr_in raddr = relaunch_replay_addr;
        replay_thread_ = std::thread(
            [this, rkey, raddr]() { replay_loop(rkey, raddr); });
        spdlog::warn("[Replay] Replay thread launched for {} (after lock release)", rkey);
    }
}
