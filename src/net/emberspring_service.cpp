// Member function bodies for EmberspringService.
// See net/emberspring_service.h for the class declaration and service documentation.

#include "net/emberspring_service.h"

#include "world/respawn_protection_load.h"
#include "world/name_match.h"
#include "util/random_hex.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::net {

std::optional<std::string> EmberspringService::teleport_player(ClientState& cs, const std::string& client_key,
                                                              double x, double y, double z,
                                                              std::optional<double> yaw_deg,
                                                              bool respawn) {
    const aoc::net::CharacterPosition to{x, y, z};
    if (!aoc::net::valid_character_position(to)) return std::string("That is outside the world");
    if (yaw_deg && !std::isfinite(*yaw_deg)) return std::string("That is no direction");
    // A bot (net/test_player.h) is CONNECTED but never finishes a world
    // bootstrap -- there is no client to send one to -- so the checks
    // below would refuse it forever. No client will ever "land" there
    // either, so it is simply put at the spot, with no `cs.teleport` and
    // no move-silence check to satisfy.
    if (cs.bot) {
        cs.position_current = to;
        cs.position_logged = to;
        cs.position_logged_at = std::chrono::steady_clock::now();
        if (yaw_deg) cs.facing_deg = *yaw_deg;
        sink_.teleported(client_key);   // what stands on the place it left ends (a player trade, docs/player-trade.md:3461-3468)
        return std::nullopt;
    }
    if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) return std::string("Not in the world yet");
    if (!cs.position_current) return std::string("The server does not know where you are standing yet");
    const auto now = std::chrono::steady_clock::now();
    if (cs.pawn_move_at == std::chrono::steady_clock::time_point{} || now - cs.pawn_move_at > kTeleportMoveSilence)
        return std::string("Your character has sent no movement for a while, and a teleport answers its "
                           "movement: on a mount, get off first");
    // A teleport not yet taken was sent from where the character still is.
    const auto from = cs.teleport && cs.teleport->stage() == aoc::net::PlayerTeleport::Stage::Place
        ? cs.teleport->from() : *cs.position_current;
    cs.teleport.emplace(from, to, yaw_deg, now, respawn);
    cs.position_current = to;
    cs.position_logged = to;
    cs.position_logged_at = now;
    const auto state = sink_.character(client_key);
    const std::string who = state ? state->identity.name : client_key;
    // A dead player stays down where it is put -- unless this is the
    // respawn it chose, which stands it up as soon as the correction has
    // gone out (`take_respawn_choice`), after which it is held and let
    // fall like anyone.
    const char* dead = !state || !state->dead ? ""
        : cs.respawn.under_way(state->died_at, now) ? ", dead: stood up there once the correction has gone out"
                                                    : ", dead, so not let fall";
    spdlog::info("[Teleport] {} from ({:.1f}, {:.1f}, {:.1f}) to ({:.1f}, {:.1f}, {:.1f}){}{}; "
                 "the next move it sends is answered with the correction", who,
                 from[0], from[1], from[2], x, y, z,
                 yaw_deg ? fmt::format(" facing {:.1f}", *yaw_deg) : std::string(), dead);
    // The panel's track: one line for the jump, as a move would have left.
    spdlog::debug("[Player] {} at=({},{},{}) facing={}", client_key, x, y, z, cs.facing_deg);
    if (!cs.position_world.empty()) {
        try {
            sink_.save_position(cs.char_id, cs.position_world, to);  // durable when it returns
            cs.position_last_saved = to;
            spdlog::info("[Position] Saved {}: ({}, {}, {}) cm (teleport)", cs.char_id, x, y, z);
        } catch (const std::exception& ex) {
            spdlog::warn("[Position] Save failed: {}", ex.what());
        }
    }
    // A corpse moved by anything but its respawn lies somewhere else now: the next settle pass stores its respawn
    // point again, from there (`hold_dead_respawn`). A respawn's own arrival is that point.
    if (!respawn && cs.position_held_for_death()) cs.dead_respawn_hold.reset();
    // Retail hides and phases out a respawned pawn before the 76 that places it (tank 2827, Revive Home 245): its revive then
    // keeps it in MOVE_None until its own 77 (phase_out_codec.h).
    if (respawn) phase_out(cs, client_key);
    sink_.teleported(client_key);   // no refusal: what stands on the place it left ends (a player trade, docs/player-trade.md:3461-3468)
    return std::nullopt;
}

void EmberspringService::phase_out(ClientState& cs, const std::string& client_key) {
    if (cs.phased_out || cs.bot || !aoc::live_rates::respawn_phase_out_on()) return;
    if (!sink_.send_pawn_blocks(cs, cs.addr, client_key, aoc::players::PhaseOutCodec::blocks(player_info_guid(client_key), true))) {
        spdlog::warn("[Respawn] The phase-out for {} could not be sent; it is moved visible", client_key);
        return;
    }
    cs.phased_out = true;
    spdlog::info("[Respawn] {} is hidden and phased out (bHidden 1, bIsPhasedOut 1) until its client says it is ready (77)", client_key);
}

void EmberspringService::phase_in(ClientState& cs, const std::string& client_key, const char* why) {
    if (!cs.phased_out) return;
    if (!sink_.send_pawn_blocks(cs, cs.addr, client_key, aoc::players::PhaseOutCodec::blocks(player_info_guid(client_key), false))) {
        spdlog::warn("[Respawn] The phase-in for {} could not be sent; tried again at its next move", client_key);
        return;
    }
    cs.phased_out = false;
    spdlog::info("[Respawn] {} is phased in and shown again ({})", client_key, why);
}

void EmberspringService::client_ready_to_phase_in(ClientState& cs, const std::string& client_key) {
    if (!cs.phased_out) {
        spdlog::info("[Respawn] {} says it is ready to phase in (77), and is not phased out", client_key);
        return;
    }
    if (cs.teleport && !cs.teleport->is_login() && cs.teleport->holds_movement()) {
        cs.teleport->client_ready_to_phase_in();
        spdlog::info("[Respawn] {} is ready to phase in (77): let fall at its next move, and shown with it", client_key);
        return;
    }
    phase_in(cs, client_key, "its client is ready (77)");
}

bool EmberspringService::cancel_teleport(ClientState& cs, const std::string& client_key) {
    using Teleport = aoc::net::PlayerTeleport;
    if (!cs.teleport || cs.teleport->is_login() || cs.teleport->stage() != Teleport::Stage::Place) return false;
    const auto from = cs.teleport->from();
    const auto to = cs.teleport->to();
    cs.teleport.reset();
    // Not taken: the character is where it was, and everything `teleport_player` wrote about where it is goes back to that place.
    const auto now = std::chrono::steady_clock::now();
    cs.position_current = from;
    cs.position_logged = from;
    cs.position_logged_at = now;
    const auto state = sink_.character(client_key);
    const std::string who = state ? state->identity.name : client_key;
    if (!cs.position_world.empty()) {
        try {
            sink_.save_position(cs.char_id, cs.position_world, from);  // durable when it returns
            cs.position_last_saved = from;
        } catch (const std::exception& ex) {
            spdlog::warn("[Position] Save failed: {}", ex.what());
        }
    }
    // Stored where it was over a dead character's respawn point: the next settle pass stores that again (`hold_dead_respawn`).
    if (cs.position_held_for_death()) cs.dead_respawn_hold.reset();
    spdlog::info("[Teleport] {}'s teleport to ({:.1f}, {:.1f}, {:.1f}) is called off before the client took it: it stays at ({:.1f}, {:.1f}, {:.1f}) and its moves are "
                 "believed again", who, to[0], to[1], to[2], from[0], from[1], from[2]);
    return true;
}

