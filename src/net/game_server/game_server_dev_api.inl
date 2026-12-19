// Included inside GameServer (net/game_server.h), on a dev-tools build only.
// The world's ops of the console's dev API (devtools/console/dev_api.h,
// docs/chat-commands.md "Dev API"): the clock, creatures placed at a point,
// players moved and given items, nodes, resource nodes and player bots,
// asked for by name with typed parameters and no character behind them,
// so the console works with nobody logged in (Keith 2026-10-07: "the
// console must NOT depend on ! chat commands at all"; 2026-10-08: "I need
// this expanded").
//
// Each op calls exactly what its "!..." command calls -- NodeLevelService's
// level/experience/info for !nodelevel/!nodexp/!nodeinfo, NodePlotCommands
// for !nodeplot/!nodebuild, ResourceControls::command for !res,
// run_server_line for !bot, jump_world_clock/rate_world_clock for !time,
// teleport_player for !goto, grant_item_stacks for !giveitem, find_mob_class
// for !mob -- so a chat command and an op cannot disagree. What a command
// reads from its sender (where it stands, which character harvests) an op
// takes as a parameter or refuses without. Every op that changes something
// answers with the new state in `data`; the read ops (DevApiAccess::Read) are
// what a viewer polls instead of parsing the log.

// ---- Creatures the dev API places (creature.spawn) ---------------------------------------------------------------
// A creature placed at a world point stands as the world's own do: a population actor (monster_population.inl),
// opened by the population tick to whoever comes near, fought, chased and killed like one -- so nobody has to be
// logged in, and no player's position, target or zone is read. Unlike the world's own it never stands up again once
// dead (respawn 0), and creature.despawn takes it off the board for good.
std::map<std::string, uint64_t> dev_spawns_;   // its id ("dev-3") to its actor
uint64_t dev_spawn_counter_ = 0;
nlohmann::json dev_creature_json(const std::string& id, uint64_t actor);
std::optional<std::string> remove_dev_creature(const std::string& id, const std::string& by);
aoc::net::CommandAnswer place_dev_creatures(const nlohmann::json& p, const std::string& by);
std::optional<std::string> dev_api_player_key(const nlohmann::json& p, aoc::net::CommandAnswer& refusal);

// Registered once, when the dev tools start (GameServer::start).
void install_dev_api(aoc::devtools::DevApi& api);
