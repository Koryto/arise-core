// Included INSIDE GameServer::install_dev_api, after its parameter/type helpers.
// Typed controls used by arise-core-dev-tools. The state changes are the same
// CharacterEditInbox, WorldState and death/announcement paths the game uses.

const auto gm_player_result = [this](const std::string& key) {
    CommandAnswer out;
    const auto state = character_states_.snapshot(key);
    if (!state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
    out.data = {{"character_id", state->identity.id}, {"player", dev_->player_now(state->identity.id)}};
    return out;
};
const auto gm_amount = [](const std::string& text, float maximum) -> std::optional<float> {
    if (text.empty() || text.size() > 64) return std::nullopt;  // operator input, not a client wire limit
    const bool percent = text.back() == '%';
    const auto* end = text.data() + text.size() - (percent ? 1 : 0);
    double value = 0;
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) || !(value > 0)) return std::nullopt;
    if (percent) value *= static_cast<double>(maximum) / 100.0;
    if (!std::isfinite(value) || value > std::numeric_limits<float>::max() || !(static_cast<float>(value) > 0))
        return std::nullopt;
    return static_cast<float>(value);
};

api.add({"creature.kill", "kills a creature by its spawn id or actor id, with no player needed",
         {{"id", Type::Text, true, "gm-N, dev-N, a population id, or 0x<actor>"}}, "world",
         [this](const Params& p, const std::string&) {
             const auto id = p.at("id").get<std::string>();
             uint64_t actor = 0;
             if (id.starts_with("0x")) {
                 const auto parsed = std::from_chars(id.data() + 2, id.data() + id.size(), actor, 16);
                 if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || actor == 0)
                     return CommandAnswer::refused("bad_params", "id is a spawn id or a complete 0x<actor> id");
             } else if (const auto* by_id = npc_combat_.find_id(id)) {
                 actor = by_id->actor_guid;
             }
             const auto* npc = npc_combat_.find(actor);
             if (!npc) return CommandAnswer::refused("not_found", "No creature " + id);
             // The GM's kill of a creature, the one `!slay` runs too (gm_creature_kill.inl, `gm_kill_creature`).
             const auto kill = gm_kill_creature(actor);
             if (!kill.killed) return CommandAnswer::refused("dead", "The creature is already dead");
             CommandAnswer out;
             out.data = {{"id", npc->id}, {"actor", fmt::format("{:#x}", actor)}, {"dead", kill.dead}};
             out.say(kill.dead ? npc->id + " is dead" : npc->id + " stands: it took no blow, its turn-in's outcome is not known yet");
             return out;
         }});

api.add({"player.set_level", "sets an online character's level (!setlevel)",
         {target_param, {"level", Type::Integer, true, "1-50"}}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             if (p.at("level") < 1 || p.at("level") > 50)
                 return CommandAnswer::refused("bad_params", "level is 1-50");
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             const auto state = character_states_.snapshot(*key);
             if (!state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             character_edits_.execute({{"character_id", state->identity.id}, {"operation", "set_level"}, {"value", p.at("level")}});
             auto out = gm_player_result(*key);
             out.say(fmt::format("{} is now level {}", state->identity.name, p.at("level").get<uint32_t>()));
             return out;
         }});

api.add({"player.flags", "sets god mode or whether creatures chase an online character (!god, !chase)",
         {target_param, {"god", Type::Boolean, false, "true: creature and zone blows deal no damage"},
          {"chase", Type::Boolean, false, "true: creatures chase this character"}}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             if (!p.contains("god") && !p.contains("chase"))
                 return CommandAnswer::refused("bad_params", "give god, chase, or both");
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             if (!cs) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (p.contains("god")) cs->invulnerable = p.at("god").get<bool>();
             if (p.contains("chase")) cs->chased = p.at("chase").get<bool>();
             auto out = gm_player_result(*key);
             out.data["flags"] = {{"god", cs->invulnerable}, {"chase", cs->chased}};
             out.say(fmt::format("God mode {}, creature chase {}", cs->invulnerable ? "on" : "off", cs->chased ? "on" : "off"));
             return out;
         }});

api.add({"player.heal", "restores health on a living character; a percentage is of maximum health",
         {target_param, {"amount", Type::Text, false, "positive points or a percentage; default 100%"}}, "player",
         [this, gm_amount, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             const auto before = character_states_.snapshot(*key);
             if (!before) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (before->dead) return CommandAnswer::refused("dead", "The character is dead; revive it first");
             const auto amount = gm_amount(p.value("amount", std::string("100%")), before->health.maximum);
             if (!amount) return CommandAnswer::refused("bad_params", "amount is positive points or a percentage, e.g. 500 or 30%");
             if (!character_states_.heal(before->identity.id, *amount))
                 return CommandAnswer::refused("not_online", "The character is no longer logged in");
             auto out = gm_player_result(*key);
             const auto after = character_states_.snapshot(*key);
             out.data["healed"] = after ? after->health.current - before->health.current : 0.0f;
             out.say(fmt::format("{} healed for {}", before->identity.name, out.data["healed"].get<float>()));
             return out;
         }});

