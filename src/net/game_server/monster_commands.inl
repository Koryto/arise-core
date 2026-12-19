// Included in GameServer::gm_commands: same GM authorization as other commands.
table.add({"!population", "[live on|off]",
    "shows world population, what is open here, and the last load/unload",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        if (!in.empty() && aoc::world::MonsterCatalog::lower(in.arguments[0]) == "live") {
            cs.population_live = in.toggle(1).value_or(!cs.population_live);
            return in.reply(std::string("Population live reporting ") +
                (cs.population_live
                     ? "on: one line per tick, counting bunches SENT. \"came back\" "
                       "means a channel that carried that monster before -- walk until "
                       "you see it, that is the round trip. Whether the client kept any "
                       "of it is answered by tools/verify_population_cycle.py."
                     : "off."));
        }
        size_t living = 0, nearby = 0, opened = 0;
        std::map<std::string, size_t> open_regions;
        uint32_t lowest = 0, highest = 0;
        for (const auto& [actor, entry] : population_actors_) {
            const auto* npc = npc_combat_.find(actor);
            if (npc && npc->alive()) ++living;
            if (cs.position_current && aoc::world::within_radius(
                    population_position(actor, entry.placement), *cs.position_current, population_radius_cm_)) ++nearby;
            if (!npc_observed(cs, actor)) continue;
            ++opened;
            ++open_regions[entry.placement.region.empty() ? "(roster)" : entry.placement.region];
            // The channel is this connection's, not the world's.
            const auto channel = channel_for(cs, actor, 0);
            if (!channel) continue;
            if (!lowest || channel < lowest) lowest = channel;
            if (channel > highest) highest = channel;
        }
        if (creature_ai().respawn.independent_of_corpse && population_slots_.size()) {
            // Round 2, stage 4: a point and its actor are not one thing any
            // more -- a corpse lies on as an actor of its own while its
            // point's new creature stands, or waits to.
            size_t lying = 0;
            for (const auto& [actor, corpse] : mob_corpses_) lying += corpse.population;
            in.reply("Population: " + std::to_string(population_slots_.size()) + " world slots, " +
                std::to_string(population_slots_.waiting()) + " waiting for their new creature; " +
                std::to_string(population_actors_.size()) + " actors, " + std::to_string(living) + " alive, " +
                std::to_string(lying) + " corpses lying; " + std::to_string(nearby) + " within radius, " +
                std::to_string(opened) + " opened to this connection. Radius " +
                std::to_string(static_cast<int>(population_radius_cm_ / 100)) + " m.");
        } else {
            in.reply("Population: " + std::to_string(population_actors_.size()) + " world slots, " +
                std::to_string(living) + " alive; " + std::to_string(nearby) + " within radius, " +
                std::to_string(opened) + " opened to this connection. Radius " +
                std::to_string(static_cast<int>(population_radius_cm_ / 100)) + " m.");
        }
        if (opened)
            in.reply("Channels " + std::to_string(lowest) + "-" + std::to_string(highest) + ".");
        // Closed and waiting for the client's word before they open again;
        // retired ones lost something the record could not send again, and
        // the monsters last on them are not opened again for this player
        // (stranded, PopulationChannelPool).
        if (cs.population_channels.closing() || cs.population_channels.retired())
            in.reply(std::to_string(cs.population_channels.closing()) + " channels closing, " +
                std::to_string(cs.population_channels.retired()) + " retired, " +
                std::to_string(cs.population_channels.stranded()) + " monsters stranded.");
        std::string regions;
        for (const auto& [name, count] : open_regions)
            regions += (regions.empty() ? "" : ", ") + name + " " + std::to_string(count);
        if (!regions.empty()) in.reply("Open here: " + regions + ".");
        // Ages rather than clock times: what matters is whether the tick is
        // still working, and a player reads "4s ago" without doing arithmetic.
        const auto ago = [](std::chrono::steady_clock::time_point when) {
            return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - when).count()) + "s ago";
        };
        in.reply(std::to_string(cs.population_reopened_total) +
            " monsters have been sent again after being unloaded here.");
        if (cs.population_last_opened)
            in.reply("Last sent open: ch=" + std::to_string(cs.population_last_opened) + " " +
                ago(cs.population_last_opened_at) + (cs.population_last_closed
                    ? "; last sent close: ch=" + std::to_string(cs.population_last_closed) + " " +
                      ago(cs.population_last_closed_at) : "; nothing closed yet."));
    }});
