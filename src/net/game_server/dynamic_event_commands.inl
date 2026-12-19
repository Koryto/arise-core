// Included in GameServer::gm_commands, beside monster_commands.inl: same GM authorization as the other commands, each
// verb's power in features/gm_tools/data/permissions.cpp (list, info, status, schedule [<event>]: investigate.records;
// start, stop, skip, stage, ff, despawn: world.spawn; goto: movement.teleport; schedule <mode>, pause, unpause:
// world.edit). The world events (DESIGN.md 2.6 of the world-events study): the runtime answers every verb
// (features/dynamic_events/runtime/event_runtime.h) and logs each with the GM's name; dynamic_events.inl carries out what
// it asks. An event is named by its quest name, its title or a word of either (`goblin`, `GoblinGraverobbers`, "Goblin
// Grave Robbers"); `!event` (the old population events) is a different command.
//
// The schedule (M2): `schedule` shows the mode and each scheduled event's slot with its next start; `schedule retail |
// manual | off` (`on` is retail) switches it until the server restarts -- config/world-events.json's "schedule" is the
// mode the server starts with; `pause` / `unpause` hold or free the retail starts of every event or one, kept over a
// restart. The housekeeping controllers (the lockouts) run whatever the mode.
//
// The Harbinger (H0, the owner's decisions of 2026-11-13; features/dynamic_events/harbinger/harbinger_rules.h): GM start
// only, in the region the GM names -- `start harbinger jun | san | tur` (or jundark, sandsquall, turquoise); with no
// region word nothing starts and the reply lists them; a place number names its slot's region (`start harbinger 2`:
// 1 JUN, 2 SAN, 3 TUR); `here` is refused. `stage harbinger p0 | p1 | p2 | p3 | victory`
// goes through its phases in turn (H0b: P2 and P3 stand only the run's region's commander and lobbies, by their region
// filter; a trailing `force` H0 asked for is still taken and changes nothing); `goto harbinger [<region>]` lands 10 m
// beside that region's Void Gate.
table.add({"!worldevent",
           "list [text] | info <event> | status [<event>] | start <event> [<place#> | here] [force] | "
           "start harbinger <jun | san | tur> [force] | "
           "stop <event> [expire | complete | fail] | skip <event> | stage <event> <n | one-word name> | "
           "stage harbinger <p0 | p1 | p2 | p3 | victory> | ff <event> <seconds> | "
           "goto <event> | goto harbinger [jun | san | tur] | despawn <target | all> [<event>] | "
           "schedule [<event> | retail | manual | off] | pause [<event>] | unpause [<event>]",
           "the world events: what there is and what runs; a GM's start, stop, skip, stage jump, fast-forward, goto and "
           "despawn; the retail schedule's mode and pauses",
    [this, &cs, client_key, gm = name](const ChatCommandInvocation& in, const ChatCommandTable&) {
        namespace de = aoc::dynamic_events;
        if (const auto why = dynamic_events_command_refusal()) return in.reply(*why);
        if (in.empty())
            return in.reply("Usage: !worldevent list | info <event> | status [<event>] | start <event> | start harbinger "
                            "<jun|san|tur> | stop <event> | skip <event> | stage <event> <n> | stage harbinger "
                            "<p0|p1|p2|p3|victory> | ff <event> <seconds> | goto <event> | despawn <target|all> | "
                            "schedule [<event> | retail | manual | off] | pause [<event>] | unpause [<event>]");
        const auto verb = aoc::world::MonsterCatalog::lower(in.arguments[0]);
        const auto say_all = [&in](const std::vector<std::string>& lines) {
            if (lines.empty()) return in.reply("Nothing.");
            for (const auto& line : lines) in.reply(line);
        };
        // A GM change: the answer, and field 32 as the change left it.
        const auto answer = [this, &in](const de::EventRuntime::Result& result) {
            in.reply(result.message);
            dynamic_event_sync_global();
        };
        try {
            if (verb == "list") return say_all(dynamic_events_->list(in.join(1)));
            if (verb == "info") {
                if (in.size() < 2) return in.reply("Usage: !worldevent info <event>");
                return say_all(dynamic_events_->info(in.join(1)));
            }
            if (verb == "status") return say_all(dynamic_events_->status(in.join(1)));
            if (verb == "start") {
                de::EventRuntime::StartOptions options;
                options.by = gm;
                size_t last = in.size();
                // The trailing words that are options: force, here, a place number, a Harbinger region (never the
                // event's only word).
                while (last > 2) {
                    const auto word = aoc::world::MonsterCatalog::lower(in.arguments[last - 1]);
                    if (word == "force") options.force = true;
                    else if (de::harbinger::region_of_word(word)) {
                        if (!options.region.empty() && de::harbinger::region_of_word(options.region) !=
                                                           de::harbinger::region_of_word(word))
                            return in.reply("Name one region: " + de::harbinger::region_choices() + ". Nothing started.");
                        options.region = word;
                    } else if (word == "here") {
                        if (!cs.position_current) return in.reply("The server does not know where you are standing yet");
                        options.here = de::Vec3{(*cs.position_current)[0], (*cs.position_current)[1],
                                                (*cs.position_current)[2]};
                    } else if (const auto place = in.number(last - 1); place && *place > 0) {
                        options.place = static_cast<int>(*place);
                    } else {
                        break;
                    }
                    --last;
                }
                if (in.size() < 2)
                    return in.reply("Usage: !worldevent start <event> [<place#> | here] [force] | !worldevent start "
                                    "harbinger <jun | san | tur> [force]");
                return answer(dynamic_events_->start(in.join(1, last), options));
            }
            if (verb == "stop") {
                if (in.size() < 2) return in.reply("Usage: !worldevent stop <event> [expire | complete | fail]");
                auto how = de::EventRuntime::StopHow::Expire;
                size_t last = in.size();
                if (in.size() > 2) {
                    const auto word = aoc::world::MonsterCatalog::lower(in.arguments.back());
                    if (word == "complete") how = de::EventRuntime::StopHow::Complete;
                    else if (word == "fail") how = de::EventRuntime::StopHow::Fail;
                    if (word == "expire" || word == "complete" || word == "fail") --last;
                }
                return answer(dynamic_events_->stop(in.join(1, last), how, gm));
            }
            if (verb == "skip") {
                if (in.size() < 2) return in.reply("Usage: !worldevent skip <event>");
                return answer(dynamic_events_->skip(in.join(1), gm));
            }
            if (verb == "stage") {
                // The last word is the stage: a name with a space in it goes by its number (`info` lists them).
                // Harbinger H0b: a trailing `force` (H0 asked for one before P2 and P3) is taken and changes nothing.
                size_t last = in.size();
                if (last > 3 && aoc::world::MonsterCatalog::lower(in.arguments[last - 1]) == "force") --last;
                if (last < 3)
                    return in.reply("Usage: !worldevent stage <event> <n | one-word name> (!worldevent info <event> lists "
                                    "the numbers) | !worldevent stage harbinger <p0 | p1 | p2 | p3 | victory>");
                return answer(dynamic_events_->stage(in.join(1, last - 1), in.arguments[last - 1], gm));
            }
            if (verb == "ff") {
                const auto seconds = in.size() >= 3 ? in.decimal(in.size() - 1) : std::nullopt;
                if (!seconds || *seconds <= 0) return in.reply("Usage: !worldevent ff <event> <seconds>");
                return answer(dynamic_events_->fast_forward(in.join(1, in.size() - 1), *seconds, gm));
            }
            if (verb == "goto") {
                if (in.size() < 2)
                    return in.reply("Usage: !worldevent goto <event | run number> | !worldevent goto harbinger "
                                    "[jun | san | tur]");
                // Harbinger H0: a trailing region word names the region's Void Gate.
                const de::harbinger::Region* region = nullptr;
                size_t last = in.size();
                if (in.size() > 2) region = de::harbinger::region_of_word(in.arguments.back());
                if (region) --last;
                const auto words = in.join(1, last);
                const auto& catalog = dynamic_events_->catalog();
                const de::WorldEvent* event = catalog.event(words);
                if (!event && de::harbinger::names_master(words)) event = catalog.event(de::harbinger::kMaster);
                // M4c: a run number names that run (Lawless PvP runs once per level zone).
                const de::EventRun* numbered = nullptr;
                if (!event && std::all_of(words.begin(), words.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    uint64_t id = 0;
                    std::from_chars(words.data(), words.data() + words.size(), id);
                    numbered = dynamic_events_->run(id);
                    if (!numbered) return in.reply("No run " + words + " is live.");
                    event = numbered->event;
                }
                if (!event) {
                    const auto found = catalog.named(words);
                    if (found.empty()) return in.reply("No world event is named \"" + words + "\". !worldevent list shows them.");
                    if (found.size() > 1) {
                        std::string names;
                        for (const auto* e : found) names += (names.empty() ? "" : ", ") + e->name;
                        return in.reply("\"" + words + "\" names more than one: " + names);
                    }
                    event = found.front();
                }
                if (de::harbinger::is_master(*event)) {
                    // 10 m beside the region's Void Gate socket, at the landscape there + 150 cm: the region named,
                    // else the live run's.
                    if (!region)
                        if (const auto* run = numbered ? numbered : dynamic_events_->live_run_of(event->name))
                            region = de::harbinger::region_of_location(run->slot ? run->slot->location : 0);
                    if (!region)
                        return in.reply("Name the Harbinger's region: !worldevent goto harbinger " +
                                        de::harbinger::region_choices() + ".");
                    const auto at = de::harbinger::goto_point(
                        *region, [this](double x, double y) { return visible_landscape(x, y); });
                    if (const auto refused = teleport_player(client_key, at.x, at.y, at.z)) return in.reply(*refused);
                    spdlog::info("[WorldEvent] GM {} goes to {}'s Void Gate in {} at ({:.0f}, {:.0f}, {:.0f})", gm,
                                 event->name, region->name, at.x, at.y, at.z);
                    return in.reply(fmt::format("Teleporting to the Harbinger's Void Gate in {} ({}): 10 m beside it at "
                                                "({:.0f}, {:.0f}, {:.0f}), the ground + 1.5 m",
                                                region->name, region->code, at.x, at.y, at.z));
                }
                if (region) return in.reply("A region word (jun, san, tur) is for the Harbinger only.");
                std::optional<de::Vec3> centre;
                std::string where;
                if (const auto* run = numbered ? numbered : dynamic_events_->live_run_of(event->name)) {
                    centre = run->centre;
                    where = fmt::format("run {}'s centre", run->id);
                } else if (!event->slots.empty()) {
                    const auto* slot = catalog.slot(event->slots.front());
                    const auto* place = slot ? catalog.location(slot->location) : nullptr;
                    if (place && (place->map_location || place->origin)) {
                        centre = place->map_location ? *place->map_location : *place->origin;
                        where = "its first slot's place, " + (place->display.empty() ? place->name : place->display);
                    }
                } else if (const auto* place = event->place ? catalog.location(event->place) : nullptr;
                           place && (place->map_location || place->origin)) {
                    // M4c: an event with no slot (Skla'Risha) goes to its place.
                    centre = place->map_location ? *place->map_location : *place->origin;
                    where = "its place, " + (place->display.empty() ? place->name : place->display);
                }
                if (!centre) return in.reply(event->name + " has no place to go to (no slot or place with a map point)");
                const auto ground = visible_landscape(centre->x, centre->y);
                const double z = std::max(centre->z, ground.value_or(centre->z)) + 150.0;
                if (const auto refused = teleport_player(client_key, centre->x, centre->y, z)) return in.reply(*refused);
                spdlog::info("[WorldEvent] GM {} goes to {} ({}) at ({:.0f}, {:.0f}, {:.0f})", gm, event->name, where,
                             centre->x, centre->y, z);
                return in.reply(fmt::format("Teleporting to {} ({}) at ({:.0f}, {:.0f}, {:.0f})", event->name, where,
                                            centre->x, centre->y, z));
            }
            if (verb == "despawn") {
                const auto what = in.size() > 1 ? aoc::world::MonsterCatalog::lower(in.arguments[1]) : std::string();
                if (what == "all") {
                    if (in.size() < 3) return in.reply("Usage: !worldevent despawn all <event>");
                    return answer(dynamic_events_->despawn_all(in.join(2), gm));
                }
                if (what != "target") return in.reply("Usage: !worldevent despawn <target | all> [<event>]");
                if (!cs.active_target.is_valid()) return in.reply("Target one of a world event's creatures first.");
                const auto id = dynamic_event_actor_ids_.find(cs.active_target.ObjectId);
                if (id == dynamic_event_actor_ids_.end())
                    return in.reply("That one is not a world event's creature; nothing changed.");
                return answer(dynamic_events_->despawn(id->second, gm));
            }
            if (verb == "schedule") {
                const auto mode = in.size() > 1 ? aoc::world::MonsterCatalog::lower(in.arguments[1]) : std::string();
                if (mode == "retail" || mode == "manual" || mode == "off" || mode == "on") {
                    if (in.size() > 2)
                        return in.reply("The schedule's mode is for every event; !worldevent pause <event> holds one event.");
                    return answer(dynamic_events_->set_schedule(mode == "on" ? std::string("retail") : mode, gm));
                }
                return say_all(dynamic_events_->schedule_lines(in.join(1)));
            }
            if (verb == "pause") return answer(dynamic_events_->pause(in.join(1), gm));
            if (verb == "unpause") return answer(dynamic_events_->unpause(in.join(1), gm));
            in.reply("Unknown verb \"" + in.arguments[0] + "\". !worldevent list | info | status | start | stop | skip | "
                     "stage | ff | goto | despawn | schedule | pause | unpause");
        } catch (const std::exception& error) {
            spdlog::warn("[WorldEvent] GM {}'s !worldevent {} failed: {}", gm, in.join(), error.what());
            in.reply(std::string("The command failed: ") + error.what());
        }
    }});

// `!worldvar` (DESIGN.md 2.6): the world variables the events read and set -- HarbingerLockout (one Harbinger a realm
// day), Event_Firebrand_Lockout and the Firebrand controller's hours. list and get: investigate.records; set: world.edit.
// A set is the runtime's (EventRuntime::set_world_variable): logged with the GM's name and kept in the state file; the
// events read it at their next check (a housekeeping controller's activation on its cron, the Firebrand's each minute).
table.add({"!worldvar", "list | get <name> | set <name> <value>",
           "the world events' world variables: list, read and set them (HarbingerLockout, Event_Firebrand_Lockout)",
    [this, gm = name](const ChatCommandInvocation& in, const ChatCommandTable&) {
        if (const auto why = dynamic_events_command_refusal()) return in.reply(*why);
        const auto verb = in.empty() ? std::string() : aoc::world::MonsterCatalog::lower(in.arguments[0]);
        try {
            const auto& all = dynamic_events_->world_variables();
            if (verb == "list") {
                if (all.empty()) in.reply("No world variable is set: every one reads 0.");
                for (const auto& [variable, value] : all) in.reply(fmt::format("{} = {}", variable, value));
                // M4c: the level zones' AreaMapVariables the runs set (Lawless PvP's Lawless_PvP_Zone_Active), read
                // only: in memory, each set back to 0 when the run that set it ends.
                for (const auto& [zone, variables] : dynamic_events_->area_variables()) {
                    const auto* place = dynamic_events_->catalog().location(zone);
                    for (const auto& [variable, value] : variables)
                        in.reply(fmt::format("{} = {} (AreaMapVariable of level zone {}; set by its runs, read only)",
                                             variable, value, place ? place->name : fmt::format("{:#x}", zone)));
                }
                return;
            }
            if (verb == "get") {
                if (in.size() != 2) return in.reply("Usage: !worldvar get <name>");
                const auto it = all.find(in.arguments[1]);
                if (it == all.end()) return in.reply(in.arguments[1] + " = 0 (never set)");
                return in.reply(fmt::format("{} = {}", it->first, it->second));
            }
            if (verb == "set") {
                int64_t value = 0;
                const std::string* text = in.size() == 3 ? &in.arguments[2] : nullptr;
                bool whole = false;
                if (text) {
                    const auto parsed = std::from_chars(text->data(), text->data() + text->size(), value);
                    whole = parsed.ec == std::errc{} && parsed.ptr == text->data() + text->size();
                }
                if (!whole) return in.reply("Usage: !worldvar set <name> <whole number>");
                const auto before = dynamic_events_->world_variable(in.arguments[1]);
                dynamic_events_->set_world_variable(in.arguments[1], value, gm);
                return in.reply(fmt::format("{} = {} now (was {}): kept in the state file; the events read it at their "
                                            "next check.",
                                            in.arguments[1], value, before));
            }
            in.reply("Usage: !worldvar list | get <name> | set <name> <value>");
        } catch (const std::exception& error) {
            spdlog::warn("[WorldEvent] GM {}'s !worldvar {} failed: {}", gm, in.join(), error.what());
            in.reply(std::string("The command failed: ") + error.what());
        }
    }});
