// Included inside GameServer (game_server.h), after processing_jobs.inl.
//
// C4 of docs/crafting.md: profession XP for crafting and processing, as the
// xp verifier found retail grants it (design generator/
// xp_rules_r2.json):
//
// * A FastCraft unit grants once, after its Add, the recipe's profession's XP
//   and Adventuring's, at the band of the craft's input-derived quality
//   (world/artisan_xp.h `craft_xp_grant`; crafting_stations.inl
//   `settle_fast_craft`).
// * A processing job grants at its claim the XpRolls it was rolled with when
//   it was queued: Quantity x a unit's value at the job's one band
//   (world/processing_jobs.h `claim_xp_grants`; processing_jobs.inl
//   `claim_processing_job`). Nothing at the start.
// * The profession's XP is x the crafter's artisan rating factor
//   (`artisan_xp_factor_of`, world/artisan_rating.h): an XP scroll's or an
//   elixir's buff, worn artisan gear. A FastCraft reads it at the unit's
//   grant, a processing job when it is queued (into its XpRolls).
//   Adventuring's is x the Adventuring XPMultiplier at the grant
//   (WorldState::add_experience; an Adventuring XP scroll).
// * A profession stops at its certification's cap -- every character is
//   Novice: 48,399 -- and the rest is discarded, as retail does (a capped
//   Metalworker gets no field-2 entry at a claim).
// * Stored and replicated as every other clock: the heartbeat's
//   `refresh_weapon_levels` stores what changed in character_leveling
//   (migration 4) and plays the level-up effect (pawn 91) when a profession
//   or a weapon reaches a higher level; `refresh_automatic_skills` plays it
//   for Adventuring (`play_level_up`); the CharacterReplicator sends the
//   ExperienceFastMap, under fixed ids (`experience_ids`).
// * `!profxp` (docs/chat-commands.md).
// config/crafting.json: grant_profession_xp, grant_adventuring_xp,
// certification_cap, level_up_effects, stable_xp_ids.

inline static const uint32_t kBroadcastPlayLevelUpEffects =
    pawn_field(aoc::protocol::emit::LevelUpEffectsCodec::kFunction);
const aoc::protocol::emit::ExperienceIds* experience_ids();
std::once_flag experience_ids_once_;
std::optional<aoc::protocol::emit::ExperienceIds> experience_ids_;
const aoc::world::CertificationRecord* held_certification(const std::string& character_id, uint64_t leveling_type);
std::optional<int64_t> profession_experience_cap(const std::string& character_id, uint64_t leveling_type);

/// The artisan rating factor of a starting-area recipe's profession XP for
/// one character (world/artisan_rating.h; docs/crafting.md "XP scrolls and
/// the artisan rating factor"): retail's XP is Artisanship_<Cat>_BaseXP --
/// the station recipes' xp lane, world/artisan_xp.h -- x Artisan_<Cat>_
/// <Prof>_XP, 1 + EvalCurve(<Cat>XP, the general rating + the profession's)
/// on the crafter's sheet, which a scroll's, an elixir's or worn gear's
/// rating raises. The formula is the recipe's own type-4 one in
/// design/crafting-recipes.json (the station recipes are that file's records
/// by id; all 611 with XP name one). `value` 1 and `note` saying why when it
/// cannot be read -- no stat data, no record, no sheet, an error on it.
struct ArtisanXpFactor {
    double value = 1.0;
    std::string formula;  // the Artisan_ formula read, when one was
    std::string note;     // why there is no factor, when there is none
};
ArtisanXpFactor artisan_xp_factor_of(const std::string& character_id, const aoc::world::CraftingStationRecipe& recipe);
static bool processing_speed_on();
double crafting_quality_bonus(const std::string& character_id, const aoc::world::CraftingStationRecipe& recipe);
aoc::world::ProcessingRatingEffects processing_rating_effects(const std::string& character_id,
                                                             const aoc::world::CraftingStationRecipe& recipe,
                                                             uint32_t quality);
