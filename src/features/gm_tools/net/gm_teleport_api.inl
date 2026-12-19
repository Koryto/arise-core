// Included inside install_dev_api; the real teleport adapter is also compiled by its recording-host test.
    api.add({"player.teleport",
             "moves a character to a point, beside another character, to an Emberspring or to a node's centre (!goto)",
             {target_param,
              {"x", Type::Number, false, "world x in cm (with y and z)"},
              {"y", Type::Number, false, "cm"},
              {"z", Type::Number, false, "cm; the player stands on the floor nearest it (never under the ground)"},
              {"yaw", Type::Number, false, "degrees, with a point"},
              {"to_player", Type::Text, false, "another character's name: 150 cm beside them"},
              {"shrine", Type::Text, false, "an Emberspring by part of its name"},
              {"node", Type::Text, false, "a node by name: on the floor at its centre"},
              {"navmesh_proof", Type::Object, false, "native floor proof for a reviewed map point"}},
             "player",
             [this, text, gm_check_navmesh_proof](const Params& p, const std::string& by) {
                 CommandAnswer refusal;
                 const auto key = dev_api_player_key(p, refusal);
                 if (!key) return refusal;
                 const int at = static_cast<int>(p.contains("x")) + static_cast<int>(p.contains("y")) +
                                static_cast<int>(p.contains("z"));
                 const int ways = static_cast<int>(at > 0) + static_cast<int>(p.contains("to_player")) +
                                  static_cast<int>(p.contains("shrine")) + static_cast<int>(p.contains("node"));
                 if (ways != 1 || (at != 0 && at != 3) || (p.contains("navmesh_proof") && at != 3))
                     return CommandAnswer::refused("bad_params", "give one of: x, y and z; to_player; shrine; node");
                 std::array<double, 3> to{};
                 std::optional<double> yaw;
                 std::string where;
                 if (at == 3) {
                     to = {p.at("x").get<double>(), p.at("y").get<double>(), p.at("z").get<double>()};
                     if (p.contains("yaw")) yaw = p.at("yaw").get<double>();
                     where = fmt::format("({:.0f}, {:.0f}, {:.0f})", to[0], to[1], to[2]);
                 } else if (p.contains("to_player")) {
                     CommandAnswer other_refusal;
                     const auto other = dev_api_player_key({{"target", text(p, "to_player")}}, other_refusal);
                     if (!other) return other_refusal;
                     const auto* other_cs = clients_.find(*other);
                     if (!other_cs || !other_cs->position_current)
                         return CommandAnswer::refused("unavailable", "the server does not know where " +
                                                                          text(p, "to_player") + " stands yet");
                     const auto& there = *other_cs->position_current;
                     // Beside them, not inside them: the console's own 150 cm.
                     to = player_landing(there[0] + 150.0, there[1], there[2]);
                     where = "beside " + text(p, "to_player");
                 } else if (p.contains("shrine")) {
                     const auto match = goto_shrines().matching(text(p, "shrine"));
                     if (!match.shrine)
                         return CommandAnswer::refused(match.candidates.empty() ? "not_found" : "ambiguous",
                                                       fmt::format("{} Embersprings match \"{}\"", match.candidates.size(),
                                                                   text(p, "shrine")));
                     to = emberspring_arrival(*match.shrine);
                     where = "the " + match.shrine->display_name + " Emberspring";
                 } else {
                     CommandAnswer out;
                     const auto* node = node_levels_.find_node(text(p, "node"), out);
                     if (!node) return out;
                     const auto dest = node_teleport_arrival(*node);
                     if (!dest)
                         return CommandAnswer::refused("unavailable",
                                                       node->label() + " has no place in the world to teleport to");
                     to = dest->at;
                     where = dest->where;
                 }
                 if (p.contains("navmesh_proof"))
                     if (const auto refused = gm_check_navmesh_proof(p.at("navmesh_proof"), to)) return *refused;
                 // A point -- the console's map, a saved place, typed coordinates -- stands on the floor nearest it, never
                 // under the ground (player_landing, npc_movement.inl); the proof above was checked on the point as sent.
                 if (at == 3) to = player_landing(to[0], to[1], to[2]);
                 if (const auto refused = teleport_player(*key, to[0], to[1], to[2], yaw))
                     return CommandAnswer::refused("refused", *refused);
                 spdlog::info("[DevApi] {} teleported to {} ({:.0f}, {:.0f}, {:.0f}) by {}", text(p, "target"), where,
                              to[0], to[1], to[2], by);
                 CommandAnswer out;
                 out.say(fmt::format("{} to {}", text(p, "target"), where));
                 const auto state = character_states_.snapshot(*key);
                 out.data = {{"to", {to[0], to[1], to[2]}},
                             {"player", state ? dev_->player_now(state->identity.id) : nlohmann::json(nullptr)}};
                 return out;
             }});
