// Out-of-line GameServer members split from starter_npcs.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/plot_sportfishing_vendor.h"

const aoc::world::StarterNpcCatalog& GameServer::starter_npc_catalog() {
    return catalogs_.starter_npc_catalog(config_.design_directory);
}


/// The outfits of the NPC appearance records (design/npc-appearances.json),
/// read once: what a starting-area character's own look puts on it.
const aoc::world::NpcAppearanceCatalog& GameServer::npc_outfits() {
    static const auto outfits =
        aoc::world::NpcAppearanceCatalog::load(config_.design_directory / "npc-appearances.json");
    return outfits;
}


/// "Gatewatcher Bronsen (Aela Gateway (the Riverlands spawn))", for the log.
std::string GameServer::starter_npc_words(const aoc::world::StarterNpc& npc) {
    const auto* place = starter_npc_catalog().place(npc.place);
    const std::string name = npc.name.empty() ? npc.record : npc.name;
    return name + " (" + (place ? place->name : npc.place) + ")";
}


/// Gives a population row what its starting-area character has in retail:
/// the name, the look, the facing, and an InteractableComponent when F on it
/// opens a dialogue this server has or moves the player. Nothing for a row
/// the catalog does not know, and nothing for a trader's or a vendor's,
/// which already carry their own interaction. The character when the row is
/// one.
const aoc::world::StarterNpc* GameServer::stamp_starter_npc(aoc::world::NpcPlacement& placement) {
    if (placement.interactable || !placement.spawn_record) return nullptr;
    const auto& catalog = starter_npc_catalog();
    const auto* npc = catalog.find(placement.spawn_record, placement.x_cm, placement.y_cm);
    if (!npc) return nullptr;
    // Its dialogue opens when the greeting lands on a node for a player with
    // no quests, or when a story quest makes it speak -- a quest it offers, a
    // talk objective whose source it is (story_quests.inl): Hammerhand
    // Rostydust's every greeting asks for 1401, Inquisitor Culsberry's root is
    // nothing but quest offers. Otherwise it stands mute rather than opening
    // an empty window.
    const bool opens = npc->dialogue_root &&
                       (dialogue_greets_someone(npc->dialogue_root) ||
                        story_catalog().involves(npc->spawn, story_settings().offer_unplayable));
    aoc::world::dress_starter_npc(placement, *npc, catalog, &npc_outfits(), opens,
                                  vendor_ic_maps() == aoc::world::VendorIcMaps::Viewer, &action_teleports());
    return npc;
}


/// What a trader, a vendor or a harbour NPC that the catalog also lists idles in: its emote and idle animation
/// (InteractInfo h31 and h32). Their rows keep the interaction their own code stamped (`stamp_trader`,
/// `stamp_vendor`, `stamp_harbour_npc`) and are not dressed, so `stamp_starter_npc` does not reach them. Nothing
/// for a row the catalog does not know.
void GameServer::stamp_starter_idle(aoc::world::NpcPlacement& placement) {
    if (!placement.spawn_record) return;
    if (const auto* npc = starter_npc_catalog().find(placement.spawn_record, placement.x_cm, placement.y_cm))
        aoc::world::give_starter_idle(placement, *npc);
}


