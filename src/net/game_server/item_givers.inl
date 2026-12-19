// Included inside GameServer (game_server.h), after consumables.inl.
//
// The item givers' world work (features/item_givers/README.md): what ItemGiverRelay forwards to. The component decides who may take what; this
// stands the NPC as a population actor, opens its dialogue, says things in callouts and gives the item through `give_custom_item`
// (consumables.inl), the code `!givecustom` runs.
//
// * Standing. A giver is a population actor dressed as a design/starter-npcs.json character (`dressed_npc_placement`, starter_npcs.inl) under the
//   id "giver:<row id>" -- an id no design/population-gates.json filter names, so no gate ever hides it -- with respawn 0 (a dev API creature's,
//   game_server_dev_api.inl), a passive temper and untouchable: nothing hurts it and it hurts nothing, whatever its template's class could be.
// * Talking. F on it is a 78 on its InteractableComponent (handle_interact in trading.inl asks `item_givers_` first); the dialogue opens on the
//   node config/item-givers.json names (`open_npc_dialogue` with a start node, as the freehold well's purchase window does). The choice that gives
//   the item is answered by handle_dialogue_response (dialogue.inl) through `item_givers_->on_choice`, not by the node's retail action.

/// The seated character of a connection: the id its inventory and its claims are kept under. Empty for a bot or a connection with none.
std::string item_giver_character(const std::string& key) {
    const auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    return cs && !cs->bot && state ? state->identity.id : std::string{};
}

/// Stands `giver` in the world; nothing when the population is off, the template cannot be dressed or the actor cannot be minted.
std::optional<aoc::item_givers::Standing> item_giver_stand(const aoc::item_givers::GiverStand& giver) {
    if (!population_initialized_ || !config_.native_mode) return std::nullopt;
    try {
        auto placement = dressed_npc_placement(*giver.npc, giver.npc->class_path, {giver.x_cm, giver.y_cm, giver.z_cm, giver.yaw_deg}, giver.id,
                                               /*opens=*/true);
        // Without the InteractableComponent F would do nothing: the template names an ICD with no OpenDialogueV2 input.
        if (!placement || !placement->interactable) return std::nullopt;
        placement->region = "GIVER";
        placement->display_name = giver.name;   // a free string on the nameplate (npc_emitter.cpp)
        // The template's emote and idle animation are retail's for that character where it stands (give_starter_idle);
        // a giver stands where it is put, in its class's own idle: h31 and h32 are not sent.
        placement->interact_info.emote_anim = 0;
        placement->interact_info.idle_anim = 0;
        placement->behaviour = aoc::world::MobBehaviour::Passive;
        placement->respawn_seconds = placement->respawn_seconds_min = placement->respawn_seconds_max = 0;
        const auto& entry = stand_placed_creature(std::move(*placement));
        const aoc::item_givers::Standing standing{entry.guids.actor, entry.guids.interactable};
        npc_combat_.mutable_find(standing.actor.ObjectId)->untouchable = true;
        return standing;
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] {} cannot be stood: {}", giver.id, ex.what());
        return std::nullopt;
    }
}

/// Takes a giver's actor off the board for good (`retire_placed_creature`, as a dev API creature's despawn does).
void item_giver_retire(uint64_t actor) {
    retire_placed_creature(actor, "an item giver removed");
}

/// How far the player stands from the actor, when the actor is open on that connection.
std::optional<double> item_giver_distance(const std::string& key, uint64_t actor) {
    const auto* cs = clients_.find(key);
    if (!cs || !npc_observed(*cs, actor)) return std::nullopt;
    return distance_to_trader(*cs, actor);
}

bool item_giver_open_dialogue(const std::string& key, const aoc::item_givers::Standing& giver, const std::string& name, uint64_t root,
                              uint64_t node, double reach_cm) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return false;
    return open_npc_dialogue(*cs, key, state->identity.name, giver.actor, name, root, "", reach_cm, 0, node);
}

/// A store kind's F: `vendor_def`'s store at the giver's actor, at no node (place.node 0, so the tax is 0 and nothing is stamped with a node). The
/// connection's vendor_store has no catalog row, so a purchase takes vendor_of_open_store's "no row of the catalog's" branch, at the store's reach.
bool item_giver_open_store(const std::string& key, const aoc::item_givers::Standing& giver, uint64_t vendor_def, const std::string& name) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return false;
    aoc::world::VendorPlace place;
    place.display_name = name;
    return open_vendor_store(*cs, key, state->identity.name, giver.actor, place, name, "", vendor_def);
}

void item_giver_close_dialogue(const std::string& key, const std::string& why) {
    if (auto* cs = clients_.find(key)) close_dialogue(*cs, key, why);
}

void item_giver_callout(const std::string& key, const std::string& text) {
    if (auto* cs = clients_.find(key)) send_trade_callout(*cs, key, text);
}

/// After a give that threw with its outcome unknown: the inventory read again from the database (the cache may have missed a committed save), the
/// character's equipment view made from it, and the containers sent again.
void item_giver_resync(const std::string& key) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return;
    const auto& id = state->identity.id;
    try {
        postgres_inventory().resync(id);
        if (const auto inventory = inventory_repository().load(id))
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, *inventory);
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] the inventory of {} could not be read again: {}", id, ex.what());
    }
    cs->equipment_restore_sent = false;
}

/// The display name of the custom item `label` (config/items-tuning.json custom_items "name"); the label when it is not configured.
std::string item_giver_item_name(const std::string& label) {
    design_catalogs();   // loads custom_items_ with them
    const auto* found = aoc::items::custom_item_named(custom_items_, label);
    return found ? found->name : label;
}

/// One copy of the custom item `label` into the character's backpack, `companion` in the inventory save's transaction.
aoc::item_givers::Grant item_giver_give(const std::string& key, const std::string& label,
                                        const std::function<void(aoc::storage::pg::Session&)>& companion) {
    using aoc::item_givers::Grant;
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return Grant::Unavailable;
    design_catalogs();   // loads custom_items_ with them
    const auto* found = aoc::items::custom_item_named(custom_items_, label);
    if (!found) return Grant::Unavailable;
    const auto given = give_custom_item(state->identity.id, state->identity.class_name, *found, {aoc::storage::pg::ItemReason::Giver}, companion);
    if (given.outcome == CustomGiven::Outcome::Full) return Grant::Full;
    if (given.outcome != CustomGiven::Outcome::Given) return Grant::Unavailable;
    cs->equipment_restore_sent = false;   // the containers go out again on the next heartbeat
    return Grant::Given;
}

/// At start, after the population: the kinds read, the stored placements stood. Native mode with a population only.
void item_givers_start() {
    if (!config_.native_mode || is_relay_mode() || !population_initialized_) return;
    const auto path = aoc::util::resolve_config_file("item-givers.json");
    item_givers_.emplace(aoc::item_givers::ItemGiverConfig::load(path), starter_npc_catalog(), item_giver_store_, item_giver_relay_);
    // The Quartermasters (retail's PTR_ONLY testing vendors, #158) exist for the test phase only: AOC_TESTING_VENDORS=0 at launch
    // and no stored one stands (docs/live-test-checklist.md "Before launch").
    const bool testing = aoc::config::dev_settings::flag("AOC_TESTING_VENDORS");
    item_givers_->testing_vendors(testing);
    if (!testing) spdlog::info("[ItemGivers] AOC_TESTING_VENDORS=0: the Quartermaster store kinds do not stand");
    item_givers_->stand_stored();
}
