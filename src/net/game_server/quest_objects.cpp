// Out-of-line GameServer members split from quest_objects.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/quest_object_interrupt.h"


/// Whether the object is a clue the character has used up: an Investigate commission of theirs, in the book that is loaded, has
/// the point naming its actor def reached and none still to come (world/commission_state.h `interact_spent`). Nothing is read from
/// the store: before `settle_commissions` has loaded the book (a few seconds after login) no clue is spent. That the user no longer
/// sees it is this server's choice, retail's IAD/PID never deletes it (docs/crafting.md choice 8b).
bool GameServer::quest_object_clue_used(const QuestObjectSite& site, const ClientState& cs) {
    const auto& o = quest_objects_.objects()[site.object];
    // Every clue names its own input PID. The tick asks this of every site for every connection, and the book's answer walks the
    // catalog for each commission held, so the rest of the objects stop here.
    if (o.input_pid == 0 || cs.commissions_of.empty()) return false;
    const auto book = commission_books_.find(cs.commissions_of);
    return book != commission_books_.end() && book->second.interact_spent(commission_catalog(), o.actor_def);
}


/// Whether the object is not there for the character: a population set stands it (`spawned_by`) and the set does not stand
/// for them, or it is a commission clue they have used (`quest_object_clue_used`) -- not opened, closed where it is open, no F on
/// it (world/quest_spawns.h `stands_for`). A server without the component stands none of the set's objects, as before the
/// component was made.
bool GameServer::quest_object_absent(const QuestObjectSite& site, const ClientState& cs) {
    const auto& o = quest_objects_.objects()[site.object];
    return (quest_spawns_ ? !quest_spawns_->stands_for(o, cs.char_id) : o.spawned_by != 0) || quest_object_clue_used(site, cs);
}


/// Whether a character among the objects (an injured traveller) is away, used and not yet back: the population pass does not
/// open it, so nobody gets its prompt and F is refused as not open. False for any other actor.
bool GameServer::quest_pawn_away(uint64_t actor) const {
    const auto found = quest_object_by_actor_.find(actor);
    return found != quest_object_by_actor_.end() && quest_object_sites_[found->second].pawn &&
           quest_object_sites_[found->second].used.back_at.has_value();
}


/// What using the object did, as the character meets it: its own record where its own set stands the site, else the site's.
/// A character among the objects (a pawn) has the site's alone, since the loader refuses a pawn with `spawned_by` and `own` is
/// written only for a spawned site (quest_spawn_object): `quest_pawn_away` reads that one.
GameServer::QuestObjectUsed& GameServer::quest_object_used(QuestObjectSite& site, const std::string& character) {
    const auto own = site.own.find(character);
    return own == site.own.end() ? site.used : own->second;
}

const GameServer::QuestObjectUsed& GameServer::quest_object_used(const QuestObjectSite& site, const std::string& character) const {
    const auto own = site.own.find(character);
    return own == site.own.end() ? site.used : own->second;
}


/// "Halbert's corpse (ICD_1402_HalbertsCorpse, Search) at Lionhold (-815599,
/// 650670, 9590)", for the log.
std::string GameServer::quest_object_words(const QuestObjectSite& site) {
    const auto& o = quest_objects_.objects()[site.object];
    const auto* icd = quest_objects_.icd(o.icd);
    const auto* def = quest_objects_.actor_def(o.actor_def);
    const auto* place = starter_npc_catalog().place(o.place);
    const std::string cls = o.class_path.substr(o.class_path.rfind('.') + 1);
    return fmt::format("{} {} ({}{}) at {} ({:.0f}, {:.0f}, {:.0f})", o.name.empty() ? o.record : o.name, cls,
                       icd ? icd->name : def ? def->name : std::string("?"),
                       icd && !icd->display_name.empty() ? ", \"" + icd->display_name + "\"" : std::string{},
                       place ? place->name : o.place, o.x_cm, o.y_cm, o.z_cm);
}


/// design/quest-objects.json, read once: by the population load (a
/// character among the objects is dressed there, `stamp_quest_pawn`) or by
/// `initialize_quest_objects`, whichever comes first.
const aoc::world::QuestObjectCatalog& GameServer::quest_object_catalog() {
    if (!quest_objects_loaded_) {
        quest_objects_loaded_ = true;
        quest_objects_ = aoc::world::QuestObjectCatalog::load(config_.design_directory / "quest-objects.json");
    }
    return quest_objects_;
}


/// A population row that stands one of the objects' characters (an injured
/// traveller of 1037): its name, its facing, its look, and an
/// InteractableComponent with its ICD's inputs -- Apply Healing Salve, the
/// kneel montage -- shown to everyone; what F on it does is the quest
/// objects' (`handle_quest_object_interact`). False for any other row.
bool GameServer::stamp_quest_pawn(aoc::world::NpcPlacement& placement) {
    if (placement.interactable || placement.id.rfind("population:questpawn:", 0) != 0) return false;
    const auto& catalog = quest_object_catalog();
    const auto* o = catalog.pawn_of_row(placement.id);
    const auto* icd = o ? catalog.icd(o->icd) : nullptr;
    if (!o || !icd || icd->inputs.empty()) return false;
    if (aoc::world::is_name(o->name)) placement.display_name = o->name;
    if (o->appearance) {
        placement.appearance_record = o->appearance;
        placement.appearance_gear.clear();
        placement.appearance_look.reset();
        if (const auto* gear = npc_outfits().find(o->appearance)) placement.appearance_gear = *gear;
        // The look that suits the race and gender of the row's class, one face of its body's pool when the record
        // randomizes its customization, by the place the pawn stands (NpcAppearanceCatalog::pick_look).
        const aoc::world::RaceGender wearer =
            placement.monster_definition ? placement.monster_definition->race_gender : aoc::world::RaceGender{};
        if (const auto* look = npc_outfits().pick_look(o->appearance, placement.archetype, wearer,
                                                       aoc::world::npc_spawn_key(placement)))
            placement.appearance_look = *look;
    }
    aoc::world::NpcPlacement::Interactable interaction;
    interaction.component_def = icd->id;
    interaction.channeling = true;
    std::vector<aoc::protocol::emit::InteractionMapEntry> entries;
    for (const auto& input : icd->inputs) {
        const auto zone = static_cast<size_t>(input.zone);
        interaction.inputs[zone] = input.pid;
        if (const auto animation = aoc::world::quest_object_animation(input.channel_animation))
            interaction.icons[zone] = aoc::protocol::emit::InteractionIcon{animation->first, animation->second, true};
        entries.push_back({input.zone, true});
    }
    if (vendor_ic_maps() == aoc::world::VendorIcMaps::Viewer) {
        interaction.visible = entries;
        interaction.gameplay = entries;
    } else {
        interaction.visible.emplace();
        interaction.gameplay.emplace();
    }
    placement.interactable = std::move(interaction);
    placement.interact_info.pop_instance = o->spawn;
    placement.interact_info.pop_asset = o->asset ? o->asset : placement.definition_guid;
    return true;
}


/// The InteractableComponent a 78 on the object names, and its status goes to.
aoc::protocol::emit::FIntrepidNetworkGUID GameServer::quest_object_ic(const QuestObjectSite& site) const {
    return site.pawn ? site.pawn_ic : aoc::net::QuestObjectEmitter::interactable(site.actor.actor);
}


