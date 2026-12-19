// Included inside GameServer (game_server.h), after action_teleports.inl.
//
// The action responses that play an ability (EActionResponse::PlayAbility, world/play_ability_responses.h,
// design/play-ability-responses.json, docs/memorial-site-prayer.md). A dialogue choice fires one (dialogue.inl): the
// Memorial Site's Disciple of the Goddess, "Say a silent prayer", plays Node_MemorialSite_Prayer, whose one hit lands on its
// player and puts on "Blessing of the Fallen" (+10 % adventuring experience for an hour). The hits land at once, on the
// player's own actor, as the ability's would at its hit time (1.25 s into the montage); the montage itself is the client's.

std::optional<aoc::world::PlayAbilityResponseCatalog> play_ability_responses_;

const aoc::world::PlayAbilityResponseCatalog& play_ability_responses() {
    if (!play_ability_responses_) {
        try {
            play_ability_responses_.emplace(
                aoc::world::PlayAbilityResponseCatalog::load(config_.design_directory / "play-ability-responses.json"));
            spdlog::info("[Dialogue] {} PlayAbility action responses loaded", play_ability_responses_->size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Dialogue] design/play-ability-responses.json could not be loaded ({}); no action response plays an "
                         "ability", ex.what());
            play_ability_responses_.emplace();
        }
    }
    return *play_ability_responses_;
}

/// Plays PlayAbility response `response` for this connection: the hits of an ability that aims only at its player land on the
/// player's own actor. False for a response that is not a PlayAbility one, or whose ability this server does not play (the
/// caller then logs it as not done); true once it is played, or refused for a player not in the world yet (said in the log).
bool play_ability_action_response(const std::string& client_key, const std::string& who, uint64_t response) {
    const auto* play = play_ability_responses().find(response);
    if (!play) return false;
    const auto hits = aoc::world::self_hits(ability_hits(), play->ability);
    if (hits.empty()) return false;
    const auto state = character_states_.snapshot(client_key);
    const auto actor = character_actor(client_key);
    if (!state || !actor) {
        spdlog::warn("[Dialogue] {} fires {} {:#x}, which plays {}; not played: no character in the world", who, play->name,
                     response, play->ability_name);
        return true;
    }
    for (const auto hit : hits) {
        const bool landed = effects().land(client_key, state, actor, play->ability, hit, 1.0f, true, false, actor);
        const auto* record = effect_records().hit_by_id(hit);
        spdlog::info("[Dialogue] {} fires {} {:#x}: {} lands {} on them{}", who, play->name, response, play->ability_name,
                     record ? record->name : fmt::format("{:#x}", hit), landed ? "" : " (refused by its requirement)");
    }
    return true;
}
