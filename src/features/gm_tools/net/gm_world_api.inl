// Included inside install_dev_api. This is authoritative process state, never a parsed log or database guess.
// Operator limits below bound one web map query; they are not game/protocol constants.
api.add({"world.navmesh", "the active navmesh pack identity and bounded region rectangles; no paths or polygon export",
    {}, "world", [this, gm_navmesh_stamp](const Params&, const std::string&) {
        const auto& nav = nav_mesh();
        constexpr size_t kInspectorRegionLimit = 2048; // Bound metadata replies; do not read a region's tiles here.
        const auto regions = nav.source_region_list();
        auto rows = Params::array();
        bool incomplete = regions.size() > kInspectorRegionLimit;
        for (size_t i = 0; i < regions.size() && i < kInspectorRegionLimit; ++i) {
            const auto& region = regions[i];
            const bool safe_id = !region.id.empty() && region.id.size() <= 128 && region.id != "." && region.id != ".." &&
                std::all_of(region.id.begin(), region.id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == '.'; });
            if (!safe_id || !std::all_of(std::begin(region.rect), std::end(region.rect), [](double value) { return std::isfinite(value); }) ||
                region.rect[0] > region.rect[2] || region.rect[1] > region.rect[3]) { incomplete = true; continue; }
            rows.push_back({{"id", region.id}, {"rect", {region.rect[0], region.rect[1], region.rect[2], region.rect[3]}},
                            {"held", region.held}});
        }
        CommandAnswer out;
        out.data = gm_navmesh_stamp(nav);
        out.data["regions"] = std::move(rows);
        out.data["region_count"] = regions.size();
        out.data["loaded_regions"] = std::count_if(regions.begin(), regions.end(), [](const auto& r) { return r.held; });
        out.data["limit"] = kInspectorRegionLimit;
        out.data["truncated"] = incomplete;
        return out;
    }, kRead});
api.add({"world.navmesh_floor", "actual floors near an explicit clicked point, including current town overlays; never teleports",
    {{"x", Type::Number, true, "game centimetres"}, {"y", Type::Number, true, "game centimetres"},
     {"z", Type::Number, true, "reference floor height in game centimetres"},
     {"agent", Type::Text, false, "default or large"}}, "world",
    [gm_navmesh_floor](const Params& p, const std::string&) { return gm_navmesh_floor(p); }, kRead});
api.add({"world.snapshot", "bounded live players, creatures and resource nodes around a world point",
         {{"x", Type::Number, false, "centre x in centimetres, with y"},
          {"y", Type::Number, false, "centre y in centimetres, with x"},
          {"target", Type::Text, false, "online character whose current point supplies the centre"},
          {"radius_m", Type::Number, false, "1-200 metres, default 100"},
          {"limit", Type::Integer, false, "1-500 rows per layer, default 200"},
          {"resources", Type::Boolean, false, "include nearby resource nodes, default true"}}, "world",
         [this](const Params& p, const std::string&) {
             constexpr size_t kMapLayerLimit = 500;
             constexpr double kMapRadiusM = 200;
             const auto limit = p.value("limit", int64_t{200});
             const auto radius = p.value("radius_m", 100.0);
             if (limit < 1 || limit > static_cast<int64_t>(kMapLayerLimit) ||
                 !std::isfinite(radius) || radius < 1 || radius > kMapRadiusM)
                 return CommandAnswer::refused("bad_params", "limit is 1-500 and radius_m is 1-200");
             const bool point = p.contains("x") || p.contains("y");
             if (point == p.contains("target") || (point && !(p.contains("x") && p.contains("y"))))
                 return CommandAnswer::refused("bad_params", "give x and y together, or target");
             double x = p.value("x", 0.0), y = p.value("y", 0.0);
             if (p.contains("target")) {
                 CommandAnswer refusal;
                 const auto key = dev_api_player_key(p, refusal);
                 if (!key) return refusal;
                 const auto* cs = clients_.find(*key);
                 if (!cs || !cs->position_current)
                     return CommandAnswer::refused("unavailable", "The character has no current world position");
                 x = (*cs->position_current)[0]; y = (*cs->position_current)[1];
             }
             if (!std::isfinite(x) || !std::isfinite(y) ||
                 !aoc::net::valid_character_position(std::array<double, 3>{x, y, 0}))
                 return CommandAnswer::refused("bad_params", "The map centre is outside the world");
             auto players = Params::array(), creatures = Params::array(), resources = Params::array();
             size_t player_count = 0, creature_count = 0, resource_count = 0;
             const auto inside = [x, y, radius](double px, double py) {
                 return std::hypot(px - x, py - y) <= radius * 100;
             };
             for (const auto& [key, cs] : clients_) {
                 if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
                 const auto& at = *cs.position_current;
                 if (!inside(at[0], at[1])) continue;
                 const auto state = character_states_.snapshot(key);
                 if (!state) continue;
                 ++player_count;
                 if (players.size() < static_cast<size_t>(limit))
                     players.push_back({{"character_id", state->identity.id}, {"name", state->identity.name},
                                        {"at", at}, {"bot", cs.bot}, {"game_master", state->identity.game_master}});
             }
             for (const auto& [actor, npc] : npc_combat_.nearby(x, y, radius * 100)) {
                 if (!inside(npc.x, npc.y)) continue;
                 ++creature_count;
                 if (creatures.size() < static_cast<size_t>(limit))
                     creatures.push_back({{"id", npc.id}, {"actor", fmt::format("{:#x}", actor)},
                                          {"name", npc.monster_definition && !npc.monster_definition->display_name.empty()
                                                       ? npc.monster_definition->display_name : npc.archetype},
                                          {"class", npc.archetype}, {"at", {npc.x, npc.y, npc.z}},
                                          {"hp", {npc.health, npc.max_health}}, {"level", npc.level},
                                          {"alive", npc.alive()}, {"behaviour", aoc::world::behaviour_name(npc.behaviour)}});
             }
             if (p.value("resources", true)) {
                 using Sink = aoc::net::IResourceNodeSink;
                 const auto nodes = resource_node_relay_.nodes_in(x, y, radius * 100,
                     Sink::kEveryFoliage | Sink::kActors | Sink::kRares);
                 resource_count = nodes.size();
                 for (const auto& node : nodes) {
                     if (resources.size() >= static_cast<size_t>(limit)) break;
                     Params row{{"id", aoc::net::format_node_id(node.id)}, {"name", node.type},
                                {"at", {node.x_cm, node.y_cm, node.z_cm}}, {"tier", node.rarity},
                                {"harvested", node.harvested}, {"suppressed", node.suppressed}};
                     if (node.respawn_in_seconds) row["respawn_in_seconds"] = *node.respawn_in_seconds;
                     resources.push_back(std::move(row));
                 }
             }
             CommandAnswer out;
             out.data = {{"centre", {x, y}}, {"radius_m", radius}, {"units", "cm"},
                         {"players", std::move(players)}, {"creatures", std::move(creatures)},
                         {"resources", std::move(resources)},
                         {"counts", {{"players", player_count}, {"creatures", creature_count}, {"resources", resource_count}}},
                         {"limit", limit}, {"truncated", player_count > static_cast<size_t>(limit) ||
                             creature_count > static_cast<size_t>(limit) || resource_count > static_cast<size_t>(limit)},
                         {"time", world_clock_json()}};
             return out;
         }, kRead});

