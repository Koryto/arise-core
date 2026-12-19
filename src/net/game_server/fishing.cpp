// Out-of-line GameServer members split from fishing.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/fishing/fishing_wire.h"

const aoc::world::fishing::FishingCatalog* GameServer::fishing_catalog() {
    if (!fishing_catalog_tried_) {
        fishing_catalog_tried_ = true;
        const auto path = config_.design_directory / "fishing.json";
        try {
            fishing_catalog_.emplace(aoc::world::fishing::FishingCatalog::load(path));
            const auto& c = *fishing_catalog_;
            size_t cachedb_rods = 0;
            for (const auto& rod : c.rods()) cachedb_rods += rod.tier_from_cachedb ? 1 : 0;
            spdlog::info("[Fishing] design/fishing.json: {} interactions, {} regions, {} ZOIs, {} rods ({} tiers from "
                         "CacheDB), {} conditions, reel {:.4f}s, LoopEnd {:.6f}, AbilityEnd {:.6f}",
                         c.interaction_count(), c.region_count(), c.zoi_count(), c.rod_count(), cachedb_rods,
                         c.conditions().size(), c.reel_seconds(), c.section("LoopEnd"), c.section("AbilityEnd"));
        } catch (const std::exception& ex) {
            spdlog::warn("[Fishing] design/fishing.json could not be read ({}): Cast Fishing Pole is refused", ex.what());
        }
    }
    return fishing_catalog_ ? &*fishing_catalog_ : nullptr;
}

const aoc::world::WaterVolumes* GameServer::water_volumes() {
    if (!water_volumes_tried_) {
        water_volumes_tried_ = true;
        const auto path = config_.design_directory / "water-volumes.json";
        try {
            water_volumes_.emplace(aoc::world::WaterVolumes::load(path));
            using Kind = aoc::world::WaterBox::Kind;
            spdlog::info("[Fishing] design/water-volumes.json: {} water boxes ({} swim, {} sea, {} anti): a cast needs "
                         "water within config/fishing.json water_reach_cm of the player", water_volumes_->size(),
                         water_volumes_->count(Kind::Swim), water_volumes_->count(Kind::Sea),
                         water_volumes_->count(Kind::Anti));
        } catch (const std::exception& ex) {
            spdlog::warn("[Fishing] design/water-volumes.json could not be read ({}): a cast's water is asked of the "
                         "navmesh's water floors, and where there is no navmesh it is not checked", ex.what());
        }
    }
    return water_volumes_ ? &*water_volumes_ : nullptr;
}

const aoc::world::fishing::FishingSettings& GameServer::fishing_settings() {
    const auto now = std::chrono::steady_clock::now();
    if (fishing_settings_ && now < fishing_settings_checked_ + std::chrono::seconds(2)) return *fishing_settings_;
    fishing_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "fishing.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (fishing_settings_ && stamp == fishing_settings_written_) return *fishing_settings_;
    fishing_settings_written_ = stamp;
    std::vector<std::string> warnings;
    bool missing = false;
    try {
        fishing_settings_ = aoc::world::fishing::FishingSettings::load(path, &warnings, &missing);
    } catch (const std::exception& ex) {
        spdlog::warn("[Fishing] {} could not be read ({}); {}", path.string(), ex.what(),
                     fishing_settings_ ? "the switches read before stay" : "the defaults apply");
        if (!fishing_settings_) fishing_settings_.emplace();
        return *fishing_settings_;
    }
    for (const auto& warning : warnings) spdlog::warn("[Fishing] config/fishing.json: {}", warning);
    spdlog::info("[Fishing] config/fishing.json {}: {}", missing ? "is missing, the defaults apply" : "read",
                 fishing_settings_->describe());
    return *fishing_settings_;
}

bool GameServer::fishing_water_check() {
    static const bool on = aoc::config::dev_settings::choice("AOC_FISHING_WATER") != "off";
    return on;
}

aoc::world::fishing::WaterProbe GameServer::fishing_water_near(const ClientState& cs, std::optional<double> reach_cm) {
    namespace fishing = aoc::world::fishing;
    if (!cs.position_current) return {};
    const auto at = *cs.position_current;
    const auto& settings = fishing_settings();
    const double reach = reach_cm.value_or(settings.water_reach_cm);
    if (const auto* water = water_volumes()) {
        const double feet = at[2] - aoc::world::kPlayerStandingHeightCm;
        const auto ground = aoc::world::water_ground_for(&terrain(), &node_platforms(), at[0], at[1], feet);
        return fishing::probe_water_near(*water, at[0], at[1], feet, reach, settings.water_window(),
                                         ground ? &*ground : nullptr);
    }
    const auto& nav = nav_mesh();
    auto probe = fishing::probe_water_ahead(at[0], at[1], cs.facing_deg, reach, fishing::kWaterProbeStepCm,
                                            [&](double x, double y) {
                                                return nav.water_near({x, y, at[2]}, fishing::kWaterProbeRadiusCm, reach);
                                            });
    probe.source = nav.empty() ? fishing::WaterSource::None : fishing::WaterSource::Navmesh;
    return probe;
}

std::string GameServer::fishing_water_unknown_why() {
    if (!water_volumes_ && nav_mesh().empty())
        return "neither design/water-volumes.json nor a navmesh (terrain/verra-nav) is loaded";
    return nav_mesh().empty() ? "no navmesh is loaded (terrain/verra-nav)" : "the navmesh holds no tile there yet";
}

std::string GameServer::fishing_water_found(const aoc::world::fishing::WaterProbe& probe, double feet_z) {
    namespace fishing = aoc::world::fishing;
    std::string found = fmt::format("{:.1f} m away", probe.distance_cm / 100.0);
    if (probe.surface_z) {
        const double dz = *probe.surface_z - feet_z;
        found += dz <= 0 ? fmt::format(", its surface {:.1f} m under the feet", -dz / 100.0)
                         : fmt::format(", its surface {:.1f} m over the feet", dz / 100.0);
    }
    if (probe.sea) found += ", the sea";
    if (probe.fishing_id) {
        const auto* catalog = fishing_catalog();
        const auto* named = catalog ? catalog->interaction(probe.fishing_id) : nullptr;
        found += fmt::format(", FishingDataId {:#x}{}", probe.fishing_id, named ? " (" + named->name + ")" : std::string());
    } else if (probe.found == fishing::WaterAhead::Water && fishing::water_table(probe) == fishing::WaterTable::Region) {
        found += ", no FishingDataId: the region's table";   // #1776
    }
    return found + " (" + fishing::water_source_name(probe.source) + ")";
}

std::string GameServer::fishing_water_missed(const ClientState& cs) {
    const auto* water = water_volumes();
    if (!water || !cs.position_current) return {};
    const auto at = *cs.position_current;
    const auto& settings = fishing_settings();
    const double feet = at[2] - aoc::world::kPlayerStandingHeightCm;
    const auto ground = aoc::world::water_ground_for(&terrain(), &node_platforms(), at[0], at[1], feet);
    const auto miss = water->why_no_water(at[0], at[1], feet, settings.water_reach_cm, settings.water_window(),
                                          ground ? &*ground : nullptr);
    return ": " + aoc::world::fishing::water_miss_text(miss, feet, settings.water_window(),
                                                       aoc::world::water_floor_name(terrain(), &node_platforms(), miss.x, miss.y));
}

bool GameServer::fishing_owns_use(const std::string& client_key) const { return fishing_runs_.count(client_key) != 0; }

uint32_t GameServer::fishing_level(const aoc::world::CharacterSnapshot& state) {
    return level_on(state, aoc::world::fishing::kFishingLevelingType);
}

