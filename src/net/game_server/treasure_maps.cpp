// Out-of-line GameServer members of treasure_maps.inl (#356; split as #35 phase B splits the others).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

aoc::features::quests::TreasureMapPersistence& GameServer::treasure_store() {
    if (!treasure_store_)
        treasure_store_ = std::make_unique<aoc::features::quests::TreasureMapPersistence>(
            config_.require_database(), postgres_inventory(), story_catalog(), design_catalogs().definitions);
    return *treasure_store_;
}

GameServer::TreasureOwner& GameServer::treasure_owner(const std::string& character, const std::string& client_key) {
    auto& slot = treasure_owners_[character];
    if (!slot) {
        slot = std::make_unique<TreasureOwner>(*this, character);
        aoc::world::TreasureEntropy entropy;
        entropy.socket_index = [this](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(treasure_dice_); };
        entropy.unit = [this] { return std::uniform_real_distribution<double>(0.0, 1.0)(treasure_dice_); };
        entropy.guid = [] { return new_commission_guid(); };
        auto roller = [this](std::span<const uint64_t> roots, aoc::world::StoryTreasureRarity rarity) {
            if (!stat_design_) throw std::runtime_error("the stat design data is not loaded");
            return aoc::items::roll_treasure_rewards(story_catalog().reward_tables(), design_catalogs().definitions, roots,
                                                     rarity, treasure_dice_, *stat_design_);
        };
        slot->maps = std::make_unique<aoc::world::TreasureMaps>(story_catalog(), slot->sink, std::move(entropy),
                                                                std::move(roller));
    }
    slot->sink.client_key = client_key;
    return *slot;
}

std::vector<aoc::world::TreasureOwnedItem> GameServer::treasure_owned(const aoc::items::InventorySnapshot& snapshot) {
    return aoc::features::quests::treasure_owned_inventory(snapshot, story_catalog(), design_catalogs().definitions);
}

/// The bags to diff a treasure commit against: `after` with only the map's and kit's slots as they were in `before`.
/// A commit settled late then sends just its own removals, not again what the player did meanwhile (#356 review).
aoc::items::InventorySnapshot GameServer::treasure_before(const aoc::items::InventorySnapshot& before,
                                                     const aoc::items::InventorySnapshot& after,
                                                     std::initializer_list<aoc::world::StoryGuid> consumed) {
    const auto mine = [&](const aoc::items::ItemInstance& item) {
        const auto g = aoc::world::commission_guid_of(item.id);
        return g && *g != aoc::world::StoryGuid{} && std::find(consumed.begin(), consumed.end(), *g) != consumed.end();
    };
    auto out = after;
    const auto restore = [&](const auto& from, auto& into) {
        for (const auto& [slot, item] : from)
            if (mine(item)) into[slot] = item;
    };
    restore(before.backpack, out.backpack);
    restore(before.equipment, out.equipment);
    restore(before.quest, out.quest);
    for (const auto& [bag, slots] : before.resource_bags)
        if (const auto at = out.resource_bags.find(bag); at != out.resource_bags.end()) restore(slots, at->second);
    return out;
}

std::optional<GameServer::TreasureHunt> GameServer::treasure_hunt_of(const aoc::items::ItemActivation& activation, uint64_t record) {
    for (const auto id : activation.offered_quests) {
        const auto scope = aoc::world::story_treasure_scope(id);
        if (!scope || scope->map_item != record) continue;
        const auto* quest = story_catalog().quest(id);
        const auto* objective = quest ? quest->objective(scope->objective) : nullptr;
        if (!objective || !objective->treasure_map) continue;
        return TreasureHunt{quest, scope->objective, &*objective->treasure_map};
    }
    return std::nullopt;
}

