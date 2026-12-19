// Out-of-line GameServer members split from artisan_xp.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


/// The experience map's fixed replication ids (protocol/emit/
/// character_replication_codec.h, ExperienceIds), made once from the
/// leveling catalog. Null -- the map's sorted places, as before C4 -- when
/// config/crafting.json's stable_xp_ids was off when first asked, or there
/// is no catalog. Read once: a connection's ids must not change under it.
const aoc::protocol::emit::ExperienceIds* GameServer::experience_ids() {
    std::call_once(experience_ids_once_, [this] {
        const auto& catalog = leveling_catalog();
        if (!crafting_settings().stable_xp_ids || catalog.empty()) {
            spdlog::info("[Leveling] The experience map goes out under its sorted places ({})",
                         catalog.empty() ? "no leveling catalog" : "config/crafting.json's stable_xp_ids is off");
            return;
        }
        experience_ids_ = aoc::protocol::emit::ExperienceIds::from(catalog);
        spdlog::info("[Leveling] The experience map goes out under fixed ids: Adventuring 1, {} other leveling types "
                     "2 to {} (their place in leveling-types.json)", experience_ids_->size(), experience_ids_->next() - 1);
    });
    return experience_ids_ && !experience_ids_->empty() ? &*experience_ids_ : nullptr;
}


/// The certification a character holds in a profession, and its record for the log: the tier it was promoted to
/// (player.character_certifications), Novice without one (9e92ffa3), or the tier AOC_CERT_OVERRIDE names --
/// the same `effective_certification` (game_server_gathering.inl) the
/// certification map sent at world entry and the gathering gate use, so the
/// cap and what the client shows agree (develop-sync, semantic S9).
const aoc::world::CertificationRecord* GameServer::held_certification(const std::string& character_id, uint64_t leveling_type) {
    return leveling_catalog().certification(effective_certification(character_id, leveling_type));
}


/// The most XP `leveling_type` holds at its certification
/// (`held_certification`, LevelingCatalog::experience_cap: Novice 48,399):
/// nothing when config/crafting.json's certification_cap is off or the type
/// or tier is not known. Our crafting (`grant_artisan_xp`), develop's
/// gathering (`finish_gathering`) and a plot station's craft
/// (StationCraftRelay::grant_experience) all grant under it, so no path
/// raises a profession past the cap the others stop at (develop-sync S9).
std::optional<int64_t> GameServer::profession_experience_cap(const std::string& character_id, uint64_t leveling_type) {
    if (!leveling_type || !crafting_settings().certification_cap) return std::nullopt;
    const auto& catalog = leveling_catalog();
    const auto* type = catalog.find(leveling_type);
    const auto* held = held_certification(character_id, leveling_type);
    return type && held ? catalog.experience_cap(*type, held->id) : std::nullopt;
}

GameServer::ArtisanXpFactor GameServer::artisan_xp_factor_of(const std::string& character_id, const aoc::world::CraftingStationRecipe& recipe) {
    ArtisanXpFactor out;
    if (!recipe.xp) return out;
    ensure_stat_design();
    const auto design = character_states_.stat_design();
    if (!design) {
        out.note = "no stat design data";
        return out;
    }
    const auto* source = catalogs_.crafting_recipes(config_.design_directory).find(recipe.id);
    if (!source) {
        out.note = fmt::format("{} ({:#x}) is not in crafting-recipes.json", recipe.name, recipe.id);
        return out;
    }
    const auto* formula = aoc::world::recipe_artisan_xp_formula(*source, *design);
    if (!formula) {
        out.note = fmt::format("{}'s profession XP names no Artisan_ formula", recipe.name);
        return out;
    }
    out.formula = formula->name;
    auto input = character_states_.sheet_input(character_id);
    if (!input) {
        out.note = "the character has no stat sheet";
        return out;
    }
    aoc::stats::StatSheet sheet(*design, std::move(*input));
    const auto factor = aoc::world::artisan_xp_factor(sheet, *formula);
    if (!factor) {
        out.note = fmt::format("{} could not be read ({})", formula->name,
                               sheet.errors().empty() ? "not a positive number" : sheet.errors().back());
        return out;
    }
    out.value = *factor;
    return out;
}