void GameServer::add_fishing_tree_ranks(const aoc::world::CharacterSnapshot& state,
                            std::vector<aoc::abilities::SkillGrant>& reachable,
                            std::vector<aoc::abilities::SkillGrant>& every) {
    if (!fishing_settings().grant_fishing_tree) return;
    const auto& catalog = skill_tree_catalog();
    const auto* tree = catalog.find("Fishing");
    if (!tree) {
        if (!fishing_tree_missing_said_)
            spdlog::warn("[Fishing] design/skill-trees.json has no tree named Fishing: Cast Fishing Pole is granted "
                         "to nobody");
        fishing_tree_missing_said_ = true;
        return;
    }
    const auto level = static_cast<int>(level_on(state, tree->leveling_type));
    auto granted = catalog.automatic_ranks_for_weapon("Fishing", level);
    auto all = catalog.automatic_ranks_for_weapon("Fishing", std::numeric_limits<int>::max());
    spdlog::debug("[Fishing] {} is owed {} of the Fishing tree's {} automatic ranks at Fishing level {}",
                  state.identity.name, granted.size(), all.size(), level);
    reachable.insert(reachable.end(), granted.begin(), granted.end());
    every.insert(every.end(), all.begin(), all.end());
}

std::optional<bool> GameServer::fishing_requirement(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                        const aoc::abilities::AbilityDefinition& definition) {
    if (definition.id != aoc::world::fishing::kEconomyFishingCast) return std::nullopt;
    (void)client_key;
    try {
        const auto inventory = inventory_repository().load(state.identity.id);
        if (!inventory) {
            spdlog::info("[Fishing] {} cannot fish: no inventory is stored", state.identity.name);
            return false;
        }
        const auto worn = inventory->equipment.find(aoc::items::EquipSlot::FishingRod);
        if (worn == inventory->equipment.end()) {
            spdlog::info("[Fishing] {} cannot fish: no rod in slot 35", state.identity.name);
            return false;
        }
        if (worn->second.creation && worn->second.creation->durability <= 0.0f) {
            spdlog::info("[Fishing] {} cannot fish: the {} is broken (durability 0)", state.identity.name,
                         item_display_name(worn->second.variant.item_id));
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[Fishing] {} cannot fish: the equipment could not be read ({})", state.identity.name, ex.what());
        return false;
    }
}

void GameServer::start_fishing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, const aoc::protocol::emit::AbilityTrigger& trigger) {
    namespace fishing = aoc::world::fishing;
    const auto pressed = std::chrono::steady_clock::now();
    // `begin_animation` held the character for the montage's whole 23.9 s; the session is not that busy (retail
    // Sprinted 4 s after a catch, Fishing Level up 39 pkt14972, and kept fishing). And `release_cast` must not
    // jump this use to its branch: LoopEnd is the session's own, on its own clock.
    cs.animation_free_at = cs.ability_start = pressed;
    cs.cast_released = true;
    const auto& name = state.identity.name;
    const auto& settings = fishing_settings();
    // The client's own prediction is answered with its end; nothing else was sent for it.
    const auto refuse_press = [&](const std::string& why) {
        spdlog::info("[Fishing] {} cannot fish: {}", name, why);
        note_refusal(client_key, name, "Economy_FishingCast", aoc::abilities::Refusal::Requirement, why);
        end_refused_trigger(cs, addr, client_key, trigger.client_instance_id);
        if (cs.last_trigger_ability == fishing::kEconomyFishingCast) { cs.last_trigger_instance = 0; cs.last_trigger_live = false; }
    };

    if (const auto running = fishing_runs_.find(client_key); running != fishing_runs_.end()) {
        if (running->second.session.phase == fishing::Phase::Ending) {
            // The end jump went out, its item has not: delete the old item via ability_ended
            // instead of ServerCasts::ended (Montage=null, DefaultGroup), which would kill this
            // new predicted cast on the client before confirm_fishing_cast arrives (#2058).
            const auto instance = cs.last_trigger_instance;
            const bool live = cs.last_trigger_live;   // instance 0 is a real use (predicted_use_end.h)
            (void)cs.server_casts.take(fishing::kEconomyFishingCast);
            finish_fishing_end(cs, addr, client_key);
            cs.last_trigger_instance = instance;
            cs.last_trigger_live = live;
        } else {
            if (settings.second_press_ends) {
                spdlog::info("[Fishing] {} pressed Cast Fishing Pole again (animation {}): the session ends",
                             name, trigger.animation_index);
                end_fishing(cs, addr, client_key, "pressed again");
            } else {
                spdlog::info("[Fishing] {} pressed Cast Fishing Pole again: the session goes on "
                             "(config/fishing.json second_press_ends is off)", name);
            }
            // The press itself is not a new use: its predicted instance ends (INFERRED, no capture).
            end_refused_trigger(cs, addr, client_key, trigger.client_instance_id);
            if (cs.last_trigger_ability == fishing::kEconomyFishingCast) { cs.last_trigger_instance = 0; cs.last_trigger_live = false; }
            return;
        }
    }
    // The client picks the AbilityEnd variant when it sees Fishing_Buff on itself (the record's second montage
    // variant); with no session here that buff is stale, and the press is answered with its end.
    if (trigger.animation_index == 1) {
        hide_effect(cs, addr, client_key, fishing::kFishingBuff);
        return refuse_press("the press asked to end a session this server is not running");
    }
    // One DefaultGroup use at a time with the sport cast (config/sport-fishing.json exclusive_with_afk): a sport
    // cast still waiting is replaced, a sport fish on the line refuses the press (sport_fishing.inl).
    if (const auto sport = sport_fishing_afk_press(cs, client_key)) return refuse_press(*sport);
    if (!settings.enabled) return refuse_press("fishing is switched off (config/fishing.json)");
    const auto* catalog = fishing_catalog();
    if (!catalog) return refuse_press("design/fishing.json is not loaded");
    if (!cs.ability_sync) return refuse_press("ability replication is off for this connection");
    if (!cs.position_current) return refuse_press("its position is not known yet");
    const auto& loot = creature_loot();
    if (!loot.has_zone_maps()) return refuse_press("design/creature-zones.json is not loaded: no region to fish in");
    const auto at = *cs.position_current;
    const auto zone = loot.zone_at(at[0], at[1], at[2]);
    const auto* zoi = catalog->zoi(zone.zoi_id);
    const std::string zoi_name = zone.zoi && !zone.zoi->name.empty() ? zone.zoi->name
                               : zoi && !zoi->name.empty()           ? zoi->name
                               : fmt::format("{:#x}", zone.zoi_id);
    std::string region = zoi ? zoi->region : std::string();
    if (region.empty())
        return refuse_press(fmt::format("{} has no fishing region (no ZOI painted there, or one design/fishing.json "
                                        "gives no region)", zone.zoi_id ? zoi_name : std::string("this spot")));
    if (settings.refuses_region(region))
        return refuse_press(fmt::format("{} is {}, which config/fishing.json refuses (refuse_regions)", zoi_name,
                                        catalog->region_name(region)));
    const auto* water = catalog->interaction_for(region, settings.water);
    if (!water) return refuse_press(fmt::format("design/fishing.json has no interaction for {}", region));
    const auto* interaction = gathering_catalog().interaction(water->id);
    if (!interaction)
        return refuse_press(fmt::format("{} ({:#x}) is not in design/gathering-records.json", water->name, water->id));
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        return refuse_press(fmt::format("the equipment could not be read ({})", ex.what()));
    }
    if (!inventory) return refuse_press("no inventory is stored");
    auto started = aoc::world::Gathering::start_interaction(*interaction, inventory->equipment, synchronized_seconds());
    if (!started.started) return refuse_press("no rod in slot 35");
    const auto rod = started.session.tool;
    if (rod.creation && rod.creation->durability <= 0.0f) return refuse_press("the rod is broken (durability 0)");
    // Water near (AOC_FISHING_WATER, docs/fishing.md "Where you can fish"): with no water within water_reach_cm the press
    // is refused (no_water_refuses_press; asked for: "only usable within 10-15 meters of water") with the client's own
    // "Cast hit invalid fishing location." -- no confirmation, cooldown, buff, rod wear or catch, and the predicted use
    // ended. With no_water_refuses_press off the cast starts and fails once its lure is down (INFERRED retail: a lure in
    // no AWaterVolume fails the gathering, Economy_Fishing_Cast_Fail's CastFail). Where neither retail's water volumes
    // nor the navmesh can say, it fishes as before.
    std::optional<fishing::WaterProbe> lure_water;
    const double feet = at[2] - aoc::world::kPlayerStandingHeightCm;
    if (fishing_water_check()) {
        lure_water = fishing_water_near(cs);
        if (lure_water->found == fishing::WaterAhead::Unknown) {
            spdlog::info("[Fishing] {}'s cast is not checked for water: {} ({} of {} points unanswered)", name,
                         fishing_water_unknown_why(), lure_water->unknown, lure_water->samples);
        } else if (lure_water->found == fishing::WaterAhead::Dry && settings.no_water_refuses_press) {
            std::string line;
            if (settings.no_water_callout)
                line = send_fishing_callout(cs, client_key, settings.no_water_text)
                    ? fmt::format(" (\"{}\" shown)", settings.no_water_text)
                    : std::string(" (the no-water line could not be sent)");
            return refuse_press(fmt::format("no water within {:.0f} m{} ({}){}{}", settings.water_reach_cm / 100.0,
                                            lure_water->source == fishing::WaterSource::Navmesh ? " ahead" : "",
                                            fishing::water_source_name(lure_water->source),
                                            fishing_water_missed(cs), line));
        }
        // Retail fishes the interaction the water itself names: the AWaterVolume.FishingDataId the lure lands in
        // (docs/fishing.md "Where you can fish"); the ZOI's region above is only the guess for when no volume answers.
        // A volume that saves none (891 of the 5,204, 308 of them the sea's) names no interaction: a lake's or a
        // river's fishes the ZOI region's table found above, as every cast did before #980 (#1776, the owner's
        // "retail or better"); the sea's is refused with the no-water line -- there is no saltwater AFK table in the
        // data and the sea's ids name lake tables (#980). fishing::water_table decides.
        if (lure_water->found == fishing::WaterAhead::Water && lure_water->source == fishing::WaterSource::Volumes) {
            const auto table = fishing::water_table(*lure_water);
            if (table == fishing::WaterTable::Refused) {
                std::string line;
                if (settings.no_water_callout)
                    line = send_fishing_callout(cs, client_key, settings.no_water_text)
                        ? fmt::format(" (\"{}\" shown)", settings.no_water_text)
                        : std::string(" (the no-water line could not be sent)");
                return refuse_press(fmt::format("the water {} names no FishingDataId: nothing to fish there{}",
                                                fishing_water_found(*lure_water, feet), line));
            }
            if (table == fishing::WaterTable::Named) {
                const auto* named = catalog->interaction(lure_water->fishing_id);
                const auto* named_interaction = named ? gathering_catalog().interaction(named->id) : nullptr;
                if (!named_interaction)
                    return refuse_press(fmt::format("the water's FishingDataId {:#x} is not in design/fishing.json and "
                                                    "design/gathering-records.json", lure_water->fishing_id));
                if (named_interaction != interaction) {
                    interaction = named_interaction;
                    region = named->region;
                    started = aoc::world::Gathering::start_interaction(*interaction, inventory->equipment, synchronized_seconds());
                    if (!started.started) return refuse_press("no rod in slot 35");
                }
            }
        }
    }

    FishingRun run;
    run.client_instance_id = trigger.client_instance_id;
    run.pressed_at = pressed;
    run.rod_checked_at = pressed;
    run.node = started.session.node;
    // The roll's subject in the [Gathering] lines, and no foliage component to look for at the grant.
    run.node.foliage_name = interaction->name;
    run.node.target_foliage_state = 0;
    apply_gathering_duration_formula(run.node, state.identity.id, name, "Fishing");
    auto& s = run.session;
    s.client_key = client_key;
    s.character_id = state.identity.id;
    s.character_name = name;
    s.interaction_id = interaction->id;
    s.interaction_name = interaction->name;
    s.zoi_id = zone.zoi_id;
    s.zoi_name = zoi_name;
    s.region = region;
    s.rod_instance_id = rod.id;
    s.rod_item_id = rod.variant.item_id;
    s.rod_name = item_display_name(rod.variant.item_id);
    s.rod_durable = rod.creation.has_value();
    s.rod_start = s.rod_now = rod.creation ? rod.creation->durability : 0.0f;
    run.rod_durability = rod.creation ? rod.creation->durability : 1.0f;
    // The two tiers the tier tables compare (world/fishing/fishing_roll.h).
    s.player_tier = settings.certification_gate
        ? leveling_catalog().tier_of(effective_certification(state.identity.id, fishing::kFishingLevelingType)).value_or(0)
        : 4;
    if (const auto* known_rod = catalog->rod(rod.variant.item_id)) {
        s.rod_tier = known_rod->certification_tier;
    } else {
        std::string record;
        try { record = design_catalogs().definitions.at(rod.variant.item_id).name; } catch (const std::exception&) {}
        s.rod_tier = fishing::FishingCatalog::tier_from_name(record);
        spdlog::info("[Fishing] {}'s rod {:#x} ({}) is not in design/fishing.json: tier {} by its name", name,
                     rod.variant.item_id, record.empty() ? std::string("no record") : record, s.rod_tier);
    }
    if (!fishing::paying_tier(s.player_tier, s.rod_tier)) {
        const std::string callout = "Your Fishing certification is too low for this rod.";
        const std::string line = send_fishing_callout(cs, client_key, callout)
            ? fmt::format(" (\"{}\" shown)", callout)
            : std::string(" (the certification line could not be sent)");
        return refuse_press(fmt::format("{} is tier {} but the Fishing certification is tier {}: no tier table will pay "
                                        "(retail rule: certification >= N and rod == N; AOC_CERT_OVERRIDE=Fishing:<tier> to test){}",
                                        s.rod_name, s.rod_tier, s.player_tier, line));
    }

    if (!confirm_fishing_cast(cs, addr, client_key, run)) {
        end_refused_trigger(cs, addr, client_key, trigger.client_instance_id);
        if (cs.last_trigger_ability == fishing::kEconomyFishingCast) { cs.last_trigger_instance = 0; cs.last_trigger_live = false; }
        return;
    }
    // The 1 s cooldown, with the confirmation as retail's (pkt93 carries both in one block): replicate_cooldown
    // would wait for the cast end (4.35 s) first, which is a cast's rule, not this one's.
    replicate_cooldown(cs, addr, client_key, state, fishing::kEconomyFishingCast);
    if (const auto owed = cs.cooldowns.find(fishing::kEconomyFishingCast);
        owed != cs.cooldowns.end() && owed->second.due_at > 0.0)
        start_cooldown(cs, addr, client_key, fishing::kEconomyFishingCast, "Economy_FishingCast");
    // Fishing_Buff with no clock (FLT_MAX), for the whole session; not an engine effect, so the entry must not
    // follow one or expire_shown_buffs would take it off on the next heartbeat.
    aoc::abilities::AbilityEffect buff;
    buff.id = catalog->buff_effect_id() ? catalog->buff_effect_id() : fishing::kFishingBuff;
    buff.name = catalog->buff_name().empty() ? std::string("Fishing_Buff") : catalog->buff_name();
    show_effect(cs, addr, client_key, state, buff, 0.0, /*endless=*/true);
    if (const auto shown = cs.shown_buffs.find(buff.id); shown != cs.shown_buffs.end()) shown->second.follows = false;

    const double now = synchronized_seconds();
    const double extra = fishing::Clock::extra_wait(fishing_rng_, settings.loop_chance_percent,
                                                    settings.loop_evaluations_per_second);
    s.started_at = now;
    fishing::Clock::schedule(s, now, run.node.duration_s, extra);
    // A dry cast fails before any bite could come.
    if (lure_water && lure_water->found == fishing::WaterAhead::Dry)
        run.cast_fails_at = std::min(now + settings.no_water_fail_seconds, s.loop_complete_at);
    std::string water_note = "water not checked (" + fishing_water_unknown_why() + ")";
    if (!lure_water)
        water_note = "water not checked (AOC_FISHING_WATER off)";
    else if (lure_water->found == fishing::WaterAhead::Water)
        water_note = "water " + fishing_water_found(*lure_water, feet);
    else if (run.cast_fails_at)
        water_note = fmt::format("NO water within {:.0f} cm ({}){}: the cast fails in {:.2f}s (no_water_refuses_press off)",
                                 settings.water_reach_cm, fishing::water_source_name(lure_water->source),
                                 fishing_water_missed(cs), *run.cast_fails_at - now);
    spdlog::info("[Fishing] {} casts into {} ({}, ZOI {}) at ({:.0f},{:.0f},{:.0f}) facing {:.0f}: rod {} tier {} "
                 "durability {}, Fishing level {} certification tier {}; {}; cycle 1 in {:.2f}s + {:.2f}s (item {}, "
                 "counter {})",
                 name, s.interaction_name, catalog->region_name(region), zoi_name, at[0], at[1], at[2], cs.facing_deg,
                 s.rod_name, s.rod_tier,
                 s.rod_durable ? fmt::format("{:.1f}", s.rod_start) : std::string("none (no wear)"),
                 fishing_level(state), s.player_tier, water_note, run.node.duration_s, extra, run.item_id,
                 run.last.animation_counter);
    fishing_runs_[client_key] = std::move(run);
}

