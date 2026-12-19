#include "net/game_server/game_server.h"

#include "abilities/basic_attack_wait.h"

#include <chrono>
#include <cmath>

void GameServer::capture_pvp_attack_intent(ClientState& cs, uint64_t ability_id) {
    cs.pvp_attack_intent = {};
    const auto& harm = cs.harm_target();
    if (!config_.native_mode || is_relay_mode() || cs.char_id.empty() || !harm.is_valid()) return;
    const auto* ability = ability_catalog().find(ability_id);
    if (!ability || (targeting_catalog().aim_mode(ability_id) != "unit"
            && !aoc::abilities::is_basic_attack(ability->name))) return;
    const auto selected = remote_players_.character_at(harm.ObjectId);
    if (!selected || selected->empty() || *selected == cs.char_id) return;
    cs.pvp_attack_intent = aoc::pvp::PvpAttackIntent{cs.char_id, *selected};
}

void GameServer::note_personal_pvp_harm(const ClientState::PendingHit& hit,
                                       const std::string& victim_character) {
    if (!hit.pvp_attack_intent) return;
    const auto& intent = *hit.pvp_attack_intent;
    if (!config_.native_mode || is_relay_mode() || intent.attacker.empty()
        || intent.target != victim_character || intent.attacker == victim_character) return;
    const auto attacker_key = caster_of(intent.attacker);
    const auto victim_key = caster_of(victim_character);
    if (!attacker_key || !victim_key || *attacker_key == *victim_key) return;
    const auto* attacker = clients_.find(*attacker_key);
    const auto* victim = clients_.find(*victim_key);
    if (!attacker || !victim || attacker->char_id != intent.attacker || victim->char_id != victim_character) return;
    const auto dead = [&](const std::string& key) {
        return character_states_.read(key, [](const auto& character) { return character.dead(); }).value_or(true);
    };
    if (dead(*attacker_key) || dead(*victim_key)) return;
    const auto attacker_group = party_service_.view_of(intent.attacker);
    const auto victim_group = party_service_.view_of(victim_character);
    if (attacker_group && victim_group && attacker_group->guid == victim_group->guid) {
        pvp_hostility_.clear_pair(intent.attacker, victim_character);
        return;
    }
    // Server policy: personal aggression lasts the existing Combatant removal
    // window. Read its runtime design value; the six-second regen clock is
    // separate. This does not change either player's native alignment tier.
    const auto* combatant = relationship_catalog().alignment("Combatant");
    if (!combatant || !combatant->removal_timer || !std::isfinite(*combatant->removal_timer)
        || !(*combatant->removal_timer > 0)) return;
    const auto now = std::chrono::steady_clock::now();
    const auto remaining = std::chrono::steady_clock::time_point::max() - now;
    if (*combatant->removal_timer >= std::chrono::duration<double>(remaining).count()) return;
    const auto window = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::duration<double>(*combatant->removal_timer));
    pvp_hostility_.record_targeted_attack(victim_character, intent.attacker, now, window);
}