bool GameServer::initialize_quest_objects() {
    if (quest_objects_initialized_) return true;
    if (!config_.native_mode || is_relay_mode()) return true;
    quest_objects_initialized_ = true;
    namespace emit = aoc::protocol::emit;
    try {
        const auto path = config_.design_directory / "quest-objects.json";
        quest_object_catalog();
        if (quest_objects_.empty()) {
            spdlog::warn("[QuestObject] No {}; no quest object stands", path.string());
            return true;
        }
        std::vector<QuestObjectSite> sites;
        std::map<uint64_t, size_t> by_interactable, by_actor;
        size_t serving = 0, talking = 0, giving = 0, idle = 0, pawns = 0, retail = 0, retail_class = 0;
        // The characters stand as population NPCs (`stamp_quest_pawn`): each
        // one's row, by its id.
        std::map<std::string, const PopulationActor*> rows;
        for (const auto& [actor, entry] : population_actors_)
            if (entry.placement.id.rfind("population:questpawn:", 0) == 0 && entry.placement.interactable)
                rows[entry.placement.id] = &entry;
        size_t unstood = 0;
        for (const auto& o : quest_objects_.objects()) {
            if (o.pawn) {
                const auto row = rows.find(o.row);
                if (row == rows.end()) {
                    ++unstood;
                    continue;
                }
                QuestObjectSite site;
                site.object = o.index;
                site.retail_class = quest_objects_.retail_class(o);
                site.pawn = true;
                site.actor.actor = row->second->guids.actor;
                site.pawn_ic = row->second->guids.interactable;
                site.actor.x_cm = o.x_cm;
                site.actor.y_cm = o.y_cm;
                site.actor.z_cm = quest_object_rest_z(o);
                if (const auto* icd = quest_objects_.icd(o.icd))
                    for (const auto& input : icd->inputs) site.inputs.push_back(input);
                for (const auto& input : site.inputs)
                    site.abilities.push_back(aoc::world::quest_object_abilities(quest_objects_, o, input, false));
                serving += !site.abilities.empty() && site.abilities.front().serves_quest;
                ++pawns;
                by_interactable[site.pawn_ic.ObjectId] = sites.size();
                by_actor[site.actor.actor.ObjectId] = sites.size();
                sites.push_back(std::move(site));
                continue;
            }
            const auto allocation = allocate_player_block(fmt::format("qobject:{}:{:#x}", o.index, o.spawn));
            if (!allocation.is_valid()) throw std::runtime_error(o.record + ": NetGUID allocation failed");
            QuestObjectSite site;
            site.object = o.index;
            site.retail_class = quest_objects_.retail_class(o);
            auto& a = site.actor;
            a.actor = aoc::net::NpcEmitter::mint(allocation, 0, false).actor;
            a.class_path = o.class_path;
            a.plain_actor = o.plain_actor;
            a.class_checksum = o.plain_actor ? quest_objects_.plain_actor_class_checksum() : quest_objects_.class_checksum();
            a.x_cm = o.x_cm;
            a.y_cm = o.y_cm;
            a.z_cm = quest_object_rest_z(o);
            a.pitch_deg = o.pitch_deg;
            a.yaw_deg = o.yaw_deg;
            a.roll_deg = o.roll_deg;
            a.base_guid = aoc::net::PickupEmitter::base_guid_for(o.spawn, o.index + 0x100000);
            a.actor_def = o.plain_actor ? 0 : o.actor_def;   // a plain Actor has no h23 to name it; the row keeps it for the use
            // Its inputs: its ICD's, each with its PID and the montage its
            // channel plays; an object with no ICD, its class default's one.
            a.ic.has_inputs = true;
            a.ic.input_states = true;
            if (const auto* icd = quest_objects_.icd(o.icd)) {
                a.ic.component_def = icd->id;
                for (const auto& input : icd->inputs) {
                    a.ic.inputs[static_cast<size_t>(input.zone)] = input.pid;
                    if (const auto animation = aoc::world::quest_object_animation(input.channel_animation))
                        a.ic.icons[static_cast<size_t>(input.zone)] =
                            emit::InteractionIcon{animation->first, animation->second, true};
                    site.inputs.push_back(input);
                }
                if (icd->ic_rep_layout_bits) {
                    a.ic_rep_layout = icd->ic_rep_layout;
                    a.ic_rep_layout_bits = icd->ic_rep_layout_bits;
                    ++retail;
                }
            } else if (const auto input = quest_objects_.input_of(o, 0)) {
                a.ic.inputs[0] = input->pid;
                site.inputs.push_back(*input);
            }
            // It opens a dialogue when its root greets someone, or when a story quest names it
            // (stamp_starter_npc's rule): Slivers of the Past's tower map is InvestigateTower's
            // DialogueSource, and its root's TOPNode is an Automatic node with no choice.
            site.dialogue = o.dialogue_root && dialogue_catalog().root(o.dialogue_root) &&
                            (dialogue_greets_someone(o.dialogue_root) ||
                             story_catalog().involves(o.spawn, story_settings().offer_unplayable));
            bool any = false;
            for (const auto& input : site.inputs) {
                site.abilities.push_back(aoc::world::quest_object_abilities(quest_objects_, o, input, site.dialogue));
                any = any || site.abilities.back().any();
            }
            const auto& first = site.abilities.empty() ? aoc::world::QuestObjectAbilities{} : site.abilities.front();
            retail_class += quest_objects_.retail_class(o);
            serving += first.serves_quest;
            talking += first.dialogue;
            giving += first.gives;
            idle += !any;
            // Built once here, so an object the emitter refuses stops the
            // server at start-up and not at the first player to walk by.
            aoc::net::QuestObjectEmitter::build_open(a, aoc::net::kPopulationFirstChannel,
                                                     aoc::net::NpcEmitter::kFirstChannelSequence, {});
            by_interactable[aoc::net::QuestObjectEmitter::interactable(a.actor).ObjectId] = sites.size();
            by_actor[a.actor.ObjectId] = sites.size();
            sites.push_back(std::move(site));
        }
        // Stood by a story quest's ActivateSpawns, or a use's SpawnPopulationSets, not at load.
        const auto held_back = static_cast<size_t>(std::count_if(sites.begin(), sites.end(), [this](const QuestObjectSite& s) {
            const auto& o = quest_objects_.objects()[s.object];
            return o.spawned_by != 0 && !o.from_load;
        }));
        quest_object_sites_ = std::move(sites);
        quest_object_by_interactable_ = std::move(by_interactable);
        quest_object_by_actor_ = std::move(by_actor);
        quest_spawns_.emplace(quest_objects_, quest_spawn_relay_);
        // A set a group of the world places stands from load, shared, until a use's DespawnPopulationSets takes it away (the Tower
        // of Carphin's sleeping 3rd-floor teleporter, docs/elevators.md "The world's teleporters").
        std::set<uint64_t> from_load;
        for (const auto& o : quest_objects_.objects())
            if (o.from_load && from_load.insert(o.spawned_by).second)
                spdlog::info("[QuestSpawn] from load: {}", quest_spawns_->activate(o.spawned_by));
        if (held_back)
            spdlog::info("[QuestObject] {} of them wait for a story quest's ActivateSpawns and {} creature(s) stand "
                         "only when one names their set (world/quest_spawns.h)", held_back,
                         quest_objects_.creatures().size());
        std::string retail_classes;
        for (const auto& name : quest_objects_.retail_classes())
            retail_classes += (retail_classes.empty() ? "" : ", ") + name;
        spdlog::info("[QuestObject] {} objects stand ({}): {} serve a story quest, {} open a dialogue, {} give items, "
                     "{} do nothing this server carries out and show no prompt; {} characters among them stand as "
                     "NPCs ({} with no population row: config/monsters/populations/quest-pawns.json); {} ICD(s) "
                     "opened with retail's own IC stream; {} of the actors of a class retail's opens show ({}), the "
                     "rest inferred (inferred_quest_objects)", quest_object_sites_.size(), path.string(),
                     serving, talking, giving, idle, pawns, unstood, retail, retail_class,
                     retail_classes.empty() ? std::string("none") : retail_classes);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[QuestObject] design/quest-objects.json rejected (startup aborted): {}", error.what());
        return false;
    }
}


/// The maps of one object for the viewer `character`: each input visible and usable while they pass its requirements, no
/// Collect objective it waits for is idle (`world/quest_object_gate.h`), it does something here, and it stands for them and is
/// not used by them.
aoc::net::QuestObjectMaps GameServer::quest_object_maps(const QuestObjectSite& site, const ClientState& cs,
                                            const std::array<uint32_t, 4>& viewer,
                                            const aoc::world::DialogueContext& context, bool busy) {
    aoc::net::QuestObjectMaps maps;
    maps.viewer = viewer;
    const auto& o = quest_objects_.objects()[site.object];
    const bool absent = quest_object_absent(site, cs);
    const auto& used = quest_object_used(site, cs.char_id);
    for (size_t n = 0; n < site.inputs.size(); ++n) {
        aoc::net::QuestObjectMaps::Entry e;
        e.zone = site.inputs[n].zone;
        e.visible = story_settings().quest_objects &&
                    aoc::world::quest_object_input_visible(quest_objects_, o, site.inputs[n], context) &&
                    site.abilities[n].any() && !used.back_at && !absent;
        e.usable = e.visible && !busy;
        maps.entries.push_back(e);
    }
    return maps;
}


/// Lets one object go on one connection: closed once any of its open went
/// out, its channel back to the pool.
void GameServer::let_go_of_quest_object(ClientState& cs, const std::string& client_key, size_t index, const char* why) {
    const auto view = cs.quest_object_views.find(index);
    if (view == cs.quest_object_views.end()) return;
    const auto actor = quest_object_sites_[index].actor.actor.ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    const bool sent_any = view->second.delivery.opened || view->second.delivery.next > 0;
    if (channel && sent_any && !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) {
        cs.population_channels.abandon(actor);
    } else if (channel) {
        release_channel(cs, actor);
    }
    spdlog::debug("[QuestObject] {} closes for {} ({})", quest_object_words(quest_object_sites_[index]), client_key,
                  why);
    cs.quest_object_views.erase(view);
}