bool GameServer::confirm_fishing_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run) {
    namespace emit = aoc::protocol::emit;
    namespace fishing = aoc::world::fishing;
    // One entry per ability, as confirm_ability keeps it.
    end_ability(cs, addr, client_key, fishing::kEconomyFishingCast);
    // Delete any prior AFK fishing item left in ReplicatedActiveAbilities by ServerCasts::ended
    // before adding the new one (matching retail confirm_tank_pkt93's deleted: [prev_rid], #2014).
    if (const auto stale = stale_fishing_items_.find(client_key); stale != stale_fishing_items_.end()) {
        const auto [comp_guid, stale_item] = stale->second;
        stale_fishing_items_.erase(stale);
        if (cs.ability_sync && comp_guid && comp_guid == ability_component_guid(client_key) && stale_item) {
            try {
                const auto del = emit::ActiveAbilityCodec::ability_ended(comp_guid, ++cs.ability_array_key, stale_item);
                (void)send_reliable_blocks(cs, addr, client_key, kPawnChannel, del);
            } catch (const std::exception&) {
            }
        }
    }
    const auto montage = montage_reference(cs, addr, client_key, cast_sections().montage("Economy_FishingCast", 0));
    if (montage.empty())
        spdlog::warn("[Fishing] {}: the fishing montage could not be exported; the cast plays no animation",
                     run.session.character_name);
    run.item_id = ++cs.ability_item_id;
    const auto item = fishing::fishing_confirmation(run.item_id, pawn_reference(client_key), montage,
                                                    ++cs.animation_counter);
    const uint32_t key = ++cs.ability_array_key;
    try {
        const auto block = emit::ActiveAbilityCodec::active_ability(ability_component_guid(client_key), key,
                                                                   run.item_id, item);
        if (!send_reliable_blocks(cs, addr, client_key, kPawnChannel, block)) {
            spdlog::warn("[Fishing] The confirmation for {} could not be sent", client_key);
            return false;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Fishing] The confirmation for {} was not built: {}", client_key, ex.what());
        return false;
    }
    cs.active_ability_items[fishing::kEconomyFishingCast] = run.item_id;
    run.last = item;
    // So that whatever ends this use -- the session's own end or any other path -- ends it as retail does:
    // the item again with no montage (net/server_cast.h).
    cs.server_casts.remember(fishing::kEconomyFishingCast, run.item_id, item);
    // The players watching the angler see it cast, as for any ability use (game_server_abilities.inl confirm_ability;
    // docs/remote-players.md "Casts"). Step 0: the montage confirmed above. The end goes out in end_ability.
    remote_players_.cast_started(clients_, cs.char_id, "Economy_FishingCast", 0, item, 0);
    spdlog::info("[Fishing] Cast Fishing Pole confirmed to {} as item {} (key {}, counter {}, montage {:#x}, "
                 "CastDuration 0)", client_key, run.item_id, key, item.animation_counter, montage.object_id);
    return true;
}

