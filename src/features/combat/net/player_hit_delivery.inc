// Player stat commits and viewer confirmations for reviewed finite native
// hits. Source/recipient admission and every price are already frozen. Each
// caller proves its nonstat/SpawnFire/Recursive stages empty before entry.
#include "player_hit_death.inc"

struct PlayerHitReceipt {
    uint64_t actor = 0;
    size_t original_index = 0;
    std::array<double, 3> at{};
};
std::vector<PlayerHitReceipt> player_receipts;
player_receipts.reserve(original_events.size() * 2);
struct GuardHitReceipt {
    uint64_t actor = 0;
    uint64_t hit_record = 0;
    uint64_t reaction_record = 0;
    uint64_t instance = 0;
    std::array<double, 3> at{};
};
std::vector<GuardHitReceipt> guard_receipts;
const auto guard_wire_records = guard_records();
const auto* guard_self_record = effect_records().hit_by_id(guard_wire_records.self_hit);

// One identity for this actual FHitInst, allocated before any price/commit.
// A preparation refusal can consume an id, but never health or a new roll.
const uint64_t wire_instance = emit::HitConfirmationCodec::instance_id(
    static_cast<uint32_t>(++hit_instance_counter_));
const auto wire_records = player_wire_records;
const auto* wire_health = effect_records().magnitude(record->stat_mods.front());
const uint64_t wire_health_id = wire_health ? wire_health->id : 0;
const bool wire_pvp_force = source.use.pvp_force.value_or(cs.pvp_force_flag);

// Relay.freeze must include this check before any preparation/RNG. The exact
// damage record is the original authored Health magnitude, including a share;
// a stat's GUID is never substituted for a magnitude's GUID on the wire.
const bool delivery_supported = wire_health_id && wire_records.hit == record->id
    && wire_records.source_type == source.event.source_type
    && wire_records.source == source.event.source_record && !wire_records.moves_nothing
    && guard_wire_records.complete() && guard_self_record
    && guard_self_record->native_nonstat_stages_empty.value_or(false)
    && guard_self_record->stat_mods.empty();