/// ServerItemUsed of an *OfferQuest map: its hunt's QuestAccept, the map its source. True when the item was a map
/// (whatever happened); false leaves the use to the rest of note_item_use.
bool GameServer::offer_treasure_map(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation,
                        const std::string& name) {
    namespace emit = aoc::protocol::emit;
    if (activation.action != "OfferQuest") return false;
    const std::string& who = state.identity.name;
    const auto hunt = treasure_hunt_of(activation, used.variant.item_id);
    if (!hunt) {
        send_trade_callout(cs, client_key, "This map leads nowhere yet.");
        spdlog::info("[Treasure] {}'s {} offers {} quest(s), none a treasure hunt of design/story-quests.json; nothing "
                     "sent", who, name, activation.offered_quests.size());
        return true;
    }
    if (!hunt->settings->available || !hunt->quest->playable) {
        send_trade_callout(cs, client_key, "This map leads nowhere yet.");
        spdlog::info("[Treasure] {}'s {} offers {}, which cannot be played here ({}); nothing taken", who, name,
                     story_quest_words(hunt->quest->id),
                     hunt->settings->unavailable_reason.empty() ? std::string("not playable")
                                                                : hunt->settings->unavailable_reason);
        return true;
    }
    auto* book = story_book(cs, state);
    if (!book) return true;
    auto player = dialogue_context_for(cs, client_key);
    if (const auto why = book->start_refusal(story_catalog(), *hunt->quest, &player)) {
        send_trade_callout(cs, client_key, *why);
        spdlog::info("[Treasure] {}'s {}: {} is not offered: {}", who, name, story_quest_words(hunt->quest->id), *why);
        return true;
    }
    emit::PlainItemWireState source;
    try {
        source = emit::ItemInstanceCodec::from_owned(used);
        emit::ItemInstanceCodec::encode_plain(source);
    } catch (const std::exception& e) {
        spdlog::warn("[Treasure] {}'s {} cannot be named as its offer's source ({}); nothing sent", who, name, e.what());
        return true;
    }
    if (cs.dialogue.active) close_dialogue(cs, client_key, "a treasure map is read");
    const auto offer = aoc::features::quests::treasure_offer_dialogue(hunt->quest->id, hunt->objective, source);
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, offer, bits)) {
        spdlog::warn("[Treasure] {}'s {} offer could not be sent: the controller channel takes nothing yet", who, name);
        return true;
    }
    cs.dialogue.active = ClientState::DialogueReplication::Active{0, name, 0, "", 0, false};
    cs.dialogue.active->item = used.variant.item_id;
    ClientState::DialogueReplication::Active::Pending pending;
    pending.type = emit::DialogueCodec::kSubQuestAccept;
    pending.quest = hunt->quest->id;
    pending.where = name;
    cs.dialogue.active->pending = pending;
    treasure_offers_[client_key] = TreasureOffer{hunt->quest->id, used.variant.item_id, used.id};
    spdlog::info("[Treasure] {} reads {} ({}): offers {} in a QuestAccept, the map its ItemSource ({} bits)", who, name,
                 used.id, story_quest_words(hunt->quest->id), bits);
    return true;
}