bool GameServer::send_fishing_item(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run,
                       float position, const char* section) {
    namespace emit = aoc::protocol::emit;
    namespace fishing = aoc::world::fishing;
    const auto item = fishing::fishing_jump(run.last, position, ++cs.animation_counter);
    const uint32_t key = ++cs.ability_array_key;
    bool sent = false;
    try {
        const auto block = emit::ActiveAbilityCodec::active_ability(ability_component_guid(client_key), key,
                                                                   run.item_id, item);
        sent = send_reliable_blocks(cs, addr, client_key, kPawnChannel, block);
    } catch (const std::exception& ex) {
        spdlog::warn("[Fishing] The {} jump for {} was not built: {}", section, client_key, ex.what());
    }
    if (!sent) spdlog::warn("[Fishing] The {} jump could not be sent to {}", section, client_key);
    run.last = item;
    cs.server_casts.remember(fishing::kEconomyFishingCast, run.item_id, item);
    // The watchers are told where the montage has got to (release_cast does the same for an ordinary cast).
    remote_players_.cast_jumped(clients_, cs.char_id, "Economy_FishingCast", 0, item, 0);
    return sent;
}

float GameServer::fishing_section(std::string_view section) {
    namespace fishing = aoc::world::fishing;
    if (const auto* catalog = fishing_catalog(); catalog && catalog->has_section(section))
        return catalog->section(section);
    if (section == "LoopEnd") return fishing::kLoopEndSection;
    if (section == "CastFail") return fishing::kCastFailSection;
    return fishing::kAbilityEndSection;
}