/// The world objects' tick, for one connection: what it walked away from,
/// what is gone and what the switches no longer send close (an open that
/// paused partway too), what lies within the radius opens, and -- after a
/// quest step, or every five seconds -- the maps of what is open are asked
/// again.
void GameServer::tick_quest_objects(ClientState& cs, const std::string& client_key) {
    if (quest_object_sites_.empty() || !cs.position_current) return;
    const auto& at = *cs.position_current;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    const auto& settings = story_settings();
    std::vector<std::pair<size_t, const char*>> close;
    std::vector<size_t> open;
    // Only a site within the close radius or one this connection holds a view of can change anything below: one with no
    // view opens only within `world_object_radius_cm_`, which the close radius covers. In index order, as the walk over
    // every site was.
    quest_object_grid_.ensure(quest_object_sites_.data(), quest_object_sites_.size(), close_radius, [&](size_t i) {
        return std::pair{quest_object_sites_[i].actor.x_cm, quest_object_sites_[i].actor.y_cm};
    });
    std::vector<size_t> nearby;
    quest_object_grid_.for_each_near(at[0], at[1], close_radius, [&](size_t i) { nearby.push_back(i); });
    for (const auto& [i, view] : cs.quest_object_views) nearby.push_back(i);
    std::sort(nearby.begin(), nearby.end());
    nearby.erase(std::unique(nearby.begin(), nearby.end()), nearby.end());
    for (const auto i : nearby) {
        const auto& site = quest_object_sites_[i];
        if (site.pawn) continue;  // a population NPC: opened and closed as one
        const double distance = std::hypot(at[0] - site.actor.x_cm, at[1] - site.actor.y_cm);
        const auto view = cs.quest_object_views.find(i);
        // Whether it stands for this viewer, and what its use did to it for them (a character's own set: their record).
        const bool absent = quest_object_absent(site, cs);
        const auto& used = quest_object_used(site, cs.char_id);
        const bool gone = used.back_at && !used.close_at;
        const bool sent = aoc::world::quest_object_sent(settings.quest_objects, settings.inferred_quest_objects,
                                                        site.retail_class);
        if (view != cs.quest_object_views.end()) {
            // An open still going out stops too once the object is used or
            // out of range (let go sends the close for what went); one that
            // is open stays through its despawn delay, closed at its end
            // (`settle_quest_objects`).
            const bool opened = view->second.delivery.opened;
            if (!sent) close.emplace_back(i, "quest objects of its class are off (config/story-quests.json)");
            else if (absent) close.emplace_back(i, quest_object_clue_used(site, cs) ? "its commission clue is used (world/commission_state.h)" : "its population set is not active (world/quest_spawns.h)");
            else if (opened ? gone : used.back_at.has_value()) close.emplace_back(i, "used and gone");
            else if (distance > close_radius) close.emplace_back(i, "out of range");
            else if (!opened) open.push_back(i);
        } else if (aoc::world::quest_object_opens_for(sent, used.back_at.has_value(), absent, distance,
                                                      world_object_radius_cm_)) {
            open.push_back(i);  // an interrupted use's too: its view was let go (interrupt_quest_object_use)
        }
    }
    for (const auto& [index, why] : close) let_go_of_quest_object(cs, client_key, index, why);
    // Only the character's id is read, once per tick: not a copy of its whole snapshot (perf on the live server, 2026-11-02).
    const auto character_id = character_states_.id_of(client_key);
    const auto viewer = character_id ? aoc::protocol::emit::CharacterGuidCodec::parse(*character_id) : std::nullopt;
    if (!viewer) return;
    std::optional<aoc::world::DialogueContext> context;
    const auto ask = [&]() -> const aoc::world::DialogueContext& {
        if (!context) context = dialogue_context_for(cs, client_key);
        return *context;
    };
    int attempted = 0;
    for (const auto index : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        auto& site = quest_object_sites_[index];
        if (!cs.population_channels.may_open(site.actor.actor.ObjectId)) continue;
        const auto channel = acquire_channel(cs, site.actor.actor.ObjectId);
        if (!channel) break;
        auto& view = cs.quest_object_views[index];
        if (view.delivery.fragments.empty()) {
            const auto maps = quest_object_maps(site, cs, *viewer, ask(), cs.quest_object_use.has_value());
            const auto sequence = next_open_sequence(cs, channel, view.delivery.reopen);
            view.delivery.fragments = aoc::net::QuestObjectEmitter::build_open(site.actor, channel, sequence, maps);
            view.sent.clear();
            for (const auto& e : maps.entries) view.sent.push_back({e.visible, e.visible && e.usable});
            view.visible_key = view.gameplay_key = maps.array_key;
        }
        ++attempted;
        if (deliver_open(cs, client_key, channel, view.delivery)) {
            spdlog::debug("[QuestObject] {} opens for {} ch={} actor={:#x}{}", quest_object_words(site), client_key,
                          channel, site.actor.actor.ObjectId, view.delivery.reopen ? " (reopen)" : "");
        } else {
            spdlog::warn("[QuestObject] {} to {} paused after {} fragments; retry next tick", quest_object_words(site),
                         client_key, view.delivery.next);
        }
    }
    if (cs.quest_objects_dirty || quest_object_maps_due_) {
        cs.quest_objects_dirty = false;
        refresh_quest_object_maps(cs, client_key, *viewer, ask());
    }
}


/// The maps of every object open here asked again; a changed item goes as a
/// delta against the key the client holds (the pickups' greying,
/// world_pickups.inl).
void GameServer::refresh_quest_object_maps(ClientState& cs, const std::string& client_key, const std::array<uint32_t, 4>& viewer,
                               const aoc::world::DialogueContext& context) {
    namespace emit = aoc::protocol::emit;
    for (auto& [index, view] : cs.quest_object_views) {
        if (!view.delivery.opened) continue;
        const auto& site = quest_object_sites_[index];
        const auto maps = quest_object_maps(site, cs, viewer, context, cs.quest_object_use.has_value());
        const auto channel = channel_for(cs, site.actor.actor.ObjectId, 0);
        if (!channel) continue;
        for (size_t n = 0; n < maps.entries.size() && n < view.sent.size(); ++n) {
            const bool visible = maps.entries[n].visible, usable = maps.entries[n].visible && maps.entries[n].usable;
            if (visible != view.sent[n].first) {
                const auto body = emit::NpcInteractableCodec::map_delta(
                    emit::GuidBoolMapCodec::kInteractVisibleStateMap, view.visible_key,
                    aoc::net::QuestObjectEmitter::map_item(maps, n, false));
                if (send_reliable_blocks(cs, cs.addr, client_key, channel,
                                         aoc::net::QuestObjectEmitter::ic_block(site.actor, body, false))) {
                    view.visible_key += 1;
                    view.sent[n].first = visible;
                }
            }
            if (usable != view.sent[n].second) {
                const auto body = emit::NpcInteractableCodec::map_delta(
                    emit::GuidBoolMapCodec::kInteractGameplayStateMap, view.gameplay_key,
                    aoc::net::QuestObjectEmitter::map_item(maps, n, true));
                if (send_reliable_blocks(cs, cs.addr, client_key, channel,
                                         aoc::net::QuestObjectEmitter::ic_block(site.actor, body, false))) {
                    view.gameplay_key += 1;
                    view.sent[n].second = usable;
                }
            }
        }
    }
}