api.add({"world.catalog", "searches the server's real spawnable creature and resource definitions",
         {{"kind", Type::Text, true, "creatures or resources"}, {"text", Type::Text, false, "up to 80 bytes"},
          {"offset", Type::Integer, false, "nonnegative page offset"}, {"limit", Type::Integer, false, "1-100"}}, "world",
         [this](const Params& p, const std::string&) {
             const auto kind = p.at("kind").get<std::string>(), text = p.value("text", std::string());
             const auto offset = p.value("offset", int64_t{0}), limit = p.value("limit", int64_t{50});
             if ((kind != "creatures" && kind != "resources") || text.size() > 80 ||
                 text.find_first_of("\r\n") != std::string::npos || offset < 0 || offset > 100000 || limit < 1 || limit > 100)
                 return CommandAnswer::refused("bad_params", "kind is creatures/resources; text <=80 bytes; offset 0-100000; limit 1-100");
             auto fold = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
             const auto wanted = fold(text);
             std::map<std::string, Params> matches;
             if (kind == "creatures") {
                 try {
                     for (const auto& [path, definition] : monster_spawns_.catalog(config_.monster_blueprints).definitions()) {
                         (void)path;
                         if (!definition || fold(definition->archetype + " " + definition->display_name).find(wanted) == std::string::npos) continue;
                         matches[definition->archetype] = {{"id", definition->archetype}, {"name", definition->display_name},
                                                           {"record", definition->archetype}};
                     }
                 } catch (const std::runtime_error& e) { return CommandAnswer::refused("unavailable", e.what()); }
             } else {
                 // Spawn resolution accepts the first partial match, so it is not a catalog search.
                 // known_kinds() is the authoritative GatherableActor PID catalog and retains every label.
                 for (const auto& definition : gatherable_actors().known_kinds()) {
                     if (fold(definition.label + " " + definition.def_name).find(wanted) == std::string::npos) continue;
                     matches[definition.label] = {{"id", fmt::format("{:#x}", definition.def_id)},
                                                  {"name", definition.label}, {"record", definition.label},
                                                  {"definition", definition.def_name}};
                 }
             }
             auto rows = Params::array(); size_t index = 0;
             for (const auto& [key, row] : matches) {
                 (void)key;
                 if (index++ >= static_cast<size_t>(offset) && rows.size() < static_cast<size_t>(limit)) rows.push_back(row);
             }
             CommandAnswer out;
             out.data = {{"kind", kind}, {"rows", std::move(rows)}, {"total", matches.size()}, {"offset", offset}, {"limit", limit}};
             return out;
         }, kRead});

