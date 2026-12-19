// Included inside install_dev_api. Restricted character names (migration 144, docs/gm-tools.md "Names"): the GM
// console's Names page. Power names.manage; the live door's principal is the account checked, a file tool is trusted.
{
    const auto names_account = [this](const Params& p, std::string& account) -> std::optional<CommandAnswer> {
        const auto* caller = dev_->live_operator();
        const bool trusted = !dev_->live() && !p.contains("operator_account");
        account = dev_->live() ? (caller ? caller->account_id : std::string()) : p.value("operator_account", std::string());
        if (!trusted && (account.empty() || !gm_permissions_.allows(account, "names.manage")))
            return CommandAnswer::refused("forbidden", "names.manage is required");
        return std::nullopt;
    };
    const auto names_by = [this](const std::string& account) {
        const auto* caller = dev_->live_operator();
        return caller ? caller->username : account.empty() ? std::string("local") : account;
    };
    const DevApiParam operator_param{"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"};
    const auto unavailable = [](const char* what) {
        return CommandAnswer::refused("unavailable", std::string("Restricted names are unavailable: ") + what);
    };

    api.add({"names.restrictions.list", "the restricted character name rules, newest first", {operator_param}, "world",
             [this, names_account, unavailable](const Params& p, const std::string&) {
                 std::string account;
                 if (auto refused = names_account(p, account)) return *refused;
                 try {
                     aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                     CommandAnswer out;
                     out.data = {{"rules", store.list()}};
                     out.say(fmt::format("{} rules", out.data["rules"].size()));
                     return out;
                 } catch (const std::exception& error) { return unavailable(error.what()); }
             }, kRead});
    api.add({"names.restrictions.check", "whether a rule forbids a name, and which",
             {{"name", Type::Text, true, "the name to check"}, operator_param}, "world",
             [this, names_account, unavailable](const Params& p, const std::string&) {
                 std::string account;
                 if (auto refused = names_account(p, account)) return *refused;
                 try {
                     aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                     const auto name = p.at("name").get<std::string>();
                     const auto reason = store.restriction(name);
                     CommandAnswer out;
                     out.data = {{"name", name}, {"restricted", reason.has_value()},
                                 {"reason", reason ? nlohmann::json(*reason) : nlohmann::json(nullptr)}};
                     out.say(reason ? name + " is restricted: " + *reason : name + " is allowed");
                     return out;
                 } catch (const std::exception& error) { return unavailable(error.what()); }
             }, kRead});
    api.add({"names.restrictions.matches", "saved characters whose names a rule now forbids (for review; nothing is renamed)",
             {operator_param}, "world",
             [this, names_account, unavailable](const Params& p, const std::string&) {
                 std::string account;
                 if (auto refused = names_account(p, account)) return *refused;
                 try {
                     aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                     CommandAnswer out;
                     out.data = {{"characters", store.matches()}};
                     out.say(fmt::format("{} characters break a rule", out.data["characters"].size()));
                     return out;
                 } catch (const std::exception& error) { return unavailable(error.what()); }
             }, kRead});
    api.add({"names.restrictions.add", "adds a rule: an exact name, or one no name may contain",
             {{"pattern", Type::Text, true, "the name, or the part of one"},
              {"match_kind", Type::Text, true, "exact or contains"},
              {"reason", Type::Text, true, "why, at most 200 bytes"}, operator_param}, "world",
             [this, names_account, names_by, unavailable](const Params& p, const std::string&) {
                 std::string account;
                 if (auto refused = names_account(p, account)) return *refused;
                 try {
                     aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                     const auto rule = store.add(p.at("pattern").get<std::string>(), p.at("match_kind").get<std::string>(),
                                                 p.at("reason").get<std::string>(), names_by(account));
                     spdlog::info("[GM] Restricted name added by {}: {} ({})", names_by(account), rule.value("pattern", ""),
                                  rule.value("match_kind", ""));
                     CommandAnswer out;
                     out.data = {{"rule", rule}};
                     out.say("Restricted " + rule.value("match_kind", std::string()) + " \"" + rule.value("pattern", std::string()) + "\"");
                     return out;
                 } catch (const std::invalid_argument& error) {
                     return CommandAnswer::refused("bad_params", error.what());
                 } catch (const std::exception& error) { return unavailable(error.what()); }
             }});
    api.add({"names.restrictions.remove", "removes a rule by its id",
             {{"id", Type::Integer, true, "the rule's id"}, operator_param}, "world",
             [this, names_account, names_by, unavailable](const Params& p, const std::string&) {
                 std::string account;
                 if (auto refused = names_account(p, account)) return *refused;
                 try {
                     aoc::gm_tools::RestrictedNamesStore store(config_.require_database());
                     const auto id = p.at("id").get<int64_t>();
                     if (!store.remove(id)) return CommandAnswer::refused("not_found", "No such rule");
                     spdlog::info("[GM] Restricted name rule {} removed by {}", id, names_by(account));
                     CommandAnswer out;
                     out.say(fmt::format("Rule {} removed", id));
                     return out;
                 } catch (const std::exception& error) { return unavailable(error.what()); }
             }});
}