/// The world's side, once a tick: a used object that despawns closes for
/// every connection it concerns once its delay is up, and stands again at its time. What a character's own set stands
/// is that character's record and closes on that character's connections alone.
void GameServer::settle_quest_objects() {
    if (quest_object_sites_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    // Every five seconds one tick asks every connection's maps again (the
    // connections' ticks follow this in the same pass): a book read late, a
    // held item that a requirement asks, change what shows without a step.
    quest_object_maps_due_ = now >= quest_object_maps_next_;
    if (quest_object_maps_due_) quest_object_maps_next_ = now + std::chrono::seconds(5);
    // One record of use settled: for `character`'s connections, or -- the site's own, an empty character -- for all of them.
    const auto settle = [&](QuestObjectSite& site, size_t i, QuestObjectUsed& used, const std::string& character) {
        if (used.close_at && now >= *used.close_at) {
            // A dialogue its use opened (a lost parcel's "Take the parcel",
            // Safe, Fast, Sure) holds it until the dialogue closes -- for a
            // minute at most: closed under it, the dialogue would close too
            // ("the object is out of sight") and its choice be refused.
            const auto actor = site.actor.actor.ObjectId;
            const bool held = now < *used.close_at + aoc::world::kQuestObjectCloseHoldBound &&
                std::any_of(clients_.begin(), clients_.end(), [actor, &character](const auto& c) {
                    return (character.empty() || c.second.char_id == character) && c.second.dialogue.active &&
                           c.second.dialogue.active->npc == actor;
                });
            // A traveller whose open is still going out on a connection waits too: let go half open sends no close
            // and leaves the client's channel bound (`quest_pawn_close_waits`); the pass finishes the open first.
            const bool half_open = site.pawn && std::any_of(clients_.begin(), clients_.end(), [actor, &character](const auto& c) {
                if (!(character.empty() || c.second.char_id == character)) return false;
                const auto view = c.second.population_views.find(actor);
                return view != c.second.population_views.end() && !view->second.opened;
            });
            if (!held && !aoc::world::quest_pawn_close_waits(half_open, now, *used.close_at)) {
                used.close_at.reset();
                for (auto& [client_key, c] : clients_) {
                    if (!(character.empty() || c.char_id == character)) continue;
                    // A character among the objects is a population NPC: let go of as one, and the open pass
                    // leaves it shut until it is back (`quest_pawn_away`).
                    if (site.pawn) let_go_of_population_view(c, client_key, site.actor.actor.ObjectId);
                    else let_go_of_quest_object(c, client_key, i, "used");
                }
            }
        }
        if (used.back_at && !used.close_at && now >= *used.back_at) {
            used.back_at.reset();
            spdlog::info("[QuestObject] {} stands again{} (used by {})", quest_object_words(site),
                         character.empty() ? std::string() : " for " + character, used.used_by);
            used.used_by.clear();
        }
    };
    for (size_t i = 0; i < quest_object_sites_.size(); ++i) {
        auto& site = quest_object_sites_[i];
        for (auto& [character, used] : site.own) settle(site, i, used, character);
        settle(site, i, site.used, std::string());
    }
}


/// How far the player stands from an object at (x, y, z), centimetres:
/// across the ground, and what the height between them has past 4 m (an
/// object's CacheDB z sits where retail's editor put it, a pawn's capsule a
/// metre over the ground). Nothing while the player's position is not known.
std::optional<double> GameServer::object_distance(const ClientState& cs, double x, double y, double z) {
    if (!cs.position_current) return std::nullopt;
    const auto& at = *cs.position_current;
    const double flat = std::hypot(at[0] - x, at[1] - y);
    const double up = std::max(0.0, std::abs(at[2] - z) - 400.0);
    return std::hypot(flat, up);
}


/// How far the player stands from a quest object (`object_distance` to its actor's place).
std::optional<double> GameServer::quest_object_distance(const ClientState& cs, const QuestObjectSite& site) {
    return object_distance(cs, site.actor.x_cm, site.actor.y_cm, site.actor.z_cm);
}


/// The distance to a quest object a dialogue was opened on; nothing when
/// `actor` is none, and -1 when it is one but not open here.
std::optional<double> GameServer::quest_object_dialogue_distance(const ClientState& cs, uint64_t actor) {
    const auto found = quest_object_by_actor_.find(actor);
    if (found == quest_object_by_actor_.end()) return std::nullopt;
    if (quest_object_sites_[found->second].pawn) return std::nullopt;  // a population NPC's own reach
    const auto view = cs.quest_object_views.find(found->second);
    if (view == cs.quest_object_views.end() || !view->second.delivery.opened) return -1.0;
    return quest_object_distance(cs, quest_object_sites_[found->second]).value_or(-1.0);
}


/// The distance to the object an NPC-style dialogue was opened on (dialogue.inl's `handle_dialogue_response` and
/// `settle_dialogue`): a quest object's, or a freehold's well's, which FreeholdBuildings opens and the quest objects do not hold
/// (`well_anchor`: the well's place, and whether this connection has it). Nothing when `actor` is neither, and -1 when it is one
/// but not open here (or the player's position is not known).
std::optional<double> GameServer::object_dialogue_distance(const ClientState& cs, uint64_t actor) {
    if (const auto object = quest_object_dialogue_distance(cs, actor)) return object;
    const auto well = freehold_buildings_.well_anchor(cs, actor);
    if (!well) return std::nullopt;
    if (!well->open) return -1.0;
    return object_distance(cs, well->x, well->y, well->well_z).value_or(-1.0);
}


/// The distance to a freehold's piece of furniture of `kind`: its storage chest, which a warehouse window was opened at
/// (settle_warehouse), or its bed, which F was pressed on (handle_interact). `object_distance` to the furniture's place, as the
/// well's dialogue is measured. Nothing when `actor` is no furniture of that kind -- a bed asked for as a chest is none, nor a well
/// -- and -1 when it is one but not open on this connection (or the player's position is not known): below every reach, so a
/// caller that holds a reach refuses it.
std::optional<double> GameServer::freehold_furniture_distance(const ClientState& cs, uint64_t actor,
                                                  aoc::freeholds::FreeholdBuildings::Kind kind) {
    const auto furniture = freehold_buildings_.furniture_anchor(cs, actor);
    if (!furniture || furniture->kind != kind) return std::nullopt;
    if (!furniture->open) return -1.0;
    return object_distance(cs, furniture->x, furniture->y, furniture->z).value_or(-1.0);
}


/// The user's pawn: ChannelingData on its InteractInfo, the object's actor
/// as the target (the crate pick-up's, crate_drop.inl) -- a clue's too, with no clock or duration: the client draws the F ring
/// itself from the PID it presses, and this only picks its montage (docs/crafting.md, "The user's choices", 8).
bool GameServer::send_quest_object_channeling(ClientState& cs, const std::string& client_key, const QuestObjectSite& site,
                                  uint8_t status) {
    namespace emit = aoc::protocol::emit;
    const auto body = emit::CargoActorCodec::channeling(site.actor.actor, status);
    emit::BunchWriter block;
    emit::append_component_block(block, body, interact_info_guid(client_key), true);
    return send_pawn_blocks(cs, cs.addr, client_key, block);
}


/// One update on an object's IC to this connection.
bool GameServer::send_quest_object_ic(ClientState& cs, const std::string& client_key, const QuestObjectSite& site,
                          const aoc::protocol::emit::InteractableState& state, bool reliable) {
    const auto channel = channel_for(cs, site.actor.actor.ObjectId, 0);
    if (!channel) return false;
    const auto body = aoc::protocol::emit::NpcInteractableCodec::write(state);
    aoc::protocol::emit::BunchWriter block;
    if (site.pawn)  // a population NPC's IC: a dynamic subobject, as a vendor's update is
        aoc::protocol::emit::append_dynamic_component_block(
            block, body, site.pawn_ic,
            aoc::protocol::emit::FIntrepidNetworkGUID{aoc::protocol::emit::InteractableComponentClass::kClassGuid, 0,
                                                      0},
            state.rep_layout);
    else
        block = aoc::net::QuestObjectEmitter::ic_block(site.actor, body, state.rep_layout);
    return reliable ? send_reliable_blocks(cs, cs.addr, client_key, channel, block)
                    : send_unreliable_block(cs, cs.addr, client_key, channel, block);
}


/// The IC's h3 for input `zone`: the status word, and who.
aoc::protocol::emit::InteractableState GameServer::quest_object_status(uint32_t status, int32_t zone,
                                                           std::optional<bool> interacted,
                                                           std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> by) {
    aoc::protocol::emit::InteractableState state;
    state.effect_count = aoc::protocol::emit::NpcInteractableCodec::kInputCount;
    auto& effect = state.effect_statuses[static_cast<uint32_t>(zone)];
    effect.status = status;
    effect.was_interacted_with = interacted;
    effect.interacting_player = by;
    return state;
}


/// Says no: the callout, and the log line with why.
void GameServer::refuse_quest_object(ClientState& cs, const std::string& client_key, const std::string& who,
                         const QuestObjectSite& site, const std::string& callout, const std::string& why) {
    const bool shown = !callout.empty() && send_trade_callout(cs, client_key, callout);
    spdlog::info("[QuestObject] {} is refused {}: {}{}", who, quest_object_words(site), why,
                 callout.empty() ? "" : fmt::format(" -- \"{}\"{}", callout, shown ? "" : " (not shown)"));
}


/// Where a quest object stands: its row's z, lowered onto the floor under it -- the landscape or a structure's
/// floor over it, whichever a line dropped from the row meets first (`aoc::world::object_rest_height_cm`) -- when
/// the row snaps (PopulationSnapping, as a creature's placement is: `population_rest_height_cm`, no standing height)
/// and sits within the landscape band over that floor. Hungry For More's rations stood 109-133 cm over Samia's Hope
/// (#97: the client's spawner puts a SnapToGround instance on the ground, the row keeps the authored height); a
/// corrupted root lowered onto the landscape under Warhelm's paving lay under it (#164). A row further up (a town's
/// floor over the landscape) or below its floor keeps its z, and so does a level actor's
/// (`QuestObjectPlacement::level_actor`: the level's own placement, `quest_object_rest_height_cm`).
double GameServer::quest_object_rest_z(const aoc::world::QuestObjectPlacement& o) {
    const bool lowers = catalogs_.population_snapping(config_.design_directory).snaps_to_ground(o.spawn);
    const auto z = aoc::world::quest_object_rest_height_cm(o, world_ground(), lowers);
    if (z != o.z_cm)
        spdlog::debug("[QuestObject] {} lowered {:.0f} cm onto the ground at ({:.0f}, {:.0f})", o.record, o.z_cm - z,
                      o.x_cm, o.y_cm);
    return z;
}


/// The first item a use of the object's input takes (its RemoveItem
/// responses) that the player holds none of; nothing when they hold each,
/// when it takes none, or when their bags cannot be read.

std::optional<uint64_t> GameServer::quest_object_missing_item(const aoc::world::CharacterSnapshot& state,
                                                  const aoc::world::QuestObjectPlacement& o,
                                                  const aoc::world::QuestObjectInput& input) {
    const auto takes = aoc::world::quest_object_takes(quest_objects_, o, input);
    if (takes.empty()) return std::nullopt;
    std::set<uint64_t> held;
    try {
        const auto inventory = inventory_repository().load(state.identity.id);
        if (!inventory) return std::nullopt;
        inventory->for_each_carried([&](const aoc::items::ItemInstance& it) {
            if (it.quantity) held.insert(it.variant.item_id);
        });
        // A crate is held on the back (take_story_items takes it from there).
        if (const auto back = inventory->equipment.find(aoc::items::EquipSlot::CargoHold);
            back != inventory->equipment.end())
            held.insert(back->second.variant.item_id);
    } catch (const std::exception& ex) {
        spdlog::warn("[QuestObject] {}'s bags could not be read: {}", state.identity.name, ex.what());
        return std::nullopt;
    }
    for (const auto item : takes)
        if (!held.count(item)) return item;
    return std::nullopt;
}


/// What the use's steps in the book will hand out -- an Interact objective's
/// GrantItem: the crate a quest's pick-up puts on the back (1035, 1100, 1101,
/// 1102, 1103) -- tried on a copy of the book, in the order
/// finish_quest_object_use takes them: the responses' objective actions, the
/// PID's completed and revealed objectives, the Interact objectives.
std::vector<aoc::world::StoryGrantRequest> GameServer::quest_object_grants_ahead(
    ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::world::QuestObjectPlacement& o, const aoc::world::QuestObjectPid* pid,
    const std::vector<const aoc::world::QuestObjectResponse*>& responses) {
    std::vector<aoc::world::StoryGrantRequest> ahead;
    if (story_catalog().empty()) return ahead;
    const auto* current = story_book(cs, state);
    if (!current) return ahead;
    auto trial = *current;
    auto trial_player = dialogue_context_for(cs, client_key);
    const auto run = story_run(cs, state, &trial_player);
    const auto take = [&](const aoc::world::StoryEffects& fx) {
        ahead.insert(ahead.end(), fx.grants.begin(), fx.grants.end());
    };
    for (const auto* r : responses)
        if (r->type == "AdvanceObjective" || r->type == "SetObjectiveState")
            for (const auto& [type, objective] : aoc::world::quest_object_objective_actions(*r))
                take(trial.objective_action(run, type, objective));
    if (pid) {
        for (const auto objective : pid->complete_objectives)
            take(trial.objective_action(run, "CompleteDialogueObjective", objective));
        for (const auto objective : pid->reveal_objectives)
            take(trial.objective_action(run, "RevealObjective", objective));
    }
    take(trial.interacted(run, o.icd, o.actor_def, o.spawn));
    return ahead;
}


/// Whether reward table `table`, or a sub-table of it, lists an item carried
/// on the back (item_goes_on_back): a quest crate's GrantItem.
bool GameServer::story_table_lists_crate(uint64_t table, int depth) {
    const auto* t = table && depth < 8 ? story_catalog().reward_tables().find(table) : nullptr;
    if (!t) return false;
    for (const auto& container : t->containers)
        for (const auto& entry : container.rewards)
            for (const auto& item : entry.items)
                if (item_goes_on_back(item.item_id)) return true;
    for (const auto sub : t->subtables)
        if (story_table_lists_crate(sub, depth + 1)) return true;
    return false;
}


/// Why a use is refused at the prompt for the crate it hands out: a crate on
/// the back already, and the use -- its own gift, or the grants of the book's
/// steps it takes (a quest crate's pick-up) -- would hand out another. As the
/// cargo actor's own pick-up is refused at the prompt (crate_drop.inl), not
/// after the channel and its montage; finish_quest_object_use refuses it again,
/// whole, should the back be taken during the channel. Nothing when the back is
/// free, the use gives no crate or the bags cannot be read.
std::optional<std::string> GameServer::quest_object_crate_refusal(ClientState& cs, const std::string& client_key,
                                                      const aoc::world::CharacterSnapshot& state,
                                                      const aoc::world::QuestObjectPlacement& o,
                                                      const aoc::world::QuestObjectInput& input) {
    try {
        const auto inventory = inventory_repository().load(state.identity.id);
        if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold)) return std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }
    bool crate = false;
    const auto gives = aoc::world::quest_object_gift(quest_objects_, o, input);
    for (const auto& g : gives.items) crate = crate || item_goes_on_back(g.item);
    for (const auto table : gives.tables) crate = crate || story_table_lists_crate(table);
    if (!crate)
        for (const auto& grant : quest_object_grants_ahead(cs, client_key, state, o, quest_objects_.pid(input.pid),
                                                           quest_objects_.responses_of(o, input)))
            crate = crate || story_table_lists_crate(grant.table);
    if (!crate) return std::nullopt;
    return std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::BackFull));
}