table.add({"!spawnmonster", "<name> [count] [level] | list [filter] | info <name> | reload",
    "spawns monsters from Blueprint JSON exports (Blueprint rank, no AI)",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        try {
            const auto action = in.empty() ? std::string{"list"}
                : aoc::world::MonsterCatalog::lower(in.join(0, 1));
            if (action == "reload") {
                if (in.size() != 1) return in.reply("Usage: !spawnmonster reload");
                const auto& catalog = monster_spawns_.reload(config_.monster_blueprints);
                spdlog::info("[MonsterCatalog] Reloaded {} monsters, {} rejected, from {}",
                    catalog.definitions().size(), catalog.rejected().size(), catalog.directory().string());
                for (const auto& rejected : catalog.rejected())
                    spdlog::warn("[MonsterCatalog] {}: {}", rejected.class_path, rejected.reason);
                return in.reply("Monster catalog reloaded: " + std::to_string(catalog.definitions().size()) +
                    " ready, " + std::to_string(catalog.rejected().size()) + " unsupported/support classes. " +
                    catalog.directory().string());
            }
            const auto& catalog = monster_spawns_.catalog(config_.monster_blueprints);
            if (action == "list") {
                const auto filter = in.size() > 1 ? in.join(1, in.size()) : "";
                const auto found = search_mobs(filter);
                return in.reply(aoc::world::format_mob_list(found.entries, found.lookup,
                    filter.empty(), catalog.rejected().size()));
            }
            if (action == "info" && in.size() != 2) return in.reply("Usage: !spawnmonster info <name>");
            const auto name = in.join(action == "info" ? 1 : 0, action == "info" ? 2 : 1);
            const auto definition = catalog.find(name);
            if (!definition) {
                const auto needle = aoc::world::MonsterCatalog::lower(name);
                size_t shown = 0;
                for (const auto& rejected : catalog.rejected()) {
                    if (aoc::world::MonsterCatalog::lower(rejected.class_path).find(needle) != std::string::npos && shown++ < 3)
                        in.reply("Unavailable: " + rejected.class_path + " -- " + rejected.reason);
                }
                return in.reply("Monster not available: " + name + ". Use !spawnmonster list or reload after adding exports.");
            }
            if (action == "info") {
                in.reply(definition->archetype + " -- " + definition->display_name +
                    ", scale " + std::to_string(definition->scale) + ", " +
                    std::to_string(definition->alignments.size()) + " alignments. No server AI.");
                in.reply("Name source: " + definition->display_name_source);
                return in.reply("Class: " + definition->class_path + " | source: " + definition->source);
            }
            if (in.size() > 3) return in.reply("Usage: !spawnmonster <name> [count 1..10] [level 1.." +
                                             std::to_string(kGmSpawnLevelMax) + "]");
            if (!cs.position_current) return in.reply("The server does not know where you are standing yet");
            const auto count = in.size() > 1 ? in.number(1) : std::optional<uint32_t>{1};
            const auto level = in.size() > 2 ? in.number(2) : std::optional<uint32_t>{1};
            if (!count || !level || *count < 1 || *count > kGmSpawnLimit || *level < 1 || *level > kGmSpawnLevelMax)
                return in.reply("Count must be 1..10 and level must be 1.." + std::to_string(kGmSpawnLevelMax));
            ensure_stat_design();
            if (!stat_design_) return in.reply("Cannot spawn monster: stat design data is missing");
            const auto rank = definition->elite_rank_at(static_cast<int>(*level));
            // Same scaling list `!event`/`!boss` pass (below) and
            // `on_npc_spawned` now recomputes with (game_server.h). Leaving
            // this at the default "NPC_Elite_Scalar" made the chat reply and
            // the ActorOpen agree with each other but not with what
            // `on_npc_spawned` registers and `flush_npc_health` announces --
            // about 756x apart for Guard_Soldier_NODEWAR at level 25 rank 0.
            const auto health = npc_stats().max_health(*stat_design_, definition->archetype, *level, rank,
                &definition->weights, definition->stat_scaling);
            if (health <= 0) return in.reply("Cannot spawn monster: health calculation failed");
            const auto ids = spawn_for_gm(cs, client_key, definition->archetype,
                static_cast<int>(*count), static_cast<int>(*level), rank,
                aoc::net::NpcSpawnMode::GeneratedBlueprint, health, definition);
            // The one `!nudge` and `!walk` move: the last of this batch.
            if (!ids.empty()) {
                const auto last = ids.rfind(", ");
                cs.last_spawned_monster = last == std::string::npos ? ids : ids.substr(last + 2);
            }
            // Stood in the world for everyone (`spawn_for_gm`), or, on a server with no world population, queued
            // for this connection alone, whose drain answers "Monster sent ... on channel N" once it opens.
            const bool placed = population_initialized_ && config_.native_mode && !is_relay_mode();
            in.reply((placed ? "Monster placed: " : "Monster queued: ") + definition->archetype + " (" + ids +
                "); level " + std::to_string(*level) + ", HP " + std::to_string(health) +
                (placed ? "; it opens for everyone within " +
                              std::to_string(static_cast<int>(population_radius_cm_ / 100.0)) + " m"
                        : std::string{}));
        } catch (const std::exception& error) {
            spdlog::warn("[MonsterCatalog] {}", error.what());
            in.reply(std::string{"Monster catalog: "} + error.what());
        }
    }});