void GameServer::tick_fishing() {
    namespace fishing = aoc::world::fishing;
    if (fishing_runs_.empty()) return;
    const auto& settings = fishing_settings();
    std::vector<std::string> keys;
    keys.reserve(fishing_runs_.size());
    for (const auto& [key, run] : fishing_runs_) keys.push_back(key);
    for (const auto& client_key : keys) {
        auto found = fishing_runs_.find(client_key);
        if (found == fishing_runs_.end()) continue;
        auto& run = found->second;
        auto* cs = clients_.find(client_key);
        // A session whose connection, pawn or character is gone ends with nothing on the wire: there is no
        // client left to tell.
        const auto drop = [&](const char* why) {
            spdlog::info("[Fishing] {}'s session dropped ({}) after {} cast(s): {} fish, {} Fishing XP",
                         run.session.character_name, why, run.session.cycles, run.session.catches,
                         run.session.fishing_xp);
            fishing_runs_.erase(client_key);
            stale_fishing_items_.erase(client_key);
        };
        if (!cs || cs->phase < ClientState::CONNECTED) { drop("the connection is gone"); continue; }
        // Whose seat it is and whether they are dead, every pass of every run: read off the seat, not a whole snapshot's
        // copy (perf on the live server, 2026-11-04). A result, which wants the whole character, copies one.
        struct Angler { bool same; bool dead; };
        const auto state = character_states_.read(client_key, [&](const aoc::world::Character& character) {
            return Angler{character.identity().id == run.session.character_id, character.dead()};
        });
        if (!state || !state->same) { drop("another character"); continue; }
        if (const auto entry = cs->active_ability_items.find(fishing::kEconomyFishingCast);
            entry == cs->active_ability_items.end() || entry->second != run.item_id) {
            drop("the use's item is gone (a new pawn?)");
            continue;
        }
        const auto steady = std::chrono::steady_clock::now();
        const double now = synchronized_seconds();
        // The rod, once a second (the stored inventory is a database read): still worn, and how worn.
        if (run.session.phase != fishing::Phase::Ending && steady - run.rod_checked_at >= std::chrono::seconds(1)) {
            run.rod_checked_at = steady;
            try {
                if (const auto inventory = inventory_repository().load(run.session.character_id)) {
                    const auto worn = inventory->equipment.find(aoc::items::EquipSlot::FishingRod);
                    run.rod_worn = worn != inventory->equipment.end() && worn->second.id == run.session.rod_instance_id;
                    if (run.rod_worn && worn->second.creation) run.rod_durability = worn->second.creation->durability;
                }
                run.rod_read_failed = false;
            } catch (const std::exception& ex) {
                if (!run.rod_read_failed)
                    spdlog::warn("[Fishing] {}'s rod could not be read ({}); the last reading stands",
                                 run.session.character_name, ex.what());
                run.rod_read_failed = true;
            }
        }
        fishing::Conditions conditions;
        conditions.dead = state->dead;
        const auto grace = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(settings.cancel_move_grace_seconds));
        conditions.moving = aoc::abilities::moving(cs->last_moved_at, steady) && cs->last_moved_at > run.pressed_at + grace;
        conditions.in_combat = player_in_combat(client_key);
        conditions.rod_worn = run.rod_worn;
        conditions.rod_durability = run.rod_durability;
        conditions.enabled = settings.enabled;
        const auto due = fishing::Clock::due(run.session, conditions, settings, now);
        // A cast with no water ahead fails once its lure is down, unless something ended it first.
        if (run.cast_fails_at && due.step != fishing::Step::End && run.session.phase == fishing::Phase::Waiting &&
            now >= *run.cast_fails_at) {
            fail_dry_cast(*cs, cs->addr, client_key, run);
            continue;
        }
        switch (due.step) {
        case fishing::Step::None:
            break;
        case fishing::Step::End:
            end_fishing(*cs, cs->addr, client_key, due.reason, due.section);
            break;
        case fishing::Step::LoopComplete:
            fishing_loop_complete(*cs, cs->addr, client_key, run);
            break;
        case fishing::Step::Result:
            if (const auto whole = character_states_.snapshot(client_key)) fishing_result(*cs, cs->addr, client_key, run, *whole);
            break;
        case fishing::Step::EndItem:
            finish_fishing_end(*cs, cs->addr, client_key);
            break;
        }
    }
}

void GameServer::fail_dry_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run) {
    run.cast_fails_at.reset();
    const auto& settings = fishing_settings();
    std::string line;
    if (settings.no_water_callout)
        line = send_fishing_callout(cs, client_key, settings.no_water_text)
            ? fmt::format(" (\"{}\" shown)", settings.no_water_text)
            : std::string(" (the no-water line could not be sent)");
    spdlog::info("[Fishing] {}'s lure lands in no water: the cast fails{}", run.session.character_name, line);
    end_fishing(cs, addr, client_key, "no water ahead", "CastFail");
}

void GameServer::fishing_loop_complete(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run) {
    namespace fishing = aoc::world::fishing;
    auto& s = run.session;
    send_fishing_item(cs, addr, client_key, run, fishing_section("LoopEnd"), "LoopEnd");
    const auto& settings = fishing_settings();
    const auto* catalog = fishing_catalog();
    const double reel = settings.reel_seconds ? *settings.reel_seconds
                      : catalog && catalog->reel_seconds() > 0 ? catalog->reel_seconds() : 4.3516;
    const double now = synchronized_seconds();
    fishing::Clock::after_loop_complete(s, now, reel);
    spdlog::info("[Fishing] {}: a bite, cycle {} (LoopEnd {:.6f}, counter {}), {:.2f}s after the cycle began "
                 "({:.2f}s + {:.2f}s); the reel ends in {:.2f}s", s.character_name, s.cycles + 1,
                 fishing_section("LoopEnd"), run.last.animation_counter, now - s.cycle_started, s.duration,
                 s.last_extra, reel);
}

double GameServer::fishing_durability_loss(const aoc::world::CharacterSnapshot& state, uint64_t interaction_id) {
    const auto* catalog = fishing_catalog();
    const auto* interaction = catalog ? catalog->interaction(interaction_id) : nullptr;
    if (!interaction || interaction->durability_loss_formula.empty()) return 1.0;
    const auto design = character_states_.stat_design();
    auto sheet_input = character_states_.sheet_input(state.identity.id);
    if (!design || !sheet_input) return 1.0;
    const auto seed = static_cast<uint32_t>(fishing_rng_());   // one draw per call, after the guards above
    const auto loss = aoc::world::evaluate_tool_wear(*design, std::move(*sheet_input),
                                                     interaction->durability_loss_formula,
                                                     aoc::world::GatheringRollContext{}, seed, std::nullopt,
                                                     "fishing rod wear");
    if (!loss.ok()) {
        for (const auto& error : loss.errors) spdlog::info("[Fishing] {} rod wear formula: {}", state.identity.name, error);
        return 1.0;
    }
    return loss.value;
}

float GameServer::wear_fishing_rod(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       FishingRun& run) {
    auto& s = run.session;
    if (!fishing_settings().durability_loss || !s.rod_durable) return s.rod_now;
    const auto loss = static_cast<float>(fishing_durability_loss(state, s.interaction_id));
    try {
        const auto inventory = inventory_repository().load(state.identity.id);
        if (!inventory) throw std::invalid_argument("no inventory is stored");
        const auto worn = inventory->equipment.find(aoc::items::EquipSlot::FishingRod);
        if (worn == inventory->equipment.end() || worn->second.id != s.rod_instance_id)
            throw std::invalid_argument("the rod is no longer in slot 35");
        const auto wear = equipment_service().wear_equipped(state.identity.id, state.identity.class_name,
                                                            inventory->backpack_capacity,
                                                            aoc::items::EquipSlot::FishingRod, loss);
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}
            .apply(state.identity.id, wear.inventory);
        run.rod_durability = wear.after;
        std::vector<std::string> unshown;
        if (!durability().send_worn_durability(cs, client_key,
                                               {{aoc::items::EquipSlot::FishingRod, wear.item.id, wear.before, wear.after}},
                                               &unshown)) {
            if (!unshown.empty())
                spdlog::warn("[Fishing] {}'s rod {} has no FGuid id: its wear is stored but not shown", s.character_name,
                             wear.item.id);
            else
                spdlog::warn("[Fishing] The rod's durability could not be sent to {}", client_key);
        }
        return wear.after;
    } catch (const std::exception& ex) {
        spdlog::warn("[Fishing] {}'s rod could not be worn down: {}", s.character_name, ex.what());
        return s.rod_now;
    }
}

