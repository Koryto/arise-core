// One known cause per actual source/recipient UObject generation. Dead is
// still object-valid; logout/replacement is not.
const auto source_generation = character_states_.native_death_generation(source_state.identity.id);
bool source_object_current = source_generation.has_value();
const auto source_client_now = [&]() -> ClientState* {
    auto* live = clients_.find(client_key);
    source_object_current = live && live->ticket_serial == source_ticket && source_generation
        && character_states_.native_death_generation(source_state.identity.id) == source_generation
        && character_effects_.character_of(source_actor) == std::optional(source_state.identity.id);
    return source_object_current ? live : nullptr;
};
const auto death_actor_valid = [&](uint64_t actor) {
    // Native checks object validity, not actor Alive. A dead source still
    // owns its existing UObject and is a valid killer until unbound/replaced.
    if (actor == source_actor) {
        const auto* client = clients_.find(client_key);
        return source_object_current && client && client->ticket_serial == source_ticket
            && character_effects_.character_of(actor) == std::optional(source_state.identity.id);
    }
    const auto found = recipients.find(actor);
    if (found == recipients.end()) return false;
    const auto* client = clients_.find(found->second.key);
    return client && client->ticket_serial == found->second.ticket_serial
        && character_effects_.character_of(actor) == std::optional(found->second.state.identity.id);
};
auto death_batch = native_player_death_batch(death_actor_valid);