api.add({"player.damage", "damages a living character through shields and unkillable effects (!hurt)",
         {target_param, {"amount", Type::Text, true, "positive points or a percentage of maximum health"}}, "player",
         [this, gm_amount, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             const auto before = character_states_.snapshot(*key);
             if (!cs || !before) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (before->dead) return CommandAnswer::refused("dead", "The character is already dead");
             const auto amount = gm_amount(p.at("amount").get<std::string>(), before->health.maximum);
             if (!amount) return CommandAnswer::refused("bad_params", "amount is positive points or a percentage, e.g. 500 or 30%");
             const auto shield_before = character_states_.temporary_health(before->identity.id);
             character_states_.damage(before->identity.id, *amount, health_floor(*key));
             const auto after = character_states_.snapshot(*key);
             const auto absorbed = shield_before - character_states_.temporary_health(before->identity.id);
             const auto taken = after ? before->health.current - after->health.current : 0.0f;
             note_blow(before->identity.name, absorbed, taken, before->identity.name, "player.damage");
             if (after && after->dead && telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death(*key, aoc::telemetry::DeathCause::Gm, {});
             // The same reactions as !hurt: no fabricated striker or hit, but a real Health stat mod and lethal flag.
             const bool lethal = aoc::abilities::blow_would_kill(*amount, absorbed, before->health.current);
             if (after && !after->dead) {
                 aoc::world::ReactionEvent event;
                 event.stat_mods = {{aoc::world::kHealthStat, -*amount}};
                 event.hit_flags = aoc::abilities::player_blow_flags({}, false, lethal);
                 effects().owner_is_hit(*key, character_actor(*key), event, 0);
             }
             settle_player_death(*cs, cs->addr, *key);
             auto out = gm_player_result(*key);
             out.data["absorbed"] = absorbed;
             out.data["damage"] = taken;
             out.say(fmt::format("{} took {} damage; {} absorbed", before->identity.name, taken, absorbed));
             return out;
         }});

api.add({"player.revive", "revives a dead character where it lies, with every pool full (!revive)",
         {target_param}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             if (!cs) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (!revive_player(*key, "player.revive")) return CommandAnswer::refused("alive", "The character is not dead");
             settle_player_death(*cs, cs->addr, *key);
             auto out = gm_player_result(*key);
             out.say("Revived where the character lies");
             return out;
         }});

api.add({"player.kill", "kills an online character and runs the normal death handling", {target_param}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             const auto state = character_states_.snapshot(*key);
             if (!cs || !state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (state->dead) return CommandAnswer::refused("dead", "The character is already dead");
             character_edits_.execute({{"character_id", state->identity.id}, {"operation", "set_health"}, {"value", 0}});
             if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_death(*key, aoc::telemetry::DeathCause::Gm, {});
             // A GM's kill is a test's tool, not a killing: it takes nothing of the bags and lays no pile, so a plan keeps its bags (docs/player-death-ashes.md, "Deaths that cost nothing").
             exempt_death_from_ashes(*key);
             settle_player_death(*cs, cs->addr, *key);
             auto out = gm_player_result(*key);
             out.say(state->identity.name + " is dead");
             return out;
         }});