namespace {
// Every node in range has its layout open started (none deferred,
// `node_layouts_unopened`), and every open this connection has started is
// fully sent and acknowledged: no fragment left, nothing reliable still
// waiting on its channel (`ClientState::node_layout_unacknowledged`). The
// floor of a town is those actors (docs/node-layout-wire.md).
bool layouts_delivered(const ClientState& cs) {
    if (cs.node_layouts_unopened) return false;
    for (const auto& entry : cs.node_layout_views)
        if (!entry.second.dormant && !entry.second.delivery.opened) return false;
    return !cs.node_layout_unacknowledged();
}
}  // namespace

EmberspringService::TeleportMoves EmberspringService::answer_teleport_moves(
    ClientState& cs, const std::string& client_key,
    const std::vector<aoc::wire::PackedCharacterMove>& moves, std::chrono::steady_clock::time_point now) {
    using Teleport = aoc::net::PlayerTeleport;
    TeleportMoves out;
    if (moves.empty()) return out;
    cs.pawn_move_at = now;
    // A login's first move: hold the pawn at the restored place until the
    // town's floor is in (PlayerTeleport::login). A new character has no
    // restored place, and is held at the start of its starting area it was
    // opened at (`ClientState::position_login_start`) in the same way, so
    // that its hold ends too and says so (`login_hold_over`): a first load
    // loads its starting scene for the first time, and the passes timed from
    // its spawn can go out before its character exists (docs/held-items-wire.md,
    // "A first load has no checkpoint").
    const bool restored = cs.position_last_saved.has_value();
    const auto& login_at = restored ? cs.position_last_saved : cs.position_login_start;
    if (!cs.teleport && !cs.position_current && login_at && !cs.bot
        && aoc::net::valid_character_position(*login_at)) {
        cs.teleport.emplace(aoc::net::PlayerTeleport::login(*login_at, now));
        cs.position_current = *login_at;
        spdlog::info("[Teleport] {} holds at its {} ({:.1f}, {:.1f}, {:.1f}) while the world loads "
                     "(login hold)", client_key, restored ? "restored place" : "start, a first load",
                     (*login_at)[0], (*login_at)[1], (*login_at)[2]);
    }
    if (!cs.teleport) {
        if (cs.phased_out) phase_in(cs, client_key, "the teleport is over");
        out.trusted = &moves.back();
        return out;
    }
    const auto state = sink_.character(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const bool may_release = !(state && state->dead);
    const bool flying = state && state->gm_no_clip;
    for (const auto& move : moves) {
        if (!cs.teleport) {
            out.trusted = &move;
            continue;
        }
        auto& teleport = *cs.teleport;
        const auto before = teleport.stage();
        const auto held_since = teleport.stage_since();
        const auto answer = teleport.answer(move.location, move.movement_mode, may_release,
                                            cs.level_visibility_at, now, layouts_delivered(cs), flying);
        if (answer.trusted) out.trusted = &move;
        if (answer.correct) {
            aoc::protocol::emit::MoveResponseCodec::Correction correction;
            correction.timestamp_bits = move.timestamp_bits;
            correction.location = teleport.to();
            correction.velocity = teleport.velocity();   // a knockback launch's; zero for every other teleport
            correction.movement_mode = answer.movement_mode;
            // The facing goes with the placing, not with the letting go.
            if (answer.movement_mode == Teleport::kMoveNone || teleport.is_displacement()) correction.yaw_deg = teleport.yaw_deg();
            out.corrections[move.timestamp_bits] = {correction, answer.reliable};
            if (answer.fell) {
                // Every teleport has the guard, a login's included (docs/moving-a-player.md, "The fall guard"): a client that loads slowly
                // is let fall before the ground under it is there, whatever sent it there.
                const bool login = teleport.is_login();
                spdlog::info("[Teleport] {}: {}fall guard: the move at ({:.1f}, {:.1f}, {:.1f}) is {:.0f} cm below the held "
                             "spot, more than {:.0f} cm: a fall through ground that has not loaded; placed again at "
                             "({:.1f}, {:.1f}, {:.1f}) (placing {}{})", who, login ? "login " : "",
                             move.location[0], move.location[1], move.location[2], teleport.to()[2] - move.location[2],
                             teleport.fall_tolerance(),
                             teleport.to()[0], teleport.to()[1], teleport.to()[2], teleport.fall_replacings(),
                             login ? std::string() : fmt::format(" of at most {}", Teleport::kGuardReplacings));
            }
            const char* mode_name = answer.movement_mode == Teleport::kMoveNone ? "MOVE_None"
                                  : answer.movement_mode == Teleport::kMoveFlying ? "MOVE_Flying"
                                  : "MOVE_Falling";
            spdlog::info("[Teleport] {}: {} correction ({}) into {} for the move at ({:.1f}, {:.1f}, {:.1f}){}",
                         who, answer.reliable ? "reliable" : "unreliable",
                         answer.reliable ? "ReliableClientMoveResponsePacked, pawn field 76"
                                         : "ClientMoveResponsePacked, pawn field 35",
                         mode_name,
                         move.location[0], move.location[1], move.location[2],
                         answer.stood_up
                             ? fmt::format(" in movement mode {}: out of MOVE_None at the new place before being "
                                           "let fall, so placed again", move.movement_mode)
                             : std::string());
        }
        if (teleport.stage() == before) continue;
        const double seconds = std::chrono::duration<double>(now - held_since).count();
        switch (teleport.stage()) {
        case Teleport::Stage::Hold:
            spdlog::info("[Teleport] {} has taken it and stands frozen at ({:.1f}, {:.1f}, {:.1f}) "
                         "while its world loads", who, move.location[0], move.location[1], move.location[2]);
            break;
        case Teleport::Stage::Release:
            spdlog::info("[Teleport] {} let fall after {:.1f} s held{}", who, seconds,
                         teleport.phase_in_ready()
                             ? ", the client is ready (77)"
                             : (now - cs.level_visibility_at >= Teleport::kStreamingQuiet
                                    ? ", the client having asked for no level for a while"
                                    : ", the longest hold"));
            break;
        case Teleport::Stage::Guard:
            if (before == Teleport::Stage::Hold || before == Teleport::Stage::Place)
                spdlog::info("[Teleport] {} left MOVE_None after {:.1f} s held (client ready 77, movement mode {})",
                             who, seconds, move.movement_mode);
            break;
        case Teleport::Stage::Done:
            if (teleport.guard_spent())
                spdlog::warn("[Teleport] {} fell below the held spot again at ({:.1f}, {:.1f}, {:.1f}), movement mode {}, after {} "
                             "placings: the destination is probably in the air, so the fall guard gives up and the character "
                             "is let fall", who, move.location[0], move.location[1], move.location[2], move.movement_mode,
                             teleport.fall_replacings());
            else
                spdlog::info("[Teleport] {} is there: ({:.1f}, {:.1f}, {:.1f}), movement mode {}", who,
                             move.location[0], move.location[1], move.location[2], move.movement_mode);
            break;
        case Teleport::Stage::Abandoned:
            spdlog::warn("[Teleport] {} did not take the teleport while {} ({:.1f} s); the server believes "
                         "its moves again, which put it at ({:.1f}, {:.1f}, {:.1f}) movement mode {}",
                         who, Teleport::name(before), seconds,
                         move.location[0], move.location[1], move.location[2], move.movement_mode);
            // Given up in its Place stage the client never took the teleport: `position_current` is the destination (`teleport_player`) and the client is
            // at the origin, so the line from one to the other is nobody's path -- the restricted volumes ask only where the next move ends
            // (`VolumeHold::place_not_taken`, docs/restricted-volumes.md "Who is asked").
            if (before == Teleport::Stage::Place) cs.volume_hold.place_not_taken();
            break;
        case Teleport::Stage::Place:
        case Teleport::Stage::Displaced:
            break;
        }
        if (teleport.finished()) {
            // A login's hold is over -- the pawn was let fall and walks, or the hold was given up -- so the client has loaded the world it was
            // held for and its character is there. Said once, for the caller's timers (`TeleportMoves::login_hold_over`).
            if (teleport.is_login()) out.login_hold_over = true;
            cs.teleport.reset();
        }
    }
    // A phase-out with no teleport holding the pawn anymore (direct Hold/Place -> Guard
    // via 77, given up, called off, or ended between moves): shown again now, so the pawn
    // is never left hidden. When Stage::Release sends reliable 76 MOVE_Falling, the usual
    // phase-in rides right behind that correction (`send_move_correction`).
    if (cs.phased_out && (!cs.teleport || !cs.teleport->holds_movement()))
        phase_in(cs, client_key, cs.teleport ? "its client is ready (77)" : "the teleport is over");
    return out;
}

bool EmberspringService::send_move_correction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                              const TeleportMoves::Answer& answer) {
    const auto block = aoc::protocol::emit::MoveResponseCodec::block(answer.reliable, answer.correction);
    const bool sent = answer.reliable ? sink_.send_pawn_blocks(cs, addr, client_key, block)
                                      : sink_.send_unreliable_pawn_block(cs, addr, client_key, block);
    if (!sent) spdlog::warn("[Teleport] A correction for {} could not be sent", client_key);
    // The release (the reliable 76 into MOVE_Falling) shows a phased-out pawn again, in the same tick: tank 4486 carries both.
    if (sent && answer.reliable && answer.correction.movement_mode == aoc::protocol::emit::MoveResponseCodec::kMoveFalling)
        phase_in(cs, client_key, "let fall");
    return sent;
}