const auto commit_player = [&](const net::PreparedHitTarget& prepared,
                               const ClientState::PendingHit* source_hit = nullptr)
        -> net::CommittedHitTarget {
    net::CommittedHitTarget committed;
    const auto& row = prepared.requested;
    const auto& frozen = recipients.at(row.actor);
    auto* victim = clients_.find(frozen.key);
    auto current = character_states_.snapshot(frozen.key);
    // The relay has just admitted this exact live session and component.
    // No asynchronous work or second admission runs between those calls.
    if (!victim || !current || victim->ticket_serial != frozen.ticket_serial)
        throw std::logic_error("admitted Sword recipient disappeared before commit");

    const auto death_scope = death_batch->admit(frozen.state.identity.id, source.instigator_actor);
    player_receipts.push_back({row.actor, prepared.original_index, frozen.at});
    if (row.flags & emit::kHitMiss) {
        // Native Miss skips stats/incoming/nonstat application. Its empty
        // per-target Spawn/Fire phase still completes, and it stays raw/wire.
        // A dodge's Evasion ends on the miss it bought (General_Stamina_Dodge_Evasion_Fragility).
        effects().owner_evaded(row.actor);
        return committed;
    }

    // This is a defensive invariant on an already verified empty payload,
    // not a fall back after an earlier row has changed the world.
    if (prepared.payload && (!prepared.payload->applications.empty()
            || !prepared.payload->removals.empty() || !prepared.payload->hit_terms.empty()))
        throw std::logic_error("nonempty payload passed the finite Sword gate");

    bool would_kill = false;
    bool duel_blow = false;
    float absorbed = 0;
    float taken = 0;
    float requested_health = 0;
    committed.effective_stat_mods.reserve(row.stat_mods.size());
    // Preserve the prepared StatMods order. Guard appended Stamina after
    // Health during native pricing. It has already been float-scaled; do
    // not run Guard, mitigation, redirect selection or a random roll here.
    for (const auto& [stat, requested] : row.stat_mods) {
        if (!character_states_.native_death_lease_current(death_scope)) return committed;
        victim = clients_.find(frozen.key);
        if (!victim || victim->ticket_serial != frozen.ticket_serial) return committed;
        if (!std::isfinite(requested) || requested > 0
            || (stat != world::kHealthStat && stat != world::kStaminaStat))
            throw std::logic_error("unsupported stat passed the finite Sword price gate");
        if (stat == world::kHealthStat) {
            current = character_states_.snapshot(frozen.key);
            if (!current) throw std::logic_error("Sword Health recipient is unavailable");
            const float health_before = current->health.current;
            const float shield_before = character_states_.temporary_health(current->identity.id);
            const bool hit_is_duel = duel_health_floor(frozen.key, client_key) > 0.0f;
            duel_blow = duel_blow || hit_is_duel;
            if (!death_batch->damage(death_scope, -requested, health_floor(frozen.key, client_key)))
                throw std::logic_error("native Sword Health session changed before commit");
            if (!character_states_.native_death_lease_current(death_scope)) return committed;
            const auto after = character_states_.snapshot(frozen.key);
            if (!after) throw std::logic_error("Sword Health result is unavailable");
            const float lost = health_before - after->health.current;
            const float shield_lost = std::max(0.0f,
                shield_before - character_states_.temporary_health(current->identity.id));
            committed.effective_stat_mods.emplace_back(stat, -lost);
            requested_health += requested;
            absorbed += shield_lost;
            taken += lost;
            if (source_hit && (lost > 0 || shield_lost > 0))
                note_personal_pvp_harm(*source_hit, frozen.state.identity.id);
            // A duel opponent's blow stops at the 10% duel floor and is never fatal (docs/duels.md),
            // so it never marks Lethal or triggers Defiant Light.
            would_kill = would_kill || (!hit_is_duel && abilities::blow_would_kill(-requested, shield_lost, health_before));
        } else {
            // Each repeated protector row reads its IMMEDIATE pool. Using
            // frozen.state here would subtract an earlier row a second time
            // in pay_guard_stamina's exhaustion check. The prepared Guard
            // flag/request remains valid even if that earlier row ended it.
            current = character_states_.snapshot(frozen.key);
            if (!current) throw std::logic_error("Sword Stamina recipient is unavailable");
            const float paid = requested < 0
                ? pay_guard_stamina(*victim, frozen.key, *current, -requested, 1.0f, &death_scope) : 0.0f;
            committed.effective_stat_mods.emplace_back(stat, -paid);
        }
    }
    if (would_kill) committed.flags |= emit::kHitLethal;

    if (!character_states_.native_death_lease_current(death_scope)) return committed;
    victim = clients_.find(frozen.key);
    if (!victim || victim->ticket_serial != frozen.ticket_serial) return committed;
    // land_on_player marks every other blow on a player; this one returns before it (land_reflect_cohort,
    // try_land_player_hit_group). The blow as priced, before a shield took it, like land_on_player's amount.
    mark_pvp_combat(*victim, frozen.key, source.instigator_actor, -requested_health);
    // And the act `land_on_player` flags a striker for (docs/pvp-flag.md), a killing blow too: nobody else does here.
    // A protector's share flags no one, as `process_damage_redirects` does not: the act was on whom they protect.
    if (requested_health < 0 && !(row.flags & emit::kHitRedirect)) {
        note_player_harm(source.instigator_actor, frozen.key);
        if (const auto attacker_char = source.instigator_actor
                ? character_effects_.character_of(source.instigator_actor) : std::nullopt) {
            if (const auto attacker_key = caster_of(*attacker_char)) {
                if (taken > 0.0f) record_pvp_damage_for_assist(*attacker_key, frozen.key, static_cast<double>(taken));
                protect_struck_player_by_player(frozen.key, *attacker_key, wire_records.hit,
                                                std::chrono::steady_clock::now());
            }
        }
    }

    // End the duel synchronously if the opponent's blow brought this duelist down to the 10% floor,
    // after harm flagging / guard checks and before OwnerIsHit reactions or any later tick's HoT.
    const bool duel_ended = duel_blow && duels_.settle_health(frozen.key);

    // Incoming callbacks see exactly this applied target and its measured
    // values, before any effect applications. They never receive the full
    // outgoing cohort, its old original row or its protector's price event.
    auto incoming = original_events.at(prepared.original_index);
    incoming.native_header = source.event.native_header;
    incoming.stat_mods = row.stat_mods;
    incoming.effective_stat_mods = committed.effective_stat_mods;
    incoming.hit_flags = static_cast<uint8_t>(row.flags | committed.flags);
    incoming.hit_primary = row.actor == source.hit_primary_actor;
    incoming.num_targets = 1;
    incoming.native_source_actor = 0;
    const auto applied_view = effect_world_.view(row.actor);
    incoming.target_views = {applied_view};
    auto applied = std::make_shared<combat::NativeHitEvent>();
    applied->instigator_actor = source.instigator_actor;
    applied->source_actor = source.source_actor;
    applied->targets.push_back({row.actor, true, *incoming.hit_flags, incoming.stat_mods,
        incoming.effective_stat_mods, applied_view});
    incoming.native_hit = std::move(applied);

    if (!duel_ended) {
        const auto branch = reflect_hit_branch(*victim, victim->addr, frozen.key, incoming,
            source.instigator_actor);
        if (!character_states_.native_death_lease_current(death_scope)) return committed;
        victim = clients_.find(frozen.key);
        if (!victim || victim->ticket_serial != frozen.ticket_serial) return committed;
        effects().with_additional_applied_hit_observer(
            [&](const net::EffectEngine::AppliedReactionHit& observed) {
                // An actual successful bare hit, with this exact causal slice.
                // A nested Reflect/other incoming hook has a different raw row
                // even if a protector happens to be the original source actor.
                if (observed.hit_record != guard_wire_records.self_hit
                    || observed.reaction_record != guard_wire_records.reaction
                    || observed.instigator_actor != row.actor || observed.source_actor != row.actor
                    || observed.target_actor != row.actor
                    || observed.causal_hit.get() != incoming.native_hit.get()) return;
                if (!character_states_.native_death_lease_current(death_scope)) return;
                const auto* guarding = clients_.find(frozen.key);
                if (!guarding || guarding->ticket_serial != frozen.ticket_serial
                    || character_effects_.character_of(row.actor) != std::optional(frozen.state.identity.id)) return;
                if (!guarding->position_current)
                    throw std::logic_error("observed Guard self-hit has no actual player position");
                guard_receipts.push_back({row.actor, observed.hit_record, observed.reaction_record,
                    emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)),
                    *guarding->position_current});
            }, [&] {
                effects().owner_is_hit(frozen.key, row.actor, incoming, source.instigator_actor);
            });
        // Incoming hooks may synchronously remove/replace the player's session.
        // Never reuse the old ClientState pointer for the new seat or connection.
        if (!character_states_.native_death_lease_current(death_scope)) return committed;
        victim = clients_.find(frozen.key);
        if (!victim || victim->ticket_serial != frozen.ticket_serial
            || character_effects_.character_of(row.actor) != std::optional(frozen.state.identity.id)) return committed;
        if (branch) end_held_effect_windows(*victim, frozen.key, branch);
        if (!character_states_.native_death_lease_current(death_scope)) return committed;
        victim = clients_.find(frozen.key);
        if (!victim || victim->ticket_serial != frozen.ticket_serial) return committed;
    }

    // Nonstat payload and per-target Spawn/Fire are known empty for these
    // exact records. Do not call land_effects/recurse_landing: they would
    // reprepare, or run a full-hit phase before later rows commit.
    note_blow(frozen.state.identity.name, absorbed, taken, source_state.identity.name, record->name);
    spdlog::info("[Combat] {} catches {} for {:.3f} ({:.3f} absorbed, {:.3f} off health)",
        record->name, frozen.state.identity.name, -requested_health, absorbed, taken);
    replicate_character_state(*victim, victim->addr, frozen.key);
    replicate_shields(*victim, victim->addr, frozen.key);
    interrupt_gathering_on_blow(*victim, victim->addr, frozen.key, "was hit");
    return committed;
};