/// Pawn field 78 on a quest object's InteractableComponent (handle_interact).
/// True when the 78 named one, whatever came of it.
bool GameServer::handle_quest_object_interact(ClientState& cs, const std::string& client_key,
                                  const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    const auto found = quest_object_by_interactable_.find(request.interactable.ObjectId);
    if (found == quest_object_by_interactable_.end()) return false;
    const auto index = found->second;
    auto& site = quest_object_sites_[index];
    const auto ic = quest_object_ic(site);
    if (request.interactable.ServerId != ic.ServerId || request.interactable.Randomizer != ic.Randomizer) return false;
    const auto& o = quest_objects_.objects()[site.object];
    const auto state = character_states_.snapshot(client_key);
    if (!state) return true;
    const std::string& who = state->identity.name;
    const int32_t zone = request.zone_id.value_or(0);
    spdlog::info("[QuestObject] {} presses F on {} (ZoneID {})", who, quest_object_words(site),
                 request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    size_t n = site.inputs.size();
    for (size_t i = 0; i < site.inputs.size(); ++i)
        if (site.inputs[i].zone == zone) n = i;
    if (n == site.inputs.size()) {
        spdlog::info("[QuestObject] {} asks for input {}, which {} does not have; ignored", who, zone,
                     quest_object_words(site));
        return true;
    }
    const auto& input = site.inputs[n];
    if (!story_settings().quest_objects) {
        refuse_quest_object(cs, client_key, who, site, "", "quest objects are off (config/story-quests.json)");
        return true;
    }
    const auto view = cs.quest_object_views.find(index);
    const bool open_here = site.pawn ? npc_observed(cs, site.actor.actor.ObjectId)
                                     : view != cs.quest_object_views.end() && view->second.delivery.opened;
    const auto distance = quest_object_distance(cs, site);
    const auto context = dialogue_context_for(cs, client_key);
    const auto passes = aoc::world::quest_object_input_passes(input, context);
    const bool absent = quest_object_absent(site, cs);
    const auto& used = quest_object_used(site, cs.char_id);
    const bool gone = used.back_at.has_value() || absent;
    const auto refusal = aoc::world::decide_quest_object_use(
        open_here, gone, state->dead, distance, quest_objects_.reach_cm(o), passes,
        cs.quest_object_use.has_value(), site.abilities[n].any());
    using R = aoc::world::QuestObjectRefusal;
    if (refusal != R::None) {
        const std::string why = std::string(aoc::world::quest_object_refusal_name(refusal)) +
            (refusal == R::TooFar ? fmt::format(" ({}, past {:.0f} cm)",
                                                distance ? fmt::format("{:.0f} cm", *distance) : std::string("?"),
                                                quest_objects_.reach_cm(o))
             : refusal == R::Requirement && input.requirement ? " (" + input.requirement->description + ")"
             : refusal == R::Gone ? (site.pawn ? " (tended by " + used.used_by + ", leaving)"
                                    : absent ? std::string(quest_object_clue_used(site, cs) ? " (its commission clue is used)"
                                                                                           : " (its population set is not active)")
                                             : " (used by " + used.used_by + ")")
             : std::string{});
        // "Someone has already tended to them." is our text, not retail's: a tended traveller's record is shared, so it must be
        // true for a player who never touched it, during the close delay or the dialogue hold.
        const std::string callout = refusal == R::TooFar ? "You are too far away."
                                  : refusal == R::Gone && site.pawn ? "Someone has already tended to them."
                                  : refusal == R::Dead ? "You cannot do that while dead."
                                  : refusal == R::Busy ? "You are busy."
                                  : refusal == R::Requirement ? (input.fail_message.empty()
                                                                     ? std::string("You cannot do that now.")
                                                                     : input.fail_message)
                                                              : std::string{};
        refuse_quest_object(cs, client_key, who, site, callout, why);
        return true;
    }
    // An object that hands a Collect objective's item out itself (The Conclave's trunk gave the journal at any press) is used
    // only while the objective it serves is active; our reading of the quest, no retail predicate is exported
    // (world/quest_object_gate.h). Refused like a requirement, before any channel.
    if (const auto idle = aoc::world::quest_object_idle_objective(quest_objects_, o, input, context)) {
        refuse_quest_object(cs, client_key, who, site, "You cannot do that now.",
                            fmt::format("{} of {} is not active", idle->objective_name, idle->quest_name));
        return true;
    }
    // A use that takes an item (a RemoveItem response: the travellers'
    // salve, the treasure map at the shovel, the drain key) is refused to a
    // player holding none, before any channel: a 5 s kneel that takes
    // nothing and counts nothing would only lock them out of the traveller.
    if (const auto missing = quest_object_missing_item(*state, o, input)) {
        refuse_quest_object(cs, client_key, who, site, "You need " + item_display_name(*missing) + ".",
                            "it takes " + item_display_name(*missing) + ", which they do not hold");
        return true;
    }
    // A pick-up that hands out a crate (a quest crate's) with one on the back
    // already: refused here, before the channel, as the cargo actor's own is.
    if (const auto crate = quest_object_crate_refusal(cs, client_key, *state, o, input)) {
        refuse_quest_object(cs, client_key, who, site, *crate,
                            "it hands out a crate and one is on their back already");
        return true;
    }
    const auto* pid = quest_objects_.pid(input.pid);
    // Its PID's channel; a clue's PID is the row's own, 2 s (the ring the client draws from it and this credit run off one number).
    const double channel_s = pid ? pid->channel_s : 0.0;
    if (pid)
        for (const auto& r : pid->start_responses)
            spdlog::info("[QuestObject] {} starts using {}: its channel-start response {} ({}) is not carried out here",
                         who, quest_object_words(site), r.name, r.type);
    const auto now = std::chrono::steady_clock::now();
    cs.quest_object_use = ClientState::QuestObjectUse{
        index, zone, now, now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(channel_s * 1000.0))), 0};
    if (channel_s <= 0) {
        finish_quest_object_use(cs, client_key);
        return true;
    }
    // The channel (the crate pick-up's order): the pawn's ChannelingData,
    // then the IC's first status with the user channelling.
    send_quest_object_channeling(cs, client_key, site, emit::CargoActorCodec::kChannelStarted);
    if (const auto user = emit::CharacterGuidCodec::parse(state->identity.id)) {
        auto start = quest_object_status(
            emit::CargoActorCodec::status_word(++site.ic_updates, emit::CargoActorCodec::kChanneling), zone, true,
            std::nullopt);
        start.channeling = std::vector<std::array<uint32_t, 4>>{*user};
        send_quest_object_ic(cs, client_key, site, start, true);
    }
    spdlog::info("[QuestObject] {} starts using {} ({}, {:.0f} cm away): done in {} s", who, quest_object_words(site),
                 input.pid_name, distance.value_or(0), channel_s);
    return true;
}


