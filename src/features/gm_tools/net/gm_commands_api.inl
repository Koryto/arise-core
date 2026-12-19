// Included inside install_dev_api. The GM console's command list (docs/gm-tools.md "Commands"): every `!` command with
// what it needs and takes (features/gm_tools/data/command_catalog.h), and whether the caller's account may use it. The
// live door's principal is the account read; a file tool (no live door) is trusted machine authority and sees all.
// Usage and summary come from the command table as it is built for `target`, the acting GM character, when one is
// named and online; without one the list is the catalog's alone. Running a command stays `player.line`, which checks
// the account again for the words actually sent.
api.add({"commands.list", "every GM command: category, power, arguments, usage and whether this account may use it",
         {{"target", Type::Text, false, "the acting GM character, for the commands' usage text"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"}}, "world",
         [this](const Params& p, const std::string&) {
             const auto* caller = dev_->live_operator();
             const bool trusted = !dev_->live() && !p.contains("operator_account");
             const auto account = dev_->live() ? (caller ? caller->account_id : std::string())
                                               : p.value("operator_account", std::string());
             if (dev_->live() && account.empty()) return CommandAnswer::refused("forbidden", "An active account is required");
             const auto effective = trusted ? std::vector<std::string>{} : gm_permissions_.effective(account);

             std::map<std::string, std::pair<std::string, std::string>> text;  // name -> (usage, summary)
             if (p.contains("target")) {
                 CommandAnswer refusal;
                 if (const auto key = dev_api_player_key(p, refusal)) {
                     auto* cs = clients_.find(*key);
                     const auto state = character_states_.snapshot(*key);
                     if (cs && state) {
                         const auto table = gm_commands(*cs, *state, *key);
                         for (const auto& command : table.commands())
                             text[command.name] = {command.usage, command.summary};
                     }
                 }
             }
             nlohmann::json list = nlohmann::json::array();
             std::vector<std::string> categories;
             size_t allowed_count = 0;
             for (const auto& info : aoc::gm_tools::command_catalog()) {
                 const auto base = aoc::gm_tools::command_base_capabilities(info.name);
                 const bool allowed = trusted || aoc::gm_tools::holds_all(effective, base);
                 allowed_count += allowed;
                 if (std::find(categories.begin(), categories.end(), info.category) == categories.end())
                     categories.push_back(info.category);
                 nlohmann::json args = nlohmann::json::array();
                 for (const auto& arg : info.args)
                     args.push_back({{"name", arg.name}, {"kind", aoc::gm_tools::to_string(arg.kind)},
                                     {"required", arg.required}, {"choices", arg.choices}, {"help", arg.help}});
                 nlohmann::json row{{"name", info.name}, {"category", info.category}, {"capability", info.capability},
                                    {"needs", base}, {"dev", info.dev}, {"varies", static_cast<bool>(info.rule)},
                                    {"args", std::move(args)}, {"allowed", allowed}};
                 if (const auto found = text.find(info.name); found != text.end()) {
                     row["usage"] = found->second.first;
                     row["summary"] = found->second.second;
                 }
                 list.push_back(std::move(row));
             }
             CommandAnswer out;
             out.say(fmt::format("{} commands, {} usable by this account", list.size(), allowed_count));
             out.data = {{"commands", std::move(list)}, {"categories", categories}, {"powers", effective},
                         {"all_powers", trusted}};
             return out;
         }, kRead});
