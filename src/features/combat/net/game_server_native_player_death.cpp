#include "net/game_server/game_server.h" // first: winsock order
#include "features/combat/net/native_player_death_batch.h"

#include <exception>
#include <memory>
#include <utility>

std::unique_ptr<aoc::net::NativePlayerDeathBatch> GameServer::native_player_death_batch(
    aoc::world::NativeDeathScopes::ActorValid actor_valid) {
    using Batch = aoc::net::NativePlayerDeathBatch;
    struct Recipient { std::string key; uint64_t actor = 0; uint64_t ticket = 0; std::string name; };
    const auto recipient_of = [this](const Batch::Lease& lease) -> std::optional<Recipient> {
        const auto key = caster_of(lease.character);
        const auto actor = character_effects_.actor_of(lease.character);
        const auto* client = key ? clients_.find(*key) : nullptr;
        const auto state = key ? character_states_.snapshot(*key) : std::nullopt;
        if (!key || !actor || !client || !state || state->identity.id != lease.character) return {};
        return Recipient{*key, *actor, client->ticket_serial, state->identity.name};
    };
    Batch::Sink sink;
    sink.actor_valid = std::move(actor_valid);
    sink.owner_dies = [this, recipient_of](const auto& lease, const auto& notice) {
        const auto recipient = recipient_of(lease);
        if (!recipient) return;
        if (!notice.cause_known)
            spdlog::warn("[Combat] {} native death has an unavailable nested Health origin", recipient->name);
        effects().owner_dies(recipient->key, recipient->actor, notice.instigator);
        if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death_by(recipient->key, notice.instigator);
        // The batch runs this step before `actor_transitioned` settles the death: the tier read is the one they died in.
        note_player_kill(notice.instigator, recipient->key);
    };
    sink.remove_death_effects = [this, recipient_of](const auto& lease, const auto&) {
        if (const auto recipient = recipient_of(lease))
            aoc::net::remove_native_death_effects(effects(), effect_records(), effect_world_, recipient->actor,
                aoc::world::EffectClock::now(),
                [this, lease] { return character_states_.native_death_lease_current(lease); });
    };
    sink.actor_transitioned = [this, recipient_of](const auto& lease) {
        const auto recipient = recipient_of(lease);
        if (!recipient) return;
        auto* client = clients_.find(recipient->key);
        if (!client || client->ticket_serial != recipient->ticket) return;
        replicate_character_state(*client, client->addr, recipient->key);
        replicate_shields(*client, client->addr, recipient->key);
        settle_player_death(*client, client->addr, recipient->key);
    };
    sink.unwinding_error = [](std::exception_ptr error) {
        try { if (error) std::rethrow_exception(error); }
        catch (const std::exception& e) { spdlog::error("[Combat] Native player death cleanup failed: {}", e.what()); }
        catch (...) { spdlog::error("[Combat] Native player death cleanup failed with an unknown exception"); }
    };
    return std::make_unique<Batch>(character_states_, std::move(sink));
}