/// Lets a use under way go, nothing credited: the pawn's ChannelingData finished as a fail, the object let go on this connection,
/// the player told "Interrupted." and the log why. Every way a use ends without its credit comes here (tick_quest_object_use,
/// client_cancels_quest_object_use) -- a channel the PID chose too (a crate pick-up, a story quest's kneel) when its user dies,
/// walks out of reach or loses the object.
void GameServer::interrupt_quest_object_use(ClientState& cs, const std::string& client_key, const std::string& why) {
    namespace emit = aoc::protocol::emit;
    if (!cs.quest_object_use) return;
    const auto use = *cs.quest_object_use;
    cs.quest_object_use.reset();
    if (use.site >= quest_object_sites_.size()) return;
    auto& site = quest_object_sites_[use.site];
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    // FINISH_FAIL (EChannelingStatus, client type layout), as GatherableActors::abandon ends a harvest: status 1 is
    // FINISH_SUCCESS, which only the credit sends.
    send_quest_object_channeling(cs, client_key, site, emit::InteractableChannelCodec::kChannelingFinishFail);
    if (site.pawn) {
        // A population NPC's IC is opened and closed with the NPC (tick_quest_objects skips it): no view to let go, so its status
        // goes back to done, as it always did.
        send_quest_object_ic(cs, client_key, site,
                             quest_object_status(emit::CargoActorCodec::status_word(++site.ic_updates,
                                                                                    emit::CargoActorCodec::kDone),
                                                 use.zone, false, std::nullopt),
                             true);
    } else {
        // The start woke the IC with the user channelling (h3 status 1, h9 the user) and nothing on the wire clears that: the done
        // status that used to follow is the lock (4), so the client kept the object as taken and never sent its F again (live
        // 2026-10-30: Prismarium's clue 3, Giant Cave's stone, both cancelled). The view is let go instead, as
        // GatherableActors::abandon lets a node go, and the tick opens it again in its idle shape if it still stands for this user
        // in reach (quest_object_opens_for): a cancelled use credited nothing, so it does. Only this connection's view goes. The
        // reopen waits for the close's acknowledgment (PopulationChannelPool::may_open), so it is never in the same tick; a
        // view whose open was only partly out is closed with the rest (let_go_of_quest_object).
        let_go_of_quest_object(cs, client_key, use.site, "its use was interrupted");
    }
    refuse_quest_object(cs, client_key, who, site, "Interrupted.", why);
}


/// The client's ServerInterruptChannel (pawn 80) while a use is under way: lets a channel the ROW chose go -- the clues' 2 s,
/// our deviation (world/quest_object_interrupt.h) -- and nothing else. True when it did.
bool GameServer::client_cancels_quest_object_use(ClientState& cs, const std::string& client_key) {
    if (!cs.quest_object_use || cs.quest_object_use->site >= quest_object_sites_.size()) return false;
    const auto& o = quest_objects_.objects()[quest_object_sites_[cs.quest_object_use->site].object];
    if (!aoc::world::quest_object_use_yields_to_client(o)) return false;
    interrupt_quest_object_use(cs, client_key, "the client stopped the channel (ServerInterruptChannel)");
    return true;
}


