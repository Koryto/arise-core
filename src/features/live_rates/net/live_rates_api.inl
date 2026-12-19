// Included inside install_dev_api (features/gm_tools/net/game_server_gm_api.cpp): the operator's live rates and design overrides
// (features/live_rates, docs/dev-settings.md) for the hosted console. The reads need no power; a change needs server.control
// (gm_tools/data/permissions.cpp) and the Admin ceiling. A change is world.set_live_rate / world.set_design_override, the
// functions the admin tool calls too; the server's poller applies it within 5 s, so nothing here touches the running factors.
// The actor written with the row is the live operator's username, else the call's audit string.
{
    const auto actor_of = [this](const std::string& by) {
        const auto* caller = dev_->live_operator();
        return caller && !caller->username.empty() ? caller->username : by;
    };
    const auto unavailable = [](const char* what, const aoc::storage::pg::DatabaseError& error) {
        spdlog::warn("[LiveRates] {} unavailable (SQLSTATE {})", what, error.sqlstate());
        return CommandAnswer::refused("unavailable", std::string(what) + " are unavailable");
    };
    api.add({"rates.get", "the live rate factors (1 = retail), their bounds, what each multiplies and who changed it last", {}, "world",
             [this, unavailable](const Params&, const std::string&) {
                 try {
                     auto session = config_.require_database().session();
                     const auto result = session.exec(
                         "select key, factor, min_factor, max_factor, description, "
                         "to_char(updated_at at time zone 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), updated_by "
                         "from world.live_rates order by key");
                     auto rows = nlohmann::json::array();
                     for (int row = 0; row < result.rows(); ++row) {
                         const auto key = result.text(row, 0);
                         rows.push_back({{"key", key}, {"factor", result.real(row, 1)},
                                         {"min", result.real(row, 2)}, {"max", result.real(row, 3)},
                                         {"description", result.text(row, 4)},
                                         {"updated_at", result.null(row, 5) ? nlohmann::json() : nlohmann::json(result.text(row, 5))},
                                         {"updated_by", result.null(row, 6) ? nlohmann::json() : nlohmann::json(result.text(row, 6))},
                                         {"dynamic", aoc::live_rates::dynamic_factor_of(key).value_or(1.0)},
                                         {"applied", aoc::live_rates::factor_of(key).value_or(1.0)}});
                     }
                     const auto snap = aoc::live_rates::current_dynamic_snapshot();
                     CommandAnswer out;
                     out.data = {{"rates", std::move(rows)},
                                 {"dynamic", {{"enabled", snap.enabled},
                                              {"mode", snap.mode == aoc::live_rates::DynamicMode::Active ? "active" : "shadow"},
                                              {"n_econ", snap.n_econ},
                                              {"n_live", snap.n_live},
                                              {"copper_trim", snap.copper_trim},
                                              {"node_xp_trim", snap.node_xp_trim},
                                              {"net_copper_ratio", snap.net_copper_ratio},
                                              {"caravan_hp", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::CaravanHp)},
                                              {"turn_in_saturation", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::TurnInSaturation)},
                                              {"settlement_crate_credit", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementCrateCredit)},
                                              {"settlement_generation", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementGeneration)},
                                              {"settlement_treasury", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementTreasury)},
                                              {"settlement_build_time", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementBuildTime)},
                                              {"computed", snap.computed_rates},
                                              {"balance_enabled", aoc::balance::enabled()},
                                              {"updated_at", snap.updated_at_utc}}}};
                     return out;
                 } catch (const aoc::storage::pg::DatabaseError& error) {
                     return unavailable("Live rates", error);
                 }
             }, kRead});
    api.add({"rates.set", "sets one live rate factor; the server applies it within 5 s, no restart (1 = retail)",
             {{"key", Type::Text, true, "a key from rates.get: xp_character, loot_chance, ..."},
              {"factor", Type::Number, true, "the multiplier, within the rate's bounds"}}, "world",
             [this, actor_of, unavailable](const Params& p, const std::string& by) {
                 const auto key = p.at("key").get<std::string>();
                 const auto factor = p.at("factor").get<double>();
                 const auto* entry = aoc::live_rates::entry_of(key);
                 if (!entry) return CommandAnswer::refused("bad_params", "No such rate: " + key);
                 if (!std::isfinite(factor) || factor < entry->min || factor > entry->max)
                     return CommandAnswer::refused("bad_params", fmt::format("{} takes {} to {}", key, entry->min, entry->max));
                 try {
                     auto session = config_.require_database().session();
                     const auto result = session.exec("select world.set_live_rate($1, $2::float8, $3)",
                                                      {key, fmt::format("{}", factor), actor_of(by)});
                     const double old = result.real(0, 0);
                     spdlog::info("[LiveRates] {} sets {} {} -> {}", actor_of(by), key, old, factor);
                     CommandAnswer out;
                     out.data = {{"key", key}, {"old", old}, {"factor", factor}, {"applies_within_s", 5}};
                     out.say(fmt::format("{} {} -> {} (live within 5 s)", key, old, factor));
                     return out;
                 } catch (const aoc::storage::pg::DatabaseError& error) {
                     return unavailable("Live rates", error);
                 }
             }, kAdmin});
    api.add({"overrides.get", "the design overrides standing (one field of one ability, damage, effect, magnitude, creature-loot, curve or equation record, or a gatherable kind's band) and the fields offered",
             {}, "world",
             [this, unavailable](const Params&, const std::string&) {
                 try {
                     auto rows = nlohmann::json::array();
                     for (const auto& row : aoc::live_rates::read_design_overrides(config_.require_database()))
                         rows.push_back({{"catalog", row.catalog}, {"record", row.record}, {"field", row.field},
                                         {"op", row.op}, {"value", row.value}});
                     CommandAnswer out;
                     out.data = {{"overrides", std::move(rows)},
                                 {"offered", {{"ability", {"/cooldown", "/cooldown_charges", "/costs/<i>/stats/<j>/value"}},
                                              {"damage", {"/base"}}, {"effect", {"/duration"}}, {"magnitude", {"/value", "/terms/<i>"}},
                                              {"loot", {"/containers/<i>/percentages/<j>", "/containers/<i>/weights/<j>",
                                                        "/containers/<i>/rewards/<j>/items/<k>/quantity", "/subtable_percentages/<j>",
                                                        "/subtable_weights/<j>", "/subtable_expression_weights/<j>", "/quality"}},
                                              {"curve", {"/keys/<i>/value"}}, {"equation", {"/equation"}},
                                              {"gather_band", {"/min", "/max", "/spread"}}}}};
                     return out;
                 } catch (const aoc::storage::pg::DatabaseError& error) {
                     return unavailable("Design overrides", error);
                 }
             }, kRead});
    api.add({"overrides.set", "sets one design override, or with no value removes it (the retail value again); applied within 5 s",
             {{"catalog", Type::Text, true, "ability, damage, effect, magnitude (scale only), loot (a creature reward table or item variation), curve, equation or gather_band (a gatherable kind's band per place, set only)"},
              {"record", Type::Text, true, "the record id as the exports write it: 0x5429e62bb34e07e4; for gather_band the kind's name (Stone_Slate)"},
              {"field", Type::Text, true, "an offered field, see overrides.get"},
              {"op", Type::Text, false, "set (the number replaces retail's) or scale (retail's times it); default set"},
              {"value", Type::Number, false, "the number; leave it out to remove the override"}}, "world",
             [this, actor_of, unavailable](const Params& p, const std::string& by) {
                 const auto catalog = p.at("catalog").get<std::string>();
                 const auto record = p.at("record").get<std::string>();
                 const auto field = p.at("field").get<std::string>();
                 const auto op = p.value("op", std::string("set"));
                 if (!aoc::live_rates::offered(catalog, field))
                     return CommandAnswer::refused("bad_params", fmt::format("{} {} is not offered", catalog, field));
                 if (op != "set" && op != "scale") return CommandAnswer::refused("bad_params", "op is set or scale");
                 if (catalog == "magnitude" && op != "scale" && p.contains("value"))
                     return CommandAnswer::refused("bad_params", "a magnitude takes scale only (it is signed)");
                 if (catalog == "gather_band" && p.contains("value") && (op != "set" || !aoc::live_rates::gather_band_kind(record)))
                     return CommandAnswer::refused("bad_params", "a gather_band takes set only, and its record is a kind's name (Stone_Slate)");
                 aoc::storage::pg::Parameter value;
                 if (p.contains("value")) {
                     const auto number = p.at("value").get<double>();
                     if (!std::isfinite(number) || (op == "set" && number < 0) || (op == "scale" && (number <= 0 || number > 100)))
                         return CommandAnswer::refused("bad_params", "set takes 0 or more, scale above 0 to 100");
                     value = fmt::format("{}", number);
                 }
                 try {
                     auto session = config_.require_database().session();
                     const auto result = session.exec("select world.set_design_override($1, $2, $3, $4, $5::float8, $6)",
                                                      {catalog, record, field, op, value, actor_of(by)});
                     const auto old = result.null(0, 0) ? nlohmann::json() : nlohmann::json(result.real(0, 0));
                     spdlog::info("[LiveRates] {} {} {} {} {}: {} -> {}", actor_of(by), value ? "sets" : "removes", catalog, record,
                                  field, old.dump(), value ? *value : std::string("retail"));
                     CommandAnswer out;
                     out.data = {{"catalog", catalog}, {"record", record}, {"field", field}, {"op", op}, {"old", old},
                                 {"value", value ? nlohmann::json(p.at("value")) : nlohmann::json()}, {"applies_within_s", 5}};
                     out.say(value ? "Override saved (live within 5 s)" : "Override removed: the retail value again (within 5 s)");
                     return out;
                 } catch (const aoc::storage::pg::DatabaseError& error) {
                    if (error.sqlstate() == "23514") return CommandAnswer::refused("bad_params", "The record id or value is refused");
                    return unavailable("Design overrides", error);
                }
            }, kAdmin});

    const auto build_tuning_json = []() -> nlohmann::json {
        const auto base_bal = aoc::balance::base_config();
        const auto bal_ov = aoc::balance::runtime_enabled_override();
        const auto snap = aoc::live_rates::current_dynamic_snapshot();
        const auto dyn_ov = aoc::live_rates::dynamic_runtime_override();
        const auto [cfg_dyn_en, cfg_dyn_mode] = aoc::live_rates::dynamic_config_defaults();
        return {
            {"balance", {
                {"enabled", aoc::balance::enabled()},
                {"config_enabled", base_bal.enabled},
                {"override", bal_ov ? nlohmann::json(*bal_ov) : nlohmann::json()},
                {"combat", {
                    {"player_damage_pve", aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve)},
                    {"player_damage_pvp", aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePvp)},
                    {"creature_damage", aoc::balance::combat_factor(aoc::balance::CombatRate::CreatureDamage)},
                    {"player_healing", aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerHealing)},
                    {"ooc_health_regen", aoc::balance::combat_factor(aoc::balance::CombatRate::OocHealthRegen)},
                    {"ooc_mana_regen", aoc::balance::combat_factor(aoc::balance::CombatRate::OocManaRegen)},
                    {"salve_heal_mult", aoc::balance::combat_factor(aoc::balance::CombatRate::SalveHeal)},
                    {"incapacitated_locks_players", aoc::balance::incapacitated_locks_players()},
                    {"guard_break_stun_enabled", aoc::balance::guard_break_stun_enabled()},
                }},
                {"caravans", {
                    {"driver_defense_enabled", aoc::balance::caravan_driver_defense_enabled()},
                    {"part_mitigation_enabled", aoc::balance::caravan_part_mitigation_enabled()},
                    {"road_speed_mult", aoc::balance::caravan_road_speed_mult()},
                    {"mana_regen_per_second", aoc::balance::caravan_mana_regen_per_second()},
                    {"combat_boost_speed_mult", aoc::balance::caravan_combat_boost_speed_mult()},
                    {"utility_abilities_enabled", aoc::balance::caravan_utility_abilities_enabled()},
                }},
                {"corruption", {
                    {"anti_laundering_enabled", aoc::balance::corruption_anti_laundering_enabled()},
                    {"hostile_cleanse_only", aoc::balance::corruption_hostile_cleanse_only()},
                    {"ally_loot_block_enabled", aoc::balance::corruption_ally_loot_block_enabled()},
                    {"killer_loot_priority_seconds", aoc::balance::corruption_killer_loot_priority_seconds()},
                    {"corrupted_drop_durability_loss_fraction", aoc::balance::corruption_drop_durability_loss_fraction()},
                    {"corrupted_refuse_services_enabled", aoc::balance::corruption_refuse_services_enabled()},
                    {"corrupted_drop_return_block_enabled", aoc::balance::corruption_drop_return_block_enabled()},
                    {"same_killer_cleanse_cooldown_seconds", aoc::balance::corruption_same_killer_cleanse_cooldown_seconds()},
                    {"blight_decay_enabled", aoc::balance::corruption_blight_decay_enabled()},
                    {"blight_max", aoc::balance::corruption_blight_cap()},
                    {"wilderness_respawn_enabled", aoc::balance::corruption_wilderness_respawn_enabled()},
                    {"wilderness_respawn_min_distance_m", aoc::balance::corruption_wilderness_respawn_min_distance_m()},
                    {"wilderness_respawn_max_distance_m", aoc::balance::corruption_wilderness_respawn_max_distance_m()},
                    {"wilderness_respawn_min_town_distance_m", aoc::balance::corruption_wilderness_respawn_min_town_distance_m()},
                    {"wilderness_respawn_min_emberspring_distance_m",
                     aoc::balance::corruption_wilderness_respawn_min_emberspring_distance_m()},
                    {"wilderness_respawn_min_clearance_floor_m", aoc::balance::corruption_wilderness_respawn_min_clearance_floor_m()},
                }},
            }},
            {"dynamic", {
                {"enabled", snap.enabled},
                {"config_enabled", cfg_dyn_en},
                {"override_enabled", dyn_ov.enabled ? nlohmann::json(*dyn_ov.enabled) : nlohmann::json()},
                {"mode", snap.mode == aoc::live_rates::DynamicMode::Active ? "active" : "shadow"},
                {"config_mode", cfg_dyn_mode == aoc::live_rates::DynamicMode::Active ? "active" : "shadow"},
                {"override_mode", dyn_ov.mode
                                      ? nlohmann::json(*dyn_ov.mode == aoc::live_rates::DynamicMode::Active ? "active" : "shadow")
                                      : nlohmann::json()},
                {"n_econ", snap.n_econ},
                {"n_live", snap.n_live},
                {"copper_trim", snap.copper_trim},
                {"node_xp_trim", snap.node_xp_trim},
                {"net_copper_ratio", snap.net_copper_ratio},
                {"caravan_hp", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::CaravanHp)},
                {"turn_in_saturation", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::TurnInSaturation)},
                {"settlement_crate_credit", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementCrateCredit)},
                {"settlement_generation", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementGeneration)},
                {"settlement_treasury", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementTreasury)},
                {"settlement_build_time", aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementBuildTime)},
                {"computed", snap.computed_rates},
                {"applied", snap.applied_rates},
                {"updated_at", snap.updated_at_utc},
            }},
        };
    };

    api.add({"tuning.get", "live combat/caravan balance and dynamic population auto-tuner state, overrides, and telemetry",
             {}, "world",
             [build_tuning_json](const Params&, const std::string&) {
                 CommandAnswer out;
                 out.data = build_tuning_json();
                 return out;
             }, kRead});

    api.add({"tuning.set", "hot-toggles combat/caravan balance and the dynamic auto-tuner without a restart (persisted in data/tuning-override.json)",
             {{"balance", Type::Text, false, "on, off, or config"},
              {"dynamic", Type::Text, false, "on, off, or config"},
              {"mode", Type::Text, false, "active, shadow, or config"},
              {"reset", Type::Boolean, false, "true to clear all runtime overrides back to config/*.json defaults"}},
             "world",
             [actor_of, build_tuning_json](const Params& p, const std::string& by) {
                 const bool reset = p.contains("reset") && p.at("reset").get<bool>();
                 std::optional<bool> next_bal = reset ? std::nullopt : aoc::balance::runtime_enabled_override();
                 const auto cur_dyn = aoc::live_rates::dynamic_runtime_override();
                 std::optional<bool> next_dyn = reset ? std::nullopt : cur_dyn.enabled;
                 std::optional<aoc::live_rates::DynamicMode> next_mode = reset ? std::nullopt : cur_dyn.mode;

                 if (!reset) {
                     bool any = false;
                     if (p.contains("balance")) {
                         const auto v = p.at("balance").get<std::string>();
                         if (v == "on") next_bal = true;
                         else if (v == "off") next_bal = false;
                         else if (v == "config") next_bal.reset();
                         else return CommandAnswer::refused("bad_params", "balance must be on, off, or config");
                         any = true;
                     }
                     if (p.contains("dynamic")) {
                         const auto v = p.at("dynamic").get<std::string>();
                         if (v == "on") next_dyn = true;
                         else if (v == "off") next_dyn = false;
                         else if (v == "config") next_dyn.reset();
                         else return CommandAnswer::refused("bad_params", "dynamic must be on, off, or config");
                         any = true;
                     }
                     if (p.contains("mode")) {
                         const auto v = p.at("mode").get<std::string>();
                         if (v == "active") next_mode = aoc::live_rates::DynamicMode::Active;
                         else if (v == "shadow") next_mode = aoc::live_rates::DynamicMode::Shadow;
                         else if (v == "config") next_mode.reset();
                         else return CommandAnswer::refused("bad_params", "mode must be active, shadow, or config");
                         any = true;
                     }
                     if (!any) return CommandAnswer::refused("bad_params", "Specify balance, dynamic, mode, or reset=true");
                 }

                 aoc::balance::set_runtime_enabled_override(next_bal);
                 aoc::live_rates::set_dynamic_runtime_override(next_dyn, next_mode);

                 aoc::balance::TuningOverrideFile persisted;
                 persisted.balance_enabled = next_bal;
                 persisted.dynamic_enabled = next_dyn;
                 if (next_mode)
                     persisted.dynamic_mode = (*next_mode == aoc::live_rates::DynamicMode::Active) ? "active" : "shadow";
                 const auto override_path = aoc::live_rates::tuning_override_path();
                 const bool saved = !override_path.empty() && aoc::balance::save_tuning_override_file(override_path, persisted);

                 const std::string actor = actor_of(by);
                 spdlog::info("[LiveRates] {} sets tuning (balance={}, dynamic={}, mode={}, persisted={})", actor,
                              next_bal ? (*next_bal ? "on" : "off") : "config",
                              next_dyn ? (*next_dyn ? "on" : "off") : "config",
                              persisted.dynamic_mode ? *persisted.dynamic_mode : std::string("config"), saved);

                 CommandAnswer out;
                 out.data = build_tuning_json();
                 out.data["override_persisted"] = saved;
                 out.say(reset
                             ? std::string("Live tuning reset to config/*.json defaults")
                             : fmt::format("Live tuning updated: balance {}, auto-tuner {} ({})",
                                           aoc::balance::enabled() ? "ON" : "OFF",
                                           aoc::live_rates::current_dynamic_snapshot().enabled ? "ON" : "OFF",
                                           aoc::live_rates::current_dynamic_snapshot().mode == aoc::live_rates::DynamicMode::Active
                                               ? "active"
                                               : "shadow"));
                 return out;
             }, kAdmin});
}