/// Whether answer_story_sub_dialogue's `pending` is a treasure offer's; if so, answers it.
bool GameServer::answer_treasure_offer(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           uint64_t quest_id, bool accept, const std::string& via) {
    const auto it = treasure_offers_.find(client_key);
    if (it == treasure_offers_.end() || it->second.quest != quest_id) return false;
    const auto offer = it->second;
    treasure_offers_.erase(it);
    const std::string& who = state.identity.name;
    if (!accept) {
        close_dialogue(cs, client_key, "the treasure map's offer is declined");
        spdlog::info("[Treasure] {} declines {} ({}); nothing changes", who, story_quest_words(quest_id), via);
        return true;
    }
    close_dialogue(cs, client_key, "the treasure map's offer is accepted");
    const auto refuse = [&](const std::string& said, const std::string& why) {
        send_trade_callout(cs, client_key, said);
        spdlog::info("[Treasure] {} accepts {} ({}): refused, {}; nothing taken", who, story_quest_words(quest_id), via, why);
        return true;
    };
    const auto* quest = story_catalog().quest(quest_id);
    auto* book = story_book(cs, state);
    if (!quest || !book) return refuse("The treasure hunt cannot start now.", "no quest or no book");
    // An earlier accept or abandon left unknown is settled first, so the book below is what the store holds.
    if (!settle_treasure(cs, client_key, state, treasure_owner(state.identity.id, client_key))) return true;
    auto player = dialogue_context_for(cs, client_key);
    if (const auto why = book->start_refusal(story_catalog(), *quest, &player)) return refuse(*why, *why);
    const auto map = aoc::world::commission_guid_of(offer.map_id);
    if (!map) return refuse("The treasure hunt cannot start now.", "the map's instance id is not a GUID");
    const auto& id = state.identity.id;
    const auto loaded = inventory_repository().load(id);
    if (!loaded) return refuse("The treasure hunt cannot start now.", "the bags could not be read");
    const auto& inventory = *loaded;
    std::vector<aoc::world::TreasureOwnedItem> owned;
    try {
        owned = treasure_owned(inventory);
    } catch (const std::exception& ex) {
        return refuse("The treasure hunt cannot start now.", std::string("the bags' maps and kits: ") + ex.what());
    }
    const auto held = std::find_if(owned.begin(), owned.end(), [&](const auto& o) { return o.instance == *map; });
    if (held == owned.end()) return refuse("You no longer carry that map.", "the map is not carried");

    // The quest as a normal start makes it, in a trial book; then bound to the map and stored with it.
    std::vector<aoc::world::StoryGuid> guids;
    for (size_t i = 0; i < quest->objectives.size(); ++i) guids.push_back(new_commission_guid());
    const auto run = story_run(cs, state, &player);
    auto trial = *book;
    auto fx = trial.start(run, *quest, new_commission_guid(), guids, aoc::world::StoryGuid{}, aoc::world::StoryReward{});
    const auto* candidate = trial.find(quest_id);
    if (!candidate) return refuse("The treasure hunt cannot start now.", "the trial start made no instance");
    std::vector<aoc::world::StoryQuestInstance> journal(book->active().begin(), book->active().end());
    auto& owner = treasure_owner(id, client_key);
    aoc::world::TreasureBindingResult bound;
    try {
        bound = owner.maps->bind(*candidate, journal, owned, *map);
    } catch (const std::exception& ex) {
        bound.error = ex.what();
    }
    if (!bound.quest) return refuse("The treasure hunt cannot start now.", "binding: " + bound.error);
    auto stored = treasure_store().commit_accept(id, *bound.quest, *held);
    if (stored.outcome == aoc::world::TreasureCommitResult::Unknown)
        stored = treasure_store().reconcile_accept(id, *bound.quest, *held);
    if (stored.outcome == aoc::world::TreasureCommitResult::Unknown) {
        owner.unsettled_accept.emplace(*bound.quest, *held);
        return refuse("Your treasure map is still being settled.",
                      "the store answers unknown (" + stored.diagnostic + "); settled at the next treasure step");
    }
    if (stored.outcome != aoc::world::TreasureCommitResult::Committed)
        return refuse("The treasure hunt cannot start now.",
                      fmt::format("the store answers {} ({})",
                                  stored.outcome == aoc::world::TreasureCommitResult::Rejected ? "rejected" : "unknown",
                                  stored.diagnostic));
    book->adopt(stored.quest ? *stored.quest : *bound.quest);
    apply_story_effects(cs, client_key, state, *book, fx, via + ", from " + item_display_name(offer.record));
    const auto& t = *book->find(quest_id)->treasure;
    spdlog::info("[Treasure] {} accepts {} ({}): bound to map {} ({}), socket {:#x} in {}, at ({:.0f}, {:.0f}, "
                 "{:.0f}); the marker is centred at ({:.0f}, {:.0f}, {:.0f})", who, story_quest_words(quest_id), via,
                 offer.map_id, aoc::world::story_treasure_rarity_name(t.rarity), t.socket, t.biome,
                 t.socket_position_cm[0], t.socket_position_cm[1], t.socket_position_cm[2], t.marker_center_cm[0],
                 t.marker_center_cm[1], t.marker_center_cm[2]);
    return true;
}

