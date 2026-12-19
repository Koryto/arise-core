// Out-of-line GameServer members split from dynamic_event_chests.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

namespace {

/// Ensures every stack still held in `slots` for `run_id` is mapped into `cs.event_reward_slots` without duplicating
/// existing mappings, restoring the connection's slot table after a relog.
void sync_event_reward_slots(ClientState& cs, uint64_t run_id,
                             const std::vector<std::optional<aoc::dynamic_events::EventRewardStack>>& slots) {
    for (size_t run_slot = 0; run_slot < slots.size(); ++run_slot) {
        if (!slots[run_slot]) continue;
        const auto guid = slots[run_slot]->guid_hex();
        const bool mapped = std::any_of(
            cs.event_reward_slots.begin(), cs.event_reward_slots.end(),
            [&](const std::optional<ClientState::EventRewardSlot>& existing) {
                return existing && existing->run == run_id && existing->run_slot == run_slot && existing->guid == guid;
            });
        if (mapped) continue;
        size_t client_slot = 0;
        while (client_slot < cs.event_reward_slots.size() && cs.event_reward_slots[client_slot]) ++client_slot;
        if (client_slot == cs.event_reward_slots.size()) cs.event_reward_slots.emplace_back();
        cs.event_reward_slots[client_slot] = ClientState::EventRewardSlot{run_id, run_slot, guid};
    }
}

}  // namespace

std::string GameServer::dynamic_event_chest_at(const DynamicEventChest& chest) {
    return fmt::format("({:.0f}, {:.0f}, {:.0f})", chest.placement.x_cm, chest.placement.y_cm, chest.placement.z_cm);
}


/// The reward chest of `stand` (EventStand::object) stands: a NetGUID block of its own, its book point lowered onto the
/// ground when its entry snaps, its ICD and PID the entry's. False when it cannot (logged).
bool GameServer::dynamic_event_stand_chest(const aoc::dynamic_events::EventStand& stand) {
    if (dynamic_event_chests_.count(stand.actor_id)) return true;
    DynamicEventChest chest;
    chest.actor_id = stand.actor_id;
    chest.run = stand.run;
    chest.class_name = stand.class_name;
    chest.block_key = fmt::format("wevt-chest:{}:{}", stand.actor_id, ++dynamic_event_chest_blocks_);
    const auto allocation = allocate_player_block(chest.block_key);
    if (!allocation.is_valid()) {
        spdlog::warn("[WorldEvent] the reward chest {} is not stood: no NetGUID block for it", stand.actor_id);
        return false;
    }
    auto& p = chest.placement;
    p.actor = aoc::net::NpcEmitter::mint(allocation, 0, false).actor;
    chest.blood_hoard = stand.blood_hoard;
    // Harbinger H8a: a Blood Hoard chest opens as the class the runtime names (harbinger_chests: the stand-in's, or its
    // own in the same blocks; the class default and its package derive from the path).
    if (!stand.open_class_path.empty()) p.class_path = stand.open_class_path;
    if (!stand.class_path.empty() && stand.class_path != p.class_path)
        spdlog::info("[WorldEvent] the {} {} is a {}: it stands as {} ({})", stand.blood_hoard ? "Blood Hoard chest"
                                                                                                : "reward chest",
                     stand.actor_id, stand.class_path, p.class_path.substr(p.class_path.rfind('.') + 1),
                     stand.blood_hoard ? "harbinger_chests stand_in; nothing opens it yet, H8b"
                                       : "its own Blueprint's components are UNKNOWN");
    else if (stand.blood_hoard)
        spdlog::info("[WorldEvent] the Blood Hoard chest {} stands as its own class (harbinger_chests own: its "
                     "Blueprint's own InteractableComponent stands beside the open's; which one F presses is UNKNOWN)",
                     stand.actor_id);
    const auto cave = creature_ai().collision.enabled && stand.place_origin_cm
                          ? aoc::dynamic_events::event_cave_bounds_cm(world_ground(), *stand.place_origin_cm)
                          : std::nullopt;
    const std::optional<double> cave_floor = cave ? std::optional<double>(cave->floor_z_cm) : std::nullopt;
    const double from_z = aoc::dynamic_events::event_stand_from_z_cm(
        stand.at_cm.z, terrain().ground(stand.at_cm.x, stand.at_cm.y), stand.on_landscape, 0.0, cave_floor);
    // Off a rock's face onto the standable floor beside it, within 1 m (M4a review issue 4).
    const auto rest = aoc::dynamic_events::event_chest_rest(world_ground(), stand.at_cm.x, stand.at_cm.y, from_z,
                                                            stand.snapping);
    p.x_cm = rest.x_cm;
    p.y_cm = rest.y_cm;
    p.z_cm = rest.z_cm;
    if (rest.nudged)
        spdlog::info("[WorldEvent] the reward chest {} is moved {:.0f} cm across off a floor too steep to stand on",
                     stand.actor_id, std::hypot(rest.x_cm - stand.at_cm.x, rest.y_cm - stand.at_cm.y));
    p.base_guid = aoc::net::PickupEmitter::base_guid_for(stand.spawn_record ? stand.spawn_record : stand.set,
                                                          0x200000 + (stand.run << 8) + stand.slot);
    if (stand.interact.component_def) p.component_def = stand.interact.component_def;
    if (stand.interact.interaction) p.input = stand.interact.interaction;
    if (const auto why = aoc::net::EventChestEmitter::refusal(p); !why.empty()) {
        native_pc_allocator_.release_player_block(chest.block_key);
        spdlog::warn("[WorldEvent] the reward chest {} is not stood: {}", stand.actor_id, why);
        return false;
    }
    dynamic_event_chest_by_ic_[aoc::net::EventChestEmitter::interactable(p.actor).ObjectId] = stand.actor_id;
    const auto& stood = dynamic_event_chests_.emplace(stand.actor_id, std::move(chest)).first->second;
    spdlog::info("[WorldEvent] the reward chest {} stands at {} ({}, {:+.0f} cm from its point; actor={:#x})",
                 stand.actor_id, dynamic_event_chest_at(stood), stand.snapping.empty() ? "no snapping" : stand.snapping,
                 stood.placement.z_cm - stand.at_cm.z, stood.placement.actor.ObjectId);
    return true;
}


