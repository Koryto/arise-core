// Included inside GameServer (game_server.h), after starter_npcs.inl.
//
// The discarded starter weapons and gathering tools lying at both starting
// areas (docs/starter-quests.md "Weapon pick-ups", world/world_pickups.h):
// 76 around the Riverlands spawn, 140 in the Anvils' Divine Gate hall, 64 at
// Bonfire and 67 at Hammer Rest.
//
// * Lying. Each is placed once at start-up from design/world-pickups.json
//   and opened to a connection within the world objects' radius
//   (net/emitters/pickup_emitter.h), closed again beyond it: the stations'
//   rules and channels. Its InteractableComponent names the viewer in its
//   maps, able to take it or not by what they hold when it opens.
// * Taken. F on one (a 78 on its IC, no ZoneID) from within its ICD's radius
//   and tolerance, holding none of its item in the backpack or a bag: the
//   item into the backpack (the 236 Add with "Acquired"), 96
//   ClientOnDoInteract on the pawn, the IC's status to the taker, and --
//   kPickupDestroyDelay later, retail's 0.1 s DespawnDelayTime -- the actor
//   closed on every connection (reason Destroyed). The taker's other open
//   pickups of the same item grey out (their gameplay map, false).
// * Back. After the placement's RespawnTime it lies there again and opens
//   to whoever is near.
// Refusals say why, in a callout and the log: [Pickup] lines throughout.

struct PickupSite {
    aoc::net::PickupActorPlacement actor;
    size_t placement = 0;                       // in world_pickups_.placements()
    /// Taken: back at this time. Unset: lying there.
    std::optional<std::chrono::steady_clock::time_point> back_at;
    /// Taken and still to be closed on every connection, at this time.
    std::optional<std::chrono::steady_clock::time_point> close_at;
    std::string taken_by;
};
aoc::world::WorldPickupCatalog world_pickups_;
std::vector<PickupSite> pickup_sites_;
aoc::util::PointGrid pickup_grid_;
/// By the IC's ObjectId, which a 78 names: the site's index.
std::map<uint64_t, size_t> pickup_by_interactable_;
bool pickups_initialized_ = false;
/// Retail's DespawnDelayTime (t154, 0.1 s) and the time a take's packets
/// take to leave: the actor is closed this long after the take.
static constexpr auto kPickupDestroyDelay = std::chrono::milliseconds(150);

/// "the Rusty Longsword (Pick up a Rusty Sword) at the Aela Gateway", for the log.
std::string pickup_words(const PickupSite& site) {
    const auto& placement = world_pickups_.placements()[site.placement];
    const auto* kind = world_pickups_.kind(placement.kind);
    const auto* place = starter_npc_catalog().place(placement.place);
    return fmt::format("the {} ({}) at {} ({:.0f}, {:.0f}, {:.0f})", kind ? kind->item_display_name : placement.kind,
                       kind ? kind->prompt : std::string("?"), place ? place->name : placement.place,
                       placement.x_cm, placement.y_cm, placement.z_cm);
}

