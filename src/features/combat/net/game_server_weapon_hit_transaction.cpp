#include "net/game_server/game_server.h" // first: winsock order
#include "abilities/damage_redirect.h"
#include "abilities/npc_damage.h"
#include "abilities/guard_block.h"
#include "features/combat/data/hostile_hit_target.h"
#include "features/combat/data/item_hit_tags.h"
#include "features/combat/data/native_hit_event.h"
#include "features/combat/data/weapon_hit_group.h"
#include "features/combat/net/hit_confirmation_cohort.h"
#include "features/combat/net/native_player_death_batch.h"
#include "features/combat/net/hit_transaction.h"
#include "features/combat/net/hit_pricing.h"
#include "protocol/emit/hit_confirmation_codec.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

void GameServer::land_weapon_hit_group(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
    const std::optional<aoc::world::CharacterSnapshot>& state, std::vector<ClientState::PendingHit> group) {
    namespace emit = aoc::protocol::emit;
    namespace world = aoc::world;
    namespace net = aoc::net;
    namespace combat = aoc::combat;
    namespace abilities = aoc::abilities;
    const auto canonical_selected_actor = [&] {
        uint64_t actor = cs.active_target.is_valid() ? cs.active_target.ObjectId : 0;
        if (const auto character = remote_players_.character_at(actor)) {
            const auto owner = caster_of(*character);
            return owner ? character_actor(*owner) : uint64_t{0};
        }
        return actor; // Actual NPC/canonical ids retain their identity.
    };
    // The unsupported route retains its existing admission/delivery. Its
    // primary mapper shares the actual player-alias fix with the native path.
    // It runs only before this adapter has rolled or applied anything.
    const auto fallback = [&] {
    if (!state || state->dead || !cs.position_current) return;
    std::vector<ClientState::PendingHit> admitted;
    std::map<uint64_t, std::vector<aoc::combat::WeaponHitTarget>> targets;
    for (auto& hit : group) {
        const auto* ability = ability_catalog().find(hit.ability_id);
        if (!aoc::combat::reviewed_item_hit(ability)) continue;
        const auto* record = effect_records().hit_by_id(hit_record_of(hit));
        auto recipient = hit_recipient_of(cs, client_key, hit.target);
        if (!record || !recipient || (pet_owner_of(hit.target) && !queued_pet_valid(hit))) continue;
        if (const auto character = character_effects_.character_of(hit.target)) {
            const auto key = caster_of(*character);
            const auto* client = key ? clients_.find(*key) : nullptr;
            if (!client || client->invulnerable) continue;
        }
        recipient->candidate.permissions = pair_permissions(cs.char_id, hit.target, false,
            hit.pvp_force, hit.targeted).value_or(0);
        if (!aoc::combat::hostile_hit_target(ability, record, recipient->candidate,
                direct_hit_in_sight(cs, client_key, hit, hit.target))
            || (!hit.weapon_requirement_passed && !extra_passes(hit, record->id, state, false, record->name, hit.target))
            || !hit_admitted(cs, client_key, state, hit, record->id)) continue;
        hit.weapon_admitted = true;
        const aoc::combat::WeaponHitTarget target{hit.target, recipient->at};
        auto& members = targets[record->id];
        if (std::none_of(members.begin(), members.end(), [&](const auto& member) { return member.actor == hit.target; }))
            members.push_back(target);
        admitted.push_back(std::move(hit));
    }
    // The complete hit array exists before Miss/Block/Crit, health changes,
    // effects or reactions. A miss/kill cannot change a later member's share.
    for (auto& hit : admitted) {
        const auto& members = targets.at(hit_record_of(hit));
        hit.hit_num_targets = static_cast<int>(members.size());
        hit.hit_primary = aoc::combat::weapon_hit_primary(members,
            canonical_selected_actor(), *cs.position_current);
    }
    for (const auto& hit : admitted) land_hit(cs, addr, client_key, state, hit);
    };
    if (try_land_player_hit_group(cs, addr, client_key, state, group, false)) return;
    fallback();
}

