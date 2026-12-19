// Included inside install_dev_api. File tools are trusted machine authority. The live door's scoped principal
// is the account whose permissions are checked; neither a selected character nor a supplied role grants access.
api.add({"gm.permissions.get", "the account permission catalog and policy; live callers may read their own policy",
         {{"username", Type::Text, false, "own username, or any/all usernames with access.manage"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"}}, "world",
         [this](const Params& p, const std::string&) {
             const auto username = p.value("username", std::string());
             try {
                 const auto* caller = dev_->live_operator();
                 const auto account = dev_->live() ? (caller ? caller->account_id : std::string())
                                                   : p.value("operator_account", std::string());
                 if (dev_->live() || !account.empty()) {
                     const auto own = gm_permissions_.active_policy(account);
                     if (!own || (dev_->live() && (!caller || !aoc::stats::ci_equals(own->username, caller->username))))
                         return CommandAnswer::refused("forbidden", "An active account is required");
                     const auto own_caps = aoc::gm_tools::effective_capabilities(*own);
                     if (!aoc::stats::ci_equals(username, own->username) &&
                         std::find(own_caps.begin(), own_caps.end(), "access.manage") == own_caps.end())
                         return CommandAnswer::refused("forbidden", "access.manage is required to inspect other accounts");
                 }
                 auto result = gm_permissions_.view(username);
                 if (!result.value("ok", false))
                     return CommandAnswer::refused(result.value("code", "bad_params"), result.value("error", "Policy could not be read"));
                 CommandAnswer out;
                 out.data = std::move(result);
                 return out;
             } catch (const aoc::storage::pg::DatabaseError& error) {
                 spdlog::warn("[GM] Permission read unavailable (SQLSTATE {})", error.sqlstate());
                 return CommandAnswer::refused("unavailable", "Account permissions are unavailable");
             }
         }, kRead});
api.add({"gm.permissions.set", "updates an active account's permissions using its current revision",
         {{"username", Type::Text, true, "existing active account username"},
          {"role", Type::Text, true, "permission role preset"},
          {"allow", Type::Array, true, "capability ids to allow"},
          {"deny", Type::Array, true, "capability ids to deny"},
          {"revision", Type::Integer, true, "revision from gm.permissions.get; zero for a new rule"},
          {"operator_account", Type::Text, false, "verified account for local file tools; ignored on live"}}, "world",
         [this](const Params& p, const std::string&) {
             if ((p.at("revision").is_number_integer() && !p.at("revision").is_number_unsigned() &&
                  p.at("revision").get<int64_t>() < 0) ||
                 p.at("allow").size() > aoc::gm_tools::capabilities().size() ||
                 p.at("deny").size() > aoc::gm_tools::capabilities().size())
                 return CommandAnswer::refused("bad_params", "A nonnegative revision and bounded capability lists are required");
             aoc::gm_tools::PermissionPolicy proposed;
             proposed.username = p.at("username").get<std::string>();
             proposed.role = p.at("role").get<std::string>();
             for (const auto* name : {"allow", "deny"}) {
                 auto& values = std::string(name) == "allow" ? proposed.allow : proposed.deny;
                 for (const auto& value : p.at(name)) {
                     if (!value.is_string()) return CommandAnswer::refused("bad_params", "Capability ids are strings");
                     values.push_back(value.get<std::string>());
                 }
             }
             try {
                 const auto* caller = dev_->live_operator();
                 const auto actor_account = dev_->live() ? (caller ? caller->account_id : std::string())
                                                        : p.value("operator_account", std::string());
                 if (dev_->live() || !actor_account.empty()) {
                     const auto own = gm_permissions_.active_policy(actor_account);
                     if (!own || (dev_->live() && (!caller || !aoc::stats::ci_equals(own->username, caller->username))))
                         return CommandAnswer::refused("forbidden", "An active account is required");
                     const auto own_caps = aoc::gm_tools::effective_capabilities(*own);
                     if (std::find(own_caps.begin(), own_caps.end(), "access.manage") == own_caps.end())
                         return CommandAnswer::refused("forbidden", "access.manage is required");
                     if (aoc::stats::ci_equals(proposed.username, own->username)) {
                         const auto effective = aoc::gm_tools::effective_capabilities(proposed);
                         if (std::find(effective.begin(), effective.end(), "access.manage") == effective.end())
                             return CommandAnswer::refused("forbidden", "You cannot remove your own access.manage permission");
                     }
                 }
                 auto result = gm_permissions_.save(proposed.username, proposed.role, proposed.allow, proposed.deny,
                                                     p.at("revision").get<uint64_t>(), actor_account);
                 if (!result.value("ok", false))
                     return CommandAnswer::refused(result.value("code", "bad_params"), result.value("error", "Policy could not be saved"));
                 invalidate_dev_permission_caches();
                 CommandAnswer out;
                 out.data = std::move(result);
                 out.say("Account permissions saved");
                 return out;
             } catch (const aoc::storage::pg::DatabaseError& error) {
                 spdlog::warn("[GM] Permission update unavailable (SQLSTATE {})", error.sqlstate());
                 return CommandAnswer::refused("unavailable", "Account permissions are unavailable");
             }
         }, kAdmin});
