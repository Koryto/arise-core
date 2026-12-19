// Included inside install_dev_api before the point-preview and teleport adapters.
// These only use the current server mesh, never a browser's exported triangles.
const auto gm_navmesh_stamp = [](const aoc::world::NavMesh& nav) {
    const auto plain = [](const std::string& text) {
        return !text.empty() && text.size() <= 128 && std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; });
    };
    const bool stamped_safely = plain(nav.pack_name()) && plain(nav.pack_client_version());
    Params out{{"available", !nav.empty() && stamped_safely}, {"empty", nav.empty()},
               {"pack_name", stamped_safely ? nav.pack_name() : std::string()},
               {"client_version", stamped_safely ? nav.pack_client_version() : std::string()},
               {"changes", std::to_string(nav.changes())}, {"units", "cm"}, {"up_axis", "z"}};
    if (nav.empty()) out["reason"] = "The server has no available navmesh";
    else if (!stamped_safely) out["reason"] = "The navmesh identity is missing or exceeds the metadata bounds";
    return out;
};
const auto gm_navmesh_floor = [this, gm_navmesh_stamp](const Params& p) {
    const auto x = p.at("x").get<double>(), y = p.at("y").get<double>(), z = p.at("z").get<double>();
    const auto agent = p.value("agent", std::string("default"));
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !aoc::net::valid_character_position(std::array<double, 3>{x, y, z}) || (agent != "default" && agent != "large"))
        return CommandAnswer::refused("bad_params", "Use finite world coordinates and the default or large navmesh agent");
    const auto& nav = nav_mesh();
    if (gm_navmesh_stamp(nav).at("available") != true)
        return CommandAnswer::refused("unavailable", "The server's current navmesh is unavailable");
    constexpr double kInspectorFloorSpanCm = 10000; // NavMesh::floors' existing default vertical span (world/nav_mesh.h).
    constexpr size_t kInspectorFloorLimit = 128; // NavMesh::floors' existing bounded Detour query (world/nav_mesh.cpp).
    const auto candidates = nav.floors(x, y, z, kInspectorFloorSpanCm,
        agent == "large" ? aoc::world::NavMesh::Agent::Large : aoc::world::NavMesh::Agent::Default);
    auto floors = Params::array();
    std::optional<double> nearest;
    for (size_t i = 0; i < candidates.size() && i < kInspectorFloorLimit; ++i) {
        const auto floor = candidates[i];
        if (!std::isfinite(floor) || std::abs(floor - z) > kInspectorFloorSpanCm ||
            !aoc::net::valid_character_position(std::array<double, 3>{x, y, floor + aoc::world::kPlayerStandingHeightCm})) continue;
        floors.push_back(floor);
        if (!nearest || std::abs(floor - z) < std::abs(*nearest - z)) nearest = floor;
    }
    if (!nearest) return CommandAnswer::refused("unavailable", "No current navmesh floor covers this point near the requested height");
    CommandAnswer out;
    out.data = gm_navmesh_stamp(nav); // The point query may have loaded its current region/overlays.
    out.data["agent"] = agent;
    out.data["point"] = {x, y, z};
    out.data["span_cm"] = kInspectorFloorSpanCm;
    out.data["floors"] = std::move(floors);
    out.data["floor_z"] = *nearest;
    out.data["teleport_z"] = *nearest + aoc::world::kPlayerStandingHeightCm;
    out.data["standing_height_cm"] = aoc::world::kPlayerStandingHeightCm;
    out.data["limit"] = kInspectorFloorLimit;
    out.data["truncated"] = candidates.size() > kInspectorFloorLimit;
    return out;
};
const auto gm_check_navmesh_proof = [gm_navmesh_floor](const Params& proof, const std::array<double, 3>& to,
                                                     bool floor_destination = false) -> std::optional<CommandAnswer> {
    const auto malformed = [] { return CommandAnswer::refused("bad_params", "navmesh_proof must contain a bounded native floor proof"); };
    static const std::set<std::string> fields{"pack_name", "client_version", "changes", "point", "floor_z", "teleport_z", "standing_height_cm"};
    if (!proof.is_object() || proof.size() != fields.size()) return malformed();
    for (const auto& [name, value] : proof.items()) {
        (void)value;
        if (!fields.contains(name)) return malformed();
    }
    for (const auto* name : {"pack_name", "client_version", "changes"})
        if (!proof.at(name).is_string()) return malformed();
    const auto pack = proof.at("pack_name").get<std::string>(), client = proof.at("client_version").get<std::string>();
    const auto changes = proof.at("changes").get<std::string>();
    const auto plain = [](const std::string& value) {
        return !value.empty() && value.size() <= 128 && std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
    };
    if (!plain(pack) || !plain(client) || changes.empty() || changes.size() > 20 ||
        (changes.size() == 20 && changes > "18446744073709551615") ||
        (changes.size() > 1 && changes[0] == '0') || !std::all_of(changes.begin(), changes.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
        return malformed();
    const auto& point = proof.at("point");
    if (!point.is_array() || point.size() != 3) return malformed();
    for (const auto& value : point)
        if (!value.is_number() || !std::isfinite(value.get<double>())) return malformed();
    for (const auto* name : {"floor_z", "teleport_z", "standing_height_cm"})
        if (!proof.at(name).is_number() || !std::isfinite(proof.at(name).get<double>())) return malformed();
    const std::array<double, 3> clicked{point[0].get<double>(), point[1].get<double>(), point[2].get<double>()};
    if (!aoc::net::valid_character_position(clicked) || !aoc::net::valid_character_position(to)) return malformed();
    const auto conflict = [] { return CommandAnswer::refused("conflict", "The navmesh point changed; select and review it again"); };
    if (to[0] != clicked[0] || to[1] != clicked[1] ||
        to[2] != proof.at(floor_destination ? "floor_z" : "teleport_z").get<double>() ||
        proof.at("standing_height_cm").get<double>() != aoc::world::kPlayerStandingHeightCm)
        return conflict();
    // This read and the teleport/spawn execute in the same game-thread mutation dispatch.
    const auto current = gm_navmesh_floor({{"x", clicked[0]}, {"y", clicked[1]}, {"z", clicked[2]}});
    if (!current.ok) return current;
    const auto& data = current.data;
    if (data.at("available") != true || data.at("pack_name") != pack || data.at("client_version") != client ||
        data.at("changes") != changes || data.at("floor_z") != proof.at("floor_z") ||
        data.at("teleport_z") != proof.at("teleport_z")) return conflict();
    return std::nullopt;
};