/// Settles this owner's accept or abandon whose store answer was unknown. False when it still is: that one step
/// waits, the unknown is dropped, and the next login restores what the store holds.
bool GameServer::settle_treasure(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                     TreasureOwner& owner) {
    using aoc::world::TreasureCommitResult;
    const std::string& who = state.identity.name;
    const auto& id = state.identity.id;
    const auto words = [](TreasureCommitResult r) {
        return r == TreasureCommitResult::Committed  ? "committed"
               : r == TreasureCommitResult::Rejected ? "rejected"
                                                     : "unknown";
    };
    if (owner.unsettled_accept) {
        const auto quest = owner.unsettled_accept->first;
        const auto stored = treasure_store().reconcile_accept(id, quest, owner.unsettled_accept->second);
        if (stored.outcome == TreasureCommitResult::Unknown) {
            // Asked once more only: a map changed since may keep it unknown for good. The store stays the truth
            // (a duplicate binding is refused there) and the next login restores what it holds.
            send_trade_callout(cs, client_key, "Your treasure hunt could not be confirmed. Log out and back in to restore it.");
            spdlog::warn("[Treasure] {}'s accept of {} is still unknown ({}); left to the next login", who,
                         story_quest_words(quest.quest), stored.diagnostic);
            owner.unsettled_accept.reset();
            return false;
        }
        if (stored.outcome == TreasureCommitResult::Committed)
            if (auto* book = story_book(cs, state)) {
                book->adopt(stored.quest ? *stored.quest : quest);
                size_t bits = 0;
                if (const auto* q = book->find(quest.quest)) send_story_items(cs, client_key, {q}, bits);
            }
        spdlog::info("[Treasure] {}'s unsettled accept of {} settles: {}", who, story_quest_words(quest.quest),
                     words(stored.outcome));
        owner.unsettled_accept.reset();
    }
    if (owner.unsettled_abandon) {
        const auto plan = *owner.unsettled_abandon;
        const auto stored = treasure_store().reconcile_abandon(id, plan);
        if (stored.outcome == TreasureCommitResult::Unknown) {
            send_trade_callout(cs, client_key, "Your treasure hunt could not be confirmed. Log out and back in to restore it.");
            spdlog::warn("[Treasure] {}'s abandon of {} is still unknown ({}); left to the next login", who,
                         story_quest_words(plan.quest.quest), stored.diagnostic);
            owner.unsettled_abandon.reset();
            owner.abandon_before.reset();
            return false;
        }
        if (stored.outcome == TreasureCommitResult::Committed) {
            if (const auto why = owner.maps->cancelled(stored.quest ? *stored.quest : plan.quest))
                spdlog::warn("[Treasure] {}'s cancelled {}: {}", who, story_quest_words(plan.quest.quest), *why);
            treasure_publish(client_key, stored, *owner.abandon_before, plan.quest, "abandons (settled)");
        }
        spdlog::info("[Treasure] {}'s unsettled abandon of {} settles: {}", who, story_quest_words(plan.quest.quest),
                     words(stored.outcome));
        owner.unsettled_abandon.reset();
        owner.abandon_before.reset();
    }
    return true;
}

/// What a committed treasure transaction changed, to memory and to the client: the inventory, the quest, the pile.
void GameServer::treasure_publish(const std::string& client_key, const aoc::features::quests::TreasurePersistenceResult& r,
                      const aoc::items::InventorySnapshot& before, const aoc::world::StoryQuestInstance& planned,
                      const char* what, aoc::world::StoryGuid kit) {
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return;
    const auto& id = state->identity.id;
    if (r.inventory) {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, *r.inventory);
        const auto from = treasure_before(before, *r.inventory,
                                          {planned.treasure ? planned.treasure->map_instance : aoc::world::StoryGuid{}, kit});
        if (!send_consumed_storage_events(*cs, client_key, *state, from, *r.inventory)) cs->equipment_restore_sent = false;
    }
    const auto& final = r.quest ? *r.quest : planned;
    if (auto* book = story_book(*cs, *state)) book->adopt(final);
    const auto* quest = story_catalog().quest(final.quest);
    const std::string title = quest ? quest->title : story_quest_words(final.quest);
    const bool completed = final.status == aoc::world::StoryQuestStatus::Completed;
    const auto [toast, removed, bits] = send_story_quest_end(*cs, client_key, *state, final, title);
    std::string pile = "no pile";
    if (r.pile) {
        const auto actor = register_loot_pile(r.pile->id, r.pile->pile, r.pile->x, r.pile->y, r.pile->z,
                                              r.pile->remaining_seconds, r.pile->yaw, true);
        pile = actor ? fmt::format("pile {} at ({:.0f}, {:.0f}, {:.0f}), up for {:.0f} s", r.pile->id, r.pile->x,
                                   r.pile->y, r.pile->z, r.pile->remaining_seconds)
                     : std::string("a pile that could not be placed (see above)");
    }
    spdlog::info("[Treasure] {} {} {}: {}; {} {}; fields 2, 3 and 4 deletes {} ({} bits)", state->identity.name, what,
                 story_quest_words(final.quest), pile, completed ? "Quest_Toast_Completed" : "Quest_Toast_Abandoned",
                 toast ? "sent" : "not sent", removed ? "sent" : "NOT sent", bits);
}