// Issue #8: any class in the catalog, found by any of its names, at the level,
// rank and behaviour asked for. The words, the search and the temper are in
// world/mob_spawn.h; this reads the catalog and spawns.
const auto mob_label = [](const aoc::world::MonsterDefinition& definition) {
    return definition.display_name.empty() || definition.display_name == definition.archetype
        ? definition.archetype : definition.archetype + " \"" + definition.display_name + "\"";
};
table.add({"!mobs", "<words>",
    "finds creature classes for !mob by archetype, display name or class path",
    [this, &state, mob_label](const ChatCommandInvocation& in, const ChatCommandTable&) {
        try {
            if (in.empty()) return in.reply("Usage: !mobs <words>, e.g. !mobs sickly or !mobs bandit archer");
            const auto typed = in.join();
            const auto found = search_mobs(typed);
            const auto& hits = found.lookup.hits;
            spdlog::info("[Mobs] {} search \"{}\" -> {} hits", state.identity.name, typed, hits.size());
            if (hits.empty()) {
                std::string close;
                for (const auto index : found.lookup.suggestions)
                    close += (close.empty() ? "" : ", ") + mob_label(*found.definitions[index]);
                return in.reply("No creature matches \"" + typed + "\"." +
                    (close.empty() ? "" : " Close: " + close + "."));
            }
            in.reply(std::to_string(hits.size()) + (hits.size() == 1 ? " class matches" : " classes match") +
                " \"" + typed + "\":");
            for (size_t i = 0; i < hits.size() && i < 8; ++i) {
                const auto& definition = *found.definitions[hits[i].index];
                std::string ranks;
                for (const auto& [level, rank] : definition.elite_ranks)
                    ranks += (ranks.empty() ? "" : " ") + std::string("L") + std::to_string(level) + ":" +
                             std::to_string(rank);
                // The radius only: whether it really starts a fight also
                // takes its relationships and something to swing (`!mob` says).
                in.reply("  " + mob_label(definition) + " -- " +
                    (!definition.intelligence.read ? std::string("temper not exported")
                     : "aggro radius " + std::to_string(static_cast<int>(definition.intelligence.aggro_radius_cm / 100)) +
                       " m") +
                    (ranks.empty() ? "" : ", ranks " + ranks) + (definition.boss_tag ? ", boss" : "") +
                    (definition.untouchable ? ", cannot be fought" : ""));
            }
            if (hits.size() > 8) in.reply(std::to_string(hits.size() - 8) + " more; narrow the search.");
        } catch (const std::exception& error) {
            spdlog::warn("[Mobs] {}", error.what());
            in.reply(std::string{"Monster catalog: "} + error.what());
        }
    }});