bool initialize_world_pickups() {
    if (pickups_initialized_) return true;
    if (!config_.native_mode || is_relay_mode()) return true;
    pickups_initialized_ = true;
    try {
        world_pickups_ = aoc::world::WorldPickupCatalog::load(config_.design_directory / "world-pickups.json");
        if (world_pickups_.empty()) {
            spdlog::warn("[Pickup] No {}; no weapon or tool lies at the starting areas",
                         (config_.design_directory / "world-pickups.json").string());
            return true;
        }
        std::vector<PickupSite> sites;
        std::map<uint64_t, size_t> by_interactable;
        std::map<std::string, size_t> per_place;
        for (const auto& placement : world_pickups_.placements()) {
            const auto* kind = world_pickups_.kind(placement.kind);
            const auto allocation = allocate_player_block(fmt::format("pickup:{}:{:#x}", placement.index, placement.spawn));
            if (!allocation.is_valid()) throw std::runtime_error(placement.record + ": NetGUID allocation failed");
            PickupSite site;
            site.placement = placement.index;
            auto& a = site.actor;
            a.actor = aoc::net::PickupEmitter::mint(allocation);
            a.class_path = placement.class_path;
            a.class_checksum = world_pickups_.class_checksum();
            a.x_cm = placement.x_cm;
            a.y_cm = placement.y_cm;
            a.z_cm = placement.z_cm;
            a.pitch_deg = placement.pitch_deg;
            a.yaw_deg = placement.yaw_deg;
            a.roll_deg = placement.roll_deg;
            a.base_guid = aoc::net::PickupEmitter::base_guid_for(placement.spawn, placement.index);
            a.actor_def = placement.actor_def;
            a.icd = kind->icd;
            a.pid = kind->pid;
            a.zone = kind->zone;
            a.ic_rep_layout = kind->ic_rep_layout;
            a.ic_rep_layout_bits = kind->ic_rep_layout_bits;
            // Built once here, so a placement the emitter refuses stops the
            // server at start-up and not at the first player to walk by.
            aoc::net::PickupEmitter::build_open(a, aoc::net::kPopulationFirstChannel,
                                                aoc::net::NpcEmitter::kFirstChannelSequence, {});
            by_interactable[aoc::net::PickupEmitter::interactable(a.actor).ObjectId] = sites.size();
            ++per_place[placement.place];
            sites.push_back(std::move(site));
        }
        pickup_sites_ = std::move(sites);
        pickup_by_interactable_ = std::move(by_interactable);
        std::string places;
        for (const auto& [place, count] : per_place) {
            const auto* known = starter_npc_catalog().place(place);
            places += fmt::format("{}{} {}", places.empty() ? "" : ", ", count, known ? known->name : place);
        }
        size_t retail = 0;
        for (const auto& [key, kind] : world_pickups_.kinds()) retail += kind.ic_rep_layout_bits ? 1 : 0;
        spdlog::info("[Pickup] {} weapons and tools lie at the starting areas ({}), {} kinds, {} of them opened with "
                     "retail's own IC and the rest from their ICD and PID; F gives the item once the player holds "
                     "none, and each lies there again after its respawn time", pickup_sites_.size(), places,
                     world_pickups_.kinds().size(), retail);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Pickup] design/world-pickups.json rejected (startup aborted): {}", error.what());
        return false;
    }
}

/// How many of `item` the player carries in the backpack, the quest storage
/// and the resource bags -- not what they wear, which retail does not count:
/// the Cleric of the traced takes wore the scepter, focus and spellbook it
/// picked up. Nothing when the inventory could not be read.
std::optional<int64_t> carried_count(const std::string& character_id, uint64_t item) {
    try {
        const auto inventory = inventory_repository().load(character_id);
        if (!inventory) return std::nullopt;
        int64_t count = 0;
        inventory->for_each_carried([&](const aoc::items::ItemInstance& held) {
            if (held.variant.item_id == item) count += held.quantity;
        });
        return count;
    } catch (const std::exception& ex) {
        spdlog::warn("[Pickup] The inventory of {} could not be read: {}", character_id, ex.what());
        return std::nullopt;
    }
}

/// Lets one pickup go on one connection: closed (reason Destroyed) once any
/// of its open went out, its channel back to the pool, its view forgotten.
void let_go_of_pickup(ClientState& cs, const std::string& client_key, size_t index, const char* why) {
    const auto view = cs.pickup_views.find(index);
    if (view == cs.pickup_views.end()) return;
    const auto actor = pickup_sites_[index].actor.actor.ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    const bool sent_any = view->second.opened || view->second.next > 0;
    if (channel && sent_any && !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) {
        // The client still holds the channel: not opened again here until a
        // reconnect (PopulationChannelPool::abandon).
        cs.population_channels.abandon(actor);
    } else if (channel) {
        release_channel(cs, actor);
    }
    spdlog::debug("[Pickup] {} closes for {} ({})", pickup_words(pickup_sites_[index]), client_key, why);
    cs.pickup_views.erase(view);
    cs.pickup_gameplay_keys.erase(index);
}

