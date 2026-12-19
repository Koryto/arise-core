// The authoritative typed console API. Kept out of the shared GameServer header.
#include "net/game_server/game_server.h"

#include "features/anticheat/net/module.h"
#include "features/gm_tools/data/command_catalog.h"
#include "features/gm_tools/data/item_catalog_query.h"
#include "features/gm_tools/storage/restricted_names_store.h"

#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/design_overrides.h"
#include "features/live_rates/data/live_rates.h"
#include "features/live_rates/storage/live_rates_poller.h"

#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>

#if AOC_DEV_TOOLS || AOC_DEV_API_LIVE
void GameServer::install_dev_api(aoc::devtools::DevApi& api) {
    using aoc::devtools::DevApiAccess;
    using aoc::devtools::DevApiParam;
    using aoc::net::CommandAnswer;
    using Type = DevApiParam::Type;
    using Params = nlohmann::json;
    constexpr auto kRead = DevApiAccess::Read;
    constexpr auto kAdmin = DevApiAccess::Admin;
    const DevApiParam node_param{"node", Type::Text, true, "a node's name or record name: Winstead, Node_Winstead"};
    const DevApiParam target_param{"target", Type::Text, true, "the character's name or 32-char hex id (a player bot too)"};
    const auto text = [](const Params& p, const char* key) { return p.at(key).get<std::string>(); };
    // A number as one of !res's words: the shortest text that reads back the same.
    const auto word = [](const Params& p, const char* key) { return fmt::format("{}", p.at(key).get<double>()); };
    const auto res = [this](std::vector<std::string> words) {
        resource_caller_.clear();
        return resource_controls_.command(words, std::nullopt, [](const std::string&) {});
    };

#include "features/gm_tools/net/gm_navmesh_helpers.inl"

    // ---- The server (server.status, server.save) -----------------------------------------------------------------
    api.add({"server.status", "the server at a glance: who is on, how many creatures stand, the clock, the dev API",
             {}, "world",
             [this](const Params&, const std::string&) {
                 size_t online = 0;
                 for (const auto& [key, cs] : clients_)
                     if (cs.phase >= ClientState::CONNECTED) ++online;
                 size_t alive = 0;
                 for (const auto& [actor, npc] : npc_combat_.all())
                     if (npc.alive()) ++alive;
                 CommandAnswer out;
                 out.data = {{"connections", online},
                             {"creatures", npc_combat_.all().size()},
                             {"creatures_alive", alive},
                             {"population", population_actors_.size()},
                             {"dev_creatures", dev_spawns_.size()},
                             {"native", config_.native_mode},
                             {"time", world_clock_json()},
                             {"dev_api_ceiling", aoc::devtools::access_name(dev_->api().ceiling())}};
                 out.say(fmt::format("{} connection(s), {} of {} creatures alive, world clock {}", online, alive,
                                     npc_combat_.all().size(), out.data.at("time").at("said").get<std::string>()));
                 return out;
             },
             kRead});
    // What a crash would lose (docs/persistence.md): the positions and the nodes' experience still waiting for
    // their writers' next interval. Items and coins never wait (net/character/position_writer.h).
    api.add({"server.save", "writes the positions and node experience still waiting for their interval, now", {},
             "world",
             [this](const Params&, const std::string&) {
                 const bool positions = position_writer_.flush_all();
                 const bool nodes = node_experience_store_.flush();
                 CommandAnswer out;
                 if (positions && nodes) out.say("Positions and node experience written");
                 else out.refuse("failed", fmt::format("written: positions {}, node experience {} (the log says why)",
                                                       positions ? "yes" : "no", nodes ? "yes" : "no"));
                 out.data = {{"positions", positions}, {"node_experience", nodes}};
                 return out;
             },
             kAdmin});

    // ---- The world clock (!time, world_time.inl) -----------------------------------------------------------------
    // Always everyone's: the dev API has no client of its own for `!time ... me`.
    api.add({"time.get", "the world clock: hour, rates, frozen, and whether anyone follows it yet", {}, "world",
             [this](const Params&, const std::string&) {
                 CommandAnswer out;
                 out.data = world_clock_json();
                 out.say(out.data.at("said").get<std::string>() +
                         (out.data.at("engaged").get<bool>() ? "" : " (nobody follows it yet: time.set puts everyone on it)"));
                 return out;
             },
             kRead});
    api.add({"time.set", "everyone on the world clock at the next time that hour comes round (!time <hour>)",
             {{"hour", Type::Text, true, "dawn, morning, noon, afternoon, dusk, evening, night, midnight, 14 or 14:30"}},
             "world",
             [this, text](const Params& p, const std::string& by) {
                 auto said = text(p, "hour");
                 for (auto& c : said) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                 const auto hour = aoc::world::time_of_day::parse_hour(said);
                 if (!hour) return CommandAnswer::refused("bad_params", "hour is a name (dawn, noon, ...) or h[:mm]");
                 CommandAnswer out;
                 out.say(jump_world_clock(*hour, std::nullopt, by));
                 out.data = world_clock_json();
                 return out;
             }});
    api.add({"time.freeze", "stops or restarts the world clock's sky for everyone (!time freeze|unfreeze)",
             {{"frozen", Type::Boolean, true, "true stops it, false lets it run"}}, "world",
             [this](const Params& p, const std::string& by) {
                 CommandAnswer out;
                 out.say(rate_world_clock(p.at("frozen").get<bool>(), std::nullopt, by));
                 out.data = world_clock_json();
                 return out;
             }});
    api.add({"time.speed", "how fast the world clock runs for everyone (!time speed <x> [<night x>] | speed default)",
             {{"scalar", Type::Number, false, "game seconds a real second by day, 0-1000 (retail 6); 0 freezes"},
              {"night", Type::Number, false, "the night's further factor, more than 0 up to 100 (retail 1.5)"},
              {"default", Type::Boolean, false, "true: back to config/world-time.json's rates"}},
             "world",
             [this](const Params& p, const std::string& by) {
                 const bool back = p.value("default", false);
                 if (back == (p.contains("scalar") || p.contains("night")))
                     return CommandAnswer::refused("bad_params", "give scalar (and night), or default: true");
                 CommandAnswer out;
                 if (back) {
                     out.say(rate_world_clock(false, world_time_settings().rates(), by));
                 } else {
                     auto rates = world_clock().rates();
                     if (p.contains("scalar")) {
                         const double scalar = p.at("scalar").get<double>();
                         if (!(scalar >= 0) || scalar > 1000) return CommandAnswer::refused("bad_params", "scalar is 0-1000");
                         rates.scalar = scalar;
                     }
                     if (p.contains("night")) {
                         const double night = p.at("night").get<double>();
                         if (!(night > 0) || night > 100)
                             return CommandAnswer::refused("bad_params", "night is more than 0, up to 100");
                         rates.night_scalar = night;
                     }
                     // As !time speed 0 does: a scalar of 0 is a freeze, the rates left as they were.
                     out.say(p.value("scalar", 1.0) == 0 ? rate_world_clock(true, std::nullopt, by)
                                                         : rate_world_clock(false, rates, by));
                 }
                 out.data = world_clock_json();
                 return out;
             }});

    // ---- Creatures (creature.spawn, creature.despawn, creature.despawn_area, creature.set_behaviour) ----------------
#include "features/gm_tools/net/gm_spawn_api.inl"
    // A creature the dev API placed, or a GM spawn: the world's own are killed, never taken away.
    api.add({"creature.despawn", "takes a placed creature (dev-N) or a GM spawn (gm-N) off the board for good",
             {{"id", Type::Text, true, "dev-3 or gm-12"}}, "world",
             [this, text](const Params& p, const std::string& by) {
                 const auto id = text(p, "id");
                 auto archetype = remove_dev_creature(id, by);
                 if (!archetype) archetype = despawn_gm_creature(by, id);   // `!despawn`'s, by its id
                 if (!archetype)
                     return CommandAnswer::refused("not_found", id + " is no placed creature or GM spawn standing "
                                                                     "(the world's own are killed, not despawned)");
                 CommandAnswer out;
                 out.say("Despawned " + id + (archetype->empty() ? "" : " (" + *archetype + ")"));
                 out.data = {{"id", id}, {"gone", true}};
                 return out;
             }});
    api.add({"creature.despawn_area", "takes every placed creature and GM spawn in a circle off the board",
             {{"x", Type::Number, true, "world x in cm"},
              {"y", Type::Number, true, "world y in cm"},
              {"radius_m", Type::Number, true, "metres, at most 1000"}},
             "world",
             [this](const Params& p, const std::string& by) {
                 const double radius_m = p.at("radius_m").get<double>();
                 if (!(radius_m > 0) || radius_m > 1000) return CommandAnswer::refused("bad_params", "radius_m is 0-1000");
                 const double x = p.at("x").get<double>(), y = p.at("y").get<double>();
                 std::vector<std::string> ids;
                 for (const auto& [actor, npc] : npc_combat_.all())
                     if ((dev_spawns_.count(npc.id) || gm_spawn(npc)) && std::hypot(npc.x - x, npc.y - y) <= radius_m * 100.0)
                         ids.push_back(npc.id);
                 auto gone = nlohmann::json::array();
                 for (const auto& id : ids)
                     if (remove_dev_creature(id, by) || despawn_gm_creature(by, id)) gone.push_back(id);
                 CommandAnswer out;
                 out.say(fmt::format("Despawned {} within {:g} m of ({:.0f}, {:.0f})", gone.size(), radius_m, x, y));
                 out.data = {{"despawned", std::move(gone)}};
                 return out;
             }});
    // !mob's temper on a creature already standing: hostile, defensive, passive, stationary, or back to its data.
    api.add({"creature.set_behaviour", "sets a creature's temper as !mob would have spawned it (leash stays the data's)",
             {{"id", Type::Text, true, "dev-3, gm-12, a population id or 0x<actor>"},
              {"behaviour", Type::Text, true, "data, hostile, defensive, passive or stationary"}},
             "world",
             [this, text](const Params& p, const std::string&) {
                 const auto behaviour = aoc::world::behaviour_from_word(text(p, "behaviour"));
                 if (!behaviour)
                     return CommandAnswer::refused("bad_params", "behaviour is data, hostile, defensive, passive or stationary");
                 const auto id = text(p, "id");
                 aoc::world::NpcCombatant* npc = nullptr;
                 if (id.rfind("0x", 0) == 0) {
                     try { npc = npc_combat_.mutable_find(std::stoull(id, nullptr, 16)); } catch (const std::exception&) {}
                 } else {
                     // By its id, as `take_gm_spawn_off` finds a GM spawn.
                     for (const auto& [actor, candidate] : npc_combat_.all())
                         if (candidate.id == id) { npc = npc_combat_.mutable_find(actor); break; }
                 }
                 if (!npc) return CommandAnswer::refused("not_found", "no creature " + id);
                 npc->behaviour = *behaviour;
                 npc_scan_grid_.full_rebuild = true;
                 if (*behaviour == aoc::world::MobBehaviour::Passive) npc_aggro_.forget(npc->actor_guid);
                 CommandAnswer out;
                 out.say(id + " is " + aoc::world::behaviour_name(*behaviour) + " now");
                 out.data = {{"id", id}, {"behaviour", aoc::world::behaviour_name(*behaviour)}};
                 return out;
             }});

    // ---- Players moved and given things (!goto, !giveitem) -------------------------------------------------------
    // The character is named; nobody else need be logged in. teleport_player holds a living player in the air until
    // the ground has loaded and then lets it fall, as !goto does (net/character/player_teleport.h).
#include "features/gm_tools/net/gm_teleport_api.inl"
    api.add({"player.give_item", "puts items into a character's backpack, as many stacks as it takes (!giveitem)",
             {target_param,
              {"item_id", Type::Text, true, "the item's record id, 0x..."},
              {"quantity", Type::Integer, false, "default 1, at most 10000"},
              {"quality", Type::Integer, false, "1-1000"}},
             "player",
             [this, text](const Params& p, const std::string&) {
                 CommandAnswer refusal;
                 const auto key = dev_api_player_key(p, refusal);
                 if (!key) return refusal;
                 uint64_t item = 0;
                 try { item = std::stoull(text(p, "item_id"), nullptr, 16); } catch (const std::exception&) {}
                 if (!item || !design_catalogs().definitions.all().count(item))
                     return CommandAnswer::refused("not_found", "no item record " + text(p, "item_id"));
                 const auto quantity = p.value("quantity", int64_t{1});
                 if (quantity < 1 || quantity > 10000) return CommandAnswer::refused("bad_params", "quantity is 1-10000");
                 std::optional<uint32_t> quality;
                 if (p.contains("quality")) {
                     const auto q = p.at("quality").get<int64_t>();
                     if (q < 1 || q > 1000) return CommandAnswer::refused("bad_params", "quality is 1-1000");
                     quality = static_cast<uint32_t>(q);
                 }
                 auto* cs = clients_.find(*key);
                 const auto state = character_states_.snapshot(*key);
                 if (!cs || !state) return CommandAnswer::refused("not_online", text(p, "target") + " is not logged in");
                 const auto granted =
                     grant_item_stacks(*cs, state->identity.id, item, static_cast<uint32_t>(quantity), quality);
                 const auto slot = granted.value("slot", int64_t{0});
                 const bool quest = granted.value("container", std::string()) == "quest";
                 const auto& definition = design_catalogs().definitions.at(item);
                 const auto label = aoc::gm_tools::ItemCatalogQuery::readable_label(definition);
                 CommandAnswer out;
                 out.say(fmt::format("{}{}{} -> {}'s {} slot {}", label,
                                     quantity > 1 ? fmt::format(" x{}", quantity) : std::string(),
                                     quality ? fmt::format(" (quality {})", *quality) : std::string(),
                                     state->identity.name, quest ? "quest items" : "backpack", slot));
                 out.data = {{"item", label}, {"item_id", aoc::gm_tools::ItemCatalogQuery::format_hex_id(item)},
                             {"item_record", definition.name}, {"quantity", quantity}, {"slot", slot},
                             {"container", quest ? "quest" : "backpack"}};
                 return out;
             }});

    // The console's typed player controls and read-only investigation feed.
#include "features/gm_tools/net/gm_dev_api.inl"
#include "features/gm_tools/net/gm_chat_api.inl"
#include "features/gm_tools/net/gm_chat_filter_api.inl"
#include "features/gm_tools/net/gm_records_api.inl"
#include "features/gm_tools/net/gm_items_api.inl"
#include "features/gm_tools/net/gm_world_api.inl"
#include "features/gm_tools/net/gm_testing_api.inl"
#include "features/gm_tools/net/gm_inventory_api.inl"
#include "features/gm_tools/net/gm_permissions_api.inl"
#include "features/gm_tools/net/gm_commands_api.inl"
#include "features/gm_tools/net/gm_names_api.inl"
#include "features/gm_tools/net/gm_moderation_api.inl"
    // The anti-cheat module's operations (features/anticheat/net/module.h): the cases. `allows` is read on the live door's HTTP thread too (see the module's dev_api.cpp).
    aoc::anticheat::install_dev_api(
        api,
        {[this] { return dev_->live(); }, [this] { return dev_->live_operator(); },
         [this](std::function<std::optional<nlohmann::json>(const aoc::devtools::live::DoorRequest&)> answer) { dev_->answer_off_game_with(std::move(answer)); }},
        [this](const std::string& account, std::string_view capability) { return gm_permissions_.allows(account, capability); },
        [this]() -> aoc::storage::pg::Database& { return config_.require_database(); });
    // Answer gm.permissions.get on the live door's HTTP thread: it touches only gm_permissions_ (Postgres pool)
    // and never game state, keeping admin-console polling (~40x/min) off the combat thread and client_mu_.
    dev_->answer_off_game_with([this, devapi = &api](const aoc::devtools::live::DoorRequest& request) -> std::optional<nlohmann::json> {
        if (request.route != aoc::devtools::live::Route::Console || !request.body.is_object() ||
            !request.body.contains("op") || !request.body.at("op").is_string() ||
            request.body.at("op").get<std::string>() != "gm.permissions.get")
            return std::nullopt;
        for (const char* key : {"character_id", "character_name", "server"})
            if (request.body.contains(key)) return std::nullopt;
        const auto* caller = request.by ? &*request.by : nullptr;
        return devapi->call(request.body, request.ceiling,
            [this, caller](const aoc::devtools::DevApiOp&, const nlohmann::json& p, const std::string&) {
                const auto username = p.value("username", std::string());
                try {
                    const auto account = caller ? caller->account_id : std::string();
                    const auto own = gm_permissions_.active_policy(account);
                    if (!own || !caller || !aoc::stats::ci_equals(own->username, caller->username))
                        return CommandAnswer::refused("forbidden", "An active account is required");
                    const auto own_caps = aoc::gm_tools::effective_capabilities(*own);
                    if (!aoc::stats::ci_equals(username, own->username) &&
                        std::find(own_caps.begin(), own_caps.end(), "access.manage") == own_caps.end())
                        return CommandAnswer::refused("forbidden", "access.manage is required to inspect other accounts");
                    auto result = gm_permissions_.view(username);
                    if (!result.value("ok", false))
                        return CommandAnswer::refused(result.value("code", "bad_params"),
                                                      result.value("error", "Policy could not be read"));
                    CommandAnswer out;
                    out.data = std::move(result);
                    return out;
                } catch (const aoc::storage::pg::DatabaseError& error) {
                    spdlog::warn("[GM] Permission read unavailable (SQLSTATE {})", error.sqlstate());
                    return CommandAnswer::refused("unavailable", "Account permissions are unavailable");
                }
            });
    });

    // ---- Nodes (node_commands.inl) -------------------------------------------------------------
    api.add({"node.info", "a node at a glance: stage, experience, citizens, mayor, plots by state (!nodeinfo)",
             {node_param}, "world",
             [this, text](const Params& p, const std::string&) { return node_levels_.info(text(p, "node")); },
             kRead});
    // `force` is our choice, not retail's (the guard on a fall to Wilderness, 2026-11-18): the word `!nodelevel <node> 0 force` ends with.
    api.add({"node.set_stage", "sets a node's stage, 0 Wilderness to 6 Metropolis; the town rebuilds (!nodelevel); a fall to 0 while "
                               "marketplace listings stand there is refused (listings_stand) unless force, where the market would take them "
                               "off (it runs and returns closed markets by mail)",
             {node_param, {"stage", Type::Integer, true, "0-6"},
              {"force", Type::Boolean, false, "true: stage 0 although marketplace listings stand there (default false: refused)"}}, "world",
             [this, text](const Params& p, const std::string&) {
                 const auto stage = p.at("stage").get<int64_t>();
                 if (stage < 0 || stage > 6) return CommandAnswer::refused("bad_params", "stage is 0-6");
                 return node_levels_.level(text(p, "node"), static_cast<uint8_t>(stage), p.value("force", false));
             }});
    api.add({"node.add_xp", "adds node experience as an action's grant would; enough raises the stage (!nodexp)",
             {node_param, {"amount", Type::Integer, true, "experience, above 0"}}, "world",
             [this, text](const Params& p, const std::string&) {
                 const auto amount = p.at("amount").get<int64_t>();
                 if (amount < 1 || amount > std::numeric_limits<uint32_t>::max())
                     return CommandAnswer::refused("bad_params", "amount is a whole number above 0");
                 return node_levels_.experience(text(p, "node"), static_cast<uint32_t>(amount));
             }});
    // A plot command's outcome as an answer: refused or not, its one line, and the node it was about.
    const auto plot_answer = [](const aoc::net::NodePlots::Outcome& outcome, const aoc::world::CityNodeRecord& node) {
        CommandAnswer out;
        if (outcome.refused) out.refuse("refused", outcome.text);
        else out.say(outcome.text);
        out.data = {{"node", node.label()}, {"guid", fmt::format("{:#x}", node.guid)}, {"changed", outcome.changed}};
        return out;
    };
    api.add({"node.build", "every plot of the node's current stage at once (!nodebuild)",
             {node_param, {"form", Type::Text, false, "operational (default), construction, empty or stations"}}, "world",
             [this, text, plot_answer](const Params& p, const std::string&) {
                 CommandAnswer out;
                 const auto* node = node_levels_.find_node(text(p, "node"), out);
                 if (!node) return out;
                 if (!node_plot_commands_)
                     return CommandAnswer::refused("unavailable", "Node plots are not available (replay/relay mode)");
                 const auto form = p.contains("form") ? text(p, "form") : std::string();
                 return plot_answer(node_plot_commands_->build_command(node->guid, node_levels_.level_if_loaded(node->guid),
                                                                       form, static_cast<int64_t>(synchronized_seconds())),
                                    *node);
             }});
    api.add({"node.set_plot",
             "shows one plot, or sets its building and state, empties it, sets an expansion, or delivers to its crate "
             "(!nodeplot)",
             {node_param,
              {"plot", Type::Text, true, "the plot's name: Plot_18_Service"},
              {"building", Type::Text, false, "a building the plot offers, by record or display name"},
              {"state", Type::Integer, false, "0-7 (default 2, operational); alone, the plot keeps its building"},
              {"empty", Type::Boolean, false, "true: back to the design default"},
              {"expansion", Type::Text, false, "an expansion by name (!nodeplot ... exp)"},
              {"expansion_state", Type::Integer, false, "0-10 with expansion (default 0, finished)"},
              {"contribute", Type::Text, false, "an item for the active crate: 0x<id> or its number in the crate list"},
              {"count", Type::Integer, false, "with contribute, default 1"}},
             "world",
             [this, text, plot_answer](const Params& p, const std::string&) {
                 CommandAnswer out;
                 const auto* node = node_levels_.find_node(text(p, "node"), out);
                 if (!node) return out;
                 if (!node_plot_commands_)
                     return CommandAnswer::refused("unavailable", "Node plots are not available (replay/relay mode)");
                 const bool empty = p.value("empty", false);
                 const int forms = static_cast<int>(empty) + static_cast<int>(p.contains("building")) +
                                   static_cast<int>(p.contains("expansion")) + static_cast<int>(p.contains("contribute"));
                 if (forms > 1) return CommandAnswer::refused("bad_params", "one of empty, building, expansion, contribute");
                 if (p.contains("state") && forms > 0 && !p.contains("building"))
                     return CommandAnswer::refused("bad_params", "state goes with a building or alone");
                 if (p.contains("expansion_state") && !p.contains("expansion"))
                     return CommandAnswer::refused("bad_params", "expansion_state goes with an expansion");
                 if (p.contains("count") && !p.contains("contribute"))
                     return CommandAnswer::refused("bad_params", "count goes with contribute");
                 // !nodeplot's own words after the node: <plot> [empty | [<building>] [state] | exp <x> [s] | contribute <i> [n]].
                 std::vector<std::string> words{text(p, "plot")};
                 if (empty) words.push_back("empty");
                 if (p.contains("building")) words.push_back(text(p, "building"));
                 if (p.contains("state")) {
                     const auto state = p.at("state").get<int64_t>();
                     if (state < 0 || state > aoc::world::building_state::kMax)
                         return CommandAnswer::refused("bad_params", "state is 0-7");
                     words.push_back(std::to_string(state));
                 }
                 if (p.contains("expansion")) {
                     words.insert(words.end(), {"exp", text(p, "expansion")});
                     if (p.contains("expansion_state")) {
                         const auto state = p.at("expansion_state").get<int64_t>();
                         if (state < 0 || state > 10) return CommandAnswer::refused("bad_params", "expansion_state is 0-10");
                         words.push_back(std::to_string(state));
                     }
                 }
                 if (p.contains("contribute")) {
                     words.insert(words.end(), {"contribute", text(p, "contribute")});
                     if (p.contains("count")) words.push_back(std::to_string(p.at("count").get<int64_t>()));
                 }
                 // A delivery's feed (the crate window) is the contributor's: with nobody behind the op, none is sent.
                 return plot_answer(node_plot_commands_->command(node->guid, node_levels_.level_if_loaded(node->guid), words,
                                                                 static_cast<int64_t>(synchronized_seconds())),
                                    *node);
             }});

    // ---- Resource nodes (!res, net/gathering/resource_controls.h) ------------------------------
    // No sender, so no "here": every op that needs a spot takes x and y. "Harvested" with nobody behind it is
    // res.deplete -- the node empty and its own respawn clock running, no loot, no experience, no node experience to
    // anyone; res.harvest_as names the character the gathered update's lock names.
    const DevApiParam id_param{"id", Type::Text, true, "the node's id from the map or res.near: f:..., a<hex>, r<n>"};
    const DevApiParam x_param{"x", Type::Number, true, "world x in cm"};
    const DevApiParam y_param{"y", Type::Number, true, "world y in cm"};
    const DevApiParam type_param{"type", Type::Text, false, "only nodes whose kind holds this word: Copper, Oak"};
    api.add({"res.kinds", "spawnable resource kinds whose name holds the text",
             {{"text", Type::Text, true, "part of a name: Copper"}}, "world",
             [res, text](const Params& p, const std::string&) { return res({"kinds", text(p, "text")}); }, kRead});
    api.add({"res.info", "one resource node: kind, tier, spot, state", {id_param}, "world",
             [res, text](const Params& p, const std::string&) { return res({"info", text(p, "id")}); }, kRead});
    api.add({"res.respawn", "one resource node full again (a hidden spot back)", {id_param}, "world",
             [res, text](const Params& p, const std::string&) { return res({"respawn", text(p, "id")}); }});
    api.add({"res.despawn", "one resource node gone (a foliage spot hidden)", {id_param}, "world",
             [res, text](const Params& p, const std::string&) { return res({"despawn", text(p, "id")}); }});
    api.add({"res.deplete",
             "one resource node harvested with nobody harvesting: empty, its own respawn clock running; no loot, no "
             "experience, no node experience to anyone",
             {id_param}, "world",
             [res, text](const Params& p, const std::string&) { return res({"harvested", text(p, "id")}); }});
    api.add({"res.harvest_as",
             "one resource node marked harvested as a character (the gathered lock names it); still no loot: a real "
             "harvest is the character's own",
             {id_param, target_param}, "player",
             [this, text](const Params& p, const std::string&) {
                 CommandAnswer refusal;
                 const auto key = dev_api_player_key(p, refusal);
                 if (!key) return refusal;
                 resource_caller_ = *key;
                 auto out = resource_controls_.command({"harvested", text(p, "id")}, std::nullopt, [](const std::string&) {});
                 resource_caller_.clear();
                 return out;
             }});
    api.add({"res.near", "the resource nodes around a spot, nearest first",
             {x_param, y_param, {"radius_m", Type::Number, false, "metres, default 30, at most 1000"}, type_param},
             "world",
             [res, text, word](const Params& p, const std::string&) {
                 std::vector<std::string> words{"near"};
                 if (p.contains("radius_m")) words.push_back(word(p, "radius_m"));
                 words.insert(words.end(), {"at", word(p, "x"), word(p, "y")});
                 if (p.contains("type")) words.insert(words.end(), {"type", text(p, "type")});
                 return res(words);
             },
             kRead});
    api.add({"res.times", "harvested or hidden resource nodes around a spot, with a respawn countdown",
             {x_param, y_param, {"radius_m", Type::Number, false, "metres, default 30, at most 1000"}, type_param},
             "world",
             [res, text, word](const Params& p, const std::string&) {
                 std::vector<std::string> words{"times"};
                 if (p.contains("radius_m")) words.push_back(word(p, "radius_m"));
                 words.insert(words.end(), {"at", word(p, "x"), word(p, "y")});
                 if (p.contains("type")) words.insert(words.end(), {"type", text(p, "type")});
                 return res(words);
             },
             kRead});
    api.add({"res.area",
             "respawns, depletes (harvested, nobody harvesting) or despawns every resource node in a circle, or "
             "(respawn only) the whole world",
             {{"action", Type::Text, true, "respawn, harvested or despawn"},
              {"radius_m", Type::Number, false, "metres (harvested and despawn: at most 1000)"},
              {"world", Type::Boolean, false, "true: the whole world (respawn only), no x/y/radius"},
              {"x", Type::Number, false, "world x in cm, with radius_m"},
              {"y", Type::Number, false, "world y in cm, with radius_m"},
              type_param},
             "world",
             [res, text, word](const Params& p, const std::string&) {
                 const auto action = text(p, "action");
                 if (action != "respawn" && action != "despawn" && action != "harvested")
                     return CommandAnswer::refused("bad_params", "action is respawn, harvested or despawn");
                 const bool world = p.value("world", false);
                 if (world == p.contains("radius_m"))
                     return CommandAnswer::refused("bad_params", "give radius_m with x and y, or world: true");
                 std::vector<std::string> words{"area", action, world ? std::string("world") : word(p, "radius_m")};
                 if (!world) {
                     if (!p.contains("x") || !p.contains("y"))
                         return CommandAnswer::refused("bad_params", "radius_m goes with x and y");
                     words.insert(words.end(), {"at", word(p, "x"), word(p, "y")});
                 }
                 if (p.contains("type")) words.insert(words.end(), {"type", text(p, "type")});
                 return res(words);
             }});
    api.add({"res.reset", "every harvested node full, hidden spots back, GM nodes removed, rares re-rolled", {}, "world",
             [res](const Params&, const std::string&) { return res({"reset"}); }});

    #include "features/gm_tools/net/gm_bot_api.inl"
    #include "features/live_rates/net/live_rates_api.inl"
}
#endif