/// Whether a processing job's Duration reads the crafter's Processing Speed
/// (AOC_PROCESSING_SPEED, docs/dev-settings.md): retail's unless `off`, at
/// the starting places (start_processing_job, the Time factor of
/// `processing_rating_effects` below) and the town and plot benches
/// (`station_craft`, ProcessingJobs::set_processing_speed) alike. Read once;
/// off is said once, as a warning.
bool GameServer::processing_speed_on() {
    static const bool on = [] {
        const bool retail = aoc::config::dev_settings::choice("AOC_PROCESSING_SPEED") != "off";
        if (!retail)
            spdlog::warn("[Craft] AOC_PROCESSING_SPEED=off: a processing job takes BaseDuration x Quantity, whatever "
                         "the crafter's Processing Speed");
        return retail;
    }();
    return on;
}


/// Artisan_Crafting_<Prof>_Quality on the crafter's sheet (world::crafting_quality_bonus): 0 at rating 0, 3 at 316
/// (design/stat-curves.json CraftingQuality). A recipe of no crafting profession takes none. The made item is
/// world::crafted_quality of the base and this, as the craft window cuts the formula's sum (cvttss2si at protocol-ref;
/// features/crafting/net/station_craft.cpp crafting_quality_bonus).
double GameServer::crafting_quality_bonus(const std::string& character_id, const aoc::world::CraftingStationRecipe& recipe) {
    const auto profession = aoc::world::crafting_profession_name(recipe.profession_id);
    if (profession.empty()) return 0;
    ensure_stat_design();
    const auto design = character_states_.stat_design();
    if (!design) return 0;
    auto input = character_states_.sheet_input(character_id);
    if (!input) return 0;
    return aoc::world::crafting_quality_bonus(*design, std::move(*input), profession);
}


/// Artisan_Processing_*_Quantity, _Rarity and _Time at the job's input
/// quality, read when the job is queued (a scroll used after does not change
/// the roll, the same rule as the XP factor). A miss is the Novice job:
/// no extra unit, no upgrade, duration unscaled. The reading itself is
/// world/processing_ratings.h processing_rating_effects_on, the one the town
/// and plot benches read too (docs/crafting.md "Processing ratings at every
/// station").
aoc::world::ProcessingRatingEffects GameServer::processing_rating_effects(const std::string& character_id,
                                                             const aoc::world::CraftingStationRecipe& recipe,
                                                             uint32_t quality) {
    aoc::world::ProcessingRatingEffects effects;
    effects.upgraded_quality = aoc::world::processing_upgraded_quality(quality);
    ensure_stat_design();
    const auto design = character_states_.stat_design();
    if (!design) return effects;
    const auto* source = catalogs_.crafting_recipes(config_.design_directory).find(recipe.id);
    if (!source) return effects;
    const auto* xp = aoc::world::recipe_artisan_xp_formula(*source, *design);
    if (!xp || xp->name.find("_Processing_") == std::string::npos) return effects;
    auto input = character_states_.sheet_input(character_id);
    if (!input) return effects;
    return aoc::world::processing_rating_effects_on(*design, *xp, std::move(*input), quality);
}


/// Whether a town's or a plot's processing job rolls the crafter's Processing
/// Quantity and Rarity (AOC_BENCH_PROCESSING_RATINGS, docs/dev-settings.md):
/// retail's unless `off`, the rule the starting places roll by
/// (processing_rating_effects above) at every bench tier, Novice to Grand
/// Master (`station_craft`, ProcessingJobs::set_processing_ratings). Read
/// once; off is said once, as a warning.
bool GameServer::bench_processing_ratings_on() {
    static const bool on = [] {
        const bool retail = aoc::config::dev_settings::choice("AOC_BENCH_PROCESSING_RATINGS") != "off";
        if (!retail)
            spdlog::warn("[Processing] AOC_BENCH_PROCESSING_RATINGS=off: a town's or a plot's processing job rolls no "
                         "extra item and no upgrade, whatever the crafter's Processing Quantity and Rarity");
        return retail;
    }();
    return on;
}


/// What a factor did, for a craft's or a job's log line: nothing at 1,
/// " (artisan factor x1.1646, Artisan_Processing_Weaving_XP)" above it, and
/// why there is none when it could not be read.
std::string GameServer::artisan_xp_factor_text(const ArtisanXpFactor& factor) {
    if (!factor.note.empty()) return fmt::format(" (no artisan factor: {})", factor.note);
    if (factor.value == 1.0) return {};
    return fmt::format(" (artisan factor x{:.4f}, {})", factor.value, factor.formula);
}


