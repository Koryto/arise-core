// Included in install_dev_api after the native floor helpers. Both map controls recheck their reviewed
// native point in the same game-thread dispatch as the existing creature/resource placement.
const auto gm_spawn_point = [gm_check_navmesh_proof](const Params& p) -> std::optional<CommandAnswer> {
    if (!p.contains("navmesh_proof")) return std::nullopt;
    if (!p.contains("z") || p.value("count", int64_t{1}) != 1)
        return CommandAnswer::refused("bad_params", "A reviewed map point places one entity with an explicit floor z");
    return gm_check_navmesh_proof(p.at("navmesh_proof"),
        {p.at("x").get<double>(), p.at("y").get<double>(), p.at("z").get<double>()}, true);
};
api.add({"creature.spawn",
    "places creatures at a world point, with no respawn; a reviewed map proof places one on its exact native floor",
    {{"template", Type::Text, true, "a class by archetype, display name or alias, as !mob takes it"},
     {"x", Type::Number, true, "world x in cm"}, {"y", Type::Number, true, "world y in cm"},
     {"z", Type::Number, false, "floor height in cm, required for a reviewed map point"},
     {"count", Type::Integer, false, "1-10, default 1; a reviewed map point requires 1"},
     {"level", Type::Integer, false, "1-51, default 1"},
     {"rank", Type::Integer, false, "0-5, default the class's own for the level"},
     {"behaviour", Type::Text, false, "data (default), hostile, defensive, passive or stationary"},
     {"spread_m", Type::Number, false, "the ring's radius in metres, default 2"},
     {"yaw", Type::Number, false, "the way they face in degrees, default 180"},
     {"navmesh_proof", Type::Object, false, "native floor proof for one reviewed map placement"}}, "world",
    [this, gm_spawn_point](const Params& p, const std::string& by) {
        if (const auto refused = gm_spawn_point(p)) return *refused;
        return place_dev_creatures(p, by);
    }});
api.add({"res.spawn", "spawns resources at a point; a reviewed map proof places one on its exact native floor",
    {{"kind", Type::Text, true, "a kind, or part of its name (res.kinds)"},
     {"x", Type::Number, true, "world x in cm"}, {"y", Type::Number, true, "world y in cm"},
     {"z", Type::Number, false, "floor height in cm, required for a reviewed map point"},
     {"tier", Type::Integer, false, "0 Common to 6 Legendary"},
     {"count", Type::Integer, false, "1-50; a reviewed map point requires 1"},
     {"spread_m", Type::Number, false, "metres the spiral spreads over"},
     {"navmesh_proof", Type::Object, false, "native floor proof for one reviewed map placement"}}, "world",
    [this, res, text, word, gm_spawn_point](const Params& p, const std::string&) {
        if (const auto refused = gm_spawn_point(p)) return *refused;
        if (p.contains("navmesh_proof")) {
            const auto tier = p.value("tier", int64_t{0});
            if (tier < 0 || tier > 6) return CommandAnswer::refused("bad_params", "tier is 0-6");
            resource_caller_.clear();
            return resource_controls_.spawn_at(text(p, "kind"), static_cast<int>(tier),
                {p.at("x").get<double>(), p.at("y").get<double>(), p.at("z").get<double>()});
        }
        std::vector<std::string> words{"spawn", text(p, "kind"), "at", word(p, "x"), word(p, "y")};
        if (p.contains("z")) words.push_back(word(p, "z"));
        if (p.contains("tier")) words.insert(words.end(), {"tier", std::to_string(p.at("tier").get<int64_t>())});
        if (p.contains("count")) words.insert(words.end(), {"count", std::to_string(p.at("count").get<int64_t>())});
        if (p.contains("spread_m")) words.insert(words.end(), {"spread", word(p, "spread_m")});
        return res(words);
    }});