bool GameServer::send_fishing_callout(ClientState& cs, const std::string& client_key, const std::string& text) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full() || text.empty()) return false;
    emit::Callout callout;
    callout.message = text;
    callout.type = 1;
    callout.chat_category = 2;
    callout.creation_ticks = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    if (const auto guid = emit::CharacterGuidCodec::parse(random_item_instance_id())) callout.key = *guid;
    const auto next = cs.callouts.next();
    const auto payload = emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout);
    if (!send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel,
                              controller_rpc_block(emit::CalloutCodec::kCalloutQueueReplicationField, payload)))
        return false;
    cs.callouts.added();
    return true;
}

void GameServer::fishing_result(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run,
                    const aoc::world::CharacterSnapshot& state) {
    namespace fishing = aoc::world::fishing;
    auto& s = run.session;
    const auto& settings = fishing_settings();
    ++s.cycles;
    // 1. The rod, catch or not (retail: one 302 every cycle, first in the tick).
    const float before = s.rod_now;
    s.rod_now = wear_fishing_rod(cs, client_key, state, run);
    // 2. The roll and the grant: develop's gathering path, with the tier answers.
    aoc::world::RollResult rolled;
    const int player_tier = s.player_tier, rod_tier = s.rod_tier;
    const bool reached = grant_gathering_reward(
        cs, addr, client_key, state, run.node, std::nullopt,
        [&](aoc::world::GatheringRollContext& ctx) { fishing::fishing_roll_answers(ctx, player_tier, rod_tier); },
        &rolled);
    const auto rod_text = s.rod_durable ? fmt::format("rod {:.0f} -> {:.0f}", before, s.rod_now)
                                        : std::string("rod not worn");
    if (!reached) {
        spdlog::warn("[Fishing] {} cycle {}: {}; the catch could not be rolled (see the [Gathering] line): the cast "
                     "fails", s.character_name, s.cycles, rod_text);
        end_fishing(cs, addr, client_key, "the cast failed", "CastFail");
        return;
    }
    int64_t fishing_xp = 0, adventuring_xp = 0;
    for (const auto& xp : rolled.experience) {
        if (xp.experience_type == aoc::world::kExperienceContextProfession) fishing_xp += std::lround(xp.amount);
        else if (xp.experience_type == aoc::world::kExperienceContextAdventuring) adventuring_xp += std::lround(xp.amount);
    }
    const bool caught = !rolled.items.empty();
    if (caught) {
        ++s.catches;
        s.fishing_xp += fishing_xp;
        std::string fish;
        for (const auto& item : rolled.items) {
            const char* style = aoc::protocol::emit::ItemStorageEventCodec::rarity_style(item.rarity);
            const std::string rarity = std::string(style).rfind("Item_", 0) == 0 ? std::string(style).substr(5) : style;
            fish += fmt::format("{}{} x{} (quality {}, {})", fish.empty() ? "" : ", ", item_display_name(item.item_id),
                                item.quantity, item.quality, rarity);
        }
        std::string node_line;
        if (settings.node_xp_enabled && settings.node_xp_amount > 0) {
            // The node earns it here, once per catch (grant_gathering_reward skips its own earn for a fishing
            // cycle), the way a story reward line does: counted where a node's zone is painted, the line either way.
            // Paid as it is, not through node_xp_for_player: the 28 is retail's line itself (config/fishing.json
            // "node_xp"), already after whatever modifier made it; docs/node-growth.md "The player-level modifier".
            const auto node_xp = settings.node_xp_amount;
            const bool counted = earn_node_experience(story_node_here(cs), node_xp);
            const auto node = story_node_name(cs);
            node_line = send_node_experience_callout(cs, client_key, node, node_xp)
                ? fmt::format(", node XP line {} {}{}", node, node_xp, counted ? "" : " (not counted)")
                : std::string(", node XP line NOT sent");
        }
        spdlog::info("[Fishing] {} cycle {}: {}; {}, Fishing +{} ({} this session), Adventuring +{}{}",
                     s.character_name, s.cycles, rod_text, fish, fishing_xp, s.fishing_xp, adventuring_xp, node_line);
    } else {
        std::string line = "nothing";
        if (settings.empty_catch_callout)
            line += send_fishing_callout(cs, client_key, settings.empty_catch_text)
                ? fmt::format(" (\"{}\" shown)", settings.empty_catch_text)
                : std::string(" (the empty-catch line could not be sent)");
        // Why nothing, when the tiers say no table could pay.
        if (!fishing::paying_tier(s.player_tier, s.rod_tier))
            line += fmt::format(" -- no tier table pays a tier {} rod at certification tier {}", s.rod_tier,
                                s.player_tier);
        spdlog::info("[Fishing] {} cycle {}: {}; {}", s.character_name, s.cycles, rod_text, line);
    }
    // 3. A rod at 0 ends the session (Economy_Fishing_Durability_Cancel -> Cast_Terminate -> AbilityEnd).
    if (s.rod_durable && s.rod_now <= 0.0f) {
        end_fishing(cs, addr, client_key, "the rod broke");
        return;
    }
    // 4. The next cycle, its duration evaluated again (a rod or a buff may have changed it).
    auto node = run.node;
    if (const auto* catalog = fishing_catalog())
        if (const auto* interaction = catalog->interaction(s.interaction_id)) node.duration_s = interaction->base_duration;
    apply_gathering_duration_formula(node, state.identity.id, state.identity.name, "Fishing");
    const double extra = fishing::Clock::extra_wait(fishing_rng_, settings.loop_chance_percent,
                                                    settings.loop_evaluations_per_second);
    fishing::Clock::after_result(s, synchronized_seconds(), node.duration_s, extra, settings.cycle_restarts_at_result);
    spdlog::debug("[Fishing] {} cycle {} begins {}: the next bite in {:.2f}s", s.character_name, s.cycles + 1,
                  settings.cycle_restarts_at_result ? "now" : "from the last jump",
                  s.loop_complete_at - synchronized_seconds());
}

void GameServer::end_fishing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& reason,
                 const std::string& section) {
    namespace fishing = aoc::world::fishing;
    const auto found = fishing_runs_.find(client_key);
    if (found == fishing_runs_.end()) return;
    auto& run = found->second;
    if (run.session.phase == fishing::Phase::Ending) return;
    const bool client_ended = (reason == "client" || reason == "the client ended it");
    if (client_ended) {
        // Client already ended Economy_FishingCast before sending ServerEndAbility.
        // Do not send an unpredicted AbilityEnd jump (spawns a ghost UAbilityInst) or a
        // null-montage ServerCasts::ended (kills any new DefaultGroup cast, #2058).
        hide_effect(cs, addr, client_key, fishing::kFishingBuff);
        run.client_instance_id.reset();
        run.session.end_reason = reason;
        (void)cs.server_casts.take(fishing::kEconomyFishingCast);
        finish_fishing_end(cs, addr, client_key);
        return;
    }
    const auto position = fishing_section(section);
    send_fishing_item(cs, addr, client_key, run, position, section.c_str());
    hide_effect(cs, addr, client_key, fishing::kFishingBuff);
    // Economy_Fishing_Cancel is not predicted on the autonomous client, so server-side cancellations
    // (movement, combat, unequip, etc.) must send ClientEndAbility so the client clears its cast bar (#2014).
    if (run.client_instance_id) {
        send_client_end_ability(cs, addr, client_key, *run.client_instance_id);
        run.client_instance_id.reset();
        // ClientEndAbility already ended the client's UAbilityInst; clearing server_casts makes
        // finish_fishing_end delete the item via ability_ended rather than sending a delayed
        // Montage=null DefaultGroup update that kills any cast started during the end delay (#2058).
        (void)cs.server_casts.take(fishing::kEconomyFishingCast);
    }
    const double delay = fishing_settings().end_item_delay_seconds;
    fishing::Clock::after_end(run.session, synchronized_seconds(), delay, reason, section);
    spdlog::info("[Fishing] {} ends the session ({}): {} {:.6f} (counter {}), Fishing_Buff off; the use's item "
                 "goes in {:.2f}s", run.session.character_name, reason, section, position,
                 run.last.animation_counter, delay);
}