void EmberspringService::offer_respawn_choices(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                               bool previous_choice_invalid) {
    const auto state = sink_.character(client_key);
    if (!state) return;
    const auto& who = state->identity.name;
    if (!state->dead) {
        spdlog::info("[Respawn] {} asks where to get up and is not dead; nothing is offered", who);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (cs.respawn.under_way(state->died_at, now)) {
        spdlog::info("[Respawn] {} asks where to get up, and the Emberspring it chose is already on its way", who);
        return;
    }
    // A corrupted player is offered no Emberspring at all: 147 goes out with ClosestLegalRespawns empty and HomeRespawn 0, and
    // the corruption respawn picked from the ZOI it lies in is kept with the offer (HandleSendClientRespawnChoices, protocol-ref;
    // docs/pvp-corruption.md, "The Corruption respawn").
    if (const auto point = roll_corruption_point(cs, *state)) {
        const auto choices = aoc::net::respawn_choices({}, 0, previous_choice_invalid);
        if (!sink_.send_pawn_rpc(cs, addr, client_key, kSendClientRespawnChoices,
                                 aoc::protocol::emit::RespawnChoicesCodec::parameters(choices))) {
            spdlog::warn("[Respawn] The respawn choices for {} could not be sent; the timer stands them up "
                         "where they lie", who);
            return;
        }
        cs.respawn.offered(state->died_at, choices, point);
        const auto& where = *cs.position_current;
        if (point->zoi_record != 0 && corruption_respawns_) {
            spdlog::info("[Respawn] {} is corrupted and lies at ({:.0f}, {:.0f}, {:.0f}) in zone of influence {:#x}: it is offered "
                         "no Emberspring and no home but the corruption respawn {} (respawn record {:#x}, at ({:.0f}, {:.0f}, {:.0f})), "
                         "picked at random from the {} of that zone{} (SendClientRespawnChoices, pawn field 147, ClosestLegalRespawns empty)",
                         who, where[0], where[1], where[2], point->zoi_record, point->name, point->respawn_record,
                         point->point[0], point->point[1], point->point[2],
                         corruption_respawns_->points_in(point->zoi_record).size(),
                         previous_choice_invalid ? ", its last choice marked invalid" : "");
        } else {
            const double dist_m = std::hypot(point->point[0] - where[0], point->point[1] - where[1]) / 100.0;
            spdlog::info("[Respawn] {} is corrupted and lies at ({:.0f}, {:.0f}, {:.0f}): it is offered "
                         "no Emberspring and no home but the wilderness corruption respawn {} (respawn record {:#x}, "
                         "at ({:.0f}, {:.0f}, {:.0f}), {:.0f} m from body){} (SendClientRespawnChoices, pawn field 147, ClosestLegalRespawns empty)",
                         who, where[0], where[1], where[2], point->name, point->respawn_record,
                         point->point[0], point->point[1], point->point[2], dist_m,
                         previous_choice_invalid ? ", its last choice marked invalid" : "");
        }
        return;
    }
    const auto* shrines = usable_shrines();
    const auto closest = shrines && cs.position_current
        ? aoc::net::closest_legal_respawns(*shrines, *cs.position_current, state->attunements)
        : std::vector<const aoc::world::Emberspring*>{};
    // The home's respawn record, the way retail's own lookup works
    // (protocol-ref): 0 for no home, or a home whose shrine is not loaded
    // -- an empty home is what retail sends a homeless player
    // (protocol/emit/respawn_choices_codec.h). Looked up whether or not
    // a closest shrine was found: retail's own lookup runs
    // unconditionally, and a closest-empty struct with a home in it is
    // still something to pick.
    const auto* home = state->home_attune_record && shrines ? shrines->by_attune_record(state->home_attune_record)
                                                             : nullptr;
    const auto choices = aoc::net::respawn_choices(closest, home ? home->respawn_record : 0, previous_choice_invalid);
    if (!sink_.send_pawn_rpc(cs, addr, client_key, kSendClientRespawnChoices,
                             aoc::protocol::emit::RespawnChoicesCodec::parameters(choices))) {
        spdlog::warn("[Respawn] The respawn choices for {} could not be sent; the timer stands them up "
                     "where they lie", who);
        return;
    }
    cs.respawn.offered(state->died_at, choices);
    if (closest.empty()) {
        std::string why;
        if (!shrines) why = "none is loaded";
        else if (!cs.position_current) why = "the server does not know where the body lies";
        else if (state->attunements.empty())
            why = "it is attuned to none, and no spawner that needs no attunement stands in this world";
        else why = fmt::format("none of the {} it is attuned to is loaded", state->attunements.size());
        spdlog::info("[Respawn] {} asks where to get up, and there is no Emberspring to offer ({}); "
                     "the empty choices go out, {}(SendClientRespawnChoices, pawn field 147)",
                     who, why,
                     home ? fmt::format("with a home at the {} Emberspring ", home->display_name) : "");
        return;
    }
    const auto& where = *cs.position_current;
    const auto& nearest = *closest.front();
    spdlog::info("[Respawn] {} lies at ({:.0f}, {:.0f}, {:.0f}) and is offered the {} Emberspring ({}, {:.0f} m "
                 "away, respawn record {:#x}), the nearest of the {} it is attuned to, and {}{} "
                 "(SendClientRespawnChoices, pawn field 147)",
                 who, where[0], where[1], where[2], nearest.display_name, nearest.name,
                 aoc::net::ground_distance_cm(nearest, where) / 100.0, nearest.respawn_record,
                 state->attunements.size(),
                 home ? fmt::format("home at the {} Emberspring", home->display_name) : "no home",
                 previous_choice_invalid ? ", its last choice marked invalid" : "");
}

void EmberspringService::take_respawn_choice(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                             uint64_t choice, const char* via) {
    using Verdict = aoc::net::PlayerRespawn::Verdict;
    const auto state = sink_.character(client_key);
    if (!state) return;
    const auto& who = state->identity.name;
    const auto now = std::chrono::steady_clock::now();
    const auto verdict = cs.respawn.judge(state->dead, state->died_at, choice, now);
    if (verdict != Verdict::Take) {
        spdlog::info("[Respawn] {} chose {:#x} ({}), {}: refused", who, choice, via,
                     aoc::net::PlayerRespawn::describe(verdict));
        if (verdict == Verdict::NothingOffered || verdict == Verdict::NotOffered)
            offer_respawn_choices(cs, addr, client_key, true);
        return;
    }
    // The offer holds a corruption respawn: it is the only choice `judge` lets through, and where the corpse goes. The point is
    // copied out of the offer, which `spend` empties.
    if (const auto* offered = cs.respawn.corruption(state->died_at)) {
        const aoc::world::CorruptionRespawnPoint point = *offered;
        cs.respawn.chose_corruption(state->died_at, point, now);
        // On the ground under the point, as an Emberspring's arrival is (`arrival_at`).
        const auto at = arrival_at(point);
        if (const auto refused = teleport_player(cs, client_key, at[0], at[1], at[2], std::nullopt, true)) {
            cs.respawn.cancel();
            spdlog::warn("[Respawn] {} chose the corruption respawn {} ({}) and cannot be moved there: {}; the timer "
                         "stands them up where they lie", who, point.name, via, *refused);
            return;
        }
        cs.respawn.spend(state->died_at);
        spdlog::info("[Respawn] {} chose the corruption respawn {} ({:#x}, {}): moved to ({:.1f}, {:.1f}, {:.1f}) by the "
                     "correction to its next move, and stood up as soon as that has gone out", who, point.name,
                     choice, via, at[0], at[1], at[2]);
        return;
    }
    const auto* shrines = usable_shrines();
    const auto* shrine = shrines ? shrines->by_respawn_record(choice) : nullptr;
    if (!shrine) {
        // Offered from the same set a moment ago; only a set that went
        // away in between gets here.
        spdlog::warn("[Respawn] {} chose {:#x} ({}), which no Emberspring answers to any more; "
                     "the timer stands them up where they lie", who, choice, via);
        return;
    }
    // The home is the one choice with a wait on it (retail's
    // `SendServerRespawnChoice_Implementation`, protocol-ref): a choice among the
    // closest takes no stamp and meets no check; the home, when it is not also one
    // of them, is refused while the last respawn at a home is under 7200 s old --
    // 147 goes out again with bHomeAttuneOnCooldown, and nothing else changes.
    const auto* offered = cs.respawn.offer(state->died_at);
    const bool home_pick = offered && aoc::net::is_home_respawn(*offered, choice);
    if (home_pick) {
        const double clock = sink_.game_seconds();
        // A stamp in the future (a clock set back) counts as just taken: restamped to now and stored, so the wait
        // ends 7200 s from here, not 7200 s after the clock has caught up with the stamp (MR 14 review).
        if (state->home_respawn_used_at > clock) {
            sink_.set_home_respawn_used(state->identity.id, clock);
            sink_.save_home_attunement(state->identity.id);
            spdlog::warn("[Respawn] {}'s last respawn at a home is stamped at game clock {:.0f}, after the clock's "
                         "{:.0f}: restamped to now, the wait runs 7200 s from here", who, state->home_respawn_used_at,
                         clock);
        }
        const auto left = aoc::net::home_respawn_cooldown_left(state->home_respawn_used_at, clock);
        if (left > 0) {
            auto again = *offered;
            again.home_attune_on_cooldown = true;
            again.previous_choice_invalid = false;
            spdlog::info("[Respawn] {} chose the {} Emberspring ({}, {:#x}), its home, and the last respawn at a home was "
                         "under {:.0f} s ago: refused, {:.0f} s to wait; 147 again with bHomeAttuneOnCooldown", who, shrine->display_name,
                         via, choice, aoc::net::kHomeRespawnCooldownSeconds, left);
            if (sink_.send_pawn_rpc(cs, addr, client_key, kSendClientRespawnChoices,
                                    aoc::protocol::emit::RespawnChoicesCodec::parameters(again)))
                cs.respawn.offered(state->died_at, again);
            else
                spdlog::warn("[Respawn] The refusal for {} could not be sent; the timer stands them up "
                             "where they lie", who);
            return;
        }
    }
    cs.respawn.chose(state->died_at, choice, shrine->display_name, now);
    // On the ground in front of the shrine, not 3 m over the shrine's own z
    // alone (`IEmberspringSink::emberspring_arrival`).
    const auto at = sink_.emberspring_arrival(*shrine);
    if (const auto refused = teleport_player(cs, client_key, at[0], at[1], at[2], std::nullopt, true)) {
        cs.respawn.cancel();
        spdlog::warn("[Respawn] {} chose the {} Emberspring ({}) and cannot be moved there: {}; the timer "
                     "stands them up where they lie", who, shrine->display_name, via, *refused);
        return;
    }
    // Spent only now that the teleport has actually started: a refused one
    // above leaves the offer as it was, for `judge` and `announced` to find
    // exactly what they did before this choice, on a retry.
    cs.respawn.spend(state->died_at);
    if (home_pick) {
        // The wait starts now, the player's own and kept across a relog: replicated as
        // HomeAttunementLastUsed (handle 59) by the next `replicate_attunements`.
        const double stamp = sink_.game_seconds();
        sink_.set_home_respawn_used(state->identity.id, stamp);
        sink_.save_home_attunement(state->identity.id);
        spdlog::info("[Respawn] {} respawned at its home: the next one at a home waits until game clock {:.0f}",
                     who, stamp + aoc::net::kHomeRespawnCooldownSeconds);
    }
    spdlog::info("[Respawn] {} chose the {} Emberspring ({}, {:#x}, {}): moved there by the correction to "
                 "its next move, and stood up as soon as that has gone out", who, shrine->display_name,
                 shrine->name, choice, via);
}

void EmberspringService::stand_up_after_placing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    const auto state = sink_.character(client_key);
    if (!state) return;
    const auto chosen = cs.respawn.stand_up(state->dead, state->died_at, true);
    if (!chosen) return;
    const std::string where = chosen->corruption ? "at the corruption respawn " + chosen->shrine
                                                 : "at the " + chosen->shrine + " Emberspring";
    if (!sink_.revive_player(client_key, "the respawn it chose", where)) return;
    // Retail's buff comes with standing up at the record's respawn, so it is asked for here and nowhere else:
    // the in-place revives and the other paths of `revive_player` grant nothing.
    grant_respawn_protection(client_key, *state, chosen->respawn_record);
    sink_.settle_player_death(cs, addr, client_key);
}