bool GameServer::try_land_player_hit_group(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const std::optional<aoc::world::CharacterSnapshot>& state,
    const std::vector<ClientState::PendingHit>& group, bool direct_slam,
    std::vector<uint64_t>* accepted_originals) {
    namespace emit = aoc::protocol::emit;
    namespace world = aoc::world;
    namespace net = aoc::net;
    namespace combat = aoc::combat;
    namespace abilities = aoc::abilities;
    const auto canonical_selected_actor = [&] {
        uint64_t actor = cs.active_target.is_valid() ? cs.active_target.ObjectId : 0;
        if (const auto character = remote_players_.character_at(actor)) {
            const auto owner = caster_of(*character);
            return owner ? character_actor(*owner) : uint64_t{0};
        }
        return actor; // Actual NPC/canonical ids retain their identity.
    };
    if (!state || state->dead || !cs.position_current || group.empty()) return false;

    auto& server = *this;
    const auto now = world::EffectClock::now();
    const auto source_actor = character_actor(client_key);
    const auto source_ticket = cs.ticket_serial;
    // A queue can contain multiple cohorts. An earlier cohort's incoming
    // reactions may already have changed the source since the queue took
    // its snapshot. Freeze this hit's actual creation-time source now.
    const auto current_source = character_states_.snapshot(client_key);
    if (!current_source) return false;
    world::CharacterSnapshot source_state = *current_source;
    const auto* ability = ability_catalog().find(group.front().ability_id);
    const auto* record = effect_records().hit_by_id(hit_record_of(group.front()));

    struct FrozenPlayer {
        uint64_t actor = 0;
        std::string key;
        uint64_t ticket_serial = 0;
        world::CharacterSnapshot state;
        abilities::HeldDrains drains;
        std::array<double, 3> at{};
        double facing_deg = 0;
        world::EffectTargetView view;
        bool invulnerable = false;
    };
    std::map<uint64_t, FrozenPlayer> recipients;
    std::map<std::string, uint64_t> frozen_keys;
    std::vector<ClientState::PendingHit> admitted;
    net::HitPricingSource source;

    // One actual player-only native hit: source, all originals and every
    // potential protector are frozen before any new roll. The shared row
    // commit owns stats, incoming hooks, death leases and viewer receipts.

    const auto supported_record = [&] {
        if (!ability || !record
            || (direct_slam ? source_state.identity.class_name != "Tank"
                    || ability->id != 0x5429e45b849c6bf6ULL || ability->class_name != "Tank"
                    || record->id != 0x5429e45b996e0000ULL
                : !combat::reviewed_item_hit(ability))
            || !record->native_nonstat_stages_empty.value_or(false)
            || !record->requirement.empty() || !record->removal_filter.empty()
            || !record->effects.empty() || !record->modifies.empty() || !record->self_effects.empty()
            || !record->recursive.empty() || !record->projectiles.empty() || !record->removes.empty()
            || !record->input_terms.empty() || !record->progress_modifiers.empty()
            || !record->modify_cooldowns.empty() || record->resurrect_id || !record->resurrect.empty()
            || !record->applicable_types || !record->life_states
            || !record->miss || !record->block || !record->critical
            || record->stat_mods.size() != 1) return false;
        if (!direct_slam) switch (record->id) {
        case 0x5429e6631018024aULL: // actual Sword Slash1
        case 0x5429e663104e024bULL: // actual Sword Slash2
        case 0x5429e6631052024cULL: // actual Sword Slash3
            break;
        default: return false;
        }
        const auto* magnitude = effect_records().magnitude(record->stat_mods.front());
        return magnitude && magnitude->stat == "Health" && magnitude->damages()
            && (!direct_slam || magnitude->id == 0x5429e45b9ee4043bULL);
    };
    if (!source_actor || !supported_record()
        || group.size() > emit::HitConfirmationCodec::kMaxTargets) return false;

    const auto source_records = ability_records(group.front());
    const auto* health_magnitude = effect_records().magnitude(record->stat_mods.front());
    if (!health_magnitude || source_records.hit != record->id || source_records.damage != health_magnitude->id
        || source_records.source_type != world::EffectContext::kAbilityRecordType
        || source_records.source != ability->id || source_records.moves_nothing) return false;

    // This whole structural scan precedes cap tallies, RNG and application.
    // Unsupported mixed actors/records use the existing group exactly once.
    std::set<uint64_t> unique_originals;
    const auto& first = group.front();
    for (const auto& hit : group) {
        if (hit.ability_id != first.ability_id || hit.instance != first.instance || hit.shot != first.shot
            || hit.shots != first.shots || hit.animation != first.animation || hit.charge != first.charge
            || hit.pvp_force != first.pvp_force || hit_record_of(hit) != record->id
            || hit.depth || hit.projectile || hit.source_projectile || hit.extra_hit || hit.on_self || hit.helped
            || hit.moves_nothing || hit.reaim || hit.resurrection || hit.pet_generation
            || (hit.source_actor && hit.source_actor != source_actor)
            || !hit.target || hit.target == source_actor
            || !unique_originals.insert(hit.target).second
            || !character_effects_.character_of(hit.target)) return false;
    }

    const auto freeze_player = [&](uint64_t actor) -> bool {
        if (recipients.contains(actor)) return true;
        const auto character = character_effects_.character_of(actor);
        const auto key = character ? caster_of(*character) : std::nullopt;
        const auto* client = key ? clients_.find(*key) : nullptr;
        const auto snapshot = key ? character_states_.snapshot(*key) : std::nullopt;
        const auto view = effect_world_.view(actor);
        if (!character || !key || !client || !snapshot || !client->position_current || !view
            || character_actor(*key) != actor || snapshot->identity.id != *character) return false;
        FrozenPlayer frozen;
        frozen.actor = actor;
        frozen.key = *key;
        frozen.ticket_serial = client->ticket_serial;
        frozen.state = *snapshot;
        frozen.drains = client->drains;
        frozen.at = *client->position_current;
        frozen.facing_deg = client->facing_deg;
        frozen.view = *view;
        frozen.invulnerable = client->invulnerable;
        recipients.emplace(actor, std::move(frozen));
        frozen_keys.emplace(*key, actor);
        return true;
    };
    for (const auto& hit : group)
        if (!freeze_player(hit.target)) return false;

    // Freeze EVERY potential native protector before pricing originals.
    // Missing/dead components are absent native candidates, not borrowed
    // player snapshots. Foreign redirect rules keep their existing route.
    for (const auto actor : unique_originals) {
        for (const auto& held : world::standing_effects(recipients.at(actor).state)) {
            const auto* redirect = redirects().find_for_effect(held.record);
            if (!redirect && !held.name.empty()) redirect = redirects().find_for_effect_name(held.name);
            if (!redirect || !(redirect->ratio > 0)) continue;
            if (redirect->name != "Tank_Protect" && redirect->name != "Tank_Aegis") return false;
            if (!std::isfinite(redirect->ratio)) return false;
            if (clients_.find(held.instigator)) {
                const auto actor_of_donor = character_actor(held.instigator);
                if (actor_of_donor && !freeze_player(actor_of_donor)) return false;
            }
        }
    }
    const auto supported_death = [&](const auto& snapshot) {
        return net::native_player_death_supported(snapshot, effect_records(), reactions(), guard_records().hit_mod, now);
    };
    if (!supported_death(source_state)) return false;
    for (const auto& [actor, frozen] : recipients)
        if (!supported_death(frozen.state)) return false;
    ensure_stat_design();
    if (!stat_design_) return false;
    source.use = effects().use_of(source_state, first.charge, false);
    bind_hit_history(cs, first, source.use);
    source.use.reviewed_item_hit = !direct_slam;
    if (direct_slam) source.use.consumed_ability = first.ability_id;
    source.use.owner_key = client_key;
    source.use.pvp_force = first.pvp_force;
    source.use.caster_at = cs.position_current;
    source.use.caster_facing_deg = cs.facing_deg;
    if (!source.use.caster_stat || (!direct_slam && !source.use.caster_item_tags)) return false;
    source.instigator_actor = source.source_actor = source_actor;

    // Only now consume the existing admitted target/cap boundary. No native
    // attempt can fall back after this phase or after the first random roll.
    std::vector<combat::WeaponHitTarget> members;
    for (auto hit : group) {
        auto recipient = hit_recipient_of(cs, client_key, hit.target);
        const auto& frozen = recipients.at(hit.target);
        if (!recipient || frozen.state.dead || frozen.invulnerable || locked_out(source_state, hit)) continue;
        recipient->candidate.permissions = pair_permissions(cs.char_id, hit.target, false,
            hit.pvp_force, hit.targeted).value_or(0);
        if (!combat::hostile_hit_target(ability, record, recipient->candidate,
                direct_hit_in_sight(cs, client_key, hit, hit.target))
            || (!hit.weapon_requirement_passed && !extra_passes(hit, record->id, current_source, false, record->name, hit.target))
            || !hit_admitted(cs, client_key, current_source, hit, record->id)) continue;
        if (!direct_slam) hit.weapon_admitted = true;
        members.push_back({hit.target, frozen.at});
        admitted.push_back(std::move(hit));
    }
    if (admitted.empty()) return true;
    const auto selected_actor = canonical_selected_actor();
    const auto primary = direct_slam ? uint64_t{0}
        : combat::weapon_hit_primary(members, selected_actor, *cs.position_current);
    for (auto& hit : admitted) if (!direct_slam) {
        hit.hit_primary = primary;
        hit.hit_num_targets = static_cast<int>(members.size());
    }
    source.hit_primary_actor = primary;
    const auto original_event = [&](const auto& hit) {
        auto event = hit_event_of(hit, 0);
        if (direct_slam) event.num_targets = static_cast<int>(admitted.size());
        return event;
    };
    source.event = original_event(admitted.front());
    source.event.stat_mods.clear();
    source.event.effective_stat_mods.clear();
    source.event.hit_flags = 0;
    source.event.owner_is_instigator = true;
    source.event.native_header = world::NativeHitExpressionHeader{
        aoc::stats::RecordRef{world::EffectContext::kHitRecordType, record->id}, record->name, record->tags,
        aoc::stats::RecordRef{world::EffectContext::kAbilityRecordType, ability->id}, ability->name, ability->tags};
    auto gathered = std::make_shared<combat::NativeHitEvent>();
    gathered->instigator_actor = gathered->source_actor = source_actor;
    for (const auto& hit : admitted)
        gathered->targets.push_back({hit.target, true, 0, {}, {}, recipients.at(hit.target).view});
    source.event.native_hit = gathered;

    // Actual row delivery and one complete viewer confirmation cohort.
    // This fragment is inside the existing member's lexical scope, so its
    // lambdas can use the existing private methods without a new GS API.
    std::vector<world::ReactionEvent> original_events;
    for (const auto& hit : admitted) original_events.push_back(original_event(hit));
    const auto player_wire_records = ability_records(admitted.front());
#include "player_hit_delivery.inc"

    const auto price_target = [&](uint64_t actor) {
        const auto& frozen = recipients.at(actor);
        net::HitPricingTarget target;
        target.actor = actor;
        target.state = &frozen.state;
        target.drains = &frozen.drains;
        target.at = frozen.at;
        target.facing_deg = frozen.facing_deg;
        target.guard_use = effects().use_of(frozen.state, 1.0f, true);
        target.guard_use.owner_key = frozen.key;
        return target;
    };
    struct Relay final : net::IHitTransactionSink {
        std::function<bool(const combat::NativeHitEvent&)> freeze;
        std::function<std::optional<net::PreparedHitTarget>(size_t, const combat::NativeHitEvent&)> original;
        std::function<std::optional<net::PreparedHitRedirects>(size_t, const std::vector<net::PreparedHitTarget>&)> redirects;
        std::function<bool(const net::PreparedHitTarget&)> admit;
        std::function<net::CommittedHitTarget(const net::PreparedHitTarget&)> apply;
        std::function<std::optional<world::EffectTargetView>(uint64_t)> view;
        std::function<void(const combat::NativeHitEvent&)> outgoing, hit_owned;
        bool freeze_source(const combat::NativeHitEvent& hit) override { return freeze(hit); }
        std::optional<net::PreparedHitTarget> prepare_original(size_t i, const combat::NativeHitEvent& hit) override {
            return original(i, hit);
        }
        std::optional<net::PreparedHitRedirects> prepare_redirects(size_t i,
            const std::vector<net::PreparedHitTarget>& rows) override { return redirects(i, rows); }
        bool admit_application(const net::PreparedHitTarget& row) override { return admit(row); }
        net::CommittedHitTarget commit(const net::PreparedHitTarget& row) override { return apply(row); }
        std::optional<world::EffectTargetView> live_view(uint64_t actor) override { return view(actor); }
        void owner_hits(const combat::NativeHitEvent& hit) override { outgoing(hit); }
        void hit_reactions(const combat::NativeHitEvent& hit) override { hit_owned(hit); }
        void dispatch_recursive_hits(const std::vector<net::PreparedHitTarget>&,
            const combat::NativeHitEvent&) override {
            // The complete SDK gate proves RecursiveHit[] empty for this
            // exact record. Spawn/Fire is per-target and likewise empty.
        }
    } relay;
    relay.freeze = [&](const auto& input) {
        return delivery_supported && input.targets.size() == admitted.size() && source.use.caster_stat
            && (direct_slam || (source.use.caster_item_tags && source.hit_primary_actor));
    };
    const auto known_damage_vector = [](const world::ReactionEvent& event) {
        if (!event.hit_flags) return false;
        if (*event.hit_flags & emit::kHitMiss) return event.stat_mods.empty();
        bool health = false, stamina = false;
        for (const auto& [stat, value] : event.stat_mods) {
            if (!std::isfinite(value) || value > 0) return false;
            if (stat == world::kHealthStat) { if (health) return false; health = true; }
            else if (stat == world::kStaminaStat) { if (stamina) return false; stamina = true; }
            else return false;
        }
        return health && (stamina == static_cast<bool>(*event.hit_flags & emit::kHitActiveBlock));
    };
    relay.original = [&](size_t index, const auto&) -> std::optional<net::PreparedHitTarget> {
        auto current = source;
        current.event = original_event(admitted.at(index));
        current.event.native_header = source.event.native_header;
        current.event.native_hit = gathered;
        current.event.hit_flags = 0;
        current.event.stat_mods.clear();
        const auto priced = net::price_original_hit(effects(), effect_records(), *stat_design_, reactions(),
            current, price_target(admitted.at(index).target), now);
        if (!priced || !known_damage_vector(priced->event)) return std::nullopt;
        net::PreparedHitTarget target;
        target.original_index = index;
        target.requested = {admitted[index].target, true, *priced->event.hit_flags, priced->event.stat_mods};
        if (!(target.requested.flags & emit::kHitMiss))
            target.payload = net::PreparedHitPayload{target.requested.actor, record->id};
        return target;
    };
    relay.redirects = [&](size_t index, const auto& originals) -> std::optional<net::PreparedHitRedirects> {
        const auto actor = originals.at(index).requested.actor;
        const auto& frozen = recipients.at(actor);
        std::vector<abilities::StandingRedirectEffect> standing;
        for (const auto& held : world::standing_effects(frozen.state))
            standing.push_back({held.record, held.name, held.instigator});
        const auto resolve = [&](const std::string& key) -> std::optional<abilities::RedirectCombatantState> {
            const auto entry = frozen_keys.find(key);
            if (entry == frozen_keys.end()) return std::nullopt;
            const auto& donor = recipients.at(entry->second);
            if (duels_.active(frozen.state.identity.id) || duels_.active(donor.state.identity.id)) return std::nullopt;
            const auto held = world::standing_effects(donor.state);
            const bool extended = std::any_of(held.begin(), held.end(), [](const auto& effect) {
                return effect.record == 6064630690472329226ULL || effect.name == "Tank_Passive_Protect_Extended";
            });
            return abilities::RedirectCombatantState{key, donor.state.identity.id, donor.state.identity.name,
                donor.state.dead, donor.at, extended, donor.invulnerable};
        };
        // Only identity/ratio is used. Native redirects independently price
        // this same record, even when an original's Health value is zero.
        const auto selected = abilities::calculate_damage_redirects(1, false, frozen.at, standing,
            server.redirects(), resolve, abilities::RedirectCalculationMode::Native, frozen.state.identity.id);
        net::PreparedHitRedirects result;
        result.retained_ratio = selected.retained_ratio;
        for (const auto& share : selected.transfers) {
            if (!share.lands) continue; // existing explicit invulnerability override
            const auto donor = frozen_keys.find(share.recipient_key);
            if (donor == frozen_keys.end()) return std::nullopt;
            auto current = source;
            current.event = original_event(admitted.at(index));
            current.event.native_header = source.event.native_header;
            auto complete_originals = std::make_shared<combat::NativeHitEvent>(*gathered);
            for (size_t original = 0; original < originals.size(); ++original)
                complete_originals->targets[original] = originals[original].requested;
            current.event.native_hit = std::move(complete_originals);
            current.event.stat_mods.clear();
            const auto priced = net::price_redirect_hit(effects(), effect_records(), *stat_design_, reactions(),
                current, price_target(donor->second), static_cast<float>(share.ratio), now);
            if (!priced || !known_damage_vector(priced->event)) return std::nullopt;
            result.shares.push_back({{donor->second, true, *priced->event.hit_flags, priced->event.stat_mods}, {}, index});
        }
        return result;
    };
    relay.admit = [&](const auto& prepared) {
        const auto found = recipients.find(prepared.requested.actor);
        if (found == recipients.end() || !prepared.requested.valid) return false;
        const auto& frozen = found->second;
        const auto* client = clients_.find(frozen.key);
        const auto actual_character = character_effects_.character_of(frozen.actor);
        const auto current = character_states_.snapshot(frozen.key);
        if (!client || client->ticket_serial != frozen.ticket_serial || client->invulnerable
            || !actual_character || *actual_character != frozen.state.identity.id
            || character_actor(frozen.key) != frozen.actor || !current) return false;
        const auto types = *record->applicable_types;
        const auto life = *record->life_states;
        if ((types && !(types & world::applicable_type::kPlayer))
            || (life && !(life & (current->dead ? world::applicable_life_state::kDead
                                               : world::applicable_life_state::kAlive)))) return false;
        // Redirect32 bypasses the relationship gate, not life/type checks.
        // Source dying in an earlier incoming hook does not cancel the
        // already prepared remaining targets. No source-alive veto here.
        if (!(prepared.requested.flags & emit::kHitRedirect)) {
            auto* current_source = source_client_now();
            if (!current_source) return false; // object/session validity; deliberately no source-Alive veto
            const bool targeted = admitted.at(prepared.original_index).targeted;
            auto candidate = hit_recipient_of(*current_source, client_key, frozen.actor, source.use.pvp_force, false, targeted);
            if (!candidate) return false;
            candidate->candidate.permissions = pair_permissions(source_state.identity.id, frozen.actor, false,
                source.use.pvp_force, targeted).value_or(0);
            if (!combat::hostile_hit_target(ability, record, candidate->candidate, true)) return false;
        }
        return record->requirement.empty(); // strict actual record gate above
    };
    relay.apply = [&](const net::PreparedHitTarget& prepared) {
        const auto* selected_hit = (prepared.requested.flags & emit::kHitRedirect)
            ? nullptr : &admitted.at(prepared.original_index);
        return commit_player(prepared, selected_hit);
    };
    relay.view = [&](uint64_t actor) { return effect_world_.view(actor); };
    const auto full_event = [&](const combat::NativeHitEvent& raw) {
        auto event = source.event;
        event.native_hit = std::make_shared<const combat::NativeHitEvent>(raw);
        event.native_source_actor = source_actor;
        event.source_view = effect_world_.view(source_actor);
        event.num_targets = static_cast<int>(raw.targets.size());
        event.hit_flags = raw.hit_flags();
        event.stat_mods.clear();
        event.effective_stat_mods.clear();
        event.target_views.clear();
        std::set<uint64_t> stats;
        for (const auto& row : raw.targets) {
            event.target_views.push_back(row.view);
            for (const auto& [stat, value] : row.stat_mods) stats.insert(stat);
        }
        for (const auto stat : stats) {
            event.stat_mods.emplace_back(stat, raw.stat_value(stat));
            if (const auto effective = raw.effective_stat_value(stat))
                event.effective_stat_mods.emplace_back(stat, *effective);
        }
        return event;
    };
    relay.outgoing = [&](const auto& raw) {
        if (!source_client_now()) return;
        effects().owner_hits(client_key, source_actor, full_event(raw), raw.reaction_actors(), false);
    };
    relay.hit_owned = [&](const auto& raw) {
        if (!source_client_now()) return;
        effects().applying_hit_reactions(client_key, source_actor, full_event(raw), raw.reaction_actors());
    };
    std::optional<combat::NativeHitEvent> result;
    effects().with_native_hit_phase([&] {
        result = net::HitTransaction::apply(*gathered, relay);
    }, [&] {
        (void)source_client_now(); // cache source generation outside WorldState's mutation lock
        death_batch->finish();
    });
    if (!result) {
        spdlog::warn("[Combat] {} native {} cohort refused before application: unread price or plan",
            client_key, record->name);
        return true; // never replay the scalar route after RNG/preparation
    }
    // Actual source hooks/children drained before native death scopes,
    // then the completed hit is emitted to each viewer.
    if (accepted_originals) *accepted_originals = result->reaction_actors();
    finish_wire(*result);
    return true;
}