table.add({"!mob", "<type> [count] [level] [rank|auto] [data|hostile|defensive|passive|stationary] [seed <n>] "
                   "[front <m> | at <x> <y> <z> | at here | at target]",
    "spawns any creature class at a level, rank and behaviour, in front of you, where you or your target stand, or at a point",
    [this, &cs, &state, client_key, mob_label](const ChatCommandInvocation& in, const ChatCommandTable&) {
        const auto typed = in.join();
        // One `[Mob]` line per command, refusals included (docs/chat-commands.md).
        const auto refuse = [&](const std::string& why) {
            spdlog::info("[Mob] {} {} refused: {}", state.identity.name, typed, why);
            in.reply(why);
        };
        try {
            const auto words = aoc::world::parse_mob_words(
                in, {static_cast<uint32_t>(kGmSpawnLimit), kGmSpawnLevelMax,
                               static_cast<int>(kGmSpawnRankMax), kGmSpawnFrontMaxM});
            if (!words.error.empty()) return refuse(words.error);
            // The catalog's own aliases first, then the search (find_mob_class).
            // An ambiguous alias falls through to the search, which lists the candidates.
            std::string not_found;
            const auto definition = find_mob_class(words.type, not_found);
            if (!definition) return refuse(not_found);
            // `seed <n>`: the class's captured look with that RandomSeed, built once for every creature of the
            // command. A class with no captured look has no face to put a seed in.
            std::optional<aoc::world::NpcLook> seeded_look;
            std::string seeded_note;   // the log line's tail
            if (words.seed) {
                using aoc::protocol::emit::CharacterCustomizationCodec;
                if (!definition->look) return refuse(definition->archetype + " has no captured look to put a seed in");
                seeded_look = CharacterCustomizationCodec::with_random_seed(*definition->look,
                                                                            static_cast<int32_t>(*words.seed));
                if (!seeded_look)
                    return refuse(definition->archetype + "'s captured look has a base preset or no seed of its own; "
                                  "where its seed sits is not known");
                seeded_note = " seed " + std::to_string(*words.seed) + " (look " +
                    std::to_string(seeded_look->customization_bits) + " bits, captured seed " +
                    std::to_string(*CharacterCustomizationCodec::random_seed(*definition->look)) + ")";
            }
            using aoc::world::MobPlace;
            if (words.place != MobPlace::Point && !cs.position_current)
                return refuse("The server does not know where you are standing yet");
            // `at target`: the creature the GM has selected. A selected player
            // does not resolve (`selection_of`), so it is refused like none.
            const aoc::world::NpcCombatant* target = nullptr;
            if (words.place == MobPlace::Target) {
                if (cs.active_target.is_valid()) target = npc_combat().find(cs.active_target.ObjectId);
                if (!target) return refuse("at target needs a creature selected (Tab to one first)");
            }
            ensure_stat_design();
            if (!stat_design_) return refuse("Cannot spawn: stat design data is missing");
            const int level = static_cast<int>(words.level);
            const int rank = words.rank ? *words.rank : definition->elite_rank_at(level);   // auto: its own curve
            const auto health = npc_stats().max_health(*stat_design_, definition->archetype,
                static_cast<uint32_t>(level), rank, &definition->weights, definition->stat_scaling);
            if (health <= 0) return refuse("Cannot spawn " + definition->archetype + ": health calculation failed");
            // Each creature gets its own point and yaw: `spawn_for_gm` puts
            // every creature of one call on the same `at`.
            std::vector<std::array<double, 3>> points;
            std::vector<aoc::net::Spot> spots;
            double here_yaw = 180.0;
            const int count = static_cast<int>(words.count);
            const double own_height = aoc::world::standing_height_of(definition);
            if (words.place == MobPlace::Point) {
                // The z is read as `!where` gives it, a player's own: the
                // spawn stands on that floor at its own standing height
                // (round 2's skeletons at a point stood a metre up and fell).
                // Without a GM position, use the old point yaw (180 degrees)
                // and still spread a batch on the shared arc.
                const std::array<double, 3> fallback{words.at[0] - kGmSpawnDistance, words.at[1], words.at[2]};
                const auto& from = cs.position_current ? *cs.position_current : fallback;
                spots = aoc::net::arc_through(from[0], from[1], words.at[0], words.at[1], count, kGmSpawnSpread);
                for (const auto& spot : spots)
                    points.push_back({spot.x, spot.y, aoc::world::floor_height_cm(words.at[2], own_height)});
            } else if (target) {
                // On the target's floor: the heights' ground there, else the
                // target's own z less its own standing height, never the GM's.
                const double floor = terrain().ground(target->x, target->y).value_or(
                    target->z - aoc::world::standing_height_of(target->monster_definition));
                const auto& from = *cs.position_current;
                spots = aoc::net::arc_through(from[0], from[1], target->x, target->y, count, kGmSpawnSpread);
                for (const auto& spot : spots)
                    points.push_back({spot.x, spot.y, floor + own_height});
            } else {
                // Front: along the facing. Here: centred on the spot.
                // The GM's own height is what the ground is read against; with no
                // heights file a slope ahead is not followed.
                const auto& from = *cs.position_current;
                if (words.place == MobPlace::Front) {
                    const double ahead = words.front_m ? *words.front_m * 100.0 : kGmSpawnDistance;
                    spots = aoc::net::arc_ahead(from[0], from[1], cs.facing_deg, ahead, count, kGmSpawnSpread);
                } else {
                    const auto behind = aoc::net::arc_ahead(from[0], from[1], cs.facing_deg + 180.0,
                        kGmSpawnDistance, 1, kGmSpawnSpread).front();
                    here_yaw = behind.yaw_deg;
                    spots = aoc::net::arc_through(behind.x, behind.y, from[0], from[1], count, kGmSpawnSpread);
                }
                for (const auto& spot : spots)
                    points.push_back({spot.x, spot.y, gm_spawn_height_cm(definition, spot.x, spot.y, from)});
            }
            for (const auto& point : points)
                if (!aoc::net::valid_character_position(point))
                    return refuse("Outside the world: (" + std::to_string(point[0]) + ", " +
                        std::to_string(point[1]) + ", " + std::to_string(point[2]) + ")");
            aoc::world::MobSpawnStyle style;
            style.behaviour = words.behaviour;
            style.look = seeded_look;
            std::string ids;
            for (size_t i = 0; i < points.size(); ++i) {
                const auto& point = points[i];
                style.yaw_deg = words.place == MobPlace::Here ? here_yaw : spots[i].yaw_deg;
                ids += (ids.empty() ? "" : ", ") + spawn_for_gm(cs, client_key, definition->archetype, 1, level,
                    rank, aoc::net::NpcSpawnMode::GeneratedBlueprint, health, definition, &point, nullptr, {}, false,
                    style);
            }
            const auto last = ids.rfind(", ");
            cs.last_spawned_monster = last == std::string::npos ? ids : ids.substr(last + 2);   // !walk, !nudge
            const auto behaviour = aoc::world::behaviour_name(words.behaviour);
            const char* anchor = words.place == MobPlace::Here ? " here" : words.place == MobPlace::Target ? " target" : "";
            spdlog::info("[Mob] {} spawn {} \"{}\" x{} L{} R{}{} {} at{} ({:.0f}, {:.0f}, {:.0f}) -> {} hp={}{}",
                state.identity.name, definition->archetype, definition->display_name, words.count, level, rank,
                words.rank ? "" : " auto", behaviour, anchor, points.front()[0], points.front()[1], points.front()[2],
                ids, health, seeded_note);
            in.reply("Spawned " + std::to_string(words.count) + " x " + mob_label(*definition) + " level " +
                std::to_string(level) + " rank " + std::to_string(rank) + (words.rank ? "" : " (its own)") + " " +
                behaviour + ", " + std::to_string(health) + " HP each" +
                (words.seed ? ", seed " + std::to_string(*words.seed) : std::string{}) + ": " + ids);
            // The nameplate draws the class's own `EliteLevelRanks`, not the
            // rank asked for: sign-off round 2, with EliteRank sent, showed a
            // rank-0 Minotaur_Berserker's 1 star and no stars on a rank-3
            // Sickly Goblin, whose curve is 0 at every level.
            if (const int own = definition->elite_rank_at(level); rank != own) {
                const bool never = std::none_of(definition->elite_ranks.begin(), definition->elite_ranks.end(),
                                                [](const auto& row) { return row.second > 0; });
                in.reply(never
                    ? "Its class shows no rank on its nameplate at any level; the server fights and pays out at rank " +
                          std::to_string(rank) + "."
                    : "Its nameplate shows the class's own rank for level " + std::to_string(level) + " (" +
                          std::to_string(own) + "); the server fights and pays out at rank " + std::to_string(rank) +
                          ". !mobs lists its curve.");
            }
            // What the behaviour word cannot change, said rather than hidden.
            // The same questions `tick_npc_attacks` asks before the behaviour counts.
            if (definition->untouchable)
                in.reply("It is a huntable creature: nothing may hit or anger it.");
            else if (!definition->intelligence.read)
                in.reply("Its export has no AIIntelligenceComponent, so it never fights, whatever the behaviour.");
            else if (words.behaviour != aoc::world::MobBehaviour::Passive &&
                     !aoc::world::may_swing_at_player(fight_back_gate(*definition, player_relationship(*definition))))
                in.reply(std::string("Its relationship to a player forbids it to swing at one (") +
                         aoc::world::to_string(aoc::world::fight_back(
                             fight_back_gate(*definition, player_relationship(*definition)))) +
                         ", docs/creatures-fight-back/coverage.md), so it will not fight a player.");
            else if (words.behaviour != aoc::world::MobBehaviour::Passive &&
                     !npc_rotation(*definition) && !npc_fought_plan(*definition))
                in.reply("It has nothing to swing at a player (no attack entry, StateTree rotation or StateTree "
                         "plan that swings), so it will not fight.");
            else if (words.behaviour == aoc::world::MobBehaviour::Hostile &&
                     !player_relationship(*definition).hostility.starts)
                in.reply("Its relationships forbid it to start a fight with a player, so hostile changes nothing "
                         "until you hit it.");
            // What it will really swing: its StateTree plan's options where
            // it fights by one (`attacks.tree_plans`, `npc_class_plan`), else
            // its legacy rotation, the plain cycle and every timer's. A
            // class whose own gates leave nothing this server can land -- a
            // shot counts (`NpcAttackCatalog::lands_a_blow`) -- runs its
            // ungated list instead (`NpcAttackCatalog::closed_out_classes`).
            if (!definition->untouchable && definition->intelligence.read) {
                std::set<std::string> said;
                std::string swings;
                const auto say = [&](const std::string& ability) {
                    if (said.insert(ability).second) swings += (swings.empty() ? "" : ", ") + ability;
                };
                if (const auto* class_plan = npc_fought_plan(*definition)) {
                    for (size_t index = 0; index < class_plan->plan.options.size(); ++index)
                        if (index < class_plan->planned.swings.size() && class_plan->planned.swings[index])
                            say(class_plan->plan.options[index].ability);
                    in.reply("It fights by its StateTree plan " + class_plan->plan.id + ": " + swings + ".");
                } else if (const auto* rotation = npc_rotation(*definition); rotation && !rotation->empty()) {
                    for (const auto& swing : rotation->swings) say(swing.ability);
                    for (const auto& timer : rotation->timers)
                        for (const auto& swing : timer.swings) say(swing.ability);
                    const auto* attack = npc_attacks().for_lineage(definition->inheritance);
                    const auto& closed_out = npc_attacks().closed_out_classes();
                    const bool ungated = attack && std::find(closed_out.begin(), closed_out.end(),
                                                             attack->class_path) != closed_out.end();
                    in.reply("It swings: " + swings + "." +
                             (ungated ? " Its own gates leave it nothing this server can land, so it uses its "
                                        "whole ungated list instead." : ""));
                }
            }
        } catch (const std::exception& error) {
            refuse(std::string{"Monster catalog: "} + error.what());
        }
    }});