/// The world objects' tick, for one connection: what it has walked away
/// from closes, what lies within the radius opens.
void tick_world_pickups(ClientState& cs, const std::string& client_key) {
    if (pickup_sites_.empty() || !cs.position_current) return;
    const auto& at = *cs.position_current;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    pickup_grid_.ensure(pickup_sites_.data(), pickup_sites_.size(), close_radius, [&](size_t i) {
        return std::pair{pickup_sites_[i].actor.x_cm, pickup_sites_[i].actor.y_cm};
    });
    std::vector<size_t> nearby;
    pickup_grid_.for_each_near(at[0], at[1], close_radius, [&](size_t i) { nearby.push_back(i); });
    for (const auto& [i, view] : cs.pickup_views) nearby.push_back(i);
    if (nearby.empty()) return;
    std::sort(nearby.begin(), nearby.end());
    nearby.erase(std::unique(nearby.begin(), nearby.end()), nearby.end());
    std::vector<size_t> close, open;
    for (const auto i : nearby) {
        const auto& a = pickup_sites_[i].actor;
        const double distance = std::hypot(at[0] - a.x_cm, at[1] - a.y_cm);
        const auto view = cs.pickup_views.find(i);
        const bool gone = pickup_sites_[i].back_at && !pickup_sites_[i].close_at;
        if (view != cs.pickup_views.end()) {
            if (view->second.opened && (distance > close_radius || gone)) close.push_back(i);
            else if (!view->second.opened) open.push_back(i);
        } else if (!pickup_sites_[i].back_at && distance <= world_object_radius_cm_) {
            open.push_back(i);
        }
    }
    for (const auto index : close) let_go_of_pickup(cs, client_key, index, "out of range or taken");
    if (open.empty()) return;
    const auto state = character_states_.snapshot(client_key);
    const auto viewer = state ? aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id) : std::nullopt;
    // What the player carries, read once for this tick's opens.
    std::optional<std::set<uint64_t>> carried;
    int attempted = 0;
    for (const auto index : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        auto& site = pickup_sites_[index];
        if (!cs.population_channels.may_open(site.actor.actor.ObjectId)) continue;
        const auto channel = acquire_channel(cs, site.actor.actor.ObjectId);
        if (!channel) break;
        auto& view = cs.pickup_views[index];
        bool usable = true;
        if (view.fragments.empty()) {
            if (!carried && state) {
                carried.emplace();
                try {
                    if (const auto inventory = inventory_repository().load(state->identity.id)) {
                        inventory->for_each_carried(
                            [&](const aoc::items::ItemInstance& held) { carried->insert(held.variant.item_id); });
                    }
                } catch (const std::exception& ex) {
                    spdlog::warn("[Pickup] The inventory of {} could not be read for its pickups: {}",
                                 state->identity.name, ex.what());
                }
            }
            const auto* kind = world_pickups_.kind(world_pickups_.placements()[site.placement].kind);
            usable = !(carried && kind && carried->count(kind->item));
            const auto sequence = next_open_sequence(cs, channel, view.reopen);
            aoc::net::PickupMaps maps;
            maps.viewer = viewer;
            maps.usable = usable;
            view.fragments = aoc::net::PickupEmitter::build_open(site.actor, channel, sequence, maps);
            cs.pickup_gameplay_keys[index] = maps.array_key;
        }
        ++attempted;
        if (deliver_open(cs, client_key, channel, view)) {
            spdlog::debug("[Pickup] {} opens for {} ch={} actor={:#x}{}{}", pickup_words(site), client_key, channel,
                          site.actor.actor.ObjectId, usable ? "" : " (greyed: they hold one)",
                          view.reopen ? " (reopen)" : "");
        } else {
            spdlog::warn("[Pickup] {} to {} paused after {} fragments; retry next tick", pickup_words(site),
                         client_key, view.next);
        }
    }
}

/// The world's side of the pickups, once a tick: a taken one closes for
/// every connection once its destroy delay is up, and lies there again when
/// its respawn time is.
void settle_world_pickups() {
    if (pickup_sites_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < pickup_sites_.size(); ++i) {
        auto& site = pickup_sites_[i];
        if (site.close_at && now >= *site.close_at) {
            site.close_at.reset();
            for (auto& [client_key, cs] : clients_) let_go_of_pickup(cs, client_key, i, "taken");
        }
        if (site.back_at && !site.close_at && now >= *site.back_at) {
            site.back_at.reset();
            spdlog::info("[Pickup] {} lies there again (taken by {})", pickup_words(site), site.taken_by);
            site.taken_by.clear();
        }
    }
}

/// Says no to a pick-up: the callout, and the log line with why.
void refuse_pickup(ClientState& cs, const std::string& client_key, const std::string& who, const PickupSite& site,
                   const std::string& callout, const std::string& why) {
    const bool shown = !callout.empty() && send_trade_callout(cs, client_key, callout);
    spdlog::info("[Pickup] {} is refused {}: {}{}", who, pickup_words(site), why,
                 callout.empty() ? "" : fmt::format(" -- \"{}\"{}", callout, shown ? "" : " (not shown)"));
}

