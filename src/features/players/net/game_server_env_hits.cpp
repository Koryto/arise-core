// ============================================================================
//  features/players/net/game_server_env_hits.cpp -- GameServer's lava and kill floors
//
//  The members game_server.h declares for it (docs/env-hit-volumes.md). The volumes, their clocks and the capsule test are
//  features/players/data/env_hit_volumes.h; this file loads design/env-hit-volumes.json once, runs the clocks once per
//  combat pass and prices a fired volume's hit on each character it touches, the way `land_fall` deals a fall.
//  AOC_ENV_HIT_OFF=1 loads nothing.
// ============================================================================
#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "abilities/npc_damage.h"
#include "world/monster_definition.h"
#include "world/npc.h"

#include <chrono>
#include <cmath>

void GameServer::tick_env_hits(std::chrono::steady_clock::time_point now) {
    if (env_hit_off_ || !config_.native_mode) return;
    if (!env_hits_tried_) {
        env_hits_tried_ = true;
        const auto path = config_.design_directory / "env-hit-volumes.json";
        try {
            env_hits_.emplace(aoc::players::EnvHitVolumes::load(path));
            spdlog::info("[EnvHit] {}: {} hit volumes (lava, kill floors)", path.string(), env_hits_->volumes().size());
        } catch (const std::exception& error) {
            spdlog::warn("[EnvHit] {}: no lava burns and no kill floor kills", error.what());
        }
    }
    if (!env_hits_) return;
    const double dt = env_hits_ticked_at_ ? std::chrono::duration<double>(now - *env_hits_ticked_at_).count() : 0.0;
    env_hits_ticked_at_ = now;
    env_hits_->tick(dt, [&](const aoc::players::EnvHitVolume& volume) {
        // A character in the world, as the breath's (BreathRelay::for_each_breath), whose capsule the box overlaps:
        // retail's GetOverlappingActors(Box, PlayerPawn_C).
        for (auto& [key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || cs.char_id.empty()) continue;
            if (!cs.bot && !cs.world_bootstrap_complete) continue;
            if (!cs.position_current || !volume.touches(*cs.position_current, aoc::world::kPlayerCapsuleRadiusCm,
                                                         aoc::world::kDefaultCapsuleHalfHeightCm)) continue;
            land_env_hit(cs, key, volume);
        }
    });
}

void GameServer::land_env_hit(ClientState& client, const std::string& key, const aoc::players::EnvHitVolume& volume) {
    const auto before = character_states_.snapshot(key);
    if (!before || before->dead || client.player_death.shown_dead() || client.invulnerable) return;
    const auto& name = before->identity.name;
    const auto* hit = effect_records().hit_by_id(volume.hit);
    const auto* magnitude = hit && !hit->stat_mods.empty() ? effect_records().magnitude(hit->stat_mods.front()) : nullptr;
    const auto design = character_states_.stat_design();
    // DamageMod's `Damage` term (its `CalculateDamage()` one, design/stat-formulas.json), which each Env_ magnitude binds
    // to its share of the target's MaxHealth: Env_Lava 0.25, Env_Lava_Kill 1.0 (design/effect-records.json "magnitudes").
    uint64_t damage_id = 0;
    if (const auto* damage_mod = design ? design->formula_named("DamageMod") : nullptr)
        for (const auto& term : damage_mod->terms)
            if (term.value.find("CalculateDamage()") != std::string::npos) damage_id = term.id;
    std::string damage_term;
    if (magnitude && damage_id)
        for (const auto& [id, expression] : magnitude->bindings())
            if (id == damage_id) damage_term = expression;
    auto input = character_states_.sheet_input(before->identity.id);
    if (damage_term.empty() || !design || !input) {
        spdlog::warn("[EnvHit] {} stands in {} and nothing prices hit {:#x}", name, volume.name, volume.hit);
        return;
    }
    // INFERRED (docs/env-hit-volumes.md, "The amount"): the Damage term on the character's own sheet (GetTarget() is the
    // character), times the share its mitigation in the hit's school lets through, as a creature's blow is
    // (abilities/npc_damage.cpp). The four Env_ magnitudes bind GlobalMod to +1.0 where DamageMod's own is -1.0; read as
    // damage, which a hit volume named Env_Lava_Kill is.
    aoc::stats::StatSheet sheet(*design, std::move(*input));
    const double damage = sheet.evaluate(damage_term, "env hit");
    const double mitigation = sheet.value(aoc::abilities::has_tag(hit->tags, "Element.Physical") ? "PhysicalMitigation"
                                                                                                  : "MagicalMitigation");
    const double amount = damage * (std::isfinite(mitigation) && mitigation > 0 ? mitigation : 1.0);
    if (!std::isfinite(amount) || !(amount > 0)) return;
    const auto health_before = before->health.current;
    const auto shield_before = character_states_.temporary_health(before->identity.id);
    character_states_.damage(before->identity.id, static_cast<float>(amount), health_floor(key));
    const auto after = character_states_.snapshot(key);
    const auto absorbed = std::max(0.0f, shield_before - character_states_.temporary_health(before->identity.id));
    const auto lost = after ? health_before - after->health.current : 0.0f;
    spdlog::info("[EnvHit] {} in {}: {} {:.1f} ({:.0f} absorbed, {:.1f} off health, {:.0f} left)", name, volume.name,
                 hit->name, amount, absorbed, lost, after ? after->health.current : 0.0f);
    note_blow(name, absorbed, lost, volume.name, hit->name);
    replicate_character_state(client, client.addr, key);
    replicate_shields(client, client.addr, key);
    interrupt_gathering(client, client.addr, key, "burned");
    if (after && after->dead) spdlog::info("[Combat] {} dies in {} ({})", name, volume.name, hit->name);
}
