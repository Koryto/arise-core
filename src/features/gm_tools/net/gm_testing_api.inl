// Included inside install_dev_api. These controls read the same catalogs/stores and
// use the same purchase, grant and cast paths as the game's existing GM commands.
const auto testing_skill_rows = [this](const std::string& key) {
    auto rows = Params::array();
    const auto owner = skill_relay_.owner(key);
    if (!owner) return rows;
    for (const auto& skill : aoc::net::skills_for(skill_tree_catalog(), owner->class_name, owner->weapon_line))
        rows.push_back({{"name", skill.name}, {"tree", fmt::format("{:#x}", skill.tree)},
                        {"rank", aoc::net::ranks_owned(skill, owner->ranks)}, {"max_rank", skill.ranks.size()},
                        {"passive", skill.passive}, {"automatic", skill.automatic}, {"rivals", skill.rival_names}});
    return rows;
};
const auto testing_bar_rows = [this](const std::string& id) {
    auto rows = Params::array();
    for (const auto& slot : stored_.bar(id)) {
        // Snapshots restore ability positions; item/pet/vehicle slots stay untouched.
        if (slot.use_type != 1 || !slot.ability_id) continue;
        const auto* ability = ability_catalog().find(slot.ability_id);
        rows.push_back({{"bank", slot.bank + 1}, {"slot", slot.slot + 1},
                        {"ability", ability ? ability->name : std::string()},
                        {"ability_id", fmt::format("{:#x}", slot.ability_id)}});
    }
    return rows;
};
api.add({"testing.catalog", "searches authoritative ability and skill catalogs for test setup",
    {{"search", Type::Text, false, "case-insensitive name filter, at most 128 bytes"},
     {"class", Type::Text, false, "class/tree name"}, {"offset", Type::Integer, false, "page offset"},
     {"limit", Type::Integer, false, "1-100 records per catalog"}}, "world",
    [this](const Params& p, const std::string&) {
        const auto search = p.value("search", std::string()), klass = p.value("class", std::string());
        const auto offset = p.value("offset", int64_t{0}), limit = p.value("limit", int64_t{50});
        if (search.size() > 128 || klass.size() > 64 || offset < 0 || offset > 100000 || limit < 1 || limit > 100)
            return CommandAnswer::refused("bad_params", "Search is at most 128 bytes; offset is 0-100000 and limit is 1-100");
        const auto contains = [&](const std::string& name) {
            if (search.empty()) return true;
            return std::search(name.begin(), name.end(), search.begin(), search.end(), [](unsigned char a, unsigned char b) {
                return std::tolower(a) == std::tolower(b);
            }) != name.end();
        };
        auto abilities = Params::array(), skills = Params::array(), classes = Params::array();
        size_t ability_count = 0, skill_count = 0;
        for (const auto& ability : ability_catalog().definitions()) {
            if ((!klass.empty() && !aoc::stats::ci_equals(klass, ability.class_name)) || !contains(ability.name)) continue;
            if (ability_count >= static_cast<size_t>(offset) && abilities.size() < static_cast<size_t>(limit))
                abilities.push_back({{"id", fmt::format("{:#x}", ability.id)}, {"name", ability.name},
                                     {"class", ability.class_name}, {"passive", ability.passive}, {"cooldown", ability.cooldown}});
            ++ability_count;
        }
        for (const auto& tree : skill_tree_catalog().trees()) {
            classes.push_back(tree.name);
            if (!klass.empty() && !aoc::stats::ci_equals(klass, tree.name)) continue;
            for (const auto& skill : aoc::net::entries_of_tree(tree)) {
                if (!contains(skill.name)) continue;
                if (skill_count >= static_cast<size_t>(offset) && skills.size() < static_cast<size_t>(limit))
                    skills.push_back({{"name", skill.name}, {"class", tree.name}, {"passive", skill.passive},
                                      {"automatic", skill.automatic}, {"max_rank", skill.ranks.size()}});
                ++skill_count;
            }
        }
        CommandAnswer out;
        out.data = {{"abilities", abilities}, {"skills", skills}, {"classes", classes},
                    {"ability_total", ability_count}, {"skill_total", skill_count}, {"offset", offset}, {"limit", limit}};
        return out;
    }, kRead});