/// Lets one chest go on one connection: the close once any of its open went out, the channel back to the pool. `gone`:
/// the chest leaves the world, so a close that cannot be sent abandons the channel rather than waiting.
void GameServer::close_dynamic_event_chest_view(ClientState& cs, const std::string& client_key, const DynamicEventChest& chest,
                                    const char* why, bool gone) {
    const auto view = cs.event_chest_views.find(chest.actor_id);
    if (view == cs.event_chest_views.end()) return;
    const auto actor = chest.placement.actor.ObjectId;
    const auto channel = channel_for(cs, actor, 0);
    const bool sent_any = view->second.opened || view->second.next > 0;
    if (channel && sent_any && !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) {
        if (!gone) return;
        cs.population_channels.abandon(actor);
    } else if (channel) {
        release_channel(cs, actor);
    }
    if (sent_any) spdlog::debug("[WorldEvent] the reward chest {} closes for {} ({})", chest.actor_id, client_key, why);
    cs.event_chest_views.erase(view);
}


/// reward_chest_claimed "hide": whether `chest` is kept from this connection, whose character is `character_id` -- all
/// its run gave them is taken. The rule is the runtime's (EventRuntime::chest_hidden_from).
bool GameServer::dynamic_event_chest_hidden(const std::string& client_key, const std::optional<std::string>& character_id,
                                const DynamicEventChest& chest) const {
    if (chest.blood_hoard) return false;  // Harbinger H8a: not a reward chest; what a run gave decides nothing of it
    return dynamic_events_ && dynamic_events_->chest_hidden_from(client_key, character_id.value_or(std::string()), chest.run);
}


/// The chest goes for a viewer who has taken all its run gave them, and stays for everyone else: closed on this
/// connection alone, one line. A close that could not be sent keeps the view, and the next tick tries again.
void GameServer::let_go_of_claimed_dynamic_event_chest(ClientState& cs, const std::string& client_key,
                                           const std::optional<std::string>& character_id, const DynamicEventChest& chest) {
    if (!cs.event_chest_views.count(chest.actor_id)) return;
    close_dynamic_event_chest_view(cs, client_key, chest, "nothing left to claim");
    if (cs.event_chest_views.count(chest.actor_id)) return;
    spdlog::info("[WorldEvent] the reward chest {} goes for {} ({}): they have taken all run {} gave them; it stays for "
                 "everyone else (reward_chest_claimed hide)",
                 chest.actor_id, client_key, character_id.value_or("no character"), chest.run);
}


/// The runtime retired `actor_id`: when it is a chest, closed on every connection, its NetGUID block given back, gone.
/// False for any other actor.
bool GameServer::dynamic_event_retire_chest(const std::string& actor_id) {
    const auto found = dynamic_event_chests_.find(actor_id);
    if (found == dynamic_event_chests_.end()) return false;
    for (auto& [client_key, cs] : clients_) close_dynamic_event_chest_view(cs, client_key, found->second, "retired", true);
    native_pc_allocator_.release_player_block(found->second.block_key);
    dynamic_event_chest_by_ic_.erase(aoc::net::EventChestEmitter::interactable(found->second.placement.actor).ObjectId);
    spdlog::info("[WorldEvent] the reward chest {} at {} is gone ({} opening(s))", actor_id,
                 dynamic_event_chest_at(found->second), found->second.uses);
    dynamic_event_chests_.erase(found);
    return true;
}


