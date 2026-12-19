#include "net/game_server/game_server.h" // first: winsock order
#include "features/combat/net/effect_application.h"
#include "world/stealth_perception.h"

#include <algorithm>

std::optional<aoc::net::PreparedHitPayload> GameServer::prepare_noncombatant_immunity(
    ClientState& cs, const std::string& client_key, const ClientState::PendingHit& hit,
    const aoc::world::ReactionEvent& event) {
    const auto* ability = ability_catalog().find(hit.ability_id);
    const auto* fired = effect_records().hit_by_id(hit_record_of(hit));
    // CL439850 full SDK CacheDB row, recovered by restore_tank_cc_shape.py.
    // One Health and one Status_Tripped application; every other stage empty.
    if (!ability || ability->name != "Tank_TremoringStrike" || ability->class_name != "Tank"
        || !fired || fired->id != 0x5429e5b8d33d00a6ULL
        || !fired->native_nc_only_application.value_or(false)
        || hit.depth || hit.projectile || hit.source_projectile || hit.extra_hit || hit.on_self || hit.helped
        || hit.resurrection || hit.reaim || hit.moves_nothing || !fired->requirement.empty()
        || !fired->input_terms.empty() || !fired->removal_filter.empty() || !fired->removes.empty()
        || !fired->recursive.empty() || !fired->projectiles.empty() || !fired->modifies.empty()
        || !fired->self_effects.empty() || !fired->progress_modifiers.empty() || !fired->modify_cooldowns.empty()
        || fired->resurrect_id || !fired->resurrect.empty() || fired->effects.size() != 1
        || fired->stat_mods.size() != 1 || !event.hit_flags
        || (*event.hit_flags & (aoc::protocol::emit::kHitMiss | aoc::protocol::emit::kHitRedirect)))
        return std::nullopt;
    const auto& applied = fired->effects.front();
    const auto* incoming = effect_records().find_by_id(applied.effect_id);
    const auto* magnitude = effect_records().magnitude(fired->stat_mods.front());
    if (!incoming || incoming->id != 0x633f21035678ULL || incoming->name != applied.effect
        || !incoming->application_roll || !incoming->application_roll->immune.empty()
        || !applied.requirement.empty() || !applied.stacks.empty()
        || !magnitude || magnitude->stat != "Health" || !magnitude->damages()) return std::nullopt;
    const auto* cc = crowd_control_records().find(incoming->crowd_control_id);
    if (!cc || cc->ignore_noncombatant_immunity != false) return std::nullopt;
    const auto instigator_actor = character_actor(client_key);
    if (!instigator_actor || (hit.source_actor && hit.source_actor != instigator_actor)) return std::nullopt;
    const auto current_source = character_states_.snapshot(client_key);
    if (!current_source || current_source->identity.class_name != "Tank") return std::nullopt;

    const auto actual = native_player_application_state(instigator_actor, hit.target);
    if (!actual || actual->target_base_character != true || actual->instigator_base_character != true
        || hit.target == instigator_actor || actual->alignment_noncombatant_immunity != true
        || actual->target_combatant != false || actual->target_corrupted != false)
        return std::nullopt; // no count/requirement evaluation or RNG before this fallback
    auto use = effects().use_of(*current_source, hit.charge, false);
    use.owner_key = client_key;
    use.pvp_force = hit.pvp_force;
    use.caster_at = cs.position_current;
    if (const auto key = caster_of(character_effects_.character_of(hit.target).value_or(std::string{})))
        if (const auto* target = clients_.find(*key)) {
            use.target_at = target->position_current;
            use.target_facing_deg = target->facing_deg;
        }
    const auto now = aoc::world::EffectClock::now();
    const auto flags = [&](const aoc::abilities::EffectRecord& record, uint64_t actor,
            const aoc::world::EffectUse& in_use, const aoc::world::ReactionEvent& in_event,
            const std::vector<std::pair<uint64_t, double>>& terms, aoc::net::PreparedEffectPhase phase) {
        if (record.id != incoming->id || actor != hit.target) return std::optional<uint8_t>{};
        // The definite NC branch returns Immune2 before any resistance
        // expression/draw. Boss and SuperArmour remain UNKNOWN, not false.
        return aoc::net::price_effect_application(effects(), effect_records(), crowd_control_records(),
            record, actor, in_use, in_event, terms, phase, now, *actual, {});
    };
    auto payload = effects().prepare_hit_payload(*fired, hit.target, now, use, event, flags);
    if (!payload || !payload->removals.empty() || !payload->hit_terms.empty()
        || payload->applications.size() != 1 || payload->applications.front().effect_id != incoming->id
        || payload->applications.front().stacks != 1 || payload->applications.front().flags != 2)
        return std::nullopt;
    return payload;
}

