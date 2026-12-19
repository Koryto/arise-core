#include "net/game_server/game_server.h" // first: winsock order
#include "abilities/damage_redirect.h"
#include "abilities/guard_block.h"
#include "abilities/npc_damage.h"
#include "features/combat/data/native_hit_event.h"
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

bool GameServer::land_reflect_cohort(const std::string& client_key, uint64_t target_actor,
    double original_amount, double guard_stamina, const HitRecords& records,
    const aoc::world::ReactionEvent& current, std::shared_ptr<const aoc::world::ReactionEvent> causal) {
    namespace emit = aoc::protocol::emit;
    namespace world = aoc::world;
    namespace net = aoc::net;
    namespace combat = aoc::combat;
    namespace abilities = aoc::abilities;
    const auto now = world::EffectClock::now();
    auto* source_client = clients_.find(client_key);
    const auto source_snapshot = character_states_.snapshot(client_key);
    const auto* record = effect_records().hit_by_id(current.hit_record);
    if (!source_client || !source_snapshot || source_snapshot->identity.class_name != "Tank"
        || !record || record->name != "Tank_Deflect_Reflect_Hit"
        || !record->native_reflect_stat_only.value_or(false) || !record->applicable_types || !record->life_states
        || !causal || !causal->native_hit || !causal->native_header || !current.native_hit || !current.native_header
        || !current.hit_flags || current.source_type != world::EffectContext::kReactionRecordType
        || !std::isfinite(original_amount) || !(original_amount > 0) || !std::isfinite(guard_stamina)
        || guard_stamina < 0 || current.native_hit->targets.size() != 1 || causal->native_hit->targets.size() != 1)
        return false;
    const auto source_actor = character_actor(client_key);
    const auto source_ticket = source_client->ticket_serial;
    const auto& source_state = *source_snapshot;
    auto& cs = *source_client;
    auto& server = *this;
    const auto& input = current.native_hit->targets.front();
    const auto& prior = causal->native_hit->targets.front();
    const auto* reflection = effect_records().find("Tank_Reflect");
    if (!source_actor || current.native_hit->instigator_actor != source_actor
        || current.native_hit->source_actor != source_actor || !input.valid || input.actor != target_actor
        || input.flags != *current.hit_flags || input.stat_mods != current.stat_mods
        || !input.effective_stat_mods.empty() || !prior.valid || prior.actor != source_actor
        || !causal->native_hit->instigator_actor || causal->native_hit->source_actor != target_actor
        || !current.native_header->hit_record || !current.native_header->source_record
        || *current.native_header->hit_record != aoc::stats::RecordRef{world::EffectContext::kHitRecordType, record->id}
        || *current.native_header->source_record != aoc::stats::RecordRef{world::EffectContext::kReactionRecordType, current.source_record}
        || !reflection || record->stat_mods.size() != 1 || record->stat_mods.front() != "Tank_Reflect_Damage"
        || !record->effects.empty() || !record->recursive.empty() || !record->projectiles.empty()
        || !record->requirement.empty() || record->input_terms.size() != 1) return false;
    const auto& term = record->input_terms.front();
    // Full SDK capability proof: the only hit input term is the already
    // consumed constant ThreatMultiplier. It is not merged/rerolled here.
    if (term.term_id != 6064628991072403459ULL || term.value != "2.0" || term.optional
        || term.keep_beyond_scope || !term.filter.empty()
        || (term.merge != "EMergeRuleOverride::Merge_Default" && term.merge != "Merge_Default")) return false;
    const auto& reflected_reactions = reactions().reactions_of(reflection->id);
    if (std::none_of(reflected_reactions.begin(), reflected_reactions.end(), [&](const auto& reaction) {
        return reaction.id == current.source_record && reaction.name == "Tank_Reflect_Trigger";
    })) return false;
    const auto* magnitude = effect_records().magnitude(record->stat_mods.front());
    if (!magnitude || magnitude->stat != "Health" || !magnitude->damages()
        || records.hit != record->id || records.damage != magnitude->id
        || records.source_type != current.source_type || records.source != current.source_record) return false;
    auto original = input;
    bool health = false, stamina = false;
    for (const auto& [stat, value] : original.stat_mods) {
        if (!std::isfinite(value) || value > 0) return false;
        if (stat == world::kHealthStat) {
            if (health || value != -static_cast<float>(original_amount)) return false;
            health = true;
        } else if (stat == world::kStaminaStat) {
            if (stamina || value != -static_cast<float>(guard_stamina)) return false;
            stamina = true;
        } else return false;
    }
    if (!health || (stamina && !(*current.hit_flags & emit::kHitActiveBlock))) return false;
    if (*current.hit_flags & emit::kHitActiveBlock) {
        if (!stamina) original.stat_mods.emplace_back(world::kStaminaStat, -static_cast<float>(guard_stamina));
    } else if (guard_stamina != 0) return false;

    struct FrozenPlayer {
        uint64_t actor = 0;
        std::string key;
        uint64_t ticket_serial = 0;
        world::CharacterSnapshot state;
        abilities::HeldDrains drains;
        std::array<double, 3> at{};
        std::optional<double> facing_deg;
        world::EffectTargetView view;
        bool invulnerable = false;
    };
    std::map<uint64_t, FrozenPlayer> recipients;
    std::map<std::string, uint64_t> frozen_keys;
    const auto freeze_player = [&](uint64_t actor) {
        if (recipients.contains(actor)) return true;
        const auto character = character_effects_.character_of(actor);
        const auto key = character ? caster_of(*character) : std::nullopt;
        const auto* client = key ? clients_.find(*key) : nullptr;
        const auto snapshot = key ? character_states_.snapshot(*key) : std::nullopt;
        const auto view = effect_world_.view(actor);
        if (!character || !key || !client || !snapshot || !view || !client->position_current
            || character_actor(*key) != actor || snapshot->identity.id != *character) return false;
        FrozenPlayer frozen;
        frozen.actor = actor; frozen.key = *key; frozen.ticket_serial = client->ticket_serial;
        frozen.state = *snapshot; frozen.drains = client->drains; frozen.at = *client->position_current;
        frozen.facing_deg = client->facing_deg; frozen.view = *view; frozen.invulnerable = client->invulnerable;
        recipients.emplace(actor, std::move(frozen)); frozen_keys.emplace(*key, actor);
        return true;
    };
    if (!freeze_player(target_actor)) return false;
    for (const auto& held : world::standing_effects(recipients.at(target_actor).state)) {
        const auto* redirect = redirects().find_for_effect(held.record);
        if (!redirect && !held.name.empty()) redirect = redirects().find_for_effect_name(held.name);
        if (!redirect || !(redirect->ratio > 0)) continue;
        if (!std::isfinite(redirect->ratio) || (redirect->name != "Tank_Protect" && redirect->name != "Tank_Aegis"))
            return false;
        if (clients_.find(held.instigator)) {
            const auto actor = character_actor(held.instigator);
            if (actor && !freeze_player(actor)) return false;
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
    net::HitPricingSource source;
    source.use = effects().use_of(source_state, 1.0f, false);
    source.use.owner_key = client_key; source.use.pvp_force = current.pvp_force;
    source.use.caster_at = cs.position_current;
    source.event = current; source.instigator_actor = source_actor; source.source_actor = source_actor;
    source.causal_hit = std::move(causal);
    auto gathered = std::make_shared<combat::NativeHitEvent>(*current.native_hit);
    gathered->targets.front() = original;
    gathered->targets.front().view = recipients.at(target_actor).view;
    source.event.native_hit = gathered;
    const std::vector<world::ReactionEvent> original_events{source.event};
    const auto player_wire_records = records;
#include "player_hit_delivery.inc"
    if (!delivery_supported) return false;
    const auto price_target = [&](uint64_t actor) {
        const auto& frozen = recipients.at(actor);
        net::HitPricingTarget target;
        target.actor = actor; target.state = &frozen.state; target.drains = &frozen.drains;
        target.at = frozen.at; target.facing_deg = frozen.facing_deg;
        target.guard_use = effects().use_of(frozen.state, 1.0f, true); target.guard_use.owner_key = frozen.key;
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
    relay.freeze = [&](const auto&) { return true; }; // all preflight above, before fresh share RNG
    relay.original = [&](size_t index, const auto&) -> std::optional<net::PreparedHitTarget> {
        // The Engine already consumed original Miss/Block/Crit and Guard.
        // Its exact requested vector is retained; no price or term rerun.
        return net::PreparedHitTarget{original, {}, index};
    };
    relay.redirects = [&](size_t index, const auto& originals) -> std::optional<net::PreparedHitRedirects> {
        const auto& frozen = recipients.at(target_actor);
        std::vector<abilities::StandingRedirectEffect> standing;
        for (const auto& held : world::standing_effects(frozen.state))
            standing.push_back({held.record, held.name, held.instigator});
        const auto resolve = [&](const std::string& key) -> std::optional<abilities::RedirectCombatantState> {
            const auto found = frozen_keys.find(key);
            if (found == frozen_keys.end()) return {};
            const auto& donor = recipients.at(found->second);
            if (duels_.active(frozen.state.identity.id) || duels_.active(donor.state.identity.id)) return {};
            const auto held = world::standing_effects(donor.state);
            const bool extended = std::any_of(held.begin(), held.end(), [](const auto& effect) {
                return effect.record == 6064630690472329226ULL || effect.name == "Tank_Passive_Protect_Extended";
            });
            return abilities::RedirectCombatantState{key, donor.state.identity.id, donor.state.identity.name,
                donor.state.dead, donor.at, extended, donor.invulnerable};
        };
        const auto selected = abilities::calculate_damage_redirects(1, false, frozen.at, standing,
            server.redirects(), resolve, abilities::RedirectCalculationMode::Native, frozen.state.identity.id);
        net::PreparedHitRedirects result;
        result.retained_ratio = selected.retained_ratio;
        for (const auto& share : selected.transfers) {
            if (!share.lands) continue;
            const auto found = frozen_keys.find(share.recipient_key);
            if (found == frozen_keys.end()) return {};
            auto priced_source = source;
            auto priced_original = std::make_shared<combat::NativeHitEvent>(*gathered);
            priced_original->targets.front() = originals.front().requested;
            priced_source.event.native_hit = std::move(priced_original);
            const auto price = net::price_redirect_hit(effects(), effect_records(), *stat_design_, reactions(),
                priced_source, price_target(found->second), static_cast<float>(share.ratio), now);
            if (!price || !price->event.hit_flags) return {};
            bool got_health = false, got_stamina = false;
            for (const auto& [stat, value] : price->event.stat_mods) {
                if (!std::isfinite(value) || value > 0) return {};
                if (stat == world::kHealthStat) { if (got_health) return {}; got_health = true; }
                else if (stat == world::kStaminaStat) { if (got_stamina) return {}; got_stamina = true; }
                else return {};
            }
            const bool miss = *price->event.hit_flags & emit::kHitMiss;
            if ((!miss && (!got_health || got_stamina != static_cast<bool>(*price->event.hit_flags & emit::kHitActiveBlock)))
                || (miss && !price->event.stat_mods.empty())) return {};
            result.shares.push_back({{found->second, true, *price->event.hit_flags, price->event.stat_mods}, {}, index});
        }
        return result;
    };
    relay.admit = [&](const auto& prepared) {
        const auto found = recipients.find(prepared.requested.actor);
        if (found == recipients.end() || !prepared.requested.valid) return false;
        const auto& frozen = found->second;
        const auto* client = clients_.find(frozen.key);
        const auto current_state = character_states_.snapshot(frozen.key);
        if (!client || !current_state || client->ticket_serial != frozen.ticket_serial || client->invulnerable
            || character_effects_.character_of(frozen.actor) != std::optional(frozen.state.identity.id)
            || character_actor(frozen.key) != frozen.actor) return false;
        if ((*record->applicable_types && !(*record->applicable_types & world::applicable_type::kPlayer))
            || (*record->life_states && !(*record->life_states & (current_state->dead
                ? world::applicable_life_state::kDead : world::applicable_life_state::kAlive)))) return false;
        if (!(prepared.requested.flags & emit::kHitRedirect)) {
            auto* current_source = source_client_now();
            if (!current_source) return false; // object/session validity; deliberately no source-Alive veto
            auto candidate = hit_recipient_of(*current_source, client_key, frozen.actor);
            const auto permissions = pair_permissions(source_state.identity.id, frozen.actor,
                false, source.use.pvp_force, true);
            if (!candidate || !permissions || !(*permissions & world::combat_action::kHarm)) return false;
            candidate->candidate.permissions = *permissions;
            if (record->targets && !world::hit_is_for(record->targets, 0, 0, candidate->candidate)) return false;
        }
        return true;
    };
    relay.apply = commit_player;
    relay.view = [&](uint64_t actor) { return effect_world_.view(actor); };
    const auto full_event = [&](const combat::NativeHitEvent& raw) {
        auto event = source.event;
        event.native_hit = std::make_shared<const combat::NativeHitEvent>(raw);
        event.native_source_actor = source_actor;
        event.source_view = effect_world_.view(source_actor);
        event.num_targets = static_cast<int>(raw.targets.size()); event.hit_flags = raw.hit_flags();
        event.stat_mods.clear(); event.effective_stat_mods.clear(); event.target_views.clear();
        std::set<uint64_t> stats;
        for (const auto& row : raw.targets) {
            event.target_views.push_back(row.view);
            for (const auto& mod : row.stat_mods) stats.insert(mod.first);
        }
        for (const auto stat : stats) {
            event.stat_mods.emplace_back(stat, raw.stat_value(stat));
            if (const auto effective = raw.effective_stat_value(stat)) event.effective_stat_mods.emplace_back(stat, *effective);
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
        spdlog::warn("[Combat] {} native Reflect cohort refused before application: unread share price", client_key);
        return true; // original roll was already consumed; never reroll/fallback after share preparation
    }
    finish_wire(*result);
    return true;
}