/// A starting-area character `npc` stood on the Blueprint of `class_path` at `pose` as population actor `id`: the
/// class's definition, the level of a plot NPC (`kPlotNpcLevel`), its health off the stat design, and the catalog's
/// dressing (`dress_starter_npc`: name, look, voice, and the dialogue F opens when `opens`), facing as `pose` says.
/// Nothing for a class with no Blueprint export here or when the stat design or the health is missing. The caller
/// sets what is its own: the region, a plot's binding, a vendor's or the buy orders' interaction. Shared by the plot
/// NPCs (`plot_npc_placement`) and the item givers (features/item_givers).
std::optional<aoc::world::NpcPlacement> GameServer::dressed_npc_placement(const aoc::world::StarterNpc& npc, const std::string& class_path,
                                                              const NpcPose& pose, const std::string& id, bool opens) {
    const auto& catalog = starter_npc_catalog();
    std::shared_ptr<const aoc::world::MonsterDefinition> definition;
    try {
        definition = monster_spawns_.catalog(config_.monster_blueprints).find(class_path);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (!definition) return std::nullopt;
    ensure_stat_design();
    if (!stat_design_) return std::nullopt;
    aoc::world::NpcPlacement placement;
    placement.id = id;
    placement.archetype = definition->archetype;
    placement.definition_guid = npc.asset;
    placement.spawn_record = npc.spawn;
    placement.x_cm = pose.x; placement.y_cm = pose.y; placement.z_cm = pose.z; placement.yaw_deg = pose.yaw_deg;
    placement.monster_definition = definition;
    placement.level = kPlotNpcLevel;
    placement.body_radius_cm = definition->body_radius_cm;
    placement.health = npc_stats().max_health(*stat_design_, placement.archetype, placement.level,
                                              placement.elite_rank, &definition->weights, definition->stat_scaling);
    if (placement.health <= 0) return std::nullopt;
    aoc::world::dress_starter_npc(placement, npc, catalog, &npc_outfits(), opens,
                                  vendor_ic_maps() == aoc::world::VendorIcMaps::Viewer, &action_teleports());
    // dress_starter_npc faces a character as its entry says; here it faces as posed.
    placement.yaw_deg = pose.yaw_deg;
    return placement;
}


/// A plot's NPC as PlotActors opens it (IPlotActorSink::plot_npc): the catalog's dressing of the spawn's
/// population instance (stands "plot": name, look, voice, and the dialogue F opens when this server has one)
/// on the Blueprint of the spawn's class, at the spawn's own pose, bound to its plot. Nothing for an instance
/// the catalog has no entry for or a class with no Blueprint export here.
std::optional<aoc::world::NpcPlacement> GameServer::plot_npc_placement(const aoc::world::PlotActorSpawn& spawn) {
    const auto& catalog = starter_npc_catalog();
    const auto* npc = catalog.plot_npc(static_cast<uint64_t>(spawn.pop_instance_id));
    if (!npc) return std::nullopt;
    const bool opens = npc->dialogue_root &&
                       (dialogue_greets_someone(npc->dialogue_root) ||
                        story_catalog().involves(npc->spawn, story_settings().offer_unplayable));
    auto made = dressed_npc_placement(*npc, spawn.class_path, {spawn.x, spawn.y, spawn.z, spawn.yaw_deg}, "plot:" + spawn.key, opens);
    if (!made) return std::nullopt;
    auto& placement = *made;
    placement.region = "PLOT";
    placement.plot = aoc::world::NpcPlacement::PlotBinding{spawn.node_plot.node, spawn.node_plot.plot,
                                                           spawn.node_plot.building};
    // A plot vendor has no dialogue: its ICD's input opens a store (vendors.inl handle_plot_vendor_interact). Its
    // IC is the vendor IC every ServiceBuilding vendor opens with (world/vendor_interactable.h): the EmberSpring
    // Weaving vendor's carries this instance and asset with bExactLocationSpawn set
    // (design generator,
    // PopInstanceId 0x5429e6f586a90002, PopAssetId 0x5429e6f418890037). The Mayoral Hall's Academic Settlement Vendor is one too
    // (ICD_Node_Scientific_Vendor opens Node_Citizen_Vendor, the settlement cloaks); with AOC_CITIZEN_VENDOR=off it stands with
    // no IC, as before its store was imported (opens_vendor_store).
    if (!placement.interactable && npc->icd) {
        if (const auto* icd = vendor_catalog().icd(npc->icd->id); icd && opens_vendor_store(*icd)) {
            placement.interactable = aoc::world::vendor_interactable(*icd, vendor_ic_maps());
            // dress_starter_npc filled the instance and asset, the voice, the emote and the idle animation; this
            // vendor stands at an ExactLocation spawn.
            placement.interact_info.exact_location_spawn = true;
        }
    }
    // The Requisition Agent has no dialogue either: its ICD's one input is Idef_ServiceNPC_BuyOrder_Window, which opens the
    // buy-order window (buy_orders.inl handle_buy_order_interact). Its IC is the same one a plot vendor opens with.
    if (!placement.interactable && buy_orders_ && npc->icd && npc->icd->input_with(kBuyOrderWindowPid)) {
        aoc::world::VendorIcd icd;
        icd.id = npc->icd->id;
        icd.name = npc->icd->name;
        icd.interact_radius_cm = npc->icd->radius_cm;
        icd.interact_tolerance_cm = npc->icd->tolerance_cm;
        for (const auto& input : npc->icd->inputs)
            icd.inputs.push_back({static_cast<uint16_t>(input.zone), input.pid, input.pid_name, aoc::world::VendorAction::Unknown});
        placement.interactable = aoc::world::vendor_interactable(icd, vendor_ic_maps());
        placement.interact_info.exact_location_spawn = true;   // the rest is dress_starter_npc's
    }
    // The Marketplace Manager has no dialogue and is no store: his ICD's one input, ID_MarketplaceVendor, is OpenMarketplaceWindow,
    // which opens the player marketplace (marketplace.inl handle_marketplace_interact; features/marketplace/data/marketplace_manager.h).
    // Retail's IC on him is this one, the Requisition Agent's shape (12 captured opens). Only while the market is open: with
    // AOC_MARKETPLACE=off he stands with no IC, as he did before.
    if (!placement.interactable && marketplace_ && npc->icd) {
        if (const auto market_icd = aoc::marketplace::marketplace_manager_icd(*npc->icd)) {
            placement.interactable = aoc::world::vendor_interactable(*market_icd, vendor_ic_maps());
            placement.interact_info.exact_location_spawn = true;   // ESnappingRules::ExactLocation; the rest is dress_starter_npc's
        }
    }
    // A crate vendor, whatever the dressing gave it (a greeting vendor got the talk-only IC of its dialogue, with no Sell Crate and no store; the Construction Crate Vendor,
    // one input and no dialogue, got none): its ICD's sell and store inputs, and its dialogue input when `opens`, make its IC, so the client prompts and the 78 reaches
    // handle_commodity_vendor_interact (crate_sales.inl), or handle_starter_npc_interact for the dialogue. The sale input is left to its own predicate (a crate on the back), as every vendor IC.
    // As the plot vendor and the Requisition Agent beside it, the IC is its ICD's alone: dress_starter_npc filled the InteractInfo's pop instance and asset; this vendor stands at an ExactLocation spawn.
    if (npc->icd) {
        if (const auto* crate_vendor = commodity_crates().vendor_for_icd(npc->icd->id)) {
            const auto icd = aoc::commodity_crates::crate_vendor_icd(*npc->icd, *crate_vendor, opens);
            placement.interactable = aoc::world::vendor_interactable(icd, vendor_ic_maps());
            placement.interact_info.exact_location_spawn = true;   // the rest is dress_starter_npc's
        }
        // The Sportfishing Vendor (a plot's too): the ICD of the harbour's, Fishing Crate Vendor at zone 0 and the lure store at zone 1 and no Talk -- the Cookhouse greeting
        // its row names is legacy data, and the dressing offers none for an ICD that has no dialogue input. Its IC is the harbour vendor's (harbour_interactable), so the client prompts and
        // the 78 reaches handle_plot_sportfishing_interact (vendors.inl).
        if (const auto* harbour_icd = harbour_catalog().icd(npc->icd->id);
            harbour_icd && aoc::world::plot_sportfishing_vendor(vendor_catalog(), *harbour_icd)) {
            placement.interactable = aoc::world::harbour_interactable(*harbour_icd, vendor_ic_maps(),
                                                                      harbour_settings().sale_input_visible == "viewer");
            placement.interact_info.exact_location_spawn = true;   // the rest is dress_starter_npc's
        }
    }
    return placement;
}


/// Where the population stands each instance now (its spawn record, x, y): a plot NPC of the same instance within
/// StandingSpots' match radius is a second one of that character (the starting places' NPCs are world.json's
/// own rows), which PlotActors must not stand over it (`starting_place_station_filter`).
aoc::world::StandingSpots GameServer::population_npc_spots() const {
    aoc::world::StandingSpots spots;
    for (const auto& [actor, entry] : population_actors_)
        if (entry.placement.spawn_record) spots.add(entry.placement.spawn_record, entry.placement.x_cm, entry.placement.y_cm);
    return spots;
}


/// Whether dialogue `root` greets a newcomer -- no quest taken, nothing held,
/// level 1 -- of some race: asked at load, so a character whose greeting
/// branches on the race (the Anvils' gatewatchers, the Ren'Kai wagoner)
/// talks, and one whose every branch asks for a quest stays mute.
bool GameServer::dialogue_greets_someone(uint64_t root) {
    aoc::world::DialogueContext context;
    context.quest_state = [](uint64_t, std::string_view) -> std::optional<int64_t> { return 0; };
    context.objective_state = [](uint64_t, uint64_t, std::string_view) -> std::optional<int64_t> { return 0; };
    context.item_count = [](uint64_t) -> std::optional<int64_t> { return 0; };
    if (dialogue_catalog().greeting(root, &context)) return true;
    for (uint8_t race = 0; race < 9; ++race) {
        context.race = race;
        if (dialogue_catalog().greeting(root, &context)) return true;
    }
    return false;
}


/// The player a dialogue's requirements are evaluated for: their level and
/// race, the node they are a citizen of (the stored node roles) and the node
/// of the NPC they talk to (`target_node`; the open dialogue's when 0), their story quests,
/// objectives and player variables (story_quests.inl; no dialogue asks after
/// a commission), and what they hold, read when a requirement first asks.
aoc::world::DialogueContext GameServer::dialogue_context_for(ClientState& cs, const std::string& client_key,
                                                 uint64_t target_node) {
    aoc::world::DialogueContext context;
    const auto state = character_states_.snapshot(client_key);
    if (state) {
        context.level = state->identity.level;
        if (state->customization_declared) context.race = state->customization.race;
        context.citizen_node = stored_.node_roles(state->identity.id).citizen;
        context.citizen = context.citizen_node != 0;
    }
    if (!target_node && cs.dialogue.active) target_node = cs.dialogue.active->target_node;
    context.target_node = static_cast<int64_t>(target_node);
    // Guild_IsMember and Guild_IsLeader: the registry (no database), for the speaking character.
    if (state) {
        context.guild_member = [this, id = state->identity.id] { return guild_registry_.guild_of(id) != nullptr; };
        context.guild_leader = [this, id = state->identity.id] {
            const auto* guild = guild_registry_.guild_of(id);
            return guild && guild->leader == id;
        };
    }
    // The node's mayoral election (elections.inl): what the Sheriff's choices and the guards' branch ask. Elections off: unset.
    if (mayor_elections_) {
        context.mayor_election_state = [this](int64_t node) {
            const auto* election = mayor_elections_ ? mayor_elections_->election(node) : nullptr;
            return election ? static_cast<int>(election->state) : 0;
        };
        if (state)
            context.mayor_candidate = [this, id = state->identity.id](int64_t node) {
                const auto* election = mayor_elections_ ? mayor_elections_->election(node) : nullptr;
                return election && std::any_of(election->candidates.begin(), election->candidates.end(),
                                               [&](const auto& candidate) { return candidate.character_id == id; });
            };
    }
    // Quests: the FTUE and side quests are not run here yet (the quest work),
    // so none is active, available, ready or complete; an objective of one is
    // in no state.
    context.quest_state = [](uint64_t, std::string_view) -> std::optional<int64_t> { return 0; };
    context.objective_state = [](uint64_t, uint64_t, std::string_view) -> std::optional<int64_t> { return 0; };
    const std::string id = state ? state->identity.id : std::string{};
    auto held = std::make_shared<std::optional<std::map<uint64_t, int64_t>>>();
    context.item_count = [this, id, held](uint64_t item) -> std::optional<int64_t> {
        if (id.empty()) return std::nullopt;
        if (!*held) {
            std::map<uint64_t, int64_t> counts;
            try {
                if (const auto inventory = inventory_repository().load(id))
                    inventory->for_each_carried(
                        [&](const aoc::items::ItemInstance& it) { counts[it.variant.item_id] += it.quantity; });
            } catch (const std::exception& ex) {
                spdlog::warn("[Dialogue] The inventory of {} could not be read for a dialogue requirement: {}", id,
                             ex.what());
                return std::nullopt;
            }
            *held = std::move(counts);
        }
        const auto found = (**held).find(item);
        return found == (**held).end() ? 0 : found->second;
    };
    // Player_HasItem's record name: the item it names, counted as above.
    context.item_count_named = [this, count = context.item_count](std::string_view record) -> std::optional<int64_t> {
        const auto* item = item_by_record_name(record);
        if (!item) return std::nullopt;
        return count(*item);
    };
    context.random = [this](int64_t low, int64_t high) {
        std::uniform_int_distribution<int64_t> draw(low, high);
        return draw(population_random_);
    };
    context.relic_instances_available = [this](std::string_view relic) -> int64_t {
        return relic_instances_available(std::string(relic));
    };
    // Quests, objectives and player variables: the character's story quests
    // (world/story_quest_state.h), once they are read. The book lives as long
    // as the server (story_books_), which is what the context points into.
    if (state && !story_catalog().empty())
        if (const auto* book = story_book(cs, *state)) return book->context(story_catalog(), std::move(context));
    return context;
}


/// The item whose record is named `record` (design/item-definitions.json's
/// name, "RVR_Aela_GoblinTrash_1to5_GoblinGillsnatcher"), read once.
const uint64_t* GameServer::item_by_record_name(std::string_view record) {
    static const std::map<std::string, uint64_t, std::less<>> by_name = [this] {
        std::map<std::string, uint64_t, std::less<>> out;
        for (const auto& [id, definition] : design_catalogs().definitions.all())
            if (!definition.name.empty()) out.emplace(definition.name, id);
        return out;
    }();
    const auto it = by_name.find(record);
    return it == by_name.end() ? nullptr : &it->second;
}


/// At start-up, once the population stands: how many rows the catalog
/// dressed, one line per character that talks or moves the player, and the
/// catalog's characters that stand nowhere.
void GameServer::log_starter_npcs_standing() {
    const auto& catalog = starter_npc_catalog();
    if (catalog.empty()) return;
    size_t teleporters = 0;
    std::set<std::string> standing;
    for (const auto& [actor, entry] : population_actors_) {
        const auto* npc = catalog.find(entry.placement.spawn_record, entry.placement.x_cm, entry.placement.y_cm);
        if (npc) standing.insert(npc->key);
    }
    for (const auto& [interactable, site] : starter_npc_sites_) {
        const auto* npc = catalog.by_key(site.key);
        if (!npc) continue;
        // The TOP Elevator Attendant: F moves the player (action_teleports.inl).
        if (const auto* teleporter = aoc::world::StarterNpcCatalog::teleport_input(*npc, action_teleports())) {
            ++teleporters;
            const auto* teleport = action_teleports().for_pid(teleporter->pid);
            spdlog::info("[StarterNpc] {} moves the player: F (input {}, {} {:#x}) fires {} {:#x}, to {} at ({:.0f}, "
                         "{:.0f}, {:.0f}); stands as {} actor={:#x} interactable={:#x}", starter_npc_words(*npc),
                         teleporter->zone, teleporter->pid_name, teleporter->pid, teleport->name, teleport->response,
                         teleport->destination_name, teleport->position_cm[0], teleport->position_cm[1],
                         teleport->position_cm[2], npc->row, site.actor.ObjectId, interactable);
            if (!npc->dialogue_root || !catalog.dialogue_input(*npc)) continue;
        }
        const auto* input = catalog.dialogue_input(*npc);
        const auto* root = dialogue_catalog().root(npc->dialogue_root);
        spdlog::info("[StarterNpc] {} talks: F (input {}, {} {:#x}) opens {} {:#x}; stands as {} actor={:#x} "
                     "interactable={:#x}{}", starter_npc_words(*npc), input ? input->zone : -1,
                     npc->icd ? npc->icd->name : std::string("?"), npc->icd ? npc->icd->id : 0,
                     root ? root->name : std::string("?"), npc->dialogue_root, npc->row, site.actor.ObjectId,
                     interactable, npc->offered_quests.empty() ? std::string{}
                         : fmt::format("; offers {} quest(s), {} of them story quests run here",
                                       npc->offered_quests.size(), story_catalog().offered_by(npc->spawn).size()));
    }
    size_t missing = 0, mute = 0, unplaced = 0;
    for (const auto& npc : catalog.npcs()) {
        if (npc.stands == "trading" || npc.stands == "vendors" || npc.stands == "plot") continue;
        if (npc.stands == "not placed") {
            ++unplaced;
            spdlog::info("[StarterNpc] {} is not placed: its class {} carries its own body, which has no Blueprint "
                         "export here", starter_npc_words(npc), npc.retail_class);
            continue;
        }
        if (!standing.count(npc.key)) {
            ++missing;
            spdlog::warn("[StarterNpc] {} ({}) is in design/starter-npcs.json and stands nowhere: its row {} is not "
                         "in the population", starter_npc_words(npc), npc.key, npc.row);
            continue;
        }
        const bool talks = std::any_of(starter_npc_sites_.begin(), starter_npc_sites_.end(),
                                       [&](const auto& site) { return site.second.key == npc.key; });
        if (!talks && npc.dialogue_root && catalog.dialogue_input(npc)) {
            ++mute;
            spdlog::info("[StarterNpc] {} stands mute: its dialogue {} {:#x} is {}", starter_npc_words(npc),
                         npc.dialogue_root_name, npc.dialogue_root,
                         dialogue_catalog().root(npc.dialogue_root)
                             ? "empty for a player with no quests" : "not in design/dialogues.json");
        }
    }
    spdlog::info("[StarterNpc] {} population rows dressed as their starting-area character; {} of them talk or "
                 "move the player ({} move it), {} with a dialogue stand mute, {} of the catalog's {} stand nowhere "
                 "and {} are not placed", starter_npcs_stamped_, starter_npc_sites_.size(), teleporters, mute,
                 missing, catalog.size(), unplaced);
}


/// F on a starting-area character's input whose PlayerInteractionDef moves
/// the player (handle_starter_npc_interact): the TOP Elevator Attendant's
/// ANV_FTUE_Dunir_ElevatorAttendant_teleporter_2, which completes with
/// ANV_Hammerrest_elevator_2, up to Hammer Rest. Taken as a dialogue's F is
/// -- on a character open here, from within its ICD's radius and tolerance
/// (200 + 30 cm) -- and done at once: that PID has no channel
/// (ChannelDuration 0), nothing the input needs passing (no
/// GameplayRequirements), and no cooldown. True: the 78 named it.
bool GameServer::use_starter_npc_teleporter(ClientState& cs, const std::string& client_key, const StarterNpcSite& site,
                                const aoc::world::StarterNpc& npc, const aoc::world::StarterNpcIcd::Input& input,
                                bool zone_sent) {
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string words = starter_npc_words(npc);
    const auto* pid = action_teleports().pid(input.pid);
    const auto* teleport = action_teleports().for_pid(input.pid);
    if (!pid || !teleport) return false;
    spdlog::info("[Teleport] {} presses F on {}: ZoneID {}{}, {} {:#x}", who, words, input.zone,
                 zone_sent ? "" : " (none sent)", pid->name, pid->id);
    if (!npc_observed(cs, site.actor.ObjectId)) {
        spdlog::info("[Teleport] {} uses {}, and it is not open here; ignored", who, words);
        return true;
    }
    const double reach = npc.icd->reach_cm();
    const auto distance = distance_to_trader(cs, site.actor.ObjectId);
    if (!distance || *distance > reach) {
        spdlog::info("[Teleport] {} uses {} from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} tolerance)", *distance,
                                            reach, npc.icd->radius_cm, npc.icd->tolerance_cm)
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    if (pid->channel_s > 0)
        spdlog::info("[Teleport] {}'s {} channels {:.1f} s in retail; done at once here", words, pid->name,
                     pid->channel_s);
    run_action_teleport(cs, client_key, who, *teleport, "F on " + words);
    return true;
}


/// Pawn field 78 on a starting-area character's InteractableComponent
/// (handle_interact): the input that opens its dialogue, or the one that
/// moves the player (`use_starter_npc_teleporter`), from within its ICD's
/// reach, on a character open on this connection. True when the 78 named
/// one, whatever came of it.
bool GameServer::handle_starter_npc_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    const auto& catalog = starter_npc_catalog();
    StarterNpcSite plot_site;
    const StarterNpcSite* found_site = nullptr;
    const auto found = starter_npc_sites_.find(request.interactable.ObjectId);
    if (found != starter_npc_sites_.end() && request.interactable.ServerId == found->second.interactable.ServerId &&
        request.interactable.Randomizer == found->second.interactable.Randomizer) {
        found_site = &found->second;
    } else if (plot_actors_) {
        // A plot's NPC (PlotActors): the instance's catalog entry, the node of its plot.
        if (const auto plot = plot_actors_->npc_for_ic(request.interactable)) {
            if (const auto* entry = catalog.plot_npc(plot->spawn_record)) {
                plot_site = StarterNpcSite{entry->key, plot->actor, plot->interactable,
                                           static_cast<uint64_t>(plot->node)};
                found_site = &plot_site;
            }
        }
    }
    if (!found_site) return false;
    const auto& site = *found_site;
    const auto* npc = catalog.by_key(site.key);
    if (!npc) return false;
    const uint16_t zone = request.zone_id.value_or(0);
    // The input that moves the player (the TOP Elevator Attendant's): its
    // teleport, no dialogue (action_teleports.inl).
    if (const auto* teleporter = aoc::world::StarterNpcCatalog::teleport_input(*npc, action_teleports(), zone))
        return use_starter_npc_teleporter(cs, client_key, site, *npc, *teleporter, request.zone_id.has_value());
    const auto* input = catalog.dialogue_input(*npc);
    if (!input) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string words = starter_npc_words(*npc);
    spdlog::info("[Dialogue] {} presses F on {}: ZoneID {}{}", who, words, zone,
                 request.zone_id ? "" : " (none sent)");
    if (zone != input->zone) {
        spdlog::info("[Dialogue] {} asks {} for input {}, which is not its dialogue's ({}); ignored", who, words, zone,
                     input->zone);
        return true;
    }
    if (!npc_observed(cs, site.actor.ObjectId)) {
        spdlog::info("[Dialogue] {} talks to {}, and it is not open here; ignored", who, words);
        return true;
    }
    const double reach = npc->icd->reach_cm();
    const auto distance = distance_to_trader(cs, site.actor.ObjectId);
    if (!distance || *distance > reach) {
        spdlog::info("[Dialogue] {} talks to {} from {}; refused", who, words,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f} ({:.0f} radius + {:.0f} tolerance)", *distance,
                                            reach, npc->icd->radius_cm, npc->icd->tolerance_cm)
                              : std::string("where one of them stands, which is not known"));
        return true;
    }
    count_destiny_interact(client_key, npc->icd->id);
    // A quest's first: a talk objective whose source it is, a quest it
    // offers (story_quests.inl); else its greeting.
    if (open_story_dialogue(cs, client_key, who, site.actor, npc->spawn, npc->name, npc->dialogue_root, reach))
        return true;
    const std::string name = npc->name.empty() ? npc->record : npc->name;
    if (open_npc_dialogue(cs, client_key, who, site.actor, name, npc->dialogue_root, "", reach, site.node)) {
        if (cs.dialogue.active) cs.dialogue.active->spawn = npc->spawn;
        return true;
    }
    // Nothing to say now: a greeting retail left empty (Inquisitor
    // Culsberry's, Sly Zareem's, Tomumua Rivermint's), or one whose every
    // choice waits on a quest step (Quartermaster Lynne, Alchemist Bairne,
    // Ash, Helmlord Avenmoor between 1405's steps). Said, so F is not met
    // with silence (docs/starter-quests.md "Story quests").
    const bool shown = send_trade_callout(cs, client_key, starter_npc_silent_words(name));
    spdlog::info("[Dialogue] {} talks to {}: nothing to say now -- \"{}\"{}", who, name,
                 starter_npc_silent_words(name), shown ? "" : " (not shown)");
    return true;
}