table.add({"!event", "[list | <region>]",
    "spawns an event population at its own coordinates; the trigger the client does not carry",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        // Firebrand and 40 other populations are placed in the source data and
        // stand up for nobody: their activation rule is not in worldSpawns.json,
        // not in the client's design records and not in a capture -- only a
        // gameplay tag says an event owns them (docs/re/npc-appearance.md has
        // the search). So the operator is the trigger until the rule turns up.
        try {
            ensure_event_population();
            const auto& placements = event_population_->placements;
            const auto wanted = in.empty() ? std::string{} : aoc::world::MonsterCatalog::lower(in.join(0, in.size()));
            if (wanted.empty() || wanted == "list") {
                std::map<std::string, size_t> regions;
                for (const auto& placement : placements) ++regions[placement.region];
                in.reply(std::to_string(regions.size()) + " events, " +
                         std::to_string(placements.size()) + " placements. !event <region>");
                // Three per line keeps a long list readable in the chat box.
                std::string line;
                size_t on_line = 0;
                for (const auto& [region, count] : regions) {
                    line += (line.empty() ? "" : ", ") + region + " (" + std::to_string(count) + ")";
                    if (++on_line % 3 == 0) { in.reply(line); line.clear(); }
                }
                if (!line.empty()) in.reply(line);
                return;
            }
            std::vector<const aoc::world::NpcPlacement*> chosen;
            for (const auto& placement : placements)
                if (aoc::world::MonsterCatalog::lower(placement.region).find(wanted) != std::string::npos)
                    chosen.push_back(&placement);
            if (chosen.empty()) return in.reply("No event region matches \"" + wanted + "\". Use !event list.");
            // One region at a time. A substring that spans several would spawn
            // hundreds of creatures across the map on a typo.
            std::set<std::string> regions;
            for (const auto* placement : chosen) regions.insert(placement->region);
            if (regions.size() > 1) {
                std::string names;
                for (const auto& region : regions) names += (names.empty() ? "" : ", ") + region;
                return in.reply("\"" + wanted + "\" matches " + std::to_string(regions.size()) +
                                " events: " + names + ". Name one.");
            }
            ensure_stat_design();
            if (!stat_design_) return in.reply("Cannot spawn event: stat design data is missing");
            // A world event's run of this camp is live (DESIGN.md R12, dynamic_events.inl): said, then spawned as asked.
            std::vector<std::pair<double, double>> points;
            for (const auto* placement : chosen) points.emplace_back(placement->x_cm, placement->y_cm);
            if (const auto warning = dynamic_event_doubled_warning(*regions.begin(), points)) in.reply(*warning);
            size_t spawned = 0, refused = 0;
            for (const auto* placement : chosen) {
                const auto& definition = placement->monster_definition;
                if (!definition) { ++refused; continue; }
                const auto health = npc_stats().max_health(*stat_design_, definition->archetype,
                    placement->level, placement->elite_rank, &definition->weights,
                    definition->stat_scaling);
                if (health <= 0) { ++refused; continue; }
                const std::array<double, 3> at{placement->x_cm, placement->y_cm, placement->z_cm};
                if (spawn_for_gm(cs, client_key, definition->archetype, 1, placement->level,
                                 placement->elite_rank, aoc::net::NpcSpawnMode::GeneratedBlueprint,
                                 health, definition, &at, nullptr, {}, false, {}, placement).empty()) ++refused;
                else ++spawned;
            }
            in.reply(*regions.begin() + ": " + std::to_string(spawned) + " spawned" +
                     (refused ? ", " + std::to_string(refused) + " refused" : "") +
                     ". They stand at their own coordinates, not yours.");
            // Where to go, because an event is rarely underfoot.
            const auto* first = chosen.front();
            in.reply("First one at x=" + std::to_string(static_cast<int>(first->x_cm / 100)) +
                     " y=" + std::to_string(static_cast<int>(first->y_cm / 100)) +
                     " m, level " + std::to_string(first->level) +
                     ", elite rank " + std::to_string(first->elite_rank) + ".");
        } catch (const std::exception& error) {
            spdlog::warn("[Event] {}", error.what());
            in.reply(std::string{"Event populations: "} + error.what());
        }
    }});