/// The Excavation Kit's cast, as use_item_cast begins: a dig for one of the character's hunts. True when the item was
/// a kit (whatever happened): the kit's cast does nothing else.
bool GameServer::treasure_dig(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const aoc::items::ItemInstance& kit_item) {
    const uint64_t record = kit_item.variant.item_id;
    bool kit = false;
    for (const auto* quest : story_catalog().quests())
        for (const auto& o : quest->objectives)
            if (o.treasure_map && std::find(o.treasure_map->kit_items.begin(), o.treasure_map->kit_items.end(), record) !=
                                      o.treasure_map->kit_items.end())
                kit = true;
    if (!kit) return false;
    const std::string& who = state.identity.name;
    const auto& id = state.identity.id;
    auto& owner = treasure_owner(id, client_key);
    if (!settle_treasure(cs, client_key, state, owner)) return true;
    const double now = synchronized_seconds();
    if (owner.maps->unknown()) {
        // A dig whose commit was not answered: settle it before any other (no reroll, no second payout). The sink
        // keeps the bags from before that dig, so a late Committed still sends the map's and kit's removal.
        const auto settled = owner.maps->reconcile(now);
        if (settled.outcome == aoc::world::TreasureCommitResult::Unknown) {
            send_trade_callout(cs, client_key, "Your last dig is still being settled.");
            spdlog::warn("[Treasure] {}'s last dig is still unknown ({}); this one waits", who, settled.error);
            return true;
        }
        if (settled.outcome == aoc::world::TreasureCommitResult::Committed) return true;   // that dig, now published
    }
    auto* book = story_book(cs, state);
    if (!book) return true;
    std::vector<const aoc::world::StoryQuestInstance*> hunts;
    for (const auto& q : book->active())
        if (q.treasure && q.treasure->lifecycle != aoc::world::StoryTreasureLifecycle::Cancelled) hunts.push_back(&q);
    if (hunts.empty()) {
        send_trade_callout(cs, client_key, "You have no treasure map to dig for.");
        spdlog::info("[Treasure] {} uses an Excavation Kit with no treasure hunt running; nothing taken", who);
        return true;
    }
    if (!cs.position_current) return true;
    const std::array<double, 3> at{(*cs.position_current)[0], (*cs.position_current)[1], (*cs.position_current)[2]};
    const auto kit_guid = aoc::world::commission_guid_of(kit_item.id);
    if (!kit_guid) return true;
    const auto loaded = inventory_repository().load(id);
    if (!loaded) return true;
    const auto& inventory = *loaded;
    std::vector<aoc::world::TreasureOwnedItem> owned;
    try {
        owned = treasure_owned(inventory);
    } catch (const std::exception& ex) {
        send_trade_callout(cs, client_key, "There is no treasure buried here.");
        spdlog::warn("[Treasure] {}'s dig: refused, the bags' maps and kits cannot be read ({}); nothing taken", who,
                     ex.what());
        return true;
    }
    std::string refused;
    for (const auto* q : hunts) {
        std::optional<std::string> why;
        try {
            why = owner.maps->validate_dig(*q, owned, *kit_guid, at);
        } catch (const std::exception& ex) {
            why = ex.what();
        }
        if (why) {
            if (refused.empty() || why->find("rarity") != std::string::npos) refused = *why;
            continue;
        }
        const auto quest = *q;   // the book's instance changes as it is published
        owner.sink.before = inventory;
        aoc::world::TreasureDigResult dug;
        try {
            if (const auto not_ready = owner.maps->prepare(quest, owned, *kit_guid, at, now,
                                                           aoc::world::LootPile::kDefaultExpirySeconds)) {
                refused = *not_ready;
                break;
            }
            dug = owner.maps->commit(quest, owned, at, now);
        } catch (const std::exception& ex) {
            refused = ex.what();
            break;
        }
        if (dug.outcome == aoc::world::TreasureCommitResult::Committed) return true;   // published by the sink
        send_trade_callout(cs, client_key, dug.outcome == aoc::world::TreasureCommitResult::Unknown
                                               ? "Your dig is being settled; try again in a moment."
                                               : "You cannot dig for that treasure now.");
        spdlog::warn("[Treasure] {}'s dig for {} is {} ({}); nothing published", who, story_quest_words(quest.quest),
                     dug.outcome == aoc::world::TreasureCommitResult::Unknown ? "unknown" : "rejected", dug.error);
        return true;
    }
    // The tooltip's own words for a kit of another rarity (#356 report: "Requires an equal rarity [Excavation Kit]").
    const std::string said = refused.find("rarity") != std::string::npos ? "Requires an equal rarity Excavation Kit."
                             : refused.find("too far") != std::string::npos ? "There is no treasure buried here."
                                                                            : "You cannot dig for that treasure now.";
    send_trade_callout(cs, client_key, said);
    spdlog::info("[Treasure] {} digs at ({:.0f}, {:.0f}, {:.0f}) with an Excavation Kit: refused, {}; nothing taken", who,
                 at[0], at[1], at[2], refused);
    return true;
}