// The two seated players' actual native application state for a crowd-control application (protocol-ref's inputs): both
// pawns are characters, the target's resolved alignment of the pair (GetCharacterRelationshipInfo through the relationship
// catalog, with the same live tier, guild and party alignments the pair permissions read) and whether the target carries
// Combatant or Corrupted. None when either actor is not a seated, non-bot player; Boss and SuperArmour stay unknown.
std::optional<aoc::net::EffectApplicationState> GameServer::native_player_application_state(
    uint64_t instigator_actor, uint64_t target_actor) {
    namespace world = aoc::world;
    struct SeatedPlayer {
        std::string key;
        const ClientState* controller = nullptr;
        world::CharacterSnapshot snapshot;
    };
    const auto seated = [&](uint64_t actor) -> std::optional<SeatedPlayer> {
        const auto character = character_effects_.character_of(actor);
        const auto key = character ? caster_of(*character) : std::nullopt;
        const auto* client = key ? clients_.find(*key) : nullptr;
        const auto snapshot = key ? character_states_.snapshot(*key) : std::nullopt;
        if (!character || !key || !client || client->bot || !snapshot
            || character_actor(*key) != actor || snapshot->identity.id != *character
            || client->char_id != *character) return std::nullopt;
        return SeatedPlayer{*key, client, *snapshot};
    };
    const auto instigator = seated(instigator_actor);
    const auto target = seated(target_actor);
    if (!instigator || !target) return std::nullopt;

    aoc::net::EffectApplicationState application;
    application.instigator_actor = instigator_actor;
    // Actual supported pawn emitters use PlayerPawn_C, whose SDK ancestry
    // is PlayerCharacter -> BaseCharacter. A borrowed owner is not accepted.
    application.target_base_character = true;
    application.instigator_base_character = true;
    application.target_dead = target->snapshot.dead;
    application.standing_effects = world::standing_effects(target->snapshot);
    // No actual runtime AActor::Tags or ActiveAbilities.DefenseState model
    // exists yet. Keep Boss/SuperArmour unknown. Do not use elite rank,
    // HeldDrains, montage census absence, active wire items or account role.

    const auto& catalog = relationship_catalog();
    const auto context = catalog.context_named("PlayerAlignmentContext_Default");
    if (catalog.empty() || !context || !catalog.context(context)) return application;
    const auto side_for = [&](const SeatedPlayer& player) -> std::optional<world::RelationshipSide> {
        auto side = player_side_now(*player.controller);
        side.alignments.clear();
        side.instances.emplace();
        const auto add = [&](const aoc::protocol::emit::Alignment& alignment) {
            if (!side.carries(alignment.record_id)) side.alignments.push_back(alignment.record_id);
            auto& instances = (*side.instances)[alignment.record_id];
            const auto append = [&](const auto& instance) {
                if (std::find(instances.begin(), instances.end(), instance) == instances.end())
                    instances.push_back(instance);
            };
            if (alignment.instances.empty()) append(world::RelationshipSide::InstanceGuid{});
            else for (const auto& instance : alignment.instances) append(instance);
        };
        // Same live tier/guild and actual party GUID inputs used by the
        // actor-aware permission resolver, BEFORE its force/protection masks.
        const auto alignments = guild_service_
            ? guild_service_->alignments(player.key, player.snapshot.identity.id)
            : pawn_alignments(player.key);
        if (alignments.empty()) return std::nullopt;
        for (const auto& alignment : alignments) add(alignment);
        if (const auto party = party_service_.view_of(player.snapshot.identity.id)) {
            // "Raid" for a raid member, as in the pair permissions (design/character-relationships.json:270; INFERRED).
            const auto* record = catalog.alignment(party->type == aoc::protocol::emit::PartyRpcCodec::kGroupTypeRaid ? "Raid" : "Party");
            if (!record) return std::nullopt;
            add({record->id, {party->guid}});
        }
        side.context = context;
        // A missing carried record is an unread pair, not proof that no
        // alignment wins. Native/default-absent and unknown stay distinct.
        for (const auto alignment : side.alignments)
            if (!catalog.alignment(alignment)) return std::nullopt;
        return side;
    };
    const auto source_side = side_for(*instigator), target_side = side_for(*target);
    if (!source_side || !target_side) return application;
    const auto resolved = catalog.resolve(*source_side, *target_side);
    if (!resolved.target_alignment) application.alignment_noncombatant_immunity = false;
    else if (const auto* matched = catalog.alignment(resolved.target_alignment))
        application.alignment_noncombatant_immunity = matched->grant_noncombatant_crowd_control_immunity;
    if (const auto* combatant = catalog.alignment("Combatant"))
        application.target_combatant = target_side->carries(combatant->id);
    if (const auto* corrupted = catalog.alignment("Corrupted"))
        application.target_corrupted = target_side->carries(corrupted->id);
    return application;
}

// IEffectSink: retail's NonCombatant crowd-control immunity for a player's crowd control on another player
// (`aoc::net::definite_noncombatant_cc_immunity`, the alignment branch of protocol-ref; docs/pvp-flag.md, "Crowd control on
// a NonCombatant"). A creature's, a pet's or a zone's owner key is no connected client and is never asked here.
bool GameServer::EffectRelay::noncombatant_cc_immune(const std::string& owner_key, uint64_t actor) {
    if (!server.clients_.find(owner_key)) return false;
    const auto instigator = server.character_actor(owner_key);
    if (!instigator || instigator == actor || !server.character_effects_.character_of(actor)) return false;
    const auto state = server.native_player_application_state(instigator, actor);
    return state && aoc::net::definite_noncombatant_cc_immunity(*state);
}