/// The world objects' tick, for one connection (runtime/event_chest.h decide_chest_view): the chests within the radius
/// open, those past the close radius close, and with reward_chest_claimed "hide" one whose run's reward this viewer has
/// taken all of closes and opens no more (walking back, a teleport, a respawn, a relog).
void GameServer::tick_dynamic_event_chests(ClientState& cs, const std::string& client_key) {
    namespace de = aoc::dynamic_events;
    if ((dynamic_event_chests_.empty() && cs.event_chest_views.empty()) || !cs.position_current) return;
    const auto& at = *cs.position_current;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    // The connection's character, read once per tick as the quest objects' is: whose claims keep a chest from it, and
    // the viewer the IC's maps name (below).
    const auto character_id = character_states_.id_of(client_key);
    const auto step_of = [&](const DynamicEventChest& chest, bool viewed, bool opened) {
        de::ChestView v;
        v.viewed = viewed;
        v.opened = opened;
        v.distance_cm = std::hypot(at[0] - chest.placement.x_cm, at[1] - chest.placement.y_cm);
        v.radius_cm = world_object_radius_cm_;
        v.close_radius_cm = close_radius;
        v.hidden = dynamic_event_chest_hidden(client_key, character_id, chest);
        return de::decide_chest_view(v);
    };
    std::vector<std::string> open;
    for (auto it = cs.event_chest_views.begin(); it != cs.event_chest_views.end();) {
        const auto chest = dynamic_event_chests_.find(it->first);
        const bool opened = it->second.opened;
        ++it;
        if (chest == dynamic_event_chests_.end()) continue;  // retire closed it everywhere
        const auto step = step_of(chest->second, true, opened);
        if (step == de::ChestViewStep::CloseOutOfRange)
            close_dynamic_event_chest_view(cs, client_key, chest->second, "out of range");
        else if (step == de::ChestViewStep::CloseClaimed)
            let_go_of_claimed_dynamic_event_chest(cs, client_key, character_id, chest->second);
    }
    for (const auto& [actor_id, chest] : dynamic_event_chests_) {
        const auto view = cs.event_chest_views.find(actor_id);
        const bool viewed = view != cs.event_chest_views.end();
        if (step_of(chest, viewed, viewed && view->second.opened) == de::ChestViewStep::Open) open.push_back(actor_id);
    }
    if (open.empty()) return;
    // The viewer the IC's maps name (EventChestEmitter::interactable_state): without them the client never offers the
    // chest's F (the first live chest, 2026-11-08).
    const auto viewer = character_id ? aoc::protocol::emit::CharacterGuidCodec::parse(*character_id) : std::nullopt;
    constexpr bool with_exports = true;  // every open: a client that was never sent the IC's class drops the connection
    int attempted = 0;
    for (const auto& actor_id : open) {
        if (attempted >= world_object_opens_per_tick_) break;
        const auto& chest = dynamic_event_chests_.at(actor_id);
        const auto actor = chest.placement.actor.ObjectId;
        if (!cs.population_channels.may_open(actor)) continue;
        const auto channel = acquire_channel(cs, actor);
        if (!channel) break;
        auto& view = cs.event_chest_views[actor_id];
        if (view.fragments.empty()) {
            try {
                const auto sequence = next_open_sequence(cs, channel, view.reopen);
                view.fragments =
                    aoc::net::EventChestEmitter::build_open(chest.placement, channel, sequence, with_exports, viewer);
            } catch (const std::exception& error) {
                spdlog::error("[WorldEvent] the reward chest {} could not be opened for {}: {}", actor_id, client_key,
                              error.what());
                release_channel(cs, actor);
                cs.event_chest_views.erase(actor_id);
                continue;
            }
        }
        ++attempted;
        // What the open carries, read before the delivery clears its fragments: for the log line below.
        size_t open_bits = 0;
        for (const auto& fragment : view.fragments) open_bits += fragment.bit_pos();
        const size_t fragments = view.fragments.size();
        if (deliver_open(cs, client_key, channel, view))
            spdlog::info("[WorldEvent] the reward chest {} opens for {} ch={} actor={:#x}{}: {} fragment(s), {} bits, "
                         "exports {}, IC {} bits, {}",
                         actor_id, client_key, channel, actor, view.reopen ? " (reopen)" : "", fragments, open_bits,
                         with_exports ? "sent" : "not sent",
                         aoc::net::EventChestEmitter::interactable_state(chest.placement, viewer).bit_pos(),
                         viewer ? "both maps name the viewer " + *character_id
                                : std::string("no maps (the connection has no CharacterGuid): no F on the client"));
        else
            spdlog::warn("[WorldEvent] the reward chest {} to {} paused after {} fragments; retry next tick", actor_id,
                         client_key, view.next);
    }
}


