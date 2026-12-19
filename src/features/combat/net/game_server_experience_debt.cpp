#include "net/game_server/game_server.h"  // first: winsock order

#include "features/combat/data/experience_debt.h"
#include "protocol/emit/experience_replication_codec.h"

void GameServer::settle_experience_debt(ClientState& cs, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state) try {
    if (!state.dead || cs.experience_debt_death == state.died_at) return;
    ensure_stat_design();
    const auto& profile = effect_records().experience_debt_profile();
    if (!profile || !stat_design_) return;
    const auto* curve = stat_design_->curve(profile->corruption_multiplier_curve);
    if (!curve) return;
    auto use = effects().use_of(state, 1.0f, true);
    const auto corruption = use.caster_stat(profile->corruption_tier_stat);
    const auto multiplier = use.caster_stat(profile->debt_multiplier_stat);
    if (!corruption || !multiplier) return;
    bool combatant = false;
    if (const auto* tier = relationship_catalog().alignment("Combatant"))
        for (const auto& alignment : pawn_alignments(client_key))
            if (alignment.record_id == tier->id) combatant = true;
    const auto amount = aoc::combat::experience_debt_amount(
        {profile->base_ratio, profile->non_corrupt_threshold, profile->combatant_multiplier},
        aoc::combat::experience_debt_span(state.experience), *corruption,
        curve->evaluate(*corruption), *multiplier, combatant);
    // Mark only after the atomic backing write succeeds. Transport retries
    // and repeated death reconciliation must never award a second debt.
    if (!character_states_.add_experience_debt(state.identity.id, amount)) return;
    cs.experience_debt_death = state.died_at;
} catch (const std::exception& error) {
    // WorldState publishes only after the backing write. Leave the death
    // marker unset so normal death reconciliation can retry, while the
    // rest of death/respawn processing keeps running during a DB failure.
    spdlog::warn("[Combat] Experience debt for {} could not be settled; will retry: {}", state.identity.id, error.what());
}

bool GameServer::replicate_experience_debt(ClientState& cs, const sockaddr_in& addr,
        const std::string& client_key, const aoc::world::CharacterSnapshot& state) {
    if (cs.experience_debt_sent == state.experience_debt) return true;
    if (!cs.character_replication.ready()) return false;
    using Codec = aoc::protocol::emit::ExperienceReplicationCodec;
    const auto block = Codec::component({{1, Codec::kAdventuring, state.experience_debt}},
        allocate_player_block(client_key).base + 23, cs.experience_debt_key + 1, Codec::kDebtField);
    // XPTracker is a subobject of the PlayerController (exported on ch 3 in
    // game_server_world_entry.cpp:531-536; retail field 4 on ch 3 in
    // docs/abilities.md:9205 and test_experience_replication_codec.cpp:94-95).
    if (!send_reliable_blocks(cs, addr, client_key, kControllerChannel, block)) return false;
    ++cs.experience_debt_key;
    cs.experience_debt_sent = state.experience_debt;
    return true;
}
