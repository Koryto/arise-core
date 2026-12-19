// Included inside install_dev_api. Saved records are parameterized reads; edits use the live authoritative inboxes.
const auto gm_records_principal = [this](const Params& p) {
    if (dev_->live()) {
        const auto* by = dev_->live_operator();
        return by ? by->account_id : std::string();
    }
    return p.value("operator_account", std::string());
};
for (const auto& view : {"characters", "account_characters", "character", "inventory", "ledger", "discrepancies", "sessions", "audit"}) {
    const std::string name = view;
    api.add({"gm.records." + name, "bounded saved " + name + " investigation; live runtime changes use separate checked actions",
             {{"target", Type::Text, false, "32-digit saved character id"},
              {"instance_id", Type::Text, false, "32-digit item instance id"},
              {"search", Type::Text, false, "literal name/id or ledger reason search, at most 128 bytes"},
              {"cursor", Type::Text, false, "next from the previous page"},
              {"kind", Type::Text, false, "exact audit event kind, or empty for all"},
              {"limit", Type::Integer, false, "1-100 rows"},
              {"include_addresses", Type::Boolean, false, "requires the extra investigate.sessions power"},
              {"operator_account", Type::Text, false, "verified local account; ignored on live"}}, "records",
             [this, name, gm_records_principal](const Params& p, const std::string&) {
                 const auto principal = gm_records_principal(p);
                 const bool trusted = !dev_->live() && !p.contains("operator_account");
                 if (!trusted && (principal.empty() || !gm_permissions_.allows(principal, "investigate.records")))
                     return CommandAnswer::refused("forbidden", "This account cannot investigate records");
                 aoc::gm_tools::RecordsQuery query;
                 query.view = name;
                 query.character = p.value("target", std::string());
                 query.instance = p.value("instance_id", std::string());
                 query.search = p.value("search", std::string());
                 query.cursor = p.value("cursor", std::string());
                 query.kind = p.value("kind", std::string());
                 if (p.contains("limit") && (p.at("limit") < 1 || p.at("limit") > 100))
                     return CommandAnswer::refused("bad_params", "limit is 1-100");
                 query.limit = p.value("limit", uint32_t{50});
                 query.include_addresses = p.value("include_addresses", false) &&
                     (trusted || gm_permissions_.allows(principal, "investigate.sessions"));
                 try {
                     aoc::gm_tools::validate_records_query(query);
                     aoc::gm_tools::RecordsStore store(config_.require_database());
                     auto data = store.read(query, principal);
                     if (data.contains("error")) return CommandAnswer::refused("forbidden", "This account cannot investigate records");
                     if (name == "account_characters") {
                         std::set<std::string> online;
                         for (const auto& [key, client] : clients_)
                             if (const auto state = character_states_.snapshot(key)) online.insert(state->identity.id);
                         for (auto& row : data.at("rows")) row["online"] = online.contains(row.at("id").get<std::string>());
                     }
                     if ((name == "inventory" || name == "ledger") && data.contains("rows")) {
                         [](auto* self, nlohmann::json& rows) {
                             if constexpr (requires { self->design_catalogs(); }) {
                                 aoc::gm_tools::ItemCatalogQuery(self->design_catalogs().definitions)
                                     .enrich_item_rows(rows);
                             }
                         }(this, data.at("rows"));
                     }
                     CommandAnswer out;
                     out.data = std::move(data);
                     return out;
                 } catch (const aoc::gm_tools::RecordsAccessDenied&) {
                     return CommandAnswer::refused("forbidden", "This account cannot investigate records");
                 } catch (const aoc::storage::pg::DatabaseError&) {
                     return CommandAnswer::refused("unavailable", "Saved records are unavailable or the bounded read timed out");
                 } catch (const std::invalid_argument& error) {
                     return CommandAnswer::refused("bad_params", error.what());
                 }
             }, kRead});
}
// A console rename's name: 1-32 letters, spaces, apostrophes or hyphens, no space at either end.
const auto gm_records_name_ok = [](const std::string& value) {
    return !value.empty() && value.size() <= 32 && value.front() != ' ' && value.back() != ' ' &&
           std::none_of(value.begin(), value.end(), [](unsigned char c) {
               return !(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c == ' ' || c == '-' || c == '\'');
           });
};
// An offline character's rename (2026-11-10: "rename characters/players"): the saved row alone, in one statement. The
// unique name index and migration 144's restricted-name trigger decide, as they do for an online rename's save
// (CharacterStore::save_name); the new name is the character's at its next login. Audited like any record change.
const auto gm_records_offline_rename = [this, gm_records_name_ok](const std::string& principal, const std::string& id,
                                                                  const std::string& value, const std::string& reason) {
    if (!gm_records_name_ok(value))
        return CommandAnswer::refused("bad_params", "A name is 1-32 letters, spaces, apostrophes or hyphens");
    const nlohmann::json change{{"value", value}, {"offline", true}};
    try {
        aoc::gm_tools::RecordsStore store(config_.require_database());
        store.audit(principal, id, "rename", reason, "requested", change);
        try {
            aoc::storage::pg::CharacterStore(config_.require_database()).save_name(id, value);
        } catch (const std::invalid_argument& error) {
            store.audit(principal, id, "rename", reason, "refused", change);
            return CommandAnswer::refused("conflict", error.what());
        }
        CommandAnswer out;
        out.data = {{"character_id", id}, {"action", "rename"}, {"offline", true}, {"result", {{"name", value}}}};
        out.say("Renamed to " + value + "; it shows at the character's next login");
        try { store.audit(principal, id, "rename", reason, "applied", change); }
        catch (const std::exception&) { out.data["warning"] = "The rename was saved, but its outcome audit write failed. Do not retry automatically."; }
        return out;
    } catch (const aoc::storage::pg::DatabaseError&) {
        return CommandAnswer::refused("unavailable", "The rename could not be saved or audited; refresh the record before trying again");
    }
};
for (const auto& action : {"rename", "experience", "remove_item"}) {
    const std::string name = action;
    api.add({"gm.records." + name, "reviewed online record change; persists an intent and outcome in account history",
             {{"target", Type::Text, true, "exact 32-digit online character id"},
              {"value", Type::Text, false, "new name or nonnegative int64 XP as decimal text"},
              {"instance_id", Type::Text, false, "exact item instance for remove_item"},
              {"reason", Type::Text, true, "reason, at most 200 bytes"},
              {"confirm", Type::Boolean, true, "must be true after review"},
              {"operator_account", Type::Text, false, "verified local account; ignored on live"}}, "records",
             [this, name, gm_records_principal, gm_records_name_ok, gm_records_offline_rename](const Params& p, const std::string&) {
                 const auto principal = gm_records_principal(p);
                 const bool trusted = !dev_->live() && !p.contains("operator_account");
                 const auto cap = name == "rename" ? "player.edit" : name == "experience" ? "player.level" : "items.remove";
                 if (!trusted && (principal.empty() || !gm_permissions_.allows(principal, cap)))
                     return CommandAnswer::refused("forbidden", "This account cannot make that record change");
                 const auto id = p.at("target").get<std::string>();
                 const auto reason = p.at("reason").get<std::string>();
                 if (!aoc::gm_tools::records_hex_id(id) || p.at("confirm") != true || reason.empty() || reason.size() > 200 ||
                     reason.find_first_not_of(" \t") == std::string::npos ||
                     std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                     return CommandAnswer::refused("bad_params", "Choose an exact character, give a plain reason and review the change");
                 CommandAnswer refusal;
                 const auto key = dev_api_player_key(Params{{"target", id}}, refusal);
                 const auto state = key ? character_states_.snapshot(*key) : std::nullopt;
                 const bool online = state && state->identity.id == id;
                 // A rename works on an offline character too (its saved row); XP and items still need it online.
                 if (name == "rename" && !online) return gm_records_offline_rename(principal, id, p.value("value", std::string()), reason);
                 if (!key) return refusal;
                 if (!online) return CommandAnswer::refused("not_online", "Offline records can be read; this change requires an online character");
                 Params edit{{"character_id", id}}, change;
                 if (name == "remove_item") {
                     const auto instance = p.value("instance_id", std::string());
                     if (!aoc::gm_tools::records_hex_id(instance)) return CommandAnswer::refused("bad_params", "Choose an exact item instance");
                     edit["operation"] = "remove_item";
                     edit["instance_id"] = instance;
                     change = {{"instance_id", instance}};
                 } else if (name == "rename") {
                     const auto value = p.value("value", std::string());
                     // Console input bound. The existing authoritative rename path owns the actual mutation.
                     if (!gm_records_name_ok(value))
                         return CommandAnswer::refused("bad_params", "A name is 1-32 letters, spaces, apostrophes or hyphens");
                     // A restricted name is refused here with its reason (the save's trigger would refuse it anyway); a game
                     // master's character is exempt, as the trigger exempts it.
                     if (!state->identity.game_master) {
                         try {
                             if (const auto why = aoc::gm_tools::RestrictedNamesStore(config_.require_database()).restriction(value))
                                 return CommandAnswer::refused("conflict", "That name is restricted: " + *why);
                         } catch (const aoc::storage::pg::DatabaseError&) {}  // the save's own check still holds
                     }
                     for (const auto& [other, client] : clients_) {
                         const auto other_state = character_states_.snapshot(other);
                         if (other_state && other_state->identity.id != id &&
                             other_state->identity.world_id == state->identity.world_id &&
                             aoc::stats::ci_equals(other_state->identity.name, value))
                             return CommandAnswer::refused("conflict", "That online character name is already in use in this world");
                     }
                     edit["operation"] = "set_name";
                     edit["value"] = value;
                     change = {{"value", value}};
                 } else {
                     const auto value = p.value("value", std::string());
                     int64_t amount = 0;
                     const auto parsed = std::from_chars(value.data(), value.data() + value.size(), amount);
                     if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || amount < 0)
                         return CommandAnswer::refused("bad_params", "XP is a nonnegative int64 decimal integer");
                     edit["operation"] = "set_experience";
                     edit["value"] = amount;
                     change = {{"value", value}};
                 }
                 bool intent_saved = false;
                 try {
                     aoc::gm_tools::RecordsStore store(config_.require_database());
                     // A failed audit write refuses the mutation; do not lose an operator change to a transient log.
                     store.audit(principal, id, name, reason, "requested", change);
                     intent_saved = true;
                     Params result;
                     try {
                         if (name == "remove_item") {
                             if (!inventory_edits_) return CommandAnswer::refused("unavailable", "Inventory edits are unavailable");
                             result = inventory_edits_->execute(edit).result;
                             if (auto* cs = clients_.find(*key)) cs->equipment_restore_sent = false;
                         } else result = character_edits_.execute(edit);
                     } catch (const std::invalid_argument& error) {
                         store.audit(principal, id, name, reason, "refused", change);
                         return CommandAnswer::refused(name == "rename" ? "conflict" : "refused", error.what());
                     }
                     CommandAnswer out;
                     out.data = {{"character_id", id}, {"action", name}, {"result", std::move(result)}};
                     try { store.audit(principal, id, name, reason, "applied", change); }
                     catch (const std::exception&) { out.data["warning"] = "The change was applied; its intent is durable, but the outcome audit write failed. Do not retry automatically."; }
                     return out;
                 } catch (const aoc::storage::pg::DatabaseError& error) {
                     if (name == "rename" && error.is("23505"))
                         return CommandAnswer::refused("conflict", "That character name is already in use in this world");
                     return CommandAnswer::refused("unavailable", intent_saved
                         ? "The server could not confirm the change. Its audit intent is durable; refresh the record before trying again"
                         : "The record change could not be audited; no change was requested");
                 } catch (const std::invalid_argument&) {
                     return CommandAnswer::refused("forbidden", "This account cannot make that record change");
                 }
             }});
}