/// What F on a character with nothing to say now shows.
std::string GameServer::starter_npc_silent_words(const std::string& name) {
    return name + " has nothing to say to you right now.";
}


// ---- GM commands (docs/chat-commands.md) ----

/// `!npcs [name]`: the starting-area characters nearest you, or those whose
/// name holds `name`, with where they stand and what F on them opens.
void GameServer::add_starter_npc_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                              const std::string&) {
    table.add({"!npcs", "[name]",
               "the starting-area characters nearest you, or those whose name holds <name>: where they stand, "
               "whether they talk",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto& catalog = starter_npc_catalog();
                   if (catalog.empty()) return in.reply("No starting-area characters are loaded");
                   std::string wanted;
                   for (const auto& word : in.arguments) wanted += (wanted.empty() ? "" : " ") + word;
                   std::transform(wanted.begin(), wanted.end(), wanted.begin(),
                                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                   std::vector<std::pair<double, const aoc::world::StarterNpc*>> rows;
                   for (const auto& npc : catalog.npcs()) {
                       if (npc.stands == "plot") continue;   // no position of its own
                       std::string name = npc.name;
                       std::transform(name.begin(), name.end(), name.begin(),
                                      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                       if (!wanted.empty() && name.find(wanted) == std::string::npos) continue;
                       double distance = 0;
                       if (cs.position_current)
                           distance = std::hypot((*cs.position_current)[0] - npc.x_cm,
                                                 (*cs.position_current)[1] - npc.y_cm);
                       rows.emplace_back(distance, &npc);
                   }
                   std::sort(rows.begin(), rows.end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
                   if (rows.empty()) return in.reply("No starting-area character is called that");
                   size_t shown = 0;
                   for (const auto& [distance, npc] : rows) {
                       if (++shown > 8) break;
                       const bool talks = std::any_of(starter_npc_sites_.begin(), starter_npc_sites_.end(),
                                                      [&](const auto& s) { return s.second.key == npc->key; });
                       const bool moves =
                           talks && aoc::world::StarterNpcCatalog::teleport_input(*npc, action_teleports());
                       in.reply(fmt::format("{} {:.0f} m: !goto {:.0f} {:.0f} {:.0f}{}", starter_npc_words(*npc),
                                            distance / 100.0, npc->x_cm, npc->y_cm, npc->z_cm + 100,
                                            moves ? " (F moves you)" : talks ? " (F talks)" : ""));
                   }
               }});
}