api.add({"testing.state", "reads live pools, effects, cooldowns, skills, action bar and recent actor events",
    {target_param}, "player", [this, testing_skill_rows, testing_bar_rows](const Params& p, const std::string&) {
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        const auto character = character_states_.snapshot(*key);
        const auto state = world_relay_.state(*key);
        if (!character || !state) return CommandAnswer::refused("not_online", "No current character state");
        CommandAnswer out;
        const auto line = aoc::net::state_line(aoc::net::EventLog::unix_now(), *state);
        out.data = {{"character_id", character->identity.id}, {"name", character->identity.name},
                    {"class", character->identity.class_name}, {"level", character->identity.level},
                    {"state", Params::parse(line.substr(line.find('{')))},
                    {"skills", testing_skill_rows(*key)}, {"bar", testing_bar_rows(character->identity.id)}};
        const auto shield = character_states_.temporary_health(character->identity.id);
        if (!std::isfinite(shield)) return CommandAnswer::refused("unavailable", "The character's current shield is unavailable");
        out.data["vitals"] = {{"health", {{"current", state->hp.current}, {"max", state->hp.maximum}}},
                              {"mana", {{"current", state->mana.current}, {"max", state->mana.maximum}}},
                              {"stamina", {{"current", state->stamina.current}, {"max", state->stamina.maximum}}},
                              {"temporary_health", {{"current", shield}}}};
        // Read the already computed gameplay sheet, including equipment, effects and the GM movement multiplier.
        // Re-evaluating a bare StatSheet here would lose that final movement adjustment (Character::refresh_sheet).
        constexpr size_t kInspectorStatLimit = 512; // Bound one inspector reply independently of future design exports.
        auto stat_rows = Params::array();
        const auto design = character_states_.stat_design();
        std::string unavailable;
        if (!design) unavailable = "The server has no stat design data";
        else if (!character->sheet_declared) unavailable = "The character has no computed stat sheet yet";
        else {
            for (size_t i = 0; i < character->sheet_stats.size() && i < kInspectorStatLimit; ++i) {
                const auto& stat = character->sheet_stats[i];
                const auto* definition = design->definition(stat.stat_id);
                if (!definition || definition->name.empty() || definition->name.size() > 128 || !std::isfinite(stat.value)) continue;
                const auto group = aoc::world::attribute_of_stat(stat.stat_id) ? "attributes"
                    : definition->name == "MoveSpeedMult" || definition->name == "MoveSpeedMultRating" || definition->name == "GravityScale"
                        ? "movement" : "stats";
                Params row{{"id", fmt::format("{:#x}", stat.stat_id)}, {"name", definition->name},
                           {"value", stat.value}, {"type", definition->type}, {"group", group}};
                // These two names are dimensionless factors in the existing movement/stat paths. Other stat units
                // are not present in StatDefinition; leave their values raw rather than inventing percentages.
                if (definition->name == "MoveSpeedMult" || definition->name == "GravityScale") row["unit"] = "multiplier";
                stat_rows.push_back(std::move(row));
            }
        }
        out.data["stats"] = {{"available", unavailable.empty()}, {"rows", std::move(stat_rows)},
                              {"total", character->sheet_stats.size()}, {"limit", kInspectorStatLimit},
                              {"truncated", character->sheet_stats.size() > kInspectorStatLimit}};
        if (!unavailable.empty()) out.data["stats"]["reason"] = unavailable;
        else if (out.data["stats"]["rows"].size() < std::min(character->sheet_stats.size(), kInspectorStatLimit))
            out.data["stats"]["reason"] = "Some stats have no matching design name or finite authoritative value";
        auto events = Params::array();
        for (const auto& event : events_.recent(character->identity.name, 60.0, aoc::net::EventLog::unix_now(), 40))
            events.push_back(Params::parse(aoc::net::event_json(event)));
        out.data["events"] = events;
        return out;
    }, kRead});
api.add({"testing.grant", "grants one exact ability record to an online character's action bar",
    {target_param, {"ability", Type::Text, true, "exact catalog ability name"},
     {"slot", Type::Integer, true, "1-32"}, {"bank", Type::Integer, false, "1-4"}}, "player",
    [this, testing_bar_rows](const Params& p, const std::string&) {
        const auto slot = p.at("slot").get<int64_t>(), bank = p.value("bank", int64_t{1});
        if (slot < 1 || slot > 32 || bank < 1 || bank > 4)
            return CommandAnswer::refused("bad_params", "This test workspace supports slots 1-32 and banks 1-4");
        const auto found = ability_catalog().matching(p.at("ability").get<std::string>());
        if (found.size() != 1 || !aoc::stats::ci_equals(found.front()->name, p.at("ability").get<std::string>()))
            return CommandAnswer::refused("not_found", "Choose an exact ability from the catalog");
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        auto* cs = clients_.find(*key);
        const auto state = character_states_.snapshot(*key);
        if (!cs || !state) return CommandAnswer::refused("not_online", "The character logged out");
        aoc::protocol::emit::ActionbarSlot placed;
        placed.use_type = 1; // ActionbarCodec, docs/abilities.md: EActionbarUseType ability.
        placed.ability_id = found.front()->id;
        placed.slot = static_cast<int32_t>(slot - 1);
        placed.bank = static_cast<int32_t>(bank - 1);
        auto next_bar = stored_.bar(state->identity.id);
        next_bar.erase(std::remove_if(next_bar.begin(), next_bar.end(), [&](const auto& held) {
            return held.same_place(placed) || held.ability_id == placed.ability_id;
        }), next_bar.end());
        next_bar.push_back(placed);
        if (next_bar.size() > aoc::protocol::emit::ActionbarCodec::kMaxSlots)
            return CommandAnswer::refused("refused", "This action bar is full; remove an existing slot first");
        auto& granted = granted_abilities_[state->identity.id];
        if (std::find(granted.begin(), granted.end(), found.front()->id) == granted.end()) granted.push_back(found.front()->id);
        resend_known_abilities(*cs, cs->addr, *key, "a test workspace grant");
        stored_.bar(state->identity.id) = std::move(next_bar);
        stored_.save_actionbar(state->identity.id);
        push_actionbar(*cs, cs->addr, *key, *state);
        CommandAnswer out;
        out.data = {{"bar", testing_bar_rows(state->identity.id)}};
        out.say(found.front()->name + " granted");
        return out;
    }});