void EmberspringService::ensure_respawn_catalog() {
    if (respawn_catalog_loaded_) return;
    respawn_catalog_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("config/world") / "respawn-spawn.json";
    std::string error;
    const auto loaded = aoc::world::load_respawn_protection(path, error);
    if (!loaded) {
        spdlog::warn("[Respawn] the protection catalog could not be read ({}): standing up grants no buff", error);
        return;
    }
    respawn_catalog_ = *loaded;
}

void EmberspringService::grant_respawn_protection(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                                  uint64_t respawn_record) {
    ensure_respawn_catalog();
    const auto* spawn = respawn_catalog_.find(respawn_record);
    if (!spawn) {
        // config/world/respawn-spawn.json is an extract of the respawn table; a record the importer
        // (tools/import_embersprings.py) names and the extract lacks stands the player up with no buff.
        spdlog::warn("[Respawn] {} stood up at respawn record {:#x}, which config/world/respawn-spawn.json does not hold: "
                     "no buff is granted", state.identity.name, respawn_record);
        return;
    }
    aoc::world::RespawnProtectionFacts facts;
    facts.combatant = sink_.respawn_owner_is_combatant(client_key);
    facts.corrupted = sink_.respawn_corrupted(state.identity.id);
    if (aoc::world::should_unflag(*spawn, facts)) sink_.unflag_respawn_combatant(client_key);
    // The buff's own requirement (`!IsCombatant(GetOwner()) && !IsCorrupted(GetOwner())`) is the engine's to ask
    // (`EffectEngine::put_on_caster`), so a corrupted owner and a Combatant a zone or a run still holds are refused
    // there, from the live tier, and this does not read the tier again.
    if (const auto* buff = spawn->emberspring()) sink_.apply_respawn_protection(client_key, buff->id);
}

