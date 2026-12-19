// ============================================================================
//  features/players/net/game_server_breath.cpp -- GameServer's underwater breath
//
//  The members game_server.h declares for it (docs/breath.md). What the rules are (features/players/data/breath.h), where
//  the head is (features/players/data/head_under_water.h) and what is decided from them (features/players/net/
//  breath_service.h) are not here; this file is the door to the connections and the effect engine (`BreathRelay`, the
//  service's sink) and the three calls that feed the service: a tick per combat pass, the newest trusted move of each
//  character, and a clear wherever something other than the character's own swimming puts it back to a full reserve.
//  AOC_BREATH_OFF=1 (config/dev_settings.h) makes `breath_service()` answer null, which turns every one of them into
//  nothing: no head is watched, nothing is sent and General_Drowning is never granted.
// ============================================================================
#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/players/data/breath_move_selector.h"
#include "features/players/data/oxygen_consumption.h"
#include "protocol/emit/world_attunements_codec.h"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>

void GameServer::BreathRelay::for_each_breath(
        const std::function<void(const std::string&, aoc::players::CharacterBreath&)>& visit) {
    // A character in the world: connected, seated, and past its world bootstrap (a bot has no bootstrap to wait for, as
    // TradeRelay::live). The record of one that has never swum is idle, and the service skips it without asking.
    for (auto& [client_key, cs] : server.clients_) {
        if (cs.phase < ClientState::CONNECTED || cs.char_id.empty()) continue;
        if (!cs.bot && !cs.world_bootstrap_complete) continue;
        visit(client_key, cs.breath);
    }
}

bool GameServer::BreathRelay::alive(const std::string& client_key) {
    const auto state = server.character_states_.snapshot(client_key);
    return state && !state->dead;
}

float GameServer::BreathRelay::oxygen_consumption_rate(const std::string& client_key) {
    // The character's own stat (docs/breath.md, "The consumption rate"): its sheet, where a water-breathing potion's
    // modifier lands like any other effect's, so no second store of the rate exists. Without a design or a sheet
    // there is nothing to ask and retail's own default stands.
    const auto design = server.character_states_.stat_design();
    const auto state = server.character_states_.snapshot(client_key);
    if (!design || !state) return aoc::players::OxygenConsumptionConstants::kDefaultRate;
    auto input = server.character_states_.sheet_input(state->identity.id);
    if (!input) return aoc::players::OxygenConsumptionConstants::kDefaultRate;
    return aoc::players::oxygen_consumption_rate(*design, std::move(*input));
}

void GameServer::BreathRelay::grant_effect(const std::string& client_key, uint64_t effect_id) {
    const auto held = server.effects().grant(client_key, server.character_actor(client_key), effect_id);
    const auto state = server.character_states_.snapshot(client_key);
    const auto* record = server.effect_records().find_by_id(effect_id);
    spdlog::info("[Breath] {} is out of air: {} {}", state ? state->identity.name : client_key,
                 record ? record->name : std::to_string(effect_id), held ? "runs" : "could not be granted");
}

void GameServer::BreathRelay::revoke_effect(const std::string& client_key, uint64_t effect_id) {
    const auto ended = server.effects().revoke(server.character_actor(client_key), effect_id);
    const auto state = server.character_states_.snapshot(client_key);
    const auto* record = server.effect_records().find_by_id(effect_id);
    spdlog::info("[Breath] {} breathes again: {} {}", state ? state->identity.name : client_key,
                 record ? record->name : std::to_string(effect_id), ended ? "ends" : "was not held");
}

void GameServer::BreathRelay::send_breath(const std::string& client_key, bool is_breathing, float current_seconds) {
    namespace emit = aoc::protocol::emit;
    auto* cs = server.clients_.find(client_key);
    if (!cs || cs->bot) return;   // a bot has no client to tell
    // PlayerInfo, stably named at bootstrap: the player block's base + 21 (EmberspringService::player_info_guid), the
    // way TradeRelay::set_trade_flag sends the trade flag.
    const auto block = emit::WorldAttunementsCodec::player_info_block(
        server.allocate_player_block(client_key).base + 21,
        emit::WorldAttunementsCodec::breathing(is_breathing, current_seconds));
    if (!server.send_pawn_blocks(*cs, cs->addr, client_key, block))
        spdlog::warn("[Breath] The breath of {} ({}, {:.2f} s) could not be sent", client_key,
                     is_breathing ? "breathing" : "not breathing", current_seconds);
}

aoc::players::BreathService* GameServer::breath_service() {
    // Only a server that serves players: the replay's own clients are never characters that swim.
    if (breath_off_ || !config_.native_mode) return nullptr;
    if (!breath_ && !breath_tried_) {
        breath_tried_ = true;
        if (const auto* water = water_volumes())
            breath_.emplace(*water, breath_relay_);
        else
            spdlog::warn("[Breath] design/water-volumes.json is not loaded: no head is watched for water, nobody drowns");
    }
    return breath_ ? &*breath_ : nullptr;
}

void GameServer::tick_breath(std::chrono::steady_clock::time_point now) {
    auto* breath = breath_service();
    if (!breath) return;
    const float dt = breath_ticked_at_ ? std::chrono::duration<float>(now - *breath_ticked_at_).count() : 0.0f;
    breath_ticked_at_ = now;
    breath->tick(dt);
}

void GameServer::observe_breath(ClientState& cs, const std::string& client_key,
                                const std::vector<aoc::wire::PackedCharacterMove>& ridden_moves,
                                const std::vector<aoc::wire::PackedCharacterMove>& elevator_rides,
                                const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held,
                                bool in_order, bool judged) {
    auto* breath = breath_service();
    if (!breath) return;
    if (!in_order) return;   // a reordered or repeated packet: its moves are older than the newest observed
    // Retail's CanBreathe (protocol-ref): a mount with bAllowsUnderwaterBreathing (+0x1118) lets its rider breathe under
    // water, and a wagon or surface boat helm/station never swims; any other ridden mount drains the rider's air from
    // the mount's own moves (#1010, #1930).
    if (caravans_.drives_a_wagon(client_key) || cs.at_a_boat_helm() || cs.manning.has_value() ||
        (cs.active_mount && cs.active_mount->ridden && cs.active_mount->allows_underwater_breathing)) {
        breath->clear(cs.breath, client_key);
        return;
    }
    // As feed_fall: not while a teleport is under way or answering the character's moves, not a move the movement judge
    // corrected, and only the move the server believes (`trusted` on foot, or the newest based ship-net / deck / lift
    // move in `elevator_rides`, #1930), never one that still reports the place left behind.
    const bool placed = teleport_held || cs.teleport.has_value() || !teleport.corrections.empty();
    if (cs.active_mount && cs.active_mount->ridden) {
        if (placed || ridden_moves.empty() || !aoc::net::valid_character_position(ridden_moves.back().location)) return;
        breath->observe(cs.breath, ridden_moves.back().movement_mode, ridden_moves.back().location);
        return;
    }
    const auto* observed = aoc::players::BreathMoveSelector::select_foot_move(
        placed, judged, teleport.trusted, elevator_rides);
    if (!observed || !aoc::net::valid_character_position(observed->location)) return;
    breath->observe(cs.breath, observed->movement_mode, observed->location);
}

void GameServer::clear_breath(ClientState& cs, const std::string& client_key) {
    if (auto* breath = breath_service()) breath->clear(cs.breath, client_key);
}

void GameServer::forget_breath_head(ClientState& cs) {
    if (auto* breath = breath_service()) breath->forget_head(cs.breath);
}