// ---- the reward storage ----------------------------------------------------------------------------------------------

aoc::protocol::emit::FIntrepidNetworkGUID GameServer::dynamic_event_reward_storage(const std::string& client_key) {
    return {allocate_player_block(client_key).pawn + kRewardStorage.index + 1, 0, 0};
}


/// A reward stack as the bags hold it: the stack's own GUID, its item at its quality, created at its quest's start.
std::optional<aoc::items::ItemInstance> GameServer::dynamic_event_reward_item(const aoc::dynamic_events::EventRewardStack& stack) {
    try {
        const auto creation =
            aoc::items::ItemCreationRules(design_catalogs().definitions).create(stack.item.item, stack.created_ticks,
                                                                                 stack.item.quality);
        if (!creation) throw std::runtime_error("the item cannot be created");
        return aoc::items::ItemInstance{stack.guid_hex(), {stack.item.item, 0}, creation, stack.item.quantity};
    } catch (const std::exception& error) {
        spdlog::warn("[WorldEvent] the reward stack {:#x} x{} cannot be made an item: {}", stack.item.item,
                     stack.item.quantity, error.what());
        return std::nullopt;
    }
}


/// The stack the runtime still holds for a client slot's mapping, or nothing (taken, or its run ended).
std::optional<aoc::dynamic_events::EventRewardStack> GameServer::dynamic_event_reward_held(const std::string& client_key,
                                                                               const ClientState::EventRewardSlot& slot) {
    if (!dynamic_events_) return std::nullopt;
    const auto* store = dynamic_events_->reward_store(client_key, slot.run);
    if (!store || slot.run_slot >= store->slots.size() || !store->slots[slot.run_slot]) return std::nullopt;
    if (store->slots[slot.run_slot]->guid_hex() != slot.guid) return std::nullopt;
    return store->slots[slot.run_slot];
}


/// The exports-only bunch that names the pawn's RewardStorageComponent, ahead of a 240 (as send_storage does ahead of
/// its 237).
bool GameServer::export_dynamic_event_reward_storage(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    const auto block = allocate_player_block(client_key);
    auto entry = emit::ExportEntry::asset(dynamic_event_reward_storage(client_key).ObjectId, kRewardStorage.export_name);
    entry.outer = std::make_unique<emit::ExportEntry>();
    entry.outer->guid = player_guid(block.pawn);
    std::vector<emit::ExportEntry> entries;
    entries.push_back(std::move(entry));
    emit::BunchWriter exports;
    emit::PackageMapExporter::write_export_section(exports, entries);
    return send_export_bunch(cs, cs.addr, client_key, kControllerChannel, exports);
}


/// The reward window: the 237 of every slot the connection holds (its stale ones freed first) and the 362 that opens it.
bool GameServer::send_dynamic_event_reward_window(ClientState& cs, const std::string& client_key, size_t& shown) {
    namespace emit = aoc::protocol::emit;
    emit::PlainStorageWireState storage{};
    storage.container_name = "";
    storage.client_retrieve_only = true;  // retail's 237, pkt140
    shown = 0;
    for (size_t i = 0; i < cs.event_reward_slots.size(); ++i) {
        auto& slot = cs.event_reward_slots[i];
        if (!slot) continue;
        const auto held = dynamic_event_reward_held(client_key, *slot);
        const auto item = held ? dynamic_event_reward_item(*held) : std::nullopt;
        if (!item) {
            slot.reset();
            continue;
        }
        storage.occupied_slots[static_cast<uint32_t>(i)] = emit::ItemInstanceCodec::from_owned(*item);
        ++shown;
    }
    while (!cs.event_reward_slots.empty() && !cs.event_reward_slots.back()) cs.event_reward_slots.pop_back();
    // Retail's 237 held its two stacks in two slots. An empty one (a press by someone given nothing, retail's answer
    // UNKNOWN) shows one empty slot rather than none.
    storage.capacity = static_cast<uint16_t>(std::max<size_t>(1, cs.event_reward_slots.size()));
    if (!send_storage(cs, cs.addr, client_key, kRewardStorage, storage, "WorldEvent")) return false;
    return send_controller_rpc(cs, cs.addr, client_key, emit::ItemStorageEventCodec::kOpenStorageClient,
                               emit::ItemStorageEventCodec::encode_open_storage(dynamic_event_reward_storage(client_key)))
        .has_value();
}