std::optional<aoc::world::CorruptionRespawnPoint> EmberspringService::roll_corruption_point(
        const ClientState& cs, const aoc::world::CharacterSnapshot& state) {
    if (!sink_.respawn_corrupted(state.identity.id)) return std::nullopt;
    if (cs.position_current) {
        if (auto wilderness = sink_.pick_corrupted_wilderness_respawn(
                *cs.position_current, [this] { return static_cast<uint32_t>(rng_()); }))
            return wilderness;
    }
    if (!corruption_respawns_) return std::nullopt;
    const auto& who = state.identity.name;
    if (!cs.position_current) {
        spdlog::info("[Respawn] {} is corrupted, but the server does not know where the body lies, so it cannot name the zone "
                     "of influence a corruption respawn is picked in: the Emberspring rule applies", who);
        return std::nullopt;
    }
    const auto& where = *cs.position_current;
    const uint64_t zoi = sink_.zoi_at(where);
    if (!zoi) {
        spdlog::info("[Respawn] {} is corrupted and lies at ({:.0f}, {:.0f}, {:.0f}), in no zone of influence: the Emberspring "
                     "rule applies", who, where[0], where[1], where[2]);
        return std::nullopt;
    }
    if (corruption_respawns_->points_in(zoi).empty()) {
        spdlog::info("[Respawn] {} is corrupted and lies at ({:.0f}, {:.0f}, {:.0f}), in zone of influence {:#x}, which has no "
                     "corruption respawn: the Emberspring rule applies", who, where[0], where[1], where[2], zoi);
        return std::nullopt;
    }
    return corruption_respawns_->pick(zoi, static_cast<uint32_t>(rng_()));
}

EmberspringService::DeadRespawnPick EmberspringService::dead_respawn_pick(const ClientState& cs,
                                                                        const aoc::world::CharacterSnapshot& state) {
    DeadRespawnPick out;
    // A corrupted character is put at a corruption respawn, never an Emberspring (docs/pvp-corruption.md, "The Corruption
    // respawn"): the one its choice is on its way to, else the one its window was offered, else -- nothing was offered for
    // this death, it left or lay before it was asked -- one picked now, as the offer picks it.
    const auto* chosen = cs.respawn.chosen(state.died_at, Clock::now());
    if (chosen && chosen->corruption) {
        out.corruption = chosen->corruption;
        out.how = "the corruption respawn it chose, on its way";
        return out;
    }
    if (!chosen) {
        if (const auto* offered = cs.respawn.corruption(state.died_at)) {
            out.corruption = *offered;
            out.how = "the corruption respawn its window was offered";
            return out;
        }
        if (!cs.respawn.offer(state.died_at)) {
            out.corruption = roll_corruption_point(cs, state);
            if (out.corruption) {
                out.how = out.corruption->zoi_record != 0
                    ? "corrupted: picked at random from the corruption respawns of its zone of influence"
                    : "corrupted: picked at random in the wilderness";
                return out;
            }
        }
    }
    const auto* shrines = usable_shrines();
    // A choice already on its way keeps going where the player sent it, the home included.
    if (chosen && shrines)
        if ((out.shrine = shrines->by_respawn_record(chosen->respawn_record))) out.how = "the respawn it chose, on its way";
    if (!out.shrine && shrines) {
        const auto pick = aoc::net::server_respawn_pick(
            *shrines, cs.position_current ? &*cs.position_current : nullptr, state.attunements,
            state.home_attune_record);
        out.shrine = pick.shrine;
        if (pick.home) out.how = "its home: no Emberspring it is attuned to could be offered";
        else if (out.shrine) out.how = fmt::format("the nearest of the {} it is attuned to", state.attunements.size());
    }
    if (out.shrine) return out;
    if (!shrines) out.why_none = "none is loaded";
    else if (state.attunements.empty() && !state.home_attune_record) out.why_none = "it is attuned to none and has no home";
    else if (!cs.position_current)
        out.why_none = state.home_attune_record ? "the server does not know where the body lies, and its home is not loaded"
                                                : "the server does not know where the body lies, and it has no home";
    else out.why_none = "neither a shrine it is attuned to nor a home is loaded";
    return out;
}