api.add({"player.gm_status", "reads invisibility and no-clip flight; flying-mount speed is not verified",
         {target_param}, "player",
         [this](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             const auto state = character_states_.snapshot(*key);
             if (!state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             CommandAnswer out;
             out.data = {{"character_id", state->identity.id}, {"game_master", state->identity.game_master},
                         {"hidden", state->gm_hidden}, {"fly", state->gm_no_clip}, {"no_clip", state->gm_no_clip},
                         {"flight_mode", "no_clip"}, {"speed_supported", false}};
             out.say("Flight uses no-clip at the client's default speed; flying-mount speed is not verified");
             return out;
         }, kRead});

api.add({"player.set_hidden", "sets invisibility on an online GM character (!hide)",
         {target_param, {"hidden", Type::Boolean, true, "true: invisible, false: visible"}}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             const auto state = character_states_.snapshot(*key);
             if (!state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (!state->identity.game_master) return CommandAnswer::refused("not_gm", "Invisibility needs a game-master character");
             const bool hidden = p.at("hidden").get<bool>();
             character_edits_.execute({{"character_id", state->identity.id}, {"operation", "set_gm_hidden"}, {"value", hidden}});
             auto out = gm_player_result(*key);
             out.data["hidden"] = hidden;
             out.say(hidden ? "Hidden" : "Visible");
             return out;
         }});

api.add({"player.set_fly", "sets no-clip flight at the client's default speed; flying-mount speed is unverified",
         {target_param, {"fly", Type::Boolean, true, "true: no-clip flight, false: normal movement"}}, "player",
         [this, gm_player_result](const Params& p, const std::string&) {
             CommandAnswer refusal;
             const auto key = dev_api_player_key(p, refusal);
             if (!key) return refusal;
             auto* cs = clients_.find(*key);
             const auto state = character_states_.snapshot(*key);
             if (!cs || !state) return CommandAnswer::refused("not_online", "The character is no longer logged in");
             if (!state->identity.game_master) return CommandAnswer::refused("not_gm", "Flight needs a game-master character");
             const bool fly = p.at("fly").get<bool>();
             if (fly && state->dead) return CommandAnswer::refused("dead", "Revive the character before enabling flight");
             if (fly && cs->active_mount && cs->active_mount->ridden)
                 return CommandAnswer::refused("mounted", "Dismount before enabling flight");
             // client_routine.txt:14-16,53-60: bGmNoClip selects MOVE_Flying (5). The flag itself is live-tested
             // in docs/gm-abilities-live.md. MaxFlySpeed 800 in docs/mounts.md:298 is the Gryphon's, not this pawn's.
             character_edits_.execute({{"character_id", state->identity.id}, {"operation", "set_gm_no_clip"}, {"value", fly}});
             auto out = gm_player_result(*key);
             out.data["fly"] = fly;
             out.data["no_clip"] = fly;
             out.data["speed_supported"] = false;
             out.say(fly ? "No-clip flight on at the client's default speed; flying-mount speed is not verified" : "No-clip flight off");
             return out;
         }});

api.add({"server.announce", "announces on screen and in every online player's chat (!announce)",
         {{"text", Type::Text, true, "a nonempty single line within the 8192-byte staff transport budget"}}, "world",
         [this](const Params& p, const std::string&) {
             const auto message = p.at("text").get<std::string>();
             if (message.empty() || message.size() > kAnnounceMaxBytes || message.find_first_not_of(' ') == std::string::npos ||
                 std::any_of(message.begin(), message.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
                 return CommandAnswer::refused("bad_params", "text is a nonempty single line of at most 8192 bytes");
             const auto reached = announce_to_world(message);
             CommandAnswer out;
             out.data = {{"text", message}, {"reached", reached}};
             out.say(fmt::format("Announced to {} player{}", reached, reached == 1 ? "" : "s"));
             return out;
         }});

api.add({"server.logs", "reads recent sanitized server logs from the in-memory feed, oldest first",
         {{"after", Type::Integer, false, "last returned cursor; default 0 starts with the oldest retained line"},
          {"limit", Type::Integer, false, "1-100 lines, default 100"},
          {"level", Type::Text, false, "minimum severity: trace, debug, info, warn, error or critical"},
          {"tag", Type::Text, false, "bracketed log tag, e.g. Combat; at most 64 bytes"},
          {"text", Type::Text, false, "case-insensitive text filter, at most 128 bytes"}}, "world",
         [this](const Params& p, const std::string&) {
             if (!config_.log_feed) return CommandAnswer::refused("unavailable", "This server has no live log feed");
             if ((p.contains("after") && p.at("after") < 0) ||
                 (p.contains("limit") && (p.at("limit") < 1 || p.at("limit") > aoc::gm_tools::kLogFeedPageLines)))
                 return CommandAnswer::refused("bad_params", "after is a nonnegative cursor; limit is 1-100");
             aoc::gm_tools::LogQuery query;
             query.after = p.value("after", uint64_t{0});
             query.limit = p.value("limit", aoc::gm_tools::kLogFeedPageLines);
             query.level = p.value("level", std::string());
             query.tag = p.value("tag", std::string());
             query.text = p.value("text", std::string());
             aoc::gm_tools::LogPage page;
             try { page = config_.log_feed->read(query); }
             catch (const std::invalid_argument& error) { return CommandAnswer::refused("bad_params", error.what()); }
             auto lines = Params::array();
             for (const auto& line : page.lines)
                 lines.push_back({{"id", line.id}, {"time", line.time}, {"level", line.level}, {"text", line.text}});
             CommandAnswer out;
             out.data = {{"lines", std::move(lines)}, {"next", page.next}, {"oldest", page.oldest}, {"lost", page.lost}};
             aoc::devtools::live::scrub_private(out.data);
             return out;
         }, kRead});
