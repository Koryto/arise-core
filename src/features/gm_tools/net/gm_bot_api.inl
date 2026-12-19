// Included inside install_dev_api. TestPlayer's actual seated state decides the typed outcome.
// TestPlayer seats several bots; a bare call acts on the first one (`first_bot_key`), a name on that one.
const auto gm_bot_available = [] {
    return AOC_DEV_TOOLS && aoc::config::dev_settings::flag("AOC_DEV_TOOLS");
};
const auto gm_bot_current = [this] { return character_states_.snapshot(first_bot_key()); };
const auto gm_bot_key_of = [this](const std::string& name) {
    for (const auto& key : bot_keys()) {
        const auto state = character_states_.snapshot(key);
        if (state && aoc::stats::ci_equals(state->identity.name, name)) return key;
    }
    return std::string();
};
const auto gm_bot_name = [](const std::string& value) {
    // Operator input, not a game/wire limit. One atom cannot smuggle command-parser arguments.
    return !value.empty() && value.size() <= 40 && !aoc::stats::ci_equals(value, "at") &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        });
};
const auto gm_bot_run = [this, gm_bot_available](const std::string& line) {
    if (!gm_bot_available())
        return CommandAnswer::refused("unavailable", "Test bots require a development server with dev commands enabled");
    CommandAnswer out;
    for (const auto& reply : run_server_line(line)) out.say(reply.text);
    return out;
};
const auto gm_bot_row = [](const auto& state) {
    return Params{{"character_id", state.identity.id}, {"name", state.identity.name},
                  {"class", state.identity.class_name}, {"level", state.identity.level}};
};

api.add({"bot.login", "logs one transient test avatar in and verifies its actual seated identity",
         {{"class", Type::Text, true, "Fighter, Mage, Cleric, ..."},
          {"level", Type::Integer, false, "1-50, default 25"},
          {"name", Type::Text, false, "1-40 letters/digits/_/-; default <Class>Bot"},
          {"x", Type::Number, false, "where it stands, cm (with y and z)"},
          {"y", Type::Number, false, "cm"}, {"z", Type::Number, false, "cm"}}, "world",
         [this, gm_bot_available, gm_bot_current, gm_bot_name, gm_bot_run, gm_bot_row](const Params& p, const std::string&) {
             if (!gm_bot_available())
                 return CommandAnswer::refused("unavailable", "Test bots require a development server with dev commands enabled");
             const auto cls = aoc::net::canonical_class(p.at("class").get<std::string>());
             const auto level = p.value("level", int64_t{25});
             const auto name = p.value("name", cls + "Bot");
             if (cls.empty() || level < 1 || level > aoc::net::TestBots::kMostLevel || !gm_bot_name(name))
                 return CommandAnswer::refused("bad_params", "Choose a known class, level 1-50 and one explicit bot name (not 'at')");
             const int at = static_cast<int>(p.contains("x")) + static_cast<int>(p.contains("y")) + static_cast<int>(p.contains("z"));
             if (at != 0 && at != 3) return CommandAnswer::refused("bad_params", "A spot is x, y and z together");
             std::array<double, 3> position{};
             if (at) {
                 position = {p.at("x").get<double>(), p.at("y").get<double>(), p.at("z").get<double>()};
                 if (!aoc::net::valid_character_position(position))
                     return CommandAnswer::refused("bad_params", "The test avatar's position is outside the world");
             }
             if (!first_bot_key().empty()) {
                 const auto current = gm_bot_current();
                 return CommandAnswer::refused("refused", current ? "A player bot is already logged in: " + current->identity.name
                                                                    : "The current test avatar state is unavailable; refresh before changing it");
             }
             std::string line = "!bot login " + cls + " " + std::to_string(level) + " " + name;
             if (at) line += fmt::format(" at {} {} {}", position[0], position[1], position[2]);
             auto out = gm_bot_run(line);
             if (!out.ok) return out;
             const auto current = gm_bot_current();
             if (first_bot_key().empty() || !current || current->identity.id.empty() ||
                 !aoc::stats::ci_equals(current->identity.name, name) || current->identity.class_name != cls ||
                 current->identity.level != static_cast<uint32_t>(level)) {
                 out.refuse("refused", "The server did not confirm the requested test avatar identity; inspect its response before repeating the action");
                 return out;
             }
             out.data = {{"bot", gm_bot_row(*current)}};
             return out;
         }});

api.add({"bot.logout", "logs a test avatar out; a supplied name must match a seated avatar, none means the first",
         {{"name", Type::Text, false, "a seated avatar's name, compared without case sensitivity"}}, "world",
         [this, gm_bot_available, gm_bot_current, gm_bot_key_of, gm_bot_name, gm_bot_run](const Params& p, const std::string&) {
             if (!gm_bot_available())
                 return CommandAnswer::refused("unavailable", "Test bots require a development server with dev commands enabled");
             const auto current = gm_bot_current();
             if (first_bot_key().empty() || !current)
                 return CommandAnswer::refused("not_online", "No current test avatar is available");
             const auto name = p.value("name", current->identity.name);
             if (!gm_bot_name(name)) return CommandAnswer::refused("bad_params", "Choose one explicit bot name");
             const auto key = gm_bot_key_of(name);
             if (key.empty()) return CommandAnswer::refused("refused", "The selected name does not match a seated test avatar");
             const auto chosen = character_states_.snapshot(key);
             auto out = gm_bot_run("!bot logout " + chosen->identity.name);
             if (!out.ok) return out;
             if (!gm_bot_key_of(chosen->identity.name).empty()) {
                 out.refuse("refused", "The test avatar is still seated; inspect the server response before repeating the action");
                 return out;
             }
             out.data = {{"name", chosen->identity.name}, {"logged_out", true}};
             return out;
         }});

api.add({"bot.list", "reads the actual transient test avatars, with the original human reply", {}, "world",
         [this, gm_bot_available, gm_bot_run, gm_bot_row](const Params&, const std::string&) {
             if (!gm_bot_available())
                 return CommandAnswer::refused("unavailable", "Test bots require a development server with dev commands enabled");
             auto out = gm_bot_run("!bot list");
             if (!out.ok) return out;
             auto rows = Params::array();
             for (const auto& key : bot_keys()) {
                 const auto state = character_states_.snapshot(key);
                 if (!state) {
                     out.refuse("unavailable", "The current test avatar state is unavailable");
                     return out;
                 }
                 rows.push_back(gm_bot_row(*state));
             }
             out.data = {{"bots", std::move(rows)}};
             return out;
         }, kRead});