table.add({"!boss", "[<name>]",
    "puts a boss at its own coordinates; one at a time, and it has to be killed to make room",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        try {
            ensure_event_population();
            std::vector<const aoc::world::NpcPlacement*> bosses;
            for (const auto& placement : event_population_->placements)
                if (placement.boss) bosses.push_back(&placement);
            // Whichever one is still standing, if any. The slot frees itself
            // when the boss dies or its GM despawns it (`!despawn`, below,
            // which takes it out of `npc_combat_`). A boss stands in the
            // world for everyone (`spawn_for_gm`), so alive is enough: one
            // nobody is near is a boss anyone can walk to, and its spawner
            // relogging changes nothing about it. Only on a server with no
            // world population is it opened on its spawner's connection
            // alone (`opened_here`), and a new handshake or a timeout clears
            // that without touching the boss itself (client_state.h,
            // forget_connection_locked). Such an orphan with nobody watching
            // it would otherwise lock the command for good, so there it
            // only counts as standing while some connected client still has
            // it open.
            //
            // An orphan found here is put down on the spot, through the
            // combat model alone (NpcCombatWorld::strike), not left in
            // npc_combat_ alive: a replacement is always summoned at the
            // same coordinates (`&at` below), and area sweeps hit every
            // living combatant by position regardless of who has it open
            // (game_server_combat.inl). Left alive, the orphan would take
            // every hit meant for its replacement and pay out a second
            // boss kill's experience when it finally died, for a creature
            // nobody could see. Nobody has it open, so there is no one to
            // announce the kill to and no award_kill to run -- this only
            // updates the world model.
            const aoc::world::NpcCombatant* standing = nullptr;
            if (!active_boss_actor_.empty())
                for (const auto& [actor, npc] : npc_combat_.all()) {
                    if (npc.id != active_boss_actor_ || !npc.alive()) continue;
                    if (population_actors_.count(actor)) { standing = &npc; break; }
                    for (auto& [key, other] : clients_)
                        if (other.phase >= ClientState::CONNECTED && opened_here(other, npc)) { standing = &npc; break; }
                    if (!standing) npc_combat_.strike(actor, npc.health);
                    break;
                }
            const auto label = [](const aoc::world::NpcPlacement& p) {
                return (p.display_name.empty() ? p.archetype : p.display_name);
            };
            if (in.empty()) {
                in.reply(std::to_string(bosses.size()) + " bosses the world does not stand up by itself:");
                for (const auto* boss : bosses)
                    in.reply("  " + label(*boss) + " -- level " + std::to_string(boss->level) +
                             ", rank " + std::to_string(boss->elite_rank) + ", at x=" +
                             std::to_string(static_cast<int>(boss->x_cm / 100)) + " y=" +
                             std::to_string(static_cast<int>(boss->y_cm / 100)) + " m");
                return in.reply(standing
                    ? "Standing now: " + active_boss_name_ + ", " + std::to_string(standing->health) +
                      "/" + std::to_string(standing->max_health) + " HP. Kill it before summoning another."
                    : "None standing. !boss <name> puts one in the world.");
            }
            if (standing)
                return in.reply(active_boss_name_ + " is still standing (" +
                                std::to_string(standing->health) + "/" +
                                std::to_string(standing->max_health) +
                                " HP). One boss at a time -- kill it first.");
            const auto wanted = aoc::world::MonsterCatalog::lower(in.join(0, in.size()));
            std::vector<const aoc::world::NpcPlacement*> matched;
            for (const auto* boss : bosses)
                if (aoc::world::MonsterCatalog::lower(label(*boss)).find(wanted) != std::string::npos ||
                    aoc::world::MonsterCatalog::lower(boss->region).find(wanted) != std::string::npos)
                    matched.push_back(boss);
            if (matched.empty()) return in.reply("No boss matches \"" + wanted + "\". Use !boss to list them.");
            if (matched.size() > 1) {
                std::string names;
                for (const auto* boss : matched) names += (names.empty() ? "" : ", ") + label(*boss);
                return in.reply("\"" + wanted + "\" matches " + std::to_string(matched.size()) +
                                ": " + names + ". Name one.");
            }
            const auto& boss = *matched.front();
            ensure_stat_design();
            if (!stat_design_) return in.reply("Cannot summon a boss: stat design data is missing");
            const auto& definition = boss.monster_definition;
            const auto health = npc_stats().max_health(*stat_design_, definition->archetype,
                boss.level, boss.elite_rank, &definition->weights, definition->stat_scaling);
            if (health <= 0) return in.reply("Cannot summon " + label(boss) + ": health calculation failed");
            const std::array<double, 3> at{boss.x_cm, boss.y_cm, boss.z_cm};
            const auto id = spawn_for_gm(cs, client_key, definition->archetype, 1, boss.level,
                                         boss.elite_rank, aoc::net::NpcSpawnMode::GeneratedBlueprint,
                                         health, definition, &at, nullptr, {}, false, {}, &boss);
            if (id.empty()) return in.reply("Could not summon " + label(boss));
            active_boss_actor_ = id;
            active_boss_name_ = label(boss);
            in.reply(label(boss) + " is in the world: level " + std::to_string(boss.level) +
                     ", rank " + std::to_string(boss.elite_rank) + ", " + std::to_string(health) + " HP.");
            in.reply("At x=" + std::to_string(static_cast<int>(boss.x_cm / 100)) + " y=" +
                     std::to_string(static_cast<int>(boss.y_cm / 100)) + " m -- its own place, not yours. " +
                     "No other boss until this one is dead.");
        } catch (const std::exception& error) {
            spdlog::warn("[Boss] {}", error.what());
            in.reply(std::string{"Boss: "} + error.what());
        }
    }});