/// abandon_story_quest of a treasure hunt: the map goes with it, in the same transaction. True when `q` was a hunt.
bool GameServer::abandon_treasure_hunt(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::world::StoryQuestInstance& found, const std::string& via) {
    if (!found.treasure) return false;
    const std::string& who = state.identity.name;
    const auto& id = state.identity.id;
    const auto q = found;   // `found` is the book's, which the publish replaces
    auto& owner = treasure_owner(id, client_key);
    if (!settle_treasure(cs, client_key, state, owner)) return true;
    // Settling may have replaced or ended the book's entry `found` named: read it again.
    auto* book = story_book(cs, state);
    const auto* live = book ? book->find(q.quest) : nullptr;
    if (!live || live->instance != q.instance || !live->treasure) return true;
    const auto loaded = inventory_repository().load(id);
    if (!loaded) {
        send_trade_callout(cs, client_key, "This treasure hunt cannot be abandoned now.");
        spdlog::warn("[Treasure] {} asks to abandon {} ({}): refused, the bags could not be read", who,
                     story_quest_words(q.quest), via);
        return true;
    }
    const auto& inventory = *loaded;
    aoc::world::TreasureAbandonResult plan;
    try {
        plan = owner.maps->abandon(q, treasure_owned(inventory));
    } catch (const std::exception& ex) {
        plan.error = ex.what();
    }
    const auto keep = [&](const std::string& why, const char* said = "This treasure hunt cannot be abandoned now.") {
        send_trade_callout(cs, client_key, said);
        size_t bits = 0;
        send_story_items(cs, client_key, {live}, bits);
        spdlog::info("[Treasure] {} asks to abandon {} ({}): refused, {}", who, story_quest_words(q.quest), via, why);
        return true;
    };
    if (!plan.plan) return keep(plan.error);
    auto stored = treasure_store().commit_abandon(id, *plan.plan);
    if (stored.outcome == aoc::world::TreasureCommitResult::Unknown)
        stored = treasure_store().reconcile_abandon(id, *plan.plan);
    if (stored.outcome == aoc::world::TreasureCommitResult::Unknown) {
        owner.unsettled_abandon = *plan.plan;
        owner.abandon_before = inventory;
    }
    if (stored.outcome != aoc::world::TreasureCommitResult::Committed)
        return keep(fmt::format("the store answers {} ({})",
                                stored.outcome == aoc::world::TreasureCommitResult::Rejected ? "rejected" : "unknown",
                                stored.diagnostic),
                    // The map is not in the bags but exists elsewhere (a warehouse, mail, a listing): abandoning it away would let it be read again.
                    stored.map_stored_elsewhere ? "Bring the treasure map back to your bags to abandon this hunt."
                                                : "This treasure hunt cannot be abandoned now.");
    if (const auto why = owner.maps->cancelled(stored.quest ? *stored.quest : plan.plan->quest))
        spdlog::warn("[Treasure] {}'s cancelled {}: {}", who, story_quest_words(q.quest), *why);
    treasure_publish(client_key, stored, inventory, plan.plan->quest, ("abandons (" + via + ")").c_str());
    return true;
}