/// Grants a craft's or a claim's XP (docs/crafting.md C4): `profession` to
/// `leveling_type` under the certification's cap, `adventuring` to
/// Adventuring. What it did, for the log: "Tailor +120 (0 -> 120, level 1),
/// Adventuring +25", or why not. `source` is what the telemetry books the XP under (telemetry.xp).
std::string GameServer::grant_artisan_xp(const aoc::world::CharacterSnapshot& state, uint64_t leveling_type, int64_t profession,
                             int64_t adventuring, aoc::telemetry::XpSource source) {
    const auto& settings = crafting_settings();
    const auto& catalog = leveling_catalog();
    const std::string& id = state.identity.id;
    std::string said;
    const auto say = [&said](const std::string& text) { said += (said.empty() ? "" : ", ") + text; };
    if (profession > 0) {
        const auto* type = leveling_type ? catalog.find(leveling_type) : nullptr;
        const std::string name =
            type ? aoc::world::LevelingCatalog::short_name(*type) : fmt::format("leveling type {:#x}", leveling_type);
        if (!leveling_type) {
            say(fmt::format("profession XP {} not granted: its profession names no leveling type", profession));
        } else if (!settings.grant_profession_xp) {
            say(fmt::format("{} {} not granted (grant_profession_xp is off)", name, profession));
        } else if (!stored_.leveling_restored(id)) {
            say(fmt::format("{} {} not granted: the stored progress was not read this session", name, profession));
        } else {
            const auto* held = held_certification(id, leveling_type);
            const auto cap = settings.certification_cap && type && held ? catalog.experience_cap(*type, held->id)
                                                                         : std::nullopt;
            const std::string tier = held ? held->name : std::string("its certification");
            const auto grant = character_states_.add_leveling_experience_capped(id, leveling_type, profession, cap);
            if (grant && telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(id, source, "", leveling_type, profession, grant->granted());
            if (!grant)
                say(fmt::format("{} {} not granted: the character is not in the world", name, profession));
            else if (grant->granted() == 0)
                say(fmt::format("{} +0: capped at {} ({}), {} discarded -- no entry changes", name, tier,
                                cap ? *cap : grant->before, grant->requested));
            else
                say(fmt::format("{} +{} ({} -> {}{}){}", name, grant->granted(), grant->before, grant->after,
                                type ? fmt::format(", level {}", type->level_for(grant->after)) : std::string{},
                                grant->capped && cap ? fmt::format(" -- capped at {} ({}), {} discarded", tier, *cap,
                                                                   grant->requested - grant->granted())
                                                     : std::string{}));
        }
    }
    if (adventuring > 0) {
        if (!settings.grant_adventuring_xp) {
            say(fmt::format("Adventuring {} not granted (grant_adventuring_xp is off)", adventuring));
        } else {
            bool granted = false;
            int64_t paid = adventuring;  // x the XPMultiplier (world/adventuring_experience.h)
            try {
                granted = character_states_.add_experience(id, adventuring, &paid);
            } catch (const std::exception& ex) {
                spdlog::warn("[Leveling] {}'s Adventuring +{} could not be granted: {}", state.identity.name,
                             adventuring, ex.what());
            }
            if (granted && telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(id, source, "", 0, adventuring, paid);
            say(!granted ? fmt::format("Adventuring {} not granted", adventuring)
                : paid != adventuring ? fmt::format("Adventuring +{} ({} x its XPMultiplier)", paid, adventuring)
                                      : fmt::format("Adventuring +{}", adventuring));
        }
    }
    return said.empty() ? std::string("no XP") : said;
}


/// A weapon's or a profession's clock, from `refresh_weapon_levels` when its
/// XP changed from `before` to `after`: the level-up effect for the level
/// that is, if it is higher. Retail plays both kinds (four professions and
/// Weapon_Ranged_Book 20, design generator/
/// levelup_effects_*); a type without a curve has one level and never rises.
void GameServer::play_leveling_type_level_up(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, const aoc::world::LevelingType& type,
                                 int64_t before, int64_t after) {
    if (!(type.profession() || type.weapon()) || !type.curve) return;
    play_level_up(cs, addr, client_key, state, type.id, aoc::world::LevelingCatalog::short_name(type),
                  type.level_for(std::max<int64_t>(0, before)), type.level_for(std::max<int64_t>(0, after)),
                  fmt::format(", {} -> {} experience", before, after));
}


// ---- GM commands (docs/chat-commands.md) ----

/// `!profxp <profession|all> [xp]`: shows a profession's XP and level, or
/// sets it.
void GameServer::add_profession_xp_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    (void)cs;
    table.add({"!profxp", "<profession|all> [xp]",
               "shows your XP and level in a profession (all: every one you have XP in), or sets it to xp",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   using aoc::world::LevelingCatalog;
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto& catalog = leveling_catalog();
                   if (catalog.professions().empty())
                       return in.reply("No professions: design/leveling-types.json was not read");
                   if (in.empty()) return in.reply("Usage: !profxp <profession|all> [xp], e.g. !profxp weaver 3550");
                   static constexpr uint32_t kMost = 1'000'000;
                   std::optional<uint32_t> value;
                   size_t words = in.size();
                   if (in.size() > 1 && in.number(in.size() - 1)) {
                       value = in.number(in.size() - 1);
                       --words;
                   }
                   const std::string named = in.join(0, words);
                   const bool all = aoc::world::CraftingRecipes::key(named) == "all";
                   std::vector<const aoc::world::LevelingType*> chosen;
                   if (all) {
                       for (const auto& profession : catalog.professions()) chosen.push_back(catalog.find(profession.id));
                   } else {
                       // A recipe's profession ("weaving") names its leveling
                       // type; else the leveling type's own name ("weaver").
                       const auto word = aoc::world::CraftingRecipes::key(named);
                       for (const auto& recipe : crafting_recipes().recipes())
                           if (aoc::world::CraftingRecipes::key(recipe.profession) == word)
                               if (const auto* type =
                                       catalog.find(crafting_recipes().leveling_type_of(recipe.profession_id))) {
                                   chosen.push_back(type);
                                   break;
                               }
                       if (chosen.empty()) chosen = catalog.professions_named(named);
                   }
                   if (chosen.empty()) {
                       std::string names;
                       for (const auto& profession : catalog.professions())
                           names += (names.empty() ? "" : ", ") + LevelingCatalog::short_name(profession);
                       return in.reply("No profession is called \"" + named + "\"; one of: " + names + ", or all");
                   }
                   if (chosen.size() > 1 && !all) {
                       std::string names;
                       for (const auto* type : chosen) names += (names.empty() ? "" : ", ") + LevelingCatalog::short_name(*type);
                       return in.reply("\"" + named + "\" names several: " + names);
                   }
                   const auto earned = [&](uint64_t type) {
                       const auto it = state->leveling_experience.find(type);
                       return it == state->leveling_experience.end() ? int64_t{0} : it->second;
                   };
                   const auto cap_text = [&](const aoc::world::LevelingType& type) {
                       const auto* held = held_certification(state->identity.id, type.id);
                       const auto cap = held ? catalog.experience_cap(type, held->id) : std::nullopt;
                       return cap ? fmt::format("{} caps it at {}", held->name, *cap) : std::string("no cap known");
                   };
                   if (!value) {
                       size_t at_zero = 0;
                       for (const auto* type : chosen) {
                           const auto xp = earned(type->id);
                           if (all && xp == 0) {
                               ++at_zero;
                               continue;
                           }
                           in.reply(fmt::format("{}: {} XP, level {} ({})", LevelingCatalog::short_name(*type), xp,
                                                type->level_for(std::max<int64_t>(0, xp)), cap_text(*type)));
                       }
                       if (all) in.reply(fmt::format("{} profession(s) at 0 XP", at_zero));
                       return;
                   }
                   if (*value > kMost) return in.reply(fmt::format("The XP is 0 to {}", kMost));
                   if (!stored_.leveling_restored(state->identity.id))
                       in.reply("Your stored progress was not read this session: this is not stored");
                   for (const auto* type : chosen) {
                       const auto before = earned(type->id);
                       character_states_.set_leveling_experience(state->identity.id, type->id, *value);
                       spdlog::info("[Leveling] A game master sets {}'s {} to {} experience, from {} (!profxp)",
                                    state->identity.name, LevelingCatalog::short_name(*type), *value, before);
                       if (!all) {
                           const auto* held = held_certification(state->identity.id, type->id);
                           const auto cap = held ? catalog.experience_cap(*type, held->id) : std::nullopt;
                           in.reply(fmt::format("{} is at {} XP now, level {}{}", LevelingCatalog::short_name(*type),
                                                *value, type->level_for(*value),
                                                cap && *value >= *cap
                                                    ? fmt::format(" -- at or above {}'s cap of {}: grants add nothing",
                                                                  held->name, *cap)
                                                    : std::string{}));
                       }
                   }
                   if (all) in.reply(fmt::format("Every profession ({}) is at {} XP now", chosen.size(), *value));
               }});
}