const aoc::world::Emberspring* EmberspringService::respawn_on_departure(ClientState& cs, const std::string& client_key) {
    const auto state = sink_.character(client_key);
    if (!state || !state->dead) return nullptr;
    const auto& who = state->identity.name;
    // Stood up below, whichever way: nothing of this death is held any more (`hold_dead_respawn`).
    const auto held = std::exchange(cs.dead_respawn_hold, std::nullopt);
    const auto pick = dead_respawn_pick(cs, *state);
    const auto* shrine = pick.shrine;
    const auto& how = pick.how;
    if (!shrine && !pick.corruption) {
        // A respawn point stored at the death (`hold_dead_respawn`) that no longer answers -- its attunements
        // cleared while it lay there -- is not where the line below says it comes back: where it fell is.
        std::string stored;
        if (held && held->stored && cs.position_current && !cs.position_world.empty()) {
            try {
                sink_.save_position(cs.char_id, cs.position_world, *cs.position_current);  // durable when it returns
                cs.position_last_saved = cs.position_current;
            } catch (const std::exception& ex) {
                spdlog::warn("[Position] Save failed: {}", ex.what());
                stored = "; the position could not be stored yet";
            }
        }
        spdlog::info("[Respawn] {} leaves the world dead, with no Emberspring to send it to ({}): its next login "
                     "stands it up where it fell, as the server's timer would{}", who, pick.why_none, stored);
        sink_.revive_player(client_key, "it left the world dead, with nowhere to respawn", "in place");
        return nullptr;
    }
    // Either arrival is traced onto the floor by the sink (`emberspring_arrival`, `arrival_at`).
    const auto at = pick.corruption ? arrival_at(*pick.corruption) : sink_.emberspring_arrival(*shrine);
    std::string stored;
    if (cs.position_world.empty()) {
        stored = "; its position is not kept (no world on record, or position persistence off), so the next login "
                 "starts where a new one would";
    } else {
        try {
            sink_.save_position(cs.char_id, cs.position_world, at);  // durable when it returns
            cs.position_last_saved = at;
        } catch (const std::exception& ex) {
            spdlog::warn("[Position] Save failed: {}", ex.what());
            stored = "; the position could not be stored yet";
        }
    }
    const std::string place = pick.corruption
        ? fmt::format("the corruption respawn {} (respawn record {:#x}, {})", pick.corruption->name, pick.corruption->respawn_record, how)
        : fmt::format("the {} Emberspring ({}, {})", shrine->display_name, shrine->name, how);
    spdlog::info("[Respawn] {} leaves the world dead and comes back at {}: its next login "
                 "stands it up at ({:.1f}, {:.1f}, {:.1f}), not where it fell{}",
                 who, place, at[0], at[1], at[2], stored);
    sink_.revive_player(client_key, "it left the world dead",
                        pick.corruption ? "at the corruption respawn " + pick.corruption->name
                                        : "at the " + shrine->display_name + " Emberspring");
    return shrine;   // null for a corruption respawn: there is no Emberspring to name
}

void EmberspringService::hold_dead_respawn(ClientState& cs, const std::string& client_key) {
    const auto state = sink_.character(client_key);
    if (!state) return;
    if (!state->dead) {
        // Up again, by whatever road: where it stands is its position again, so a revive in place comes back in
        // place. A respawn at a shrine has stored that arrival already (`teleport_player`), and stands there.
        const auto held = std::exchange(cs.dead_respawn_hold, std::nullopt);
        if (!held || !held->stored || cs.position_world.empty() || !cs.position_current) return;
        if (!aoc::net::position_moved_on(*cs.position_current, cs.position_last_saved)) return;
        const auto at = *cs.position_current;
        try {
            sink_.save_position(cs.char_id, cs.position_world, at);  // durable when it returns
            cs.position_last_saved = at;
            spdlog::info("[Respawn] {} is up again where it stands: ({:.1f}, {:.1f}, {:.1f}) is stored as its "
                         "position again, not the respawn point its death had stored", state->identity.name,
                         at[0], at[1], at[2]);
        } catch (const std::exception& ex) {
            spdlog::warn("[Position] Save failed: {}", ex.what());
        }
        return;
    }
    // Once a death: the next pass of the same death finds it held.
    if (cs.dead_respawn_hold && cs.dead_respawn_hold->died_at == state->died_at) return;
    cs.dead_respawn_hold = ClientState::DeadRespawnHold{state->died_at, false};
    if (cs.position_world.empty()) return;   // no world on record, or position persistence off: nothing is kept
    const auto& who = state->identity.name;
    const auto pick = dead_respawn_pick(cs, *state);
    if (!pick.shrine && !pick.corruption) {
        spdlog::info("[Respawn] {} lies dead with no Emberspring to send it to ({}): its stored position stays "
                     "where it fell", who, pick.why_none);
        return;
    }
    const auto at = pick.corruption ? arrival_at(*pick.corruption) : sink_.emberspring_arrival(*pick.shrine);
    try {
        sink_.save_position(cs.char_id, cs.position_world, at);  // durable when it returns
    } catch (const std::exception& ex) {
        spdlog::warn("[Position] Save failed: {}", ex.what());
        return;
    }
    cs.position_last_saved = at;
    cs.dead_respawn_hold->stored = true;
    const std::string place = pick.corruption
        ? fmt::format("the corruption respawn {} (respawn record {:#x}, {})", pick.corruption->name, pick.corruption->respawn_record, pick.how)
        : fmt::format("the {} Emberspring ({}, {})", pick.shrine->display_name, pick.shrine->name, pick.how);
    spdlog::info("[Respawn] {} lies dead: {} is stored as its position, ({:.1f}, {:.1f}, "
                 "{:.1f}), until it gets up, so a server killed meanwhile still brings it back there",
                 who, place, at[0], at[1], at[2]);
}

const aoc::world::EmberspringSet& EmberspringService::goto_shrines() {
    if (!shrines_.shrines.empty()) return shrines_;
    if (goto_shrines_.shrines.empty())
        goto_shrines_ = aoc::world::EmberspringSet::load(
            aoc::util::resolve_runtime_directory("config/world") / "embersprings.json");
    return goto_shrines_;
}

bool EmberspringService::replicate_attunements(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.chat_welcome_sent) return true;
    const auto state = sink_.attuned(client_key);
    if (!state) return true;
    const auto now = std::chrono::steady_clock::now();
    emit::WorldAttunementsCodec::Blocks blocks;
    size_t unknown = 0;
    int32_t home_index = 0;
    if (!state->attunements.empty() || state->home_attune_record) {
        const auto* shrines = usable_shrines();
        if (!shrines) return true;
        if (!state->attunements.empty())
            blocks = emit::WorldAttunementsCodec::blocks_of(aoc::net::attune_numbers(*shrines, state->attunements, &unknown));
        if (state->home_attune_record)
            if (const auto* home = shrines->by_attune_record(state->home_attune_record)) home_index = home->attune_index;
    }
    const double last_used = state->home_respawn_used_at;
    const auto due = cs.attunement.due(blocks, home_index, last_used);
    if (!due) {
        if (!cs.attunement.started()) cs.attunement.sent(blocks, now, last_used);
        return true;
    }
    const auto stream = emit::WorldAttunementsCodec::properties(*due);
    if (!sink_.send_pawn_blocks(cs, addr, client_key,
                          emit::WorldAttunementsCodec::player_info_block(player_info_guid(client_key), stream))) {
        spdlog::warn("[Attune] WorldAttunements for {} could not be sent; next heartbeat", state->name);
        return false;
    }
    const bool first = !cs.attunement.started();
    cs.attunement.sent(blocks, now, last_used);
    size_t numbers = 0;
    for (const auto& block : blocks) numbers += block.size();
    spdlog::info("[Attune] {}'s PlayerInfo is told {} of WorldAttunements: {} number{} now (handle 58, "
                 "{} bits){}{}", state->name, first ? "all" : "the change", numbers,
                 numbers == 1 ? "" : "s", stream.bit_pos(),
                 unknown ? fmt::format("; {} attune record{} no Emberspring answers to left out", unknown,
                                       unknown == 1 ? "" : "s") : std::string(),
                 (first && home_index) ? fmt::format("; HomeAttunement {} ahead of it (handle 57)", home_index)
                                       : std::string());
    return true;
}