/// A use under way, from the combat loop: its IC ticks as they fall due,
/// and its effects once the channel is done. A user who dies or walks off
/// lets go, and so does one who steps away from a channel the row chose
/// (world::quest_object_use_moved, checked before the credit).
void GameServer::tick_quest_object_use(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.quest_object_use) return;
    auto& use = *cs.quest_object_use;
    if (use.site >= quest_object_sites_.size()) {
        cs.quest_object_use.reset();
        return;
    }
    auto& site = quest_object_sites_[use.site];
    const auto state = character_states_.snapshot(client_key);
    const auto distance = quest_object_distance(cs, site);
    const auto& o = quest_objects_.objects()[site.object];
    const bool absent = quest_object_absent(site, cs);
    const auto& used = quest_object_used(site, cs.char_id);
    // Switched off under the use: every quest object, or -- not a character
    // -- its class's inferred open, which the world tick closes as well.
    const auto& settings = story_settings();
    const bool off = !settings.quest_objects ||
        (!site.pawn && !aoc::world::quest_object_sent(settings.quest_objects, settings.inferred_quest_objects,
                                                      site.retail_class));
    const bool moved = aoc::world::quest_object_use_moved(o, use.started, cs.last_moved_at);
    if (!state || state->dead || !distance || *distance > 2 * quest_objects_.reach_cm(o) || used.back_at || absent ||
        off || moved) {
        interrupt_quest_object_use(
            cs, client_key,
            !state || state->dead ? std::string("the user died")
            : off ? std::string("quest objects were turned off (config/story-quests.json)")
            : absent ? std::string(quest_object_clue_used(site, cs) ? "its commission clue was used under the use"
                                                                    : "its population set was deactivated under the use")
            : used.back_at ? "someone else used it first (" + used.used_by + ")"
            : moved ? std::string("the user moved (a step more than 300 ms after it began, as a harvest ends)")
                    : fmt::format("the user walked off ({})",
                                  distance ? fmt::format("{:.0f} cm", *distance) : std::string("nowhere known")));
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto due = aoc::world::pickup_ticks_due(now - use.started, use.due - use.started);
    while (use.ticks < due) {
        ++use.ticks;
        send_quest_object_ic(cs, client_key, site,
                             quest_object_status(emit::CargoActorCodec::status_word(++site.ic_updates,
                                                                                    emit::CargoActorCodec::kChanneling),
                                                 use.zone, std::nullopt, std::nullopt),
                             false);
    }
    if (now >= use.due) finish_quest_object_use(cs, client_key);
}


/// Every connection's use under way (the combat loop).
void GameServer::tick_quest_object_uses() {
    if (quest_object_sites_.empty()) return;
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.quest_object_use) continue;
        tick_quest_object_use(cs, client_key);
    }
}


/// The use is done: what the object does, for the user, in the design
/// data's order -- its PID's items and reward table, its responses and its
/// actor def's, the objectives it completes or reveals, the Interact
/// objectives it counts for -- then ClientOnDoInteract, the IC's done
/// status, its dialogue, and the object gone for everyone when it despawns.
void GameServer::finish_quest_object_use(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.quest_object_use) return;
    const auto use = *cs.quest_object_use;
    cs.quest_object_use.reset();
    auto& site = quest_object_sites_[use.site];
    const auto& o = quest_objects_.objects()[site.object];
    const auto input = quest_objects_.input_of(o, use.zone);
    const auto state = character_states_.snapshot(client_key);
    if (!state || !input) return;
    const std::string& who = state->identity.name;
    const bool channelled = use.due > use.started;
    if (channelled) send_quest_object_channeling(cs, client_key, site, emit::CargoActorCodec::kChannelFinished);
    std::vector<std::string> did;
    const auto* pid = quest_objects_.pid(input->pid);
    // What it gives: its PID's items, its reward table and its GiveItem
    // responses' tables, rolled now (the quests' reward rules).
    aoc::world::StoryReward gift;
    const auto gives = aoc::world::quest_object_gift(quest_objects_, o, *input);
    for (const auto& g : gives.items) gift.items.push_back({g.item, g.quantity, 1});
    const auto& tables = gives.tables;
    const auto responses = quest_objects_.responses_of(o, *input);
    if (!tables.empty()) {
        ensure_stat_design();
        const auto rolled = aoc::world::story_roll(story_catalog().reward_tables(), &design_catalogs().definitions,
                                                   stat_design_.get(), tables, 1,
                                                   static_cast<int32_t>(state->identity.level), story_dice_,
                                                   story_catalog().glint_tiers());
        for (const auto& note : rolled.notes) spdlog::info("[QuestObject] {}: {}", quest_object_words(site), note);
        for (const auto& item : rolled.reward.items) gift.items.push_back(item);
        for (const auto& x : rolled.reward.experience) gift.experience.push_back(x);
    }
    // What the use's steps in the book will hand out -- an Interact objective's
    // GrantItem: the crate a quest's pick-up puts on the back (1035, 1100,
    // 1101, 1102, 1103) -- tried first on a copy of the book, in the order the
    // use takes them below, so that it is given with the object's own gift in
    // one stored step (start_story_quest's way). Refused -- no room, or a crate
    // on the back already -- nothing of the use is done: the objective does
    // not move and the object stays.
    std::vector<aoc::world::StoryGrantRequest> ahead;
    if (story_settings().refuse_unplaced_rewards)
        ahead = quest_object_grants_ahead(cs, client_key, *state, o, pid, responses);
    std::vector<StoryGrantKey> given_ahead;
    if (!gift.items.empty() || !gift.experience.empty() || !ahead.empty()) {
        if (story_settings().refuse_unplaced_rewards) {
            // As a commission's reward: all of it in one stored step, or --
            // with no room -- nothing, and nothing else of the use either:
            // the object stays, and the player makes room and uses it again.
            std::string given;
            if (const auto refusal = give_story_grants_whole(cs, client_key, *state, ahead, given_ahead, given, &gift,
                                                             "use it again")) {
                if (site.pawn) {
                    auto back = quest_object_status(
                        emit::CargoActorCodec::status_word(++site.ic_updates, emit::CargoActorCodec::kDone), use.zone,
                        false, std::nullopt);
                    if (channelled) back.channeling = std::vector<std::array<uint32_t, 4>>{};
                    send_quest_object_ic(cs, client_key, site, back, true);
                } else {
                    // The done status is the lock: left under it the object would take no more F, so "use it again" could not
                    // happen. Let go as an interrupted use is (interrupt_quest_object_use); the tick opens it again.
                    let_go_of_quest_object(cs, client_key, use.site, "what it gives has no room");
                }
                refuse_quest_object(cs, client_key, who, site, *refusal,
                                    "what it gives (" + story_reward_text(gift) +
                                        (ahead.empty() ? std::string{}
                                                       : fmt::format(", and {} objective grant(s)", ahead.size())) +
                                        ") cannot be placed; it stays");
                return;
            }
            did.push_back("gives " + (given.empty() ? story_reward_text(gift) : given));
        } else {
            // With the use's objective grants paid ahead (above), the gift is told to the drop log with them, as a quest's (give_story_grants_whole).
            did.push_back("gives " + story_reward_text(gift) + ": " +
                          give_story_reward(cs, client_key, *state, gift, aoc::drop_log::DropSource{aoc::drop_log::Kind::QuestObject, quest_object_words(site), ""}));
        }
    }
    // What it takes, says and advances.
    auto* book = story_catalog().empty() ? nullptr : story_book(cs, *state);
    auto player = dialogue_context_for(cs, client_key);
    const auto run_story = [&](aoc::world::StoryEffects fx, const std::string& via) {
        if (book && fx.any()) apply_story_effects(cs, client_key, *state, *book, fx, via);
    };
    bool opens_dialogue = false;
    const aoc::world::ActionTeleport* teleport = nullptr;   // carried out last, once the use is closed
    for (const auto* r : responses) {
        if (r->type == "GiveItem") continue;
        if (r->type == "RemoveItem") {
            for (const auto& item : r->items)
                did.push_back(fmt::format("takes {}: {}", item_display_name(item.item),
                                          take_story_items(cs, client_key, *state, item.item, item.quantity, item.all,
                                                           r->name)));
        } else if (r->type == "Callout" && !r->message.empty()) {
            send_trade_callout(cs, client_key, r->message);
            did.push_back("says \"" + r->message + "\"");
        } else if ((r->type == "AdvanceObjective" || r->type == "SetObjectiveState") && book) {
            for (const auto& [type, objective] : aoc::world::quest_object_objective_actions(*r)) {
                auto fx = book->objective_action(story_run(cs, *state, &player), type, objective);
                did.push_back(fx.any() ? fmt::format("{} {:#x}", type, objective)
                                       : fmt::format("{} {:#x}: no running story quest has it", r->type, objective));
                run_story(std::move(fx), r->name + " at " + o.record);
            }
        } else if (r->type == "OpenDialogueV2") {
            opens_dialogue = site.dialogue;
        } else if (r->type == "Teleport") {
            // The world's teleporters (docs/elevators.md "The world's teleporters"): the destination is the response's row of
            // design/action-teleports.json, carried out as a dialogue's or an attendant's is (action_teleports.inl).
            teleport = action_teleports().response(r->id);
            did.push_back(teleport ? "moves the user (" + r->name + ")"
                                   : r->name + " (Teleport): no row of design/action-teleports.json, not carried out");
        } else if ((r->type == "SpawnPopulationSets" || r->type == "DespawnPopulationSets") && quest_spawns_) {
            // Shared: the response carries no instanced flag (world/quest_spawns.h), INFERRED. The Tower of Carphin's sleeping
            // 3rd-floor teleporter wakes this way for everyone, until the server restarts.
            for (const auto set : r->sets)
                did.push_back(r->type == "SpawnPopulationSets" ? quest_spawns_->activate(set) : quest_spawns_->deactivate(set));
        } else {
            did.push_back(r->name + " (" + r->type + ") not carried out here");
        }
    }
    if (pid && book) {
        for (const auto objective : pid->complete_objectives) {
            auto fx = book->objective_action(story_run(cs, *state, &player), "CompleteDialogueObjective", objective);
            if (fx.any()) did.push_back(fmt::format("completes objective {:#x}", objective));
            run_story(std::move(fx), pid->name + " at " + o.record);
        }
        for (const auto objective : pid->reveal_objectives) {
            auto fx = book->objective_action(story_run(cs, *state, &player), "RevealObjective", objective);
            if (fx.any()) did.push_back(fmt::format("reveals objective {:#x}", objective));
            run_story(std::move(fx), pid->name + " at " + o.record);
        }
    }
    // The Interact objectives that name it, then what it gave (a Collect
    // objective's items, a material).
    if (book) {
        auto fx = book->interacted(story_run(cs, *state, &player), o.icd, o.actor_def, o.spawn);
        if (fx.any()) did.push_back("counts for " + fx.text());
        run_story(std::move(fx), "the use of " + (o.name.empty() ? o.record : o.name));
        std::vector<uint64_t> given;
        for (const auto& item : gift.items) given.push_back(item.item);
        story_items_changed(cs, client_key, "a quest object's items", given);
    }
    // An Investigate commission's clue (docs/crafting.md "The five SAN Investigate commissions"): its use reaches the point that names
    // the actor def. That retail credits it so is inferred.
    const uint32_t counted = commission_progress_.interacted(cs, client_key, *state, o.actor_def);
    forget_story_grants_given(given_ahead);  // any the book did not hand out after all
    // Retail's close of a use: ClientOnDoInteract on the pawn, the IC's done
    // status naming the user.
    const auto ic = quest_object_ic(site);
    send_pawn_rpc(cs, cs.addr, client_key, aoc::net::PickupEmitter::kClientOnDoInteract,
                  aoc::net::PickupEmitter::on_do_interact(ic, site.actor.actor));
    const auto pawn = pawn_reference(client_key);
    auto done = quest_object_status(emit::CargoActorCodec::status_word(++site.ic_updates, emit::CargoActorCodec::kDone),
                                    use.zone, true,
                                    emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer});
    if (channelled) done.channeling = std::vector<std::array<uint32_t, 4>>{};
    send_quest_object_ic(cs, client_key, site, done, true);
    cs.quest_objects_dirty = true;
    // Gone for everyone when its actor def or PID says so, back at its time.
    const auto now = std::chrono::steady_clock::now();
    std::string gone;
    if (quest_objects_.despawns(o, *input)) {
        const auto* def = quest_objects_.actor_def(o.actor_def);
        // A character among the objects (a tended traveller) goes the same way: shared, so one tender takes it away
        // from everyone (the settle closes the NPC on every connection).
        const auto [delay, back] = aoc::world::quest_object_gone_for(def ? def->despawn_delay_s : 0, o.respawn_s);
        // The user's own record where their own set stands it (a horn of The Final Call); else the site's, everyone's.
        const bool own = site.own.count(cs.char_id) > 0;
        auto& used = quest_object_used(site, cs.char_id);
        used.close_at = now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(delay * 1000.0)));
        used.back_at = now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(back * 1000.0)));
        used.used_by = who;
        gone = fmt::format("; it is gone for {} and stands again in {:.0f} s", own ? who : std::string("everyone"), back);
    }
    std::string said;
    for (const auto& d : did) said += (said.empty() ? "" : "; ") + d;
    spdlog::info("[QuestObject] {} uses {}{}: {}{}", who, quest_object_words(site),
                 channelled ? fmt::format(" after {} s", std::chrono::duration_cast<std::chrono::milliseconds>(
                                                             use.due - use.started).count() / 1000.0)
                            : std::string{},
                 said.empty() ? std::string("nothing comes of it") : said, gone);
    // A clue that counted for nothing (its user holds no commission naming it) stays open for them under the done status, which is
    // the lock: let go as a cancelled use is, so its F reaches the server again once they hold one.
    if (o.input_pid != 0 && counted == 0) let_go_of_quest_object(cs, client_key, use.site, "its use counted for nothing");
    // A teleporter moves its user and stays: left under its done status, it would take no F of theirs when they come back.
    if (teleport) {
        let_go_of_quest_object(cs, client_key, use.site, "its user is moved");
        run_action_teleport(cs, client_key, who, *teleport, quest_object_words(site));
    }
    if (opens_dialogue) {
        // A talk objective whose source it is opens on that objective's node first, as a character's F
        // does (the tower map's "An ancient map sits splayed across the table."); else its root.
        const std::string speaker = o.name.empty() ? o.record : o.name;
        const double reach = quest_objects_.reach_cm(o) + 200;
        if (!open_story_dialogue(cs, client_key, who, site.actor.actor, o.spawn, speaker, o.dialogue_root, reach))
            open_npc_dialogue(cs, client_key, who, site.actor.actor, speaker, o.dialogue_root, "", reach);
    }
}