// The inverse of `!spawnmonster`/`!spawn`/`!mob`/`!event`/`!boss`: every one
// of them funnels through `spawn_for_gm` (game_server.h), which places the
// creature in `gm_spawn_book_` (net/npc/gm_spawn_book.h) -- in the world for
// everyone where it is a creature class's, owned there by the spawner's
// character -- and lists it in this connection's own `cs.gm_spawned`: the
// records this reads rather than keeping a third one of its own. A
// bare `!despawn` acts on whatever the GM has targeted in the world
// (`cs.active_target`, set by `ServerSetActiveTarget` ->
// `handle_active_target`, game_server.h) when that names a GM spawn
// (`gm_spawn`); a target that instead names a population or roster creature
// is refused outright rather than quietly falling back to something else --
// the world is not this command's to clear. With nothing targeted, or a
// target naming no creature at all, it falls back to the last one this
// connection stood up with `!spawnmonster` (`cs.last_spawned_monster`, the
// same fallback `!nudge`/`!walk` already use). A targeted `!despawn` takes
// any GM's spawn, not only this GM's: everyone sees a creature-class spawn
// now, and this is how one whose spawner never comes back is taken down.
// `!despawn all` takes down every id in `cs.gm_spawned` and every world-
// standing spawn this character owns (`owned_by`), however long ago, and
// after a relog too -- never another GM's. Despawning closes it on every
// client that has it open.
table.add({"!despawn", "[all]",
    "removes a GM spawn: your targeted one, else your last spawn; \"all\" removes every spawn of yours",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        const bool all = !in.empty() && aoc::world::MonsterCatalog::lower(in.arguments[0]) == "all";
        if (in.size() > 1 || (!in.empty() && !all)) return in.reply("Usage: !despawn [all]");
        if (all) {
            // This connection's, and this character's that stand in the world from an earlier connection.
            std::set<std::string> mine(cs.gm_spawned.begin(), cs.gm_spawned.end());
            for (auto& id : gm_spawn_book_.owned_by(cs.char_id.empty() ? client_key : cs.char_id))
                mine.insert(std::move(id));
            if (mine.empty()) return in.reply("Nothing to despawn: you have not spawned anything here");
            const std::vector<std::string> ids(mine.begin(), mine.end());
            size_t removed = 0;
            for (const auto& id : ids) {
                if (!despawn_gm_creature(client_key, id)) continue;
                ++removed;
                if (cs.last_spawned_monster == id) cs.last_spawned_monster.clear();
            }
            return in.reply("Despawned " + std::to_string(removed) + " of your spawns.");
        }
        std::string id;
        if (cs.active_target.is_valid()) {
            if (const auto* targeted = npc_combat_.find(cs.active_target.ObjectId)) {
                if (!gm_spawn(*targeted))
                    return in.reply(aoc::dynamic_events::is_event_actor(targeted->id)
                                        ? "That one is a world event's creature, not a GM spawn: !worldevent despawn target "
                                          "takes it off."
                                        : "That one belongs to the world, not a GM spawn.");
                id = targeted->id;
            }
        }
        if (id.empty()) {
            if (cs.last_spawned_monster.empty())
                return in.reply("Nothing to despawn: target a GM spawn, or spawn one first.");
            id = cs.last_spawned_monster;
        }
        const auto archetype = despawn_gm_creature(client_key, id);
        if (!archetype) return in.reply(id + " is not here to despawn.");
        if (cs.last_spawned_monster == id) cs.last_spawned_monster.clear();
        in.reply("Despawned " + id + (archetype->empty() ? "." : " (" + *archetype + ")."));
    }});