const auto finish_wire = [&](const combat::NativeHitEvent& full) {
    if (full.targets.empty()) return;
    if (full.targets.size() != player_receipts.size()
        || full.targets.size() > emit::HitConfirmationCodec::kMaxTargets)
        throw std::logic_error("Sword wire receipts do not match the applied native array");

    net::HitConfirmationCohort cohort(wire_instance);
    std::map<std::string, uint32_t> viewer_fields;
    std::map<std::string, std::vector<emit::HitInstance>> viewer_batches;
    const auto& watcher_rule = creature_ai().guards;
    const double radius = std::max(0.0, watcher_rule.third_party_radius_cm);
    const auto participant_viewer = [&](const std::string& viewer_key) {
        return viewer_key == client_key
            || std::any_of(player_receipts.begin(), player_receipts.end(), [&](const auto& receipt) {
                return recipients.at(receipt.actor).key == viewer_key;
            });
    };
    for (auto& [viewer_key, viewer] : clients_) {
        if (viewer.bot || viewer.phase < ClientState::CONNECTED || !ability_component_guid(viewer_key)) continue;
        const bool participant = participant_viewer(viewer_key);
        if (!participant && (!watcher_rule.third_party_hits || !viewer.position_current)) continue;
        // Each viewer resolves its OWN opened actor aliases, including own
        // pawn references. Canonical effect actors never go straight to wire.
        const auto instigator = combat_actor_reference(viewer_key, full.instigator_actor);
        const auto origin = combat_actor_reference(viewer_key, full.source_actor);
        if (!instigator || !origin) continue;
        for (size_t index = 0; index < full.targets.size(); ++index) {
            const auto& row = full.targets[index];
            const auto& receipt = player_receipts[index];
            if (!row.valid || row.actor != receipt.actor) continue;
            if (!participant) {
                const auto& viewer_at = *viewer.position_current;
                const double dx = viewer_at[0] - receipt.at[0];
                const double dy = viewer_at[1] - receipt.at[1];
                const double dz = viewer_at[2] - receipt.at[2];
                if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
            }
            const auto target = combat_actor_reference(viewer_key, row.actor);
            if (!target) continue;
            emit::HitInstance instance;
            instance.instance = wire_instance;
            instance.hit_record = wire_records.hit;
            instance.source_type = wire_records.source_type;
            instance.source_record = wire_records.source;
            instance.pvp_force = wire_pvp_force;
            instance.instigator = *instigator;
            instance.source = *origin;
            instance.unnamed_first = wire_records.predicted;
            instance.unnamed_second = wire_records.predicted_simulated;
            instance.target.component = *target;
            instance.target.x_cm = receipt.at[0];
            instance.target.y_cm = receipt.at[1];
            instance.target.z_cm = receipt.at[2];
            instance.target.flags = row.flags;
            if (!(row.flags & emit::kHitMiss)) {
                const auto requested = std::find_if(row.stat_mods.begin(), row.stat_mods.end(),
                    [](const auto& mod) { return mod.first == world::kHealthStat; });
                const auto effective = std::find_if(row.effective_stat_mods.begin(), row.effective_stat_mods.end(),
                    [](const auto& mod) { return mod.first == world::kHealthStat; });
                if (requested == row.stat_mods.end() || effective == row.effective_stat_mods.end())
                    throw std::logic_error("applied Sword Health value has no wire measure");
                instance.target.stat_mods.push_back({wire_health_id, requested->second, effective->second});
            }
            // Preserve the existing captured Guard hit-mod policy. Native
            // Guard's Stamina stays in raw/event/store: no capture proves a
            // serialized Stamina magnitude GUID for this damage confirmation.
            if (row.flags & emit::kHitActiveBlock) {
                if (const auto block = guard_records().hit_mod)
                    instance.target.hit_mods.push_back({block, *target});
            }
            if (row.flags & emit::kHitRedirect) cohort.append_redirect(viewer_key, std::move(instance));
            else cohort.add_original(viewer_key, std::move(instance));
            viewer_fields.emplace(viewer_key, participant ? emit::HitConfirmationCodec::kFieldIndex
                : static_cast<uint32_t>(watcher_rule.third_party_field));
        }
    }
    for (auto& delivery : cohort.take())
        viewer_batches[delivery.viewer].push_back(std::move(delivery.hit));
    // The same RPC parameter may contain additional, independently created
    // FHitInsts. A real Guard self-hit follows the main cohort as in capture;
    // it is never another target appended to the Sword's raw target array.
    for (const auto& observed : guard_receipts) {
        for (auto& [viewer_key, viewer] : clients_) {
            if (viewer.bot || viewer.phase < ClientState::CONNECTED || !ability_component_guid(viewer_key)) continue;
            const bool participant = participant_viewer(viewer_key);
            if (!participant) {
                if (!watcher_rule.third_party_hits || !viewer.position_current) continue;
                const auto& at = *viewer.position_current;
                const double dx = at[0] - observed.at[0], dy = at[1] - observed.at[1], dz = at[2] - observed.at[2];
                if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
            }
            const auto actor = combat_actor_reference(viewer_key, observed.actor);
            if (!actor) continue;
            emit::HitInstance self;
            self.instance = observed.instance;
            self.hit_record = observed.hit_record;
            self.source_type = world::EffectContext::kReactionRecordType;
            self.source_record = observed.reaction_record;
            self.instigator = self.source = self.target.component = *actor;
            self.target.x_cm = observed.at[0];
            self.target.y_cm = observed.at[1];
            self.target.z_cm = observed.at[2];
            self.unnamed_first = self.unnamed_second = false;
            viewer_batches[viewer_key].push_back(std::move(self));
            viewer_fields.emplace(viewer_key, participant ? emit::HitConfirmationCodec::kFieldIndex
                : static_cast<uint32_t>(watcher_rule.third_party_field));
        }
    }
    for (auto& [viewer_key, batch] : viewer_batches) {
        auto* viewer = clients_.find(viewer_key);
        if (!viewer) continue;
        try {
            const auto payload = emit::HitConfirmationCodec::batch(batch);
            if (!send_controller_rpc(*viewer, viewer->addr, viewer_key,
                    viewer_fields.at(viewer_key), payload))
                spdlog::warn("[Combat] Sword cohort {:#x} could not be sent to {}", wire_instance, viewer_key);
        } catch (const std::exception& error) {
            spdlog::warn("[Combat] Applied Sword cohort {:#x} was not encoded for {}: {}",
                wire_instance, viewer_key, error.what());
        }
    }
};
