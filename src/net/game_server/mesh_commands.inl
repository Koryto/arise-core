// Included in GameServer::gm_commands: same GM authorization as other
// commands. A mesh no creature class wears, put into the world as an engine
// SkeletalMeshActor for every connection (net/world_state/
// skeletal_mesh_actors.h, docs/skeletal-mesh-actors.md). The command only
// registers it (client_mu_ is held here); the tick delivers it.
table.add({"!kraken", "[scale 0.05-10] | clear",
    "puts the Kraken's mesh 40 m ahead of you (times its scale) for everyone, in its rest pose; clear takes them all down",
    [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
        if (!in.empty() && in.arguments[0] == "clear") {
            const auto count = mesh_actors_.clear();
            return in.reply(fmt::format("{} mesh(es) taken down", count));
        }
        if (in.size() > 1) return in.reply("Usage: !kraken [scale 0.05-10] | clear");
        const auto scale = in.empty() ? std::optional<double>(1.0) : in.decimal(0);
        if (!scale || !(*scale >= 0.05 && *scale <= 10.0)) return in.reply("The scale is a number from 0.05 to 10");
        if (!cs.position_current) return in.reply("The server does not know where you are standing yet");
        const auto& from = *cs.position_current;
        // Ahead of where the GM looks, facing back at them, as every GM spawn stands (`spawn_for_gm`, `arc_ahead`).
        const auto spot = aoc::net::arc_ahead(from[0], from[1], cs.facing_deg,
                                              aoc::net::SkeletalMeshActors::kKrakenDistanceCm * *scale, 1, 0.0).front();
        const double x = spot.x, y = spot.y;
        // The landscape under it where the heights file has it
        // (world/terrain_heights.h), else under the GM, by the capsule's
        // middle (the same fallback !gatherable uses, game_server_console.inl).
        const double ground = terrain().ground(x, y).value_or(
            from[2] - aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm);
        const double z = ground + aoc::net::SkeletalMeshActors::kKrakenOriginAboveGroundCm * *scale;
        try {
            const auto actor = mesh_actors_.spawn(aoc::net::SkeletalMeshActors::kKrakenMesh, x, y, z, spot.yaw_deg, *scale);
            in.reply(fmt::format("The Kraken rises at ({:.0f}, {:.0f}, {:.0f}), scale {}, actor {:#x}. "
                                 "A mesh in its rest pose: no animation, health or fight. !kraken clear takes it down.",
                                 x, y, z, *scale, actor.ObjectId));
        } catch (const std::exception& error) {
            in.reply(std::string("Could not put up the Kraken: ") + error.what());
        }
    }});