api.add({"bot.control", "typed controls for the existing body bots and test party (development builds only)",
         {target_param, {"action", Type::Text, true, "spawn, remove, move, party_add or party_remove"},
          {"name", Type::Text, true, "one bot or party member; letters, digits, underscore or hyphen"},
          {"class", Type::Text, false, "class for spawn"}, {"level", Type::Integer, false, "1-50 for spawn"},
          {"side", Type::Text, false, "friend or enemy for spawn"}, {"ahead_m", Type::Number, false, "0-30 metres"}}, "player",
         [this](const Params& p, const std::string&) {
             if (!AOC_DEV_TOOLS || !aoc::config::dev_settings::flag("AOC_DEV_TOOLS"))
                 return CommandAnswer::refused("unavailable", "Body bots require a development server with dev commands enabled");
             const auto action = p.at("action").get<std::string>(), name = p.at("name").get<std::string>();
             const auto atom = [](const std::string& value) {
                 return !value.empty() && value.size() <= 40 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
                     return std::isalnum(c) || c == '_' || c == '-';
                 });
             };
             if (!atom(name) || aoc::stats::ci_equals(name, "all"))
                 return CommandAnswer::refused("bad_params", "name is one explicit member, up to 40 letters, digits, _ or -");
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             const auto state = character_states_.snapshot(*key);
             if (!cs || !state || !state->identity.game_master || !cs->position_current)
                 return CommandAnswer::refused("not_gm", "Select an online GM with a current position");
             const auto existing = std::find_if(bots_.all().begin(), bots_.all().end(), [&](const auto& bot) {
                 return aoc::stats::ci_equals(bot.name, name);
             });
             const bool known = existing != bots_.all().end();
             std::string line;
             if (action == "spawn") {
                 const auto cls = aoc::net::canonical_class(p.value("class", std::string()));
                 const auto level = p.value("level", int64_t{25});
                 const auto side = p.value("side", std::string("friend"));
                 const auto ahead = p.value("ahead_m", 3.0);
                 if (cls.empty() || level < 1 || level > aoc::net::TestBots::kMostLevel ||
                     (side != "friend" && side != "enemy") || !std::isfinite(ahead) || ahead <= 0 || ahead > aoc::net::TestBots::kMostAheadM)
                     return CommandAnswer::refused("bad_params", "spawn needs a known class, level 1-50, friend/enemy and ahead_m 0-30");
                 if (known || bot_relay_.player_named(name) || bots_.all().size() >= aoc::net::TestBots::kMostBots)
                     return CommandAnswer::refused("refused", "The name belongs to a bot/online player, or the server's bot limit has been reached");
                 line = fmt::format("!bot spawn {} {} {} front {} {}", cls, level, side, ahead, name);
             } else if (action == "remove" || action == "move") {
                 if (!known) return CommandAnswer::refused("not_found", "No body bot named " + name);
                 if (action == "remove") line = "!bot remove " + name;
                 else {
                     const auto ahead = p.value("ahead_m", 3.0);
                     if (!std::isfinite(ahead) || ahead <= 0 || ahead > aoc::net::TestBots::kMostAheadM)
                         return CommandAnswer::refused("bad_params", "ahead_m is 0-30");
                     if (!bot_relay_.move_body(*key, existing->body, ahead * 100))
                         return CommandAnswer::refused("refused", "The server could not move that bot body");
                     CommandAnswer out;
                     out.say("Moved " + name + " in front of the selected GM");
                     out.data = {{"action", action}, {"name", name}, {"ahead_m", ahead}};
                     return out;
                 }
             } else if (action == "party_add" || action == "party_remove") {
                 // Resolve exactly, as the test party does; never let a free-form command through this operation.
                 if (!known && !bot_relay_.player_named(name)) return CommandAnswer::refused("not_found", "No bot or online player named " + name);
                 if (bots_.in_party(name) == (action == "party_add"))
                     return CommandAnswer::refused("refused", action == "party_add" ? "Already in the party" : "Not in the party");
                 line = "!party " + std::string(action == "party_add" ? "add " : "remove ") + name;
             } else return CommandAnswer::refused("bad_params", "Unsupported body-bot action");
             CommandAnswer out;
             // The typed API checked the actual operator; do not reauthorize as the selected GM's account.
             for (const auto& reply : run_gm_line(*cs, *key, line, true)) out.say(reply.text);
             const bool exists_after = std::any_of(bots_.all().begin(), bots_.all().end(), [&](const auto& bot) {
                 return aoc::stats::ci_equals(bot.name, name);
             });
             if ((action == "spawn" && !exists_after) || (action == "remove" && exists_after) ||
                 (action == "party_add" && !bots_.in_party(name)) || (action == "party_remove" && bots_.in_party(name)))
                 out.refuse("refused", "The server refused the bot or party change; see its response");
             out.data = {{"action", action}, {"name", name}, {"party", bots_.in_party(name)}};
             return out;
         }});
