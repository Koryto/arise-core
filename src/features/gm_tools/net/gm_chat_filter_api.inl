// Included inside install_dev_api. Rules are operator policy, never a power obtained from the chosen GM avatar.
for (const auto* operation : {"get", "set", "test"}) {
    const std::string action = operation;
    std::vector<aoc::devtools::DevApiParam> parameters{{"operator_account", Type::Text, false, "verified local account; ignored on live"}};
    if (action == "set") {
        parameters.push_back({"revision", Type::Text, true, "decimal revision from chat.filter.get"});
        parameters.push_back({"enabled", Type::Boolean, true, "enable this saved rule set"});
        parameters.push_back({"rules", Type::Array, true, "at most 64 literal rules"});
    } else if (action == "test") {
        parameters.push_back({"text", Type::Text, true, "dry-run sample, at most 8192 bytes"});
        parameters.push_back({"channel", Type::Text, true, "say, shout, global, guild, party, tell or other"});
    }
    api.add({"chat.filter." + action, "operator-owned literal chat filter " + action,
        parameters, "world", [this, action](const Params& p, const std::string&) {
            const auto* caller = dev_->live_operator();
            const auto actor = dev_->live() ? (caller ? caller->account_id : std::string()) : p.value("operator_account", std::string());
            const bool trusted = !dev_->live() && !p.contains("operator_account");
            if (!trusted && (actor.empty() || !gm_permissions_.allows(actor, "access.manage")))
                return CommandAnswer::refused("forbidden", "access.manage is required for chat filter policy");
            try {
                CommandAnswer out;
                if (action == "get") out.data = gm_chat_filter_.view();
                else if (action == "test") out.data = gm_chat_filter_.preview(p.at("text").get<std::string>(), p.at("channel").get<std::string>());
                else {
                    if (p.at("enabled").get<bool>() && aoc::gm_tools::ChatFilter::has_ban_rules(p.at("rules")) &&
                        (aoc::gm_tools::chat_account_id(actor).empty() || !gm_permissions_.allows(actor, "moderate.ban")))
                        return CommandAnswer::refused("forbidden", "Enabling automatic ban rules also requires moderate.ban on a verified account");
                    if (!gm_chat_filter_.save(p.at("revision").get<std::string>(), p.at("enabled").get<bool>(), p.at("rules"), actor))
                        return CommandAnswer::refused("conflict", "Chat filter policy changed; reload it and review your changes");
                    out.data = gm_chat_filter_.view();
                    spdlog::info("[ChatFilter] Rules saved at revision {} by {}", out.data.at("revision").get<std::string>(),
                                 actor.empty() ? "local tools" : actor);
                    out.say("Chat filter policy saved");
                }
                return out;
            } catch (const std::invalid_argument& error) {
                return CommandAnswer::refused("bad_params", error.what());
            } catch (const nlohmann::json::exception&) {
                return CommandAnswer::refused("bad_params", "Invalid chat filter rules");
            } catch (const std::exception&) {
                return CommandAnswer::refused("unavailable", "Chat filter policy could not be saved; the previous active rules remain in use");
            }
        }, action == "set" ? kAdmin : kRead});
}