static bool bench_processing_ratings_on();
static std::string artisan_xp_factor_text(const ArtisanXpFactor& factor);
std::string grant_artisan_xp(const aoc::world::CharacterSnapshot& state, uint64_t leveling_type, int64_t profession,
                             int64_t adventuring, aoc::telemetry::XpSource source);

/// The level-up effect (docs/crafting.md C4; bug #10, the aura): `state` went
/// from level `from` to level `to` on the clock `category` -- Adventuring, a
/// weapon or a profession, its LevelingTypeDef id. When that is a higher level
/// (`level_rise`; the last, when one change crosses several, R18):
/// BroadcastPlayLevelUpEffects(category, to), pawn field 91, a NetMulticast
/// that is not reliable -- unreliably on the owner's pawn channel as retail
/// sends it, and the same block to every player who has this character open
/// (RemotePlayers::level_up). The client plays the LevelingTypeDef's own
/// level-up effect (BaseLevelUpEffect: NS_Level_Up and its sound for
/// Adventuring) only for this RPC; its banner comes from the experience map,
/// which is why the banner showed without the aura. `detail` follows the
/// levels in the log (", 3550 -> 3600 experience"). From the heartbeat, under
/// client_mu_. It never throws: the effect is cosmetic, and a send that fails
/// is logged here instead of reaching the heartbeat step, so it cannot hold
/// back the bookkeeping and the skill refresh its callers do around it.
void play_level_up(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, uint64_t category, std::string_view name,
                   uint32_t from, uint32_t to, std::string_view detail = {}) {
    namespace emit = aoc::protocol::emit;
    const auto level = aoc::world::level_rise(from, to);
    if (!level) return;
    if (category == aoc::protocol::emit::ExperienceReplicationCodec::kAdventuring) {
        destinies_.on_event(client_key, aoc::destinies::event::level(static_cast<int32_t>(*level)));
    }
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, aoc::telemetry::Milestone::LevelUp, name, static_cast<int64_t>(category), from, *level);
    try {
        if (!crafting_settings().level_up_effects) {
            spdlog::info("[Leveling] {} reaches {} level {} (from {}); no effect: level_up_effects is off",
                         state.identity.name, name, *level, from);
            return;
        }
        const auto parameters = emit::LevelUpEffectsCodec::parameters(category, static_cast<int32_t>(*level));
        const bool sent = kBroadcastPlayLevelUpEffects &&
                          send_unreliable_block(cs, addr, client_key, kPawnChannel,
                                                emit::PawnRpcCodec::block(kBroadcastPlayLevelUpEffects, parameters));
        // The views other players hold of this character: SDK-based (the RPC
        // is a NetMulticast on every APlayerPawn_C); no capture shows a viewer's.
        const size_t viewers =
            remote_players_.level_up(clients_, cs.char_id, category, static_cast<int32_t>(*level));
        // Adventuring past 25: this server's curve runs to 50, the record's
        // LevelCapOverride stops at 25, so retail never sends such a level.
        // Sent all the same -- the record's Levels hold an entry for each of
        // the 50, as a weapon's hold one for each of its 25 -- and named, for
        // live check L11 (docs/remote-players.md); unverified on a client.
        const auto* record = leveling_catalog().find(category);
        const bool past_cap = record && record->past_cap(*level);
        spdlog::info("[Leveling] {} reaches {} level {} (from {}{}){}: BroadcastPlayLevelUpEffects (pawn {}) {}; to {} "
                     "other player(s)", state.identity.name, name, *level, from, detail,
                     past_cap ? ", past the record's LevelCapOverride: a level retail never sends" : "",
                     kBroadcastPlayLevelUpEffects, sent ? "sent" : "could not be sent", viewers);
    } catch (const std::exception& error) {
        spdlog::warn("[Leveling] {}'s level-up effect ({} level {}, from {}) failed and is dropped: {}",
                     state.identity.name, name, *level, from, error.what());
    }
}
void play_leveling_type_level_up(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, const aoc::world::LevelingType& type,
                                 int64_t before, int64_t after);
void add_profession_xp_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
