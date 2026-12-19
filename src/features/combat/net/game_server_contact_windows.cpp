#include "net/game_server/game_server.h"

void GameServer::start_contact_windows(ClientState& cs, const std::string& client_key,
    const aoc::abilities::AbilityDefinition& definition, int32_t animation, int32_t instance) {
    if (definition.name != "Tank_Charge" && definition.name != "Tank_Slam") return;
    const auto* timing = timing_catalog().find(definition.name);
    if (!timing) return;
    const auto step = timing->for_step(animation);
    const auto rate = montage_speed(client_key, &definition, animation);
    std::vector<aoc::net::ActiveHitWindow> windows;
    for (const auto& window : step.windows) {
        if (window.multiple_hits || key_excludes_enemy(definition.id, window.key)) continue;
        windows.push_back({window.key, window.targeting_key, window.at,
                          step.wall_from(0, window.at, rate),
                          step.wall_from(0, window.at + window.duration, rate)});
    }
    contact_windows_.start(client_key, definition.id, instance, animation, windows, cs.ability_start);
}

void GameServer::drain_contact_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!contact_windows_.holds(client_key)) return;
    // The native hold cap ends Charge's contact states before sampling
    // another authoritative movement update (docs/tank-fixes.md).
    if (cancel_capped_hold(cs, addr, client_key)) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state || state->dead || !cs.position_current) {
        contact_windows_.cancel(client_key);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    for (const auto& sample : contact_windows_.sample(client_key, now)) {
        ClientState::PendingSweep sweep;
        sweep.due = now;
        sweep.ability_id = sample.ability;
        sweep.instance = sample.instance;
        sweep.animation = sample.animation;
        sweep.hit_key = sample.key;
        sweep.montage = sample.montage;
        sweep.planned = sample.elapsed;
        sweep.window_token = sample.token;
        sweep.follows_caster = true;
        sweep.may_lend = false;
        if (const auto* own = ability_hits().find(sample.ability)) {
            if (const auto targeting = own->targeting.find(sample.targeting); targeting != own->targeting.end())
                sweep.volume = targeting->second;
            if (const auto targeting = own->targeting_ids.find(sample.targeting); targeting != own->targeting_ids.end())
                sweep.volume_id = targeting->second;
        }
        land_sweep(cs, addr, client_key, state, sweep);
    }
}

void GameServer::end_contact_windows(const std::string& client_key, uint64_t ability, int32_t instance) {
    contact_windows_.cancel(client_key, ability, instance);
}