void EmberspringService::discover_embersprings(ClientState& cs, const std::string& client_key) {
    // A teleport under way is not where the player is yet -- the placing, the hold, the let-fall -- so nothing is discovered under it. The fall guard of a teleport that is no login's is not: it only watches a pawn that has been
    // let go and believes its moves, and for a player who swims or flies after a `!tp` it lasts its whole window (20 s), because only a Walking move ends it early (docs/moving-a-player.md, "The fall guard"). A login's guard holds
    // the discovery back as it always did.
    const bool held_back = cs.teleport && !(cs.teleport->stage() == aoc::net::PlayerTeleport::Stage::Guard && !cs.teleport->is_login());
    if (!cs.position_current || cs.world_object_views.empty() || held_back) return;
    if (!cs.attunement.settled(std::chrono::steady_clock::now())) return;
    const auto state = sink_.attuned(client_key);
    if (!state || state->dead) return;
    std::vector<size_t> open;
    for (const auto& [index, view] : cs.world_object_views)
        if (view.opened) open.push_back(index);
    const auto found = aoc::net::discovered_shrine(shrines_, open, *cs.position_current, state->dead,
                                                   state->attunements);
    if (found) announce_discovery(cs, client_key, shrines_.shrines[*found]);
}

std::string EmberspringService::set_attunement_by_command(ClientState& cs, const std::string& client_key, const std::string& what) {
    const auto state = sink_.character(client_key);
    if (!state) return "No character";
    const auto* shrines = usable_shrines();
    if (!shrines) return "No Emberspring is loaded";
    const auto& id = state->identity.id;
    const auto word = aoc::world::fold_name(what);
    std::string done;
    if (word.empty()) {
        std::string names;
        size_t shown = 0;
        for (const auto record : state->attunements)
            if (const auto* shrine = shrines->by_attune_record(record); shrine && shown < 12)
                names += (shown++ ? ", " : "") + shrine->display_name;
        if (state->attunements.size() > shown)
            names += fmt::format("{}{} more", shown ? " and " : "", state->attunements.size() - shown);
        return state->attunements.empty()
            ? "You are attuned to no Emberspring; a death revives you where you lie"
            : fmt::format("You are attuned to {}: {}", state->attunements.size(), names);
    }
    if (word == "none") {
        sink_.set_attunements(id, {});
        // The home is a separate table from the attuned set
        // (docs/embersprings.md, "Interacting with a shrine, and a home")
        // and survived this before: cleared here too, the way a 142 sets
        // one, so the reply below stays true and a death is not still
        // offered a home this server no longer remembers.
        sink_.set_home_attunement(id, 0);
        sink_.save_home_attunement(id);
        namespace emit = aoc::protocol::emit;
        emit::BunchWriter home_stream;
        emit::WorldAttunementsCodec::write_home_attunement(home_stream, 0);
        const auto home_properties = emit::WorldAttunementsCodec::properties(home_stream);
        sink_.send_pawn_blocks(cs, cs.addr, client_key,
            emit::WorldAttunementsCodec::player_info_block(player_info_guid(client_key), home_properties));
        done = "You are attuned to no Emberspring now; a death revives you where you lie";
    } else if (word == "all") {
        auto all = state->attunements;
        for (const auto& shrine : shrines->shrines)
            if (std::find(all.begin(), all.end(), shrine.attune_record) == all.end())
                all.push_back(shrine.attune_record);
        sink_.set_attunements(id, all);
        done = fmt::format("You are attuned to all {} Embersprings now", shrines->shrines.size());
    } else {
        const auto match = shrines->matching(what);
        if (!match.shrine) {
            if (match.candidates.empty())
                return "No Emberspring matches \"" + what + "\"; give part of its name, or all, or none";
            constexpr size_t kShown = 8;
            std::string names;
            for (size_t i = 0; i < std::min(kShown, match.candidates.size()); ++i)
                names += (i ? ", " : "") + match.candidates[i]->display_name;
            if (match.candidates.size() > kShown)
                names += fmt::format(" and {} more", match.candidates.size() - kShown);
            return fmt::format("{} Embersprings match \"{}\": {}", match.candidates.size(), what, names);
        }
        if (!sink_.attune(id, match.shrine->attune_record))
            return "You are attuned to the " + match.shrine->display_name + " Emberspring already";
        done = fmt::format("You are attuned to the {} Emberspring now (attune number {})",
                           match.shrine->display_name, match.shrine->attune_index);
    }
    sink_.save_attunements(id);
    replicate_attunements(cs, cs.addr, client_key);
    const auto after = sink_.character(client_key);
    spdlog::info("[Attune] !attune {} for {}: attuned to {} now", what, state->identity.name,
                 after ? after->attunements.size() : 0);
    return done;
}

void EmberspringService::handle_shrine_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto request = emit::HomeAttunementCodec::read_interact(data, data_len, pos, payload_bits);
    if (!request) {
        spdlog::warn("[Attune] {} interacts with something ({} bits), and the Interactable cannot be read; ignored",
                     client_key, payload_bits);
        return;
    }
    const auto state = sink_.character(client_key);
    if (!state) return;
    // Getting on a mount left standing: retail's own rider sends this
    // same 78, ZoneID 2, naming the mount's own InteractableComponent,
    // 1.2-1.7 s after every one of its six captured opens
    // (mount_mounting_raptor 3.501). Checked first: a mount's own parts
    // are never one of the placed shrines', so the lookup below would
    // only log it as unknown. The whole mount-up -- ClientRestart, the
    // camera, the animation, the controller, the role, the rider link and
    // the seat, in retail's order -- is the summon path's
    // (game_server_inventory.inl, `interact_own_mount`), one implementation
    // for this and for `!mountdrive`'s summon.
    if (sink_.ride_own_mount(cs, client_key, request->interactable, request->zone_id)) return;
    std::vector<size_t> open;
    for (const auto& [index, view] : cs.world_object_views)
        if (view.opened) open.push_back(index);
    const auto shrine_index = aoc::net::shrine_for_interactable(placements_, open, request->interactable);
    if (!shrine_index) {
        spdlog::info("[Attune] {} interacts with {:#x}, which is not an open Emberspring's component; ignored",
                     state->identity.name, request->interactable.ObjectId);
        return;
    }
    const auto& shrine = shrines_.shrines[*shrine_index];
    cs.home_attune_prompt = aoc::net::HomeAttunePrompt{*shrine_index, shrine.attune_record};
    if (!sink_.send_pawn_rpc(cs, addr, client_key, kSendClientPromptForHomeAttunement,
                       emit::HomeAttunementCodec::prompt_parameters(shrine.attune_record))) {
        spdlog::warn("[Attune] The home prompt for {} at the {} Emberspring could not be sent",
                     state->identity.name, shrine.display_name);
        return;
    }
    spdlog::info("[Attune] {} interacts with the {} Emberspring's InteractableComponent (counter {}); prompted "
                 "to make it home (SendClientPromptForHomeAttunement, pawn field 146)",
                 state->identity.name, shrine.display_name, request->counter);
}