// ---- GM commands (docs/chat-commands.md) ----

/// `!qobjects [words]`: the quest objects nearest you, or those whose name,
/// class or ICD holds the words -- where, what F on them does, whether you
/// may use them now.
void GameServer::add_quest_object_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!qobjects", "[words]",
               "the quest objects nearest you, or those whose name, class or ICD holds <words>: where, what F on them "
               "does and whether you may now",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (quest_object_sites_.empty()) return in.reply("No quest object stands");
                   std::string wanted;
                   for (const auto& word : in.arguments) wanted += (wanted.empty() ? "" : " ") + word;
                   const auto lower = [](std::string text) {
                       std::transform(text.begin(), text.end(), text.begin(),
                                      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                       return text;
                   };
                   wanted = lower(wanted);
                   const auto context = dialogue_context_for(cs, client_key);
                   std::vector<std::pair<double, size_t>> rows;
                   const auto now = std::chrono::steady_clock::now();
                   for (size_t i = 0; i < quest_object_sites_.size(); ++i) {
                       const auto& site = quest_object_sites_[i];
                       const auto& o = quest_objects_.objects()[site.object];
                       std::string serves;
                       for (const auto& s : o.serves) serves += " " + s.quest_name + " " + s.objective_name;
                       if (!wanted.empty() && lower(quest_object_words(site) + serves).find(wanted) == std::string::npos)
                           continue;
                       rows.emplace_back(cs.position_current ? std::hypot((*cs.position_current)[0] - o.x_cm,
                                                                          (*cs.position_current)[1] - o.y_cm)
                                                             : 0.0,
                                         i);
                   }
                   std::sort(rows.begin(), rows.end());
                   if (rows.empty()) return in.reply("No quest object is called that");
                   for (size_t n = 0; n < rows.size() && n < 8; ++n) {
                       const auto& site = quest_object_sites_[rows[n].second];
                       const auto& o = quest_objects_.objects()[site.object];
                       bool usable = false;
                       for (size_t k = 0; k < site.inputs.size(); ++k) {
                           usable = usable ||
                                    (aoc::world::quest_object_input_visible(quest_objects_, o, site.inputs[k], context) &&
                                     site.abilities[k].any());
                       }
                       const bool absent = quest_object_absent(site, cs);
                       const auto& used = quest_object_used(site, cs.char_id);
                       const auto back = used.back_at ? std::chrono::duration_cast<std::chrono::seconds>(
                                                            *used.back_at - now).count() : 0;
                       in.reply(fmt::format("{} {:.0f} m: !goto {:.0f} {:.0f} {:.0f}{}{}{}", quest_object_words(site),
                                            rows[n].first / 100.0, o.x_cm, o.y_cm, o.z_cm + 150,
                                            o.serves.empty() ? std::string{} : " [" + o.serves.front().quest_name + "]",
                                            usable && !absent ? " (F: yes)" : " (F: not for you now)",
                                            absent ? std::string(quest_object_clue_used(site, cs)
                                                                      ? " (not standing: its commission clue is used)"
                                                                      : " (not standing: its population set is not active)")
                                            : used.back_at ? fmt::format(" (used by {}, back in {} s)", used.used_by,
                                                                         std::max<int64_t>(back, 0))
                                                           : std::string{}));
                   }
               }});
}