// ---- the press (78) --------------------------------------------------------------------------------------------------

/// Where the player is, as the runtime measures from a chest at height `chest_z_cm`: it measures in 3D, and the server's
/// reach rule for an object is object_distance's (flat, and the height past 400 cm), so the point is given at the
/// chest's height plus that slack only. Nothing when the connection has no place yet.
std::optional<aoc::dynamic_events::Vec3> GameServer::dynamic_event_player_point(const ClientState& cs, double chest_z_cm) {
    if (!cs.position_current) return std::nullopt;
    const auto& p = *cs.position_current;
    const double dz = p[2] - chest_z_cm;
    const double slack = std::max(0.0, std::abs(dz) - 400.0);
    return aoc::dynamic_events::Vec3{p[0], p[1], chest_z_cm + (dz < 0 ? -slack : slack)};
}


/// A 78 on a reward chest's IC. True when it named one (handled, whatever the answer).
bool GameServer::handle_dynamic_event_chest_interact(ClientState& cs, const std::string& client_key,
                                         const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    const auto found = dynamic_event_chest_by_ic_.find(request.interactable.ObjectId);
    if (found == dynamic_event_chest_by_ic_.end()) return false;
    auto chest = dynamic_event_chests_.find(found->second);
    if (chest == dynamic_event_chests_.end()) return false;
    const auto ic = aoc::net::EventChestEmitter::interactable(chest->second.placement.actor);
    if (request.interactable.ServerId != ic.ServerId || request.interactable.Randomizer != ic.Randomizer) return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state || !dynamic_events_) return true;
    const std::string& who = state->identity.name;
    const auto view = cs.event_chest_views.find(chest->first);
    const bool open_here = view != cs.event_chest_views.end() && view->second.opened;
    const auto at = dynamic_event_player_point(cs, chest->second.placement.z_cm);
    spdlog::info("[WorldEvent] {} presses F on the reward chest {} (ZoneID {})", who, chest->first,
                 request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    const auto opened = dynamic_events_->open_chest(client_key, chest->first, at, state->dead, open_here);
    if (opened.refusal != aoc::dynamic_events::ChestRefusal::None) {
        if (const auto callout = aoc::dynamic_events::chest_refusal_callout(opened.refusal); !callout.empty())
            send_trade_callout(cs, client_key, std::string(callout));
        return true;  // the runtime's line says why
    }
    sync_event_reward_slots(cs, opened.run, opened.slots);
    cs.event_reward_window_chest = chest->first;  // the takes go through it (M3 review F2)
    size_t shown = 0;
    const bool sent = send_dynamic_event_reward_window(cs, client_key, shown);
    if (shown == 0) send_trade_callout(cs, client_key, "You have no unclaimed rewards for this event.");
    // The IC's h3 after the press (pkt145), to every connection the chest is open on.
    chest = dynamic_event_chests_.find(found->second);
    if (chest != dynamic_event_chests_.end()) {
        auto& c = chest->second;
        ++c.uses;
        const auto pawn = pawn_reference(client_key);
        const auto block = aoc::net::EventChestEmitter::used_block(
            c.placement, aoc::net::EventChestEmitter::used_status(c.uses), {pawn.object_id, pawn.server_id, pawn.randomizer});
        for (auto& [key, other] : clients_) {
            const auto v = other.event_chest_views.find(c.actor_id);
            if (v == other.event_chest_views.end() || !v->second.opened) continue;
            if (const auto channel = channel_for(other, c.placement.actor.ObjectId, 0))
                send_reliable_blocks(other, other.addr, key, channel, block);
        }
    }
    spdlog::info("[WorldEvent] {} opens the reward window at {}: {} stack(s) shown{}", who, chest->first, shown,
                 sent ? "" : " (the 237 or the 362 could not be sent)");
    return true;
}


// ---- the take (809, or an 808 from the reward storage) -----------------------------------------------------------------