/// Pawn field 78 on a pickup's InteractableComponent (handle_interact). True
/// when the 78 named one, whatever came of it.
bool handle_pickup_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    const auto found = pickup_by_interactable_.find(request.interactable.ObjectId);
    if (found == pickup_by_interactable_.end()) return false;
    const auto index = found->second;
    auto& site = pickup_sites_[index];
    const auto ic = aoc::net::PickupEmitter::interactable(site.actor.actor);
    if (request.interactable.ServerId != ic.ServerId || request.interactable.Randomizer != ic.Randomizer) return false;
    const auto& placement = world_pickups_.placements()[site.placement];
    const auto* kind = world_pickups_.kind(placement.kind);
    if (!kind) return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return true;
    const std::string& who = state->identity.name;
    spdlog::info("[Pickup] {} presses F on {} (ZoneID {})", who, pickup_words(site),
                 request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    if (request.zone_id.value_or(0) != kind->zone) {
        spdlog::info("[Pickup] {} asks for input {}, which {} does not have; ignored", who, *request.zone_id,
                     kind->icd_name);
        return true;
    }
    const auto view = cs.pickup_views.find(index);
    const bool open_here = view != cs.pickup_views.end() && view->second.opened;
    std::optional<double> distance;
    if (cs.position_current) {
        const auto& at = *cs.position_current;
        distance = std::sqrt((at[0] - placement.x_cm) * (at[0] - placement.x_cm) +
                             (at[1] - placement.y_cm) * (at[1] - placement.y_cm) +
                             (at[2] - placement.z_cm) * (at[2] - placement.z_cm));
    }
    const auto held = site.back_at || !open_here ? std::optional<int64_t>(0) : carried_count(state->identity.id, kind->item);
    const auto refusal = aoc::world::decide_pickup(open_here, site.back_at.has_value(), state->dead, distance,
                                                   kind->reach_cm(), held);
    using R = aoc::world::PickupRefusal;
    if (refusal != R::None) {
        const std::string why = std::string(aoc::world::pickup_refusal_name(refusal)) +
            (refusal == R::TooFar ? fmt::format(" ({}, past {:.0f} cm)", distance ? fmt::format("{:.0f} cm", *distance)
                                                                                : std::string("nowhere known"),
                                                kind->reach_cm())
             : refusal == R::AlreadyHeld ? fmt::format(" ({} x{})", kind->item_name, *held)
             : refusal == R::Taken ? " by " + site.taken_by : std::string{});
        const std::string callout = refusal == R::AlreadyHeld ? "You already have a " + kind->item_display_name + "."
                                  : refusal == R::TooFar ? "You are too far away."
                                  : refusal == R::Taken ? "Someone else picked it up."
                                  : refusal == R::Dead ? "You cannot do that while dead."
                                  : refusal == R::Unreadable ? "Your bags could not be read; try again shortly."
                                                             : std::string{};
        refuse_pickup(cs, client_key, who, site, callout, why);
        return true;
    }
    // The item, quality 1, into the backpack in one stored step.
    aoc::items::EquipmentService::CraftOutput output;
    output.item_id = kind->item;
    output.quantity = kind->quantity;
    output.quality = 1;
    aoc::items::EquipmentService::CraftResult made;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Pickup}, [&] {
            made = equipment_service().craft_items(state->identity.id, state->identity.class_name,
                                                   kBackpackStorage.capacity, {}, {output},
                                                   &GameServer::random_item_instance_id, fdatetime_now_ticks());
        });
    } catch (const std::exception& ex) {
        const std::string what = ex.what();
        refuse_pickup(cs, client_key, who, site, what == "Backpack full"      ? "Your backpack is full."
                                                 : what == "Quest items full" ? "Your quest items are full."
                                                                              : "You cannot pick that up.",
                      "the backpack refused it: " + what);
        return true;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                 made.inventory);
    // Retail's order (the traced Divine Gate takes): the Add with its toast
    // and ClientOnDoInteract in one go, then the IC, then the close.
    if (!send_trade_storage_events(cs, cs.addr, client_key, *state, made.before, made.inventory))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    const bool interacted = send_pawn_rpc(cs, cs.addr, client_key, aoc::net::PickupEmitter::kClientOnDoInteract,
                                          aoc::net::PickupEmitter::on_do_interact(ic, site.actor.actor));
    const auto taker = emit::CharacterGuidCodec::parse(state->identity.id);
    const auto channel = channel_for(cs, site.actor.actor.ObjectId, 0);
    bool ic_sent = false;
    if (taker && channel) {
        const auto pawn = pawn_reference(client_key);
        const auto key = cs.pickup_gameplay_keys.count(index) ? cs.pickup_gameplay_keys[index]
                                                              : emit::GuidBoolMapCodec::kLiveArrayKey;
        ic_sent = send_reliable_blocks(cs, cs.addr, client_key, channel,
                                       aoc::net::PickupEmitter::taken_update(
                                           site.actor, emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id,
                                                                                  pawn.randomizer},
                                           *taker, key));
    }
    const auto now = std::chrono::steady_clock::now();
    site.close_at = now + kPickupDestroyDelay;
    site.back_at = now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(placement.respawn_s * 1000.0)));
    site.taken_by = who;
    // The taker's other pickups of the same item grey out: their gameplay
    // map, false for the taker (the trader's Sell Crate delta, trading.inl).
    size_t greyed = 0;
    if (taker) {
        for (auto& [other, other_view] : cs.pickup_views) {
            if (other == index || !other_view.opened) continue;
            const auto& other_placement = world_pickups_.placements()[pickup_sites_[other].placement];
            if (other_placement.kind != placement.kind) continue;
            const auto other_channel = channel_for(cs, pickup_sites_[other].actor.actor.ObjectId, 0);
            if (!other_channel) continue;
            auto& key = cs.pickup_gameplay_keys[other];
            if (!key) key = emit::GuidBoolMapCodec::kLiveArrayKey;
            const auto fields = emit::NpcInteractableCodec::map_delta(
                emit::GuidBoolMapCodec::kInteractGameplayStateMap, key,
                emit::StateMapItem{1, kind->zone, {{*taker, false}}});
            emit::BunchWriter block;
            block.write_bit(0);   // no rep layout: the custom-delta field alone
            block.write_bit(0);
            emit::write_intrepid_guid(block, aoc::net::PickupEmitter::interactable(pickup_sites_[other].actor.actor));
            block.write_bit(1);   // stably named
            block.write_sip(fields.bit_pos());
            block.write_bit_range(fields.data(), 0, fields.bit_pos());
            if (send_reliable_blocks(cs, cs.addr, client_key, other_channel, block)) {
                key += 1;
                ++greyed;
            }
        }
    }
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Pickup, state->identity.id, kind->item_name, pickup_words(site), aoc::drop_log::items_of(made.made));
    spdlog::info("[Pickup] {} takes {}: {} x{} into the backpack ({} new stack(s)){}{}; it is gone for everyone and "
                 "lies there again in {} s{}", who, pickup_words(site), kind->item_name, kind->quantity,
                 made.made.size(), interacted ? "" : " (ClientOnDoInteract could not be sent)",
                 ic_sent ? "" : " (the IC's status could not be sent)", placement.respawn_s,
                 greyed ? fmt::format("; {} more of it here grey out for them", greyed) : std::string{});
    // The story quests asked now (story_quests.inl story_items_changed).
    story_items_changed(cs, client_key, "picked up", {kind->item});
    return true;
}