api.add({"testing.skill", "sets a purchased skill rank through the normal skill purchase path",
    {target_param, {"skill", Type::Text, true, "exact skill name"}, {"rank", Type::Integer, true, "0 refunds it"}}, "player",
    [this, testing_skill_rows](const Params& p, const std::string&) {
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        const auto owner = skill_relay_.owner(*key);
        if (!owner) return CommandAnswer::refused("not_online", "No skill owner");
        const auto skills = aoc::net::skills_for(skill_tree_catalog(), owner->class_name, owner->weapon_line);
        const auto* skill = aoc::net::find_skill(skills, p.at("skill").get<std::string>());
        const auto rank = p.at("rank").get<int64_t>();
        if (!skill || !aoc::stats::ci_equals(skill->name, p.at("skill").get<std::string>()))
            return CommandAnswer::refused("not_found", "Choose an exact skill in the character's class, Universal or drawn weapon tree");
        if (rank < 0 || rank > static_cast<int64_t>(skill->ranks.size()))
            return CommandAnswer::refused("bad_params", "Rank is outside this skill's range");
        if (skill->automatic) return CommandAnswer::refused("refused", "Automatic ranks follow the character's level");
        const auto change = aoc::net::plan_set(skill_tree_catalog(), skills, *skill, owner->ranks, static_cast<int>(rank));
        if (!change.refused.empty()) return CommandAnswer::refused("refused", change.refused);
        skill_relay_.apply(*key, change);
        CommandAnswer out;
        out.data = {{"skills", testing_skill_rows(*key)}};
        out.say(skill->name + " set to rank " + std::to_string(rank));
        return out;
    }});
api.add({"testing.cast", "queues one real ability press; accepted/refused combat results are read from actor events",
    {target_param, {"ability", Type::Text, true, "exact ability name"},
     {"aim", Type::Text, false, "self, selected or an exact visible creature id"}}, "player",
    [this](const Params& p, const std::string&) {
        const auto found = ability_catalog().matching(p.at("ability").get<std::string>());
        if (found.size() != 1 || !aoc::stats::ci_equals(found.front()->name, p.at("ability").get<std::string>()) || found.front()->passive)
            return CommandAnswer::refused("not_found", "Choose an exact active ability");
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        const auto aim = p.value("aim", std::string("selected"));
        if (aim != "selected" && aim != "self") {
            const auto around = cast_relay_.creatures_near(*key);
            if (std::none_of(around.begin(), around.end(), [&](const auto& creature) { return creature.name == aim; }))
                return CommandAnswer::refused("not_found", "Aim is self, selected or the exact id of a visible creature");
        }
        cast_.start(*key, {found.front()->name, aim, "x1"});
        CommandAnswer out;
        out.data = {{"queued", true}, {"ability", found.front()->name}, {"aim", aim},
                    {"note", "Queued for the combat tick; this is not a confirmed hit. Read state/events and record the observed result."}};
        return out;
    }});
api.add({"testing.clear_bar", "clears ability slots before restoring a saved ability bar; item/pet/vehicle slots stay",
    {target_param}, "player", [this](const Params& p, const std::string&) {
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        auto* cs = clients_.find(*key);
        const auto state = character_states_.snapshot(*key);
        if (!cs || !state) return CommandAnswer::refused("not_online", "The character logged out");
        auto& bar = stored_.bar(state->identity.id);
        // Keep explicit empty slots: push_actionbar leaves a wholly absent bar
        // alone. Defaults at these same bank/slot positions clear the client too
        // (ActionbarCodec's captured default slot representation).
        for (auto& slot : bar) if (slot.use_type == 1) {
            const auto bank = slot.bank, index = slot.slot;
            slot = {};
            slot.bank = bank;
            slot.slot = index;
        }
        stored_.save_actionbar(state->identity.id);
        push_actionbar(*cs, cs->addr, *key, *state);
        return CommandAnswer{};
    }});