/// A take from the reward window. `single`: an 808 (one event), which is this file's only when its source is the reward
/// storage -- false lets the player's own storage handler have it. A 809 is always this file's.
bool GameServer::dynamic_event_reward_request(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                  size_t pos, uint64_t payload_bits, bool single) {
    namespace emit = aoc::protocol::emit;
    if (single && cs.event_reward_slots.empty()) return false;  // nothing shown: not a reward take
    const size_t end = std::min(data_len * 8, pos + static_cast<size_t>(payload_bits));
    std::vector<emit::ItemStorageEventWire> events;
    try {
        if (single) events.push_back(emit::ItemStorageEventCodec::decode(data, end, pos));
        else events = emit::ItemStorageEventCodec::decode_loot_request(data, end, pos);
    } catch (const std::exception& error) {
        if (single) return false;
        spdlog::warn("[WorldEvent] {}'s 809 could not be read: {}", client_key, error.what());
        return true;
    }
    const auto storage = dynamic_event_reward_storage(client_key);
    if (events.empty() || events.front().source.storage.ObjectId != storage.ObjectId) {
        if (single) return false;
        spdlog::info("[WorldEvent] {}'s 809 names no slot of the reward storage; ignored", client_key);
        return true;
    }
    const auto state = character_states_.snapshot(client_key);
    if (!state || !dynamic_events_) return true;
    const std::string& who = state->identity.name;
    if (refused_while_dead(cs, client_key, "loot")) return true;
    // Through the chest whose press opened the window: it still stands, and the player is within its reach (M3 review
    // F2: a take needed nothing else -- no press, no reach, no chest).
    aoc::dynamic_events::EventRuntime::RewardAccess via;
    via.chest = cs.event_reward_window_chest;
    if (const auto c = dynamic_event_chests_.find(via.chest); c != dynamic_event_chests_.end())
        via.at = dynamic_event_player_point(cs, c->second.placement.z_cm);
    if (const auto why = dynamic_events_->reward_access_refusal(client_key, via)) {
        spdlog::info("[WorldEvent] {} takes from the reward window: refused, {}; nothing taken", who, *why);
        return true;
    }
    // Each slot asked for, whole, once: out of the runtime's store.
    struct Asked {
        uint32_t slot = 0;
        ClientState::EventRewardSlot mapping;
        aoc::dynamic_events::EventRewardStack stack;
        aoc::items::ItemInstance item;
    };
    std::vector<Asked> asked;
    for (const auto& event : events) {
        if (event.source.storage.ObjectId != storage.ObjectId) continue;
        for (const auto& reference : event.source.slots) {
            const auto s = reference.slot;
            if (std::any_of(asked.begin(), asked.end(), [s](const Asked& a) { return a.slot == s; })) continue;
            if (s >= cs.event_reward_slots.size() || !cs.event_reward_slots[s]) {
                spdlog::info("[WorldEvent] {} takes reward slot {}, which holds nothing; ignored", who, s);
                continue;
            }
            const auto mapping = *cs.event_reward_slots[s];
            const auto held = dynamic_event_reward_held(client_key, mapping);
            if (!held || reference.instance_id != mapping.guid) {
                spdlog::info("[WorldEvent] {} takes reward slot {} ({}), which {}; ignored", who, s, reference.instance_id,
                             held ? "holds another stack" : "is taken already or its run has ended");
                if (!held) cs.event_reward_slots[s].reset();
                continue;
            }
            if (reference.quantity != held->item.quantity) {
                spdlog::info("[WorldEvent] {} takes {} of reward slot {}'s {}: a part of a stack is not taken (a take is "
                             "the whole stack, as retail's Take All); ignored", who, reference.quantity, s,
                             held->item.quantity);
                continue;
            }
            if (item_goes_on_back(held->item.item)) {
                spdlog::warn("[WorldEvent] {}'s reward slot {} holds {:#x}, which goes on the back; not taken here", who, s,
                             held->item.item);
                continue;
            }
            const auto item = dynamic_event_reward_item(*held);
            if (!item) continue;
            auto taken = dynamic_events_->take_reward(client_key, mapping.run, mapping.run_slot, via);
            if (!taken) continue;
            asked.push_back({s, mapping, std::move(*taken), *item});
        }
    }
    if (asked.empty()) return true;
    std::vector<aoc::items::ItemInstance> offered;
    for (const auto& a : asked) offered.push_back(a.item);
    const auto put_back_all = [&] {
        for (const auto& a : asked) dynamic_events_->put_back_reward(client_key, a.mapping.run, a.mapping.run_slot, a.stack);
    };
    aoc::items::EquipmentService::LootResult result;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Quest}, [&] {
            result = equipment_service().loot_items(state->identity.id, state->identity.class_name,
                                                    kBackpackStorage.capacity, offered, &GameServer::random_item_instance_id);
        });
    } catch (const std::exception& error) {
        put_back_all();
        spdlog::warn("[WorldEvent] {} could not take from the reward window: {}; it all stays there", who, error.what());
        return true;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                result.inventory);
    const std::string instigator = emit::CharacterGuidCodec::parse(state->identity.id) ? state->identity.id : "";
    size_t left_behind = 0;
    for (size_t i = 0; i < asked.size(); ++i) {
        const auto& a = asked[i];
        if (i >= result.placed.size() || result.placed[i].empty()) {
            dynamic_events_->put_back_reward(client_key, a.mapping.run, a.mapping.run_slot, a.stack);
            ++left_behind;
            continue;
        }
        cs.event_reward_slots[a.slot].reset();
        try {
            auto remove = emit::StorageEventReplies::event(emit::ItemStorageEventCodec::EventType::Remove, storage, a.slot,
                                                           a.item, a.item.quantity, instigator);
            if (remove.item) remove.loot = loot_toast(*remove.item, emit::LootCalloutWire::kLootRemoved);
            if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent,
                                     emit::ItemStorageEventCodec::encode(remove)))
                cs.equipment_restore_sent = false;
            std::string where;
            for (const auto& placement : result.placed[i]) {
                if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent,
                                         emit::ItemStorageEventCodec::encode(
                                             loot_add_event(cs, client_key, a.item, placement, instigator))))
                    cs.equipment_restore_sent = false;
                where += (where.empty() ? "" : ", ") +
                         fmt::format("{} {} x{}{}",
                                     placement.where.kind == aoc::items::ContainerKind::Backpack ? "backpack"
                                     : placement.where.kind == aoc::items::ContainerKind::Quest  ? "quest storage"
                                                                                                 : "resource bag",
                                     placement.slot, placement.quantity, placement.merged ? " (onto a stack)" : "");
            }
            spdlog::info("[WorldEvent] {} takes {} x{} (q{}) from reward slot {} into {}", who,
                         item_display_name(a.item.variant.item_id), a.item.quantity, a.stack.item.quality, a.slot, where);
        } catch (const std::exception& error) {
            spdlog::warn("[WorldEvent] {}'s take of reward slot {} could not be described: {}", who, a.slot, error.what());
            cs.equipment_restore_sent = false;
        }
    }
    while (!cs.event_reward_slots.empty() && !cs.event_reward_slots.back()) cs.event_reward_slots.pop_back();
    if (left_behind) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[WorldEvent] {} has no room for {} reward stack(s); they stay in the reward window", who,
                     left_behind);
    }
    refresh_item_casts(cs, cs.addr, client_key);
    // Settled, the put-backs done: the runtime settles the take (EventRuntime::settle_take: each run it took from notes
    // their character when it left them none of its reward), and with reward_chest_claimed "hide" the chest of each
    // run it names goes for them now, after the take's replies (the tick would within a world-object tick).
    const auto character_id = character_states_.id_of(client_key);
    const auto gone = dynamic_events_->settle_take(client_key, character_id.value_or(std::string()));
    for (const auto& [actor_id, chest] : dynamic_event_chests_)
        if (gone.count(chest.run)) let_go_of_claimed_dynamic_event_chest(cs, client_key, character_id, chest);
    return true;
}