// ---- GM commands (docs/chat-commands.md) ----

/// `!pickups [kind]`: the pickups nearest you (or of a kind whose name holds
/// the word), where they lie and whether they are there.
void add_pickup_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                         const std::string&) {
    table.add({"!pickups", "[kind]",
               "the weapons and tools lying nearest you, or of a kind whose name holds <kind>: where, and whether "
               "they are there",
               [this, &cs](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (pickup_sites_.empty()) return in.reply("No weapon or tool lies at the starting areas");
                   std::string wanted;
                   for (const auto& word : in.arguments) wanted += word;
                   std::transform(wanted.begin(), wanted.end(), wanted.begin(),
                                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                   std::vector<std::pair<double, size_t>> rows;
                   const auto now = std::chrono::steady_clock::now();
                   for (size_t i = 0; i < pickup_sites_.size(); ++i) {
                       const auto& placement = world_pickups_.placements()[pickup_sites_[i].placement];
                       const auto* kind = world_pickups_.kind(placement.kind);
                       std::string name = placement.kind + " " + (kind ? kind->item_display_name : "");
                       std::transform(name.begin(), name.end(), name.begin(),
                                      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                       if (!wanted.empty() && name.find(wanted) == std::string::npos) continue;
                       const double distance = cs.position_current
                           ? std::hypot((*cs.position_current)[0] - placement.x_cm,
                                        (*cs.position_current)[1] - placement.y_cm) : 0;
                       rows.emplace_back(distance, i);
                   }
                   std::sort(rows.begin(), rows.end());
                   if (rows.empty()) return in.reply("No pickup of that kind");
                   for (size_t n = 0; n < rows.size() && n < 8; ++n) {
                       const auto& site = pickup_sites_[rows[n].second];
                       const auto& placement = world_pickups_.placements()[site.placement];
                       const auto back = site.back_at ? std::chrono::duration_cast<std::chrono::seconds>(
                                                            *site.back_at - now).count() : 0;
                       in.reply(fmt::format("{} {:.0f} m: !goto {:.0f} {:.0f} {:.0f}{}", pickup_words(site),
                                            rows[n].first / 100.0, placement.x_cm, placement.y_cm,
                                            placement.z_cm + 100,
                                            site.back_at ? fmt::format(" (taken by {}, back in {} s)", site.taken_by,
                                                                       std::max<int64_t>(back, 0))
                                                         : std::string{}));
                   }
               }});
}