void EmberspringService::handle_set_home_attunement(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                                    const uint8_t* data, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto yes = emit::HomeAttunementCodec::read_set_home(data, pos, payload_bits);
    const auto prompt = cs.home_attune_prompt;
    cs.home_attune_prompt.reset();
    if (!yes) {
        spdlog::warn("[Attune] {} answers a home prompt, and bYes cannot be read; ignored", client_key);
        return;
    }
    const auto state = sink_.character(client_key);
    if (!state) return;
    if (!*yes) {
        spdlog::info("[Attune] {} declines the home prompt", state->identity.name);
        return;
    }
    if (!prompt) {
        spdlog::info("[Attune] {} answers yes to a home prompt this connection has none cached for; ignored",
                     state->identity.name);
        return;
    }
    const bool attuned =
        std::find(state->attunements.begin(), state->attunements.end(), prompt->attune_record) !=
        state->attunements.end();
    const auto decision =
        aoc::net::decide_home_attune(*yes, attuned, state->home_attune_record, prompt->attune_record);
    if (decision.outcome == aoc::net::HomeAttuneOutcome::NotAttuned) {
        spdlog::info("[Attune] {} answers yes to make the shrine at prompt into its home, but is not attuned to "
                     "it; retail attunes it there first (AttunePlayerToIndex), which this server does not do yet",
                     state->identity.name);
        return;
    }
    sink_.set_home_attunement(state->identity.id, prompt->attune_record);
    sink_.save_home_attunement(state->identity.id);
    const auto& shrine = shrines_.shrines[prompt->shrine_index];
    const bool notified = sink_.send_pawn_rpc(cs, addr, client_key, kClientNotifyHomeAttune,
        emit::HomeAttunementCodec::notify_parameters(placements_[prompt->shrine_index].actor));
    const bool resulted = sink_.send_pawn_rpc(cs, addr, client_key, kSendClientHomeAttuneResult,
        emit::HomeAttunementCodec::result_parameters(prompt->attune_record, decision.changed));
    // HomeAttunement, reliably: this server's own choice, as
    // WorldAttunements already is (docs/embersprings.md, "Not the same
    // as retail"); retail sent 239 frame 231's PlayerInfo block
    // unreliably.
    emit::BunchWriter home_stream;
    emit::WorldAttunementsCodec::write_home_attunement(home_stream, shrine.attune_index);
    const auto stream = emit::WorldAttunementsCodec::properties(home_stream);
    const bool told = sink_.send_pawn_blocks(cs, addr, client_key,
        emit::WorldAttunementsCodec::player_info_block(player_info_guid(client_key), stream));
    spdlog::info("[Attune] {} is now home at the {} Emberspring (attune number {}, {}){}{}{}",
                 state->identity.name, shrine.display_name, shrine.attune_index,
                 decision.changed ? "changed from its last home" : "the same home as before",
                 notified ? "" : "; ClientNotifyHomeAttune (pawn field 92) could not be sent",
                 resulted ? "" : "; SendClientHomeAttuneResult (pawn field 145) could not be sent",
                 told ? "" : "; HomeAttunement (handle 57) could not be sent");
    sink_.home_attuned(cs, client_key, shrine.name);
}

void EmberspringService::announce_discovery(ClientState& cs, const std::string& client_key, const aoc::world::Emberspring& shrine) {
    namespace emit = aoc::protocol::emit;
    const auto state = sink_.character(client_key);
    if (!state || !sink_.attune(state->identity.id, shrine.attune_record)) return;
    sink_.save_attunements(state->identity.id);
    const auto text = aoc::net::discovery_text(shrine);
    bool on_screen = false;
    if (!cs.callouts.full()) {
        emit::Callout callout;
        callout.message = text;
        callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
        // The queue's key: a GUID of the server's making, as retail's
        // aff2496d-9ad846c3-b0ed5fd7-7b349ecd was.
        static std::mt19937_64 guids{aoc::util::random_seed64()};
        const uint64_t high = guids(), low = guids();
        callout.key = {static_cast<uint32_t>(high >> 32), static_cast<uint32_t>(high),
                       static_cast<uint32_t>(low >> 32), static_cast<uint32_t>(low)};
        const auto next = cs.callouts.next();
        const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
        // The controller's own channel: `CharacterReplicationCodec::UpdateBlocks::kControllerChannel`,
        // the same 3 `GameServer::kControllerChannel` names
        // (net/game_server/game_server_inventory.inl) -- a bare 3 here
        // before this, found in review.
        on_screen = sink_.send_reliable_blocks(
                cs, cs.addr, client_key, emit::CharacterReplicationCodec::UpdateBlocks::kControllerChannel,
                sink_.controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload));
        if (on_screen) cs.callouts.added();
    }
    const bool listed = replicate_attunements(cs, cs.addr, client_key);
    const bool chatted = sink_.send_chat_line(cs, cs.addr, client_key, text, emit::ChatCategory::SysBroadcast);
    const auto after = sink_.character(client_key);
    spdlog::info("[Attune] {} discovers the {} Emberspring ({}, attune number {}) {:.0f} m from its point, inside "
                 "its {:.0f} m: attuned, {} in all. \"{}\"{}{}{}", state->identity.name, shrine.display_name,
                 shrine.name, shrine.attune_index,
                 cs.position_current ? aoc::net::attune_distance_cm(shrine, *cs.position_current) / 100.0 : 0.0,
                 shrine.discovery_radius_cm / 100.0, after ? after->attunements.size() : 0, text,
                 on_screen ? "" : "; the callout (controller field 115) could not be sent",
                 listed ? "" : "; WorldAttunements could not be sent",
                 chatted ? "" : "; the chat line could not be sent");
}

const aoc::world::EmberspringSet* EmberspringService::usable_shrines() {
    if (!shrines_.shrines.empty()) return &shrines_;
    if (!goto_shrines_.shrines.empty()) return &goto_shrines_;
    if (shrines_missing_) return nullptr;
    try {
        return &goto_shrines();
    } catch (const std::exception& error) {
        shrines_missing_ = true;
        spdlog::warn("[Emberspring] No shrine is loaded, so no respawn or attunement can be told: {}",
                    error.what());
        return nullptr;
    }
}

uint32_t EmberspringService::pawn_field(std::string_view name) {
    const auto index = aoc::net::rpc::NetFunctionTable::index_of(name, aoc::net::rpc::NetFunctionTable::Cache::Pawn);
    return index.value_or(0);
}

}  // namespace aoc::net