// ---- the reward stage and the end (the runtime's sink) -----------------------------------------------------------------

/// sink.reward_given: the 240 Adds into the client slots the stacks get (no toast, pkt320), the Adventuring XP at once,
/// the node XP of the node the player stands in (no callout).
void GameServer::dynamic_event_reward_given(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                const aoc::dynamic_events::EventPlayerReward& reward, size_t first_slot) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        spdlog::info("[WorldEvent] {} is given {}'s reward with no character in the world: nothing sent", client_key,
                     run.event->name);
        return;
    }
    const std::string& who = state->identity.name;
    const std::string instigator = emit::CharacterGuidCodec::parse(state->identity.id) ? state->identity.id : "";
    const auto storage = dynamic_event_reward_storage(client_key);
    std::vector<emit::ItemStorageEventWire> adds;
    std::string slots;
    for (size_t i = 0; i < reward.stacks.size(); ++i) {
        const auto& stack = reward.stacks[i];
        const auto item = dynamic_event_reward_item(stack);
        if (!item) continue;
        auto& mapped = cs->event_reward_slots;
        size_t slot = 0;
        while (slot < mapped.size() && mapped[slot]) ++slot;
        if (slot == mapped.size()) mapped.emplace_back();
        mapped[slot] = ClientState::EventRewardSlot{run.id, first_slot + i, stack.guid_hex()};
        adds.push_back(emit::StorageEventReplies::event(emit::ItemStorageEventCodec::EventType::Add, storage,
                                                        static_cast<uint32_t>(slot), *item, item->quantity, instigator));
        slots += (slots.empty() ? "" : ", ") + std::to_string(slot);
    }
    std::string said;
    if (!adds.empty()) {
        const bool exported = export_dynamic_event_reward_storage(*cs, client_key);
        const bool sent = exported && send_controller_rpc(*cs, cs->addr, client_key,
                                                          emit::ItemStorageEventCodec::kClientReceiveBatchedStorageEvents,
                                                          emit::ItemStorageEventCodec::encode_batch(adds))
                                          .has_value();
        said = fmt::format("the 240 with {} stack(s) in reward slot(s) {}{}", adds.size(), slots,
                           sent ? "" : " NOT sent");
    } else {
        said = "no stack";
    }
    const auto adventuring = reward.xp("Adventuring");
    if (adventuring > 0)
        said += "; " + grant_artisan_xp(*state, 0, 0, adventuring, aoc::telemetry::XpSource::Quest);
    for (const auto& x : reward.experience)
        if (x.type != "Adventuring") said += fmt::format("; {} {} not given (no such XP here)", x.type, x.amount);
    if (reward.node_xp > 0) {
        if (!story_settings().node_xp)
            said += fmt::format("; node XP {} not paid (config/story-quests.json node_xp is off)", reward.node_xp);
        else if (earn_node_experience(story_node_here(*cs), reward.node_xp))
            said += fmt::format("; node XP {} to the node {} (no callout: retail showed none)", reward.node_xp,
                                story_node_name(*cs));
        else
            said += fmt::format("; node XP {} not counted (no node where the player stands)", reward.node_xp);
    }
    spdlog::info("[WorldEvent] {} is given {}'s reward (run {}): {}", who, run.event->name, run.id, said);
}