void GameServer::finish_fishing_end(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    namespace fishing = aoc::world::fishing;
    const auto found = fishing_runs_.find(client_key);
    if (found == fishing_runs_.end()) return;
    const auto s = found->second.session;
    const uint32_t ended_item = found->second.item_id;
    const auto pending_instance = found->second.client_instance_id;
    const bool server_cast_pending = cs.server_casts.has(fishing::kEconomyFishingCast);
    fishing_runs_.erase(found);
    end_ability(cs, addr, client_key, fishing::kEconomyFishingCast);
    if (ended_item && server_cast_pending) {
        if (const uint64_t comp = ability_component_guid(client_key))
            stale_fishing_items_[client_key] = {comp, ended_item};
    }
    const bool client_ended = (s.end_reason == "client" || s.end_reason == "the client ended it");
    if (pending_instance && !client_ended)
        send_client_end_ability(cs, addr, client_key, *pending_instance);
    if (cs.last_trigger_ability == fishing::kEconomyFishingCast) { cs.last_trigger_instance = 0; cs.last_trigger_live = false; }
    const auto rod = s.rod_durable ? fmt::format("rod {:.0f} -> {:.0f}", s.rod_start, s.rod_now)
                                   : std::string("rod not worn");
    spdlog::info("[Fishing] {} stops fishing ({}) after {} cast(s): {} fish, {} Fishing XP, {}", s.character_name,
                 s.end_reason.empty() ? std::string("ended") : s.end_reason, s.cycles, s.catches, s.fishing_xp, rod);
}

void GameServer::add_fishing_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    static constexpr std::array<const char*, 5> kTierNames{"Novice", "Apprentice", "Journeyman", "Master", "Grandmaster"};
    table.add({"!fishing", "[spots | kit [novice|apprentice|journeyman|master|grandmaster]]",
               "AFK fishing: what a cast where you stand would fish and with which rod; retail's places to fish from; a "
               "rod of a tier, a lure and chum",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   namespace fishing = aoc::world::fishing;
                   const auto tier_name = [](int tier) {
                       return tier >= 0 && tier < static_cast<int>(kTierNames.size()) ? std::string(kTierNames[tier])
                                                                                      : fmt::format("tier {}", tier);
                   };
                   const auto lower = [](std::string text) {
                       for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                       return text;
                   };
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto* catalog = fishing_catalog();
                   if (!catalog) return in.reply("No fishing: design/fishing.json was not read");
                   const std::string verb = in.empty() ? std::string("status") : lower(in.arguments[0]);

                   if (verb == "spots") {
                       // Where retail's players stood, read off their own ServerMovePacked (docs/fishing.md 12).
                       struct Spot { const char* what; double x, y, z, yaw; };
                       static const std::array<Spot, 3> kSpots{{
                           {"Wildport, Jundark (JUN): retail's AFK fisher cast 27 times from here "
                            "(aoc_tank_fishing pkt4); a Novice rod catches Starfish",
                            -1717516, 814320, 11307, 346},
                           {"Joeva's lake, Riverlands (RVR): retail put its Rowboat in from here "
                            "(rowboat spawn pkt4); a Novice rod catches Bluegill and Largemouth Bass",
                            -1011700, 572378, 10623, 18},
                           {"Turquoise Sea Trading Post shore (TUR): retail placed its Corsair from here "
                            "(Summoning corsair ship in dock pkt1885); the sea, for !sf ground here and a ship's deed",
                            -1975612, 25920, 4175, 210},
                       }};
                       for (const auto& spot : kSpots)
                           in.reply(fmt::format("{}: !goto {:.0f} {:.0f} {:.0f} {:.0f}", spot.what, spot.x, spot.y,
                                                spot.z, spot.yaw));
                       return in.reply("Face the water and press Cast Fishing Pole (the Fishing page of the skills "
                                       "window) with a rod in the fishing-rod slot");
                   }

                   if (verb == "kit") {
                       int tier = 0;
                       if (in.size() > 1) {
                           const std::string word = lower(in.arguments[1]);
                           tier = -1;
                           for (size_t i = 0; i < kTierNames.size(); ++i)
                               if (word == lower(kTierNames[i]) || word == std::to_string(i + 1)) tier = static_cast<int>(i);
                           if (tier < 0) return in.reply("!fishing kit [novice|apprentice|journeyman|master|grandmaster]");
                       }
                       // The tier's plain rod, Gear_Artisan_Fishing_Tool_Pole_T<n>, not its FTUE or Destiny copy.
                       const std::string record = fmt::format("Gear_Artisan_Fishing_Tool_Pole_T{}", tier + 1);
                       const fishing::FishingRod* rod = nullptr;
                       for (const auto& known : catalog->rods())
                           if (known.name == record) { rod = &known; break; }
                       if (!rod) return in.reply("design/fishing.json has no " + record);
                       std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
                       const auto output = [&outputs](uint64_t item_id, uint32_t quantity) {
                           aoc::items::EquipmentService::CraftOutput out;
                           out.item_id = item_id;
                           out.quantity = quantity;
                           out.quality = 1;
                           outputs.push_back(out);
                       };
                       output(rod->item_id, 1);
                       std::string extras;
                       if (const auto* sport = sport_catalog()) {
                           // The Flying Lure (level 1) and five Saltwater Chum, for a sport cast (docs/sport-fishing.md).
                           for (const auto& lure : sport->lures())
                               if (lure.level <= 1) {
                                   output(lure.item_id, 1);
                                   extras += ", a " + lure.display;
                                   break;
                               }
                           for (const auto& chum : sport->chum()) {
                               output(chum.item_id, 5);
                               extras += ", 5 " + item_display_name(chum.item_id);
                           }
                       }
                       aoc::items::EquipmentService::CraftResult made;
                       try {
                           postgres_inventory().with_reason({aoc::storage::pg::ItemReason::GmGive, state->identity.id}, [&] {
                               made = equipment_service().craft_items(state->identity.id, state->identity.class_name,
                                                                      kBackpackStorage.capacity, {}, outputs,
                                                                      &GameServer::random_item_instance_id,
                                                                      fdatetime_now_ticks());
                           });
                       } catch (const std::exception& ex) {
                           return in.reply(std::string("The kit does not fit: ") + ex.what());
                       }
                       aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
                           state->identity.id, made.inventory);
                       if (!send_trade_storage_events(cs, cs.addr, client_key, *state, made.before, made.inventory))
                           cs.equipment_restore_sent = false;
                       const auto durability = made.made.empty() || !made.made.front().creation
                                                   ? 0.0f : made.made.front().creation->durability;
                       spdlog::info("[Fishing] {} is given a fishing kit (!fishing kit): {} ({:#x}, {}, durability {:.0f}){}",
                                    state->identity.name, rod->display_name, rod->item_id, tier_name(tier), durability,
                                    extras);
                       return in.reply(fmt::format("{} ({}, durability {:.0f}){} in your backpack: equip the rod in the "
                                                   "fishing-rod slot{}", rod->display_name, tier_name(tier), durability,
                                                   extras, extras.empty() ? std::string{} : " and the lure in the lure slot"));
                   }

                   if (verb != "status")
                       return in.reply("!fishing | !fishing spots | !fishing kit [novice|apprentice|journeyman|master|"
                                       "grandmaster]");
                   const auto& settings = fishing_settings();
                   // Where: the lookup start_fishing makes.
                   std::string region;
                   if (!cs.position_current) {
                       in.reply("Where you stand is not known yet");
                   } else if (!creature_loot().has_zone_maps()) {
                       in.reply("design/creature-zones.json is not loaded: no region to fish in");
                   } else {
                       const auto at = *cs.position_current;
                       const auto zone = creature_loot().zone_at(at[0], at[1], at[2]);
                       const auto* zoi = catalog->zoi(zone.zoi_id);
                       const std::string zoi_name = zone.zoi && !zone.zoi->name.empty() ? zone.zoi->name
                                                  : zoi && !zoi->name.empty()           ? zoi->name
                                                  : fmt::format("{:#x}", zone.zoi_id);
                       region = zoi ? zoi->region : std::string();
                       const auto* water = region.empty() ? nullptr : catalog->interaction_for(region, settings.water);
                       if (region.empty())
                           in.reply(fmt::format("You stand in {}, which has no fishing region: a cast here is refused",
                                                zone.zoi_id ? zoi_name : std::string("no ZOI")));
                       else if (settings.refuses_region(region))
                           in.reply(fmt::format("You stand in {} ({}), which config/fishing.json refuses", zoi_name,
                                                catalog->region_name(region)));
                       else
                           in.reply(fmt::format("You stand in {} ({}): where no water volume names one, a cast fishes {}",
                                                zoi_name, catalog->region_name(region),
                                                water ? water->name : std::string("nothing (no interaction)")));
                       // Water near: what start_fishing asks (AOC_FISHING_WATER, world/fishing/fishing_water.h), and
                       // where it is not, the nearest water within 100 m.
                       const double reach_m = settings.water_reach_cm / 100.0;
                       const double feet = at[2] - aoc::world::kPlayerStandingHeightCm;
                       if (!fishing_water_check()) {
                           in.reply("Water: not checked (AOC_FISHING_WATER is off); a cast fishes anywhere in a region");
                       } else {
                           const auto found = fishing_water_near(cs);
                           const char* outcome = settings.no_water_refuses_press ? "Cast Fishing Pole is refused here"
                                                                                 : "a cast here fails (CastFail)";
                           if (found.found == fishing::WaterAhead::Water) {
                               in.reply(fmt::format("Water: {}, within the cast's {:.0f} m", fishing_water_found(found, feet),
                                                    reach_m));
                               if (found.source == fishing::WaterSource::Volumes && !found.fishing_id)
                                   in.reply(fishing::water_table(found) == fishing::WaterTable::Refused
                                                ? "This sea names no FishingDataId: Cast Fishing Pole is refused here"
                                                : "This water names no FishingDataId: a cast fishes the region's table");
                           } else if (found.found == fishing::WaterAhead::Dry &&
                                      found.source == fishing::WaterSource::Volumes) {
                               const auto farther = fishing_water_near(cs, kFishingWaterLookCm);
                               in.reply(fmt::format("No water within {:.0f} m{}. {}. Nearest water: {}", reach_m,
                                                    fishing_water_missed(cs), outcome,
                                                    farther.found == fishing::WaterAhead::Water
                                                        ? fishing_water_found(farther, feet)
                                                        : fmt::format("none within {:.0f} m", kFishingWaterLookCm / 100.0)));
                           } else if (found.found == fishing::WaterAhead::Dry) {
                               in.reply(fmt::format("No water within {:.0f} m ahead ({}): {}. Face the water", reach_m,
                                                    fishing::water_source_name(found.source), outcome));
                           } else {
                               in.reply(fmt::format("Water: unknown, {}; a cast here fishes as before",
                                                    fishing_water_unknown_why()));
                           }
                       }
                   }
                   // The rod, and the tier table it and the certification make pay.
                   const int player_tier = settings.certification_gate
                       ? leveling_catalog().tier_of(effective_certification(state->identity.id, fishing::kFishingLevelingType)).value_or(0)
                       : 4;
                   std::optional<int> rod_tier;
                   try {
                       const auto inventory = inventory_repository().load(state->identity.id);
                       const aoc::items::ItemInstance* rod = nullptr;
                       if (inventory)
                           if (const auto worn = inventory->equipment.find(aoc::items::EquipSlot::FishingRod);
                               worn != inventory->equipment.end())
                               rod = &worn->second;
                       if (!rod) {
                           in.reply("No rod in the fishing-rod slot (!fishing kit gives one)");
                       } else {
                           const auto* known = catalog->rod(rod->variant.item_id);
                           rod_tier = known ? known->certification_tier : 0;
                           in.reply(fmt::format("Rod: {} ({}), durability {}", item_display_name(rod->variant.item_id),
                                                tier_name(*rod_tier),
                                                rod->creation ? fmt::format("{:.1f}", rod->creation->durability)
                                                              : std::string("none (it does not wear)")));
                       }
                   } catch (const std::exception& ex) {
                       in.reply(std::string("The equipment could not be read: ") + ex.what());
                   }
                   const auto xp = state->leveling_experience.find(fishing::kFishingLevelingType);
                   in.reply(fmt::format("Fishing level {} ({} XP); certification {}{}", fishing_level(*state),
                                        xp == state->leveling_experience.end() ? int64_t{0} : static_cast<int64_t>(xp->second),
                                        tier_name(player_tier),
                                        settings.certification_gate ? " (AOC_CERT_OVERRIDE=Fishing:<tier> raises it)"
                                                                    : " (certification_gate off)"));
                   if (rod_tier && !region.empty()) {
                       const auto paying = fishing::paying_tier(player_tier, *rod_tier);
                       const auto* r = catalog->region(region);
                       if (!paying) {
                           in.reply(fmt::format("A {} rod requires {} certification (you have {}): Cast Fishing Pole is "
                                                "refused", tier_name(*rod_tier), tier_name(*rod_tier),
                                                tier_name(player_tier)));
                       } else if (r) {
                           for (const auto& tier : r->tiers) {
                               if (!tier.rod_tier || *tier.rod_tier != *paying) continue;
                               std::string entries;
                               for (const auto& entry : tier.entries) {
                                   const std::string name = entry.nothing      ? std::string("nothing")
                                                          : entry.items.empty() ? entry.table
                                                                                : entry.items.front().second;
                                   entries += (entries.empty() ? "" : ", ") + fmt::format("{} {:.0f}", name, entry.weight);
                               }
                               in.reply(fmt::format("{} pays: {}", tier.table, entries));
                           }
                       }
                   }
                   if (const auto run = fishing_runs_.find(client_key); run != fishing_runs_.end()) {
                       const auto& s = run->second.session;
                       in.reply(fmt::format("Fishing now: {} in {}, {} cast(s), {} fish, +{} XP, rod {:.0f}",
                                            fishing::phase_name(s.phase), s.interaction_name, s.cycles, s.catches,
                                            s.fishing_xp, s.rod_now));
                   } else {
                       in.reply(settings.enabled ? std::string("Not fishing")
                                                 : std::string("Not fishing (config/fishing.json enabled is off)"));
                   }
               }});
}