/// sink.reward_unclaimed: the run ended with `stacks` in `client_key`'s store. Each one this connection shows goes out of
/// the reward storage (a Remove, no toast); with `to_backpack` it goes to the bags as a take does.
void GameServer::dynamic_event_reward_unclaimed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                    const std::vector<aoc::dynamic_events::EventRewardStack>& stacks, bool to_backpack) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs) {
        spdlog::info("[WorldEvent] {} left {} reward stack(s) of {} and is not connected: they go with the run",
                     client_key, stacks.size(), run.event->name);
        return;
    }
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const std::string instigator =
        state && emit::CharacterGuidCodec::parse(state->identity.id) ? state->identity.id : std::string();
    const auto storage = dynamic_event_reward_storage(client_key);
    std::vector<aoc::items::ItemInstance> items;
    size_t removed = 0;
    for (const auto& stack : stacks) {
        const auto guid = stack.guid_hex();
        size_t slot = 0;
        while (slot < cs->event_reward_slots.size() &&
               !(cs->event_reward_slots[slot] && cs->event_reward_slots[slot]->run == run.id &&
                 cs->event_reward_slots[slot]->guid == guid))
            ++slot;
        const auto item = dynamic_event_reward_item(stack);
        if (slot < cs->event_reward_slots.size()) {
            cs->event_reward_slots[slot].reset();
            if (item) {
                try {
                    const auto remove = emit::StorageEventReplies::event(
                        emit::ItemStorageEventCodec::EventType::Remove, storage, static_cast<uint32_t>(slot), *item,
                        item->quantity, instigator);
                    send_controller_rpc(*cs, cs->addr, client_key, kClientReceiveStorageEvent,
                                        emit::ItemStorageEventCodec::encode(remove));
                    ++removed;
                } catch (const std::exception& error) {
                    spdlog::warn("[WorldEvent] {}'s reward slot {} could not be emptied: {}", who, slot, error.what());
                }
            }
        }
        if (item) items.push_back(*item);
    }
    while (!cs->event_reward_slots.empty() && !cs->event_reward_slots.back()) cs->event_reward_slots.pop_back();
    std::string said = fmt::format("{} stack(s) out of the reward window", removed);
    if (to_backpack && !items.empty() && state) {
        try {
            aoc::items::EquipmentService::LootResult result;
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Quest}, [&] {
                result = equipment_service().loot_items(state->identity.id, state->identity.class_name,
                                                        kBackpackStorage.capacity, items, &GameServer::random_item_instance_id);
            });
            aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                        result.inventory);
            size_t given = 0;
            for (size_t i = 0; i < items.size() && i < result.placed.size(); ++i) {
                if (result.placed[i].empty()) continue;
                ++given;
                for (const auto& placement : result.placed[i])
                    send_controller_rpc(*cs, cs->addr, client_key, kClientReceiveStorageEvent,
                                        emit::ItemStorageEventCodec::encode(
                                            loot_add_event(*cs, client_key, items[i], placement, instigator)));
            }
            said += fmt::format(", {} given to the bags (reward_unclaimed backpack){}", given,
                                given < items.size() ? fmt::format(", {} lost: no room", items.size() - given) : "");
            refresh_item_casts(*cs, cs->addr, client_key);
        } catch (const std::exception& error) {
            said += fmt::format(", NOT given to the bags: {}", error.what());
        }
    }
    spdlog::info("[WorldEvent] {}'s unclaimed reward of {} (run {}): {}", who, run.event->name, run.id, said);
}
