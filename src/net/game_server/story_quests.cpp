// Out-of-line GameServer members split from story_quests.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/party_quest_loot.h"
#include "features/destinies/data/destiny_travel.h"

// Included inside GameServer (game_server.h), after starter_npcs.inl.
//
// The starting areas' story quests (docs/starter-quests.md "Story quests"),
// run the way the commissions are (commissions.inl): design/story-quests.json
// (world/story_quest_catalog.h), the rules in world/story_quest_state.h, the
// wire the QuestConsumerComponent's fields 2, 3 and 4 as the commissions'
// and field 5 for the givers' markers, the store migration 45
// (storage/postgres/story_quest_store.h).
//
// * A zone of influence grants its LocationQuests on entering it: the
//   heartbeat reads the ZOI the character stands in off the client's own
//   area map (design/creature-zones.json, as a creature's loot does) and
//   starts each quest whose ActivationRule passes -- 1400 Welcome to Verra in
//   the Ruins of Aela (its rule, WelcomeToVerra <= 0, and its OnStart action,
//   WelcomeToVerra = 1, make it once a character), 1401 at the Divine Gate.
// * F on a starting-area character (starter_npcs.inl) opens, before its
//   greeting, what a quest has for it: a talk objective whose source it is,
//   else a quest it offers whose rule passes -- the dynamic node, shown in
//   the greeting's stead with its choices marked Objective (6) or QuestOffer
//   (7). A node's OnEnter actions run as it shows (Bronsen's Meet_2 completes
//   his objective), a choice's as it is taken; an AcceptQuest node shows as
//   a QuestAccept sub-dialogue with the quest's preview and its rolled
//   reward, a Confirmation node ("Continue to Lionhold?") as a Confirmation;
//   the 834 SubDialogue that answers either names no node, and is taken for
//   the one queued (dialogue.inl).
// * Kills count for Kill objectives by the creature's spawn record (as the
//   commissions'), and roll a Collect objective's quest-item drops; setting
//   home at an Emberspring moves an Interact objective waiting there; the
//   heartbeat moves GoTo and Collect objectives.
// * Every step is stored, sent (fields 2 and 4, field 3 for the markers of
//   the objectives that count and show) and logged "[Quest] ...". A reward
//   table is rolled by the client's rules and its items go where they belong
//   (a resource into a worn resource bag, the rest into the backpack, the
//   236 Adds with "Acquired"), its XP to Adventuring. A completed quest pays
//   the reward it began with, shows Quest_Toast_Completed and leaves the
//   journal; 374 abandons one that may be abandoned.
// * Each character that offers the player a quest now carries the client's
//   quest-giver marker (field 5, QuestGiverInfos; settle_story_givers).
// * `!quest` (docs/chat-commands.md).

aoc::storage::pg::StoryQuestStore& GameServer::story_store() {
    if (!story_store_) story_store_.emplace(config_.require_database());
    return *story_store_;
}

   // queue_story_sub_dialogue's own nesting

const aoc::world::StoryQuestCatalog& GameServer::story_catalog() {
    return catalogs_.story_quest_catalog(config_.design_directory);
}


/// config/story-quests.json, read again whenever it changes.
const aoc::world::StorySettings& GameServer::story_settings() {
    // The file is looked at once in two seconds, not at every heartbeat.
    const auto now = std::chrono::steady_clock::now();
    if (story_settings_ && now < story_settings_checked_ + std::chrono::seconds(2)) return *story_settings_;
    story_settings_checked_ = now;
    const auto path = aoc::util::resolve_config_file("story-quests.json");
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (story_settings_ && stamp == story_settings_written_) return *story_settings_;
    story_settings_written_ = stamp;
    try {
        story_settings_ = aoc::world::StorySettings::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Quest] {} could not be read ({}); {}", path.string(), ex.what(),
                     story_settings_ ? "the switches read before stay" : "the defaults apply");
        if (!story_settings_) story_settings_.emplace();
        return *story_settings_;
    }
    const auto& s = *story_settings_;
    const auto on = [](bool b) { return b ? "on" : "off"; };
    spdlog::info("[Quest] Story quests {}; zone grants {}, unplayable offers {}, choice types {}, QuestAccept "
                 "sub-dialogue {}, Confirmation sub-dialogue {}, map markers {}, quest drops {} (on the corpse {}, for the party {}), "
                 "quest objects {} (of the inferred classes {}), inferred offers {}, unplaced rewards refused {}, "
                 "QuestComplete sub-dialogue {} (the next part after it {}), node XP {}, quest-giver markers {}, "
                 "starting-zone spawns {}, whole starter slots {}, side quests {} ({})",
                 on(s.story_quests), on(s.zone_grants), on(s.offer_unplayable), on(s.dynamic_choice_types),
                 on(s.accept_sub_dialogue), on(s.confirmation_sub_dialogue), on(s.map_markers), on(s.quest_drops),
                 on(s.corpse_quest_drops), on(s.party_quest_loot), on(s.quest_objects), on(s.inferred_quest_objects), on(s.inferred_offers),
                 on(s.refuse_unplaced_rewards),
                 on(s.completion_sub_dialogue), on(s.continue_after_completion), on(s.node_xp), on(s.quest_giver_markers),
                 on(s.starting_zone_spawns), on(s.whole_starter_slots), on(s.side_quests), path.string());
    return s;
}


/// design/starting-zones.json, read once (world/starting_zones.h); DesignLibrary holds it.
const aoc::world::StartingZoneCatalog& GameServer::starting_zones() {
    return catalogs_.starting_zones(config_.design_directory);
}


/// Where a character with no checkpoint begins: a start of the starting area
/// its creation picked (CreateCharacterInfo field 5; world/starting_zones.h)
/// -- the Divine Gate hall for the Anvils, the Aela Gateway for the
/// Riverlands -- when starting_zone_spawns is on. None, and the configured
/// spawn stands, when it is off or the blob names no area this server knows.
/// The rule is aoc::world::starting_zone_start (world/starting_zone_start.h);
/// this reads the blob for it, says what it found and makes a position of the
/// start. The catalog is asked before the switch is looked at, so with the
/// switch and the collision both off the file is read at the first login.
std::optional<aoc::net::CharacterPosition> GameServer::starting_zone_spawn(const std::string& character_id) {
    const auto begins = aoc::world::starting_zone_start(
        starting_zones(), story_settings().starting_zone_spawns, character_id,
        [this, &character_id] { return character_repository_.create_info_of(character_id); });
    using Outcome = aoc::world::StartingZoneStart::Outcome;
    switch (begins.outcome) {
    case Outcome::Off:
    case Outcome::NoZones:
        break;
    case Outcome::Unreadable:
        spdlog::warn("[Position] {}'s creation blob could not be read ({}); the configured spawn stands",
                     character_id, begins.error);
        break;
    case Outcome::NoPick:
        spdlog::info("[Position] {}'s creation names no starting area; the configured spawn stands", character_id);
        break;
    case Outcome::UnknownPick:
        spdlog::warn("[Position] {} picked the starting area \"{}\", which design/starting-zones.json does not "
                     "name; the configured spawn stands", character_id, begins.picked);
        break;
    case Outcome::Start:
        spdlog::info("[Position] {} begins in {} (picked \"{}\"): one of the {} starts of {}, ({:.0f}, {:.0f}, {:.0f}) cm",
                     character_id, begins.zone->name, begins.picked, begins.zone->starts.size(),
                     begins.zone->player_starts_name, begins.start->x, begins.start->y, begins.start->z);
        return aoc::net::CharacterPosition{begins.start->x, begins.start->y, begins.start->z};
    }
    return std::nullopt;
}


/// "RVR_FTUE_QST_1400_WelcomeToVerra \"Welcome to Verra\"".
std::string GameServer::story_quest_words(uint64_t quest) {
    const auto* q = story_catalog().quest(quest);
    return q ? fmt::format("{} \"{}\"", q->name, q->title) : fmt::format("quest {:#x}", quest);
}


/// This connection's character's story quests: read from the store the
/// first time (a failed read is tried again 30 s later). Null while they
/// cannot be read.
aoc::world::StoryQuestBook* GameServer::story_book(ClientState& cs, const aoc::world::CharacterSnapshot& state) {
    const auto& id = state.identity.id;
    if (cs.story_quests_of == id) return &story_books_[id];
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.story_retry) return nullptr;
    aoc::storage::pg::StoryQuestStore::Loaded loaded;
    try {
        loaded = story_store().load(id);
    } catch (const std::exception& ex) {
        cs.story_retry = now + std::chrono::seconds(30);
        spdlog::warn("[Quest] {}'s story quests could not be read ({}); tried again in 30 s", state.identity.name,
                     ex.what());
        return nullptr;
    }
    auto& book = story_books_[id];
    book.restore(std::move(loaded.quests), std::move(loaded.variables));
    book.reconcile_revealed_turn_ins(story_catalog());
    cs.story_quests_of = id;
    for (const auto& q : book.active())
        spdlog::info("[Quest] {}'s quest is back (character_story_quests): {}, {}", state.identity.name,
                     story_quest_words(q.quest), story_objectives_text(q));
    std::string done, vars;
    for (const auto& [quest, at] : book.completed()) done += (done.empty() ? "" : ", ") + story_quest_words(quest);
    for (const auto& [name, value] : book.variables()) vars += fmt::format("{}{}={}", vars.empty() ? "" : ", ", name, value);
    spdlog::info("[Quest] {}'s story quests read: {} running, {} completed ({}), variables {}", state.identity.name,
                 book.active().size(), book.completed().size(), done.empty() ? "none" : done,
                 vars.empty() ? "none" : vars);
    // The sets the running quests have turned on are in memory only: a restart took them (world/quest_spawns.h "Restore").
    quest_spawns_restore(state.identity.name, state.identity.id, book);
    return &book;
}


/// "Clear the path of Wretched Goblins 3/5 (active); Check in with ...
/// (hidden)" -- where each objective stands, for the log.
std::string GameServer::story_objectives_text(const aoc::world::StoryQuestInstance& q) {
    const auto* quest = story_catalog().quest(q.quest);
    std::string out;
    for (const auto& s : q.objectives) {
        const auto* o = quest ? quest->objective(s.objective) : nullptr;
        std::string state = s.succeeded ? "succeeded" : s.failed ? "failed" : s.active ? "active" : "not active";
        if (s.hidden) state += ", hidden";
        out += fmt::format("{}{} {}/{} ({})", out.empty() ? "" : "; ", o ? (o->text.empty() ? o->name : o->text)
                                                                       : fmt::format("{:#x}", s.objective),
                           s.count, o ? o->target() : 1, state);
    }
    return out;
}


void GameServer::store_story_quest(const aoc::world::CharacterSnapshot& state, const aoc::world::StoryQuestInstance& q) {
    try {
        story_store().save(state.identity.id, q);
    } catch (const std::exception& ex) {
        spdlog::warn("[Quest] {}'s {} could not be stored ({}); it lasts until the server stops",
                     state.identity.name, story_quest_words(q.quest), ex.what());
    }
}


/// What the book runs with for this character: the design data, the time,
/// the player a rule asks about, GUIDs and a quest's reward.
aoc::world::StoryRun GameServer::story_run(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                               const aoc::world::DialogueContext* player) {
    aoc::world::StoryRun run{story_catalog(), synchronized_seconds(), player, {}, {}};
    run.new_guid = [] { return new_commission_guid(); };
    const int32_t level = static_cast<int32_t>(state.identity.level);
    run.roll_reward = [this, level](const aoc::world::StoryQuest& quest) { return roll_story_reward(quest, level); };
    run.node = story_node_here(cs);
    run.character = state.identity.id;   // whose instanced spawn sets an ActivateSpawns of this book names (world/quest_spawns.h)
    return run;
}


/// The city node of the zone of influence the character stands in: a quest
/// started now takes it as its NodeId (pkt476's 1113, Bonfire's). 0 where
/// no zone is painted or its position is not known.
uint64_t GameServer::story_node_here(const ClientState& cs) {
    if (!cs.position_current) return 0;
    const auto& at = *cs.position_current;
    return zone_node_at(at[0], at[1], at[2]);
}


/// The city node of the zone of influence the point (x, y, z), in centimetres, lies in: the zone painted there
/// (creature_loot().zone_at), then the node the story catalog gives it. 0 where no zone is painted or no node owns it.
/// Also what the freehold estates ask for the node whose level a purchase needs (FreeholdRelay::node_level_at).
uint64_t GameServer::zone_node_at(double x, double y, double z) {
    const auto& loot = creature_loot();
    if (!loot.has_zone_maps()) return 0;
    return story_catalog().node_of_zoi(loot.zone_at(x, y, z).zoi_id);
}


/// A quest's own reward, rolled for a player of `player_level`.
aoc::world::StoryReward GameServer::roll_story_reward(const aoc::world::StoryQuest& quest, int32_t player_level) {
    ensure_stat_design();
    const auto rolled = aoc::world::story_roll(story_catalog().reward_tables(), &design_catalogs().definitions,
                                               stat_design_.get(), quest.rewards, quest.level, player_level,
                                               story_dice_, story_catalog().glint_tiers(),
                                               story_settings().node_xp ? story_settings().node_xp_amount : 0);
    for (const auto& note : rolled.notes) spdlog::info("[Quest] {}'s reward: {}", quest.name, note);
    return rolled.reward;
}


/// "Certificate_T1_Glint x3, Adventuring 520" -- a reward, for the log.
std::string GameServer::story_reward_text(const aoc::world::StoryReward& reward) {
    std::string out;
    for (const auto& i : reward.items)
        out += fmt::format("{}{} x{}", out.empty() ? "" : ", ", item_display_name(i.item), i.quantity);
    for (const auto& x : reward.experience) out += fmt::format("{}{} {}", out.empty() ? "" : ", ", x.type, x.amount);
    if (reward.node_xp) out += fmt::format("{}node XP {}", out.empty() ? "" : ", ", reward.node_xp);
    return out.empty() ? std::string("nothing") : out;
}


/// Hands a reward over: each item where it belongs (the 236 Adds with
/// "Acquired"), the Adventuring XP. What happened, for the log; an item that
/// does not fit (a resource with no worn resource bag, a full backpack, a
/// crate when one is carried) is said and the rest still given.
/// `source`, when set, is where the reward came from, and the drop log is told what was GIVEN: an item that is not ("NOT given") was never created.
/// The item ledger's reason is the source's kind (arrival_reason); with none, `otherwise` (a quest's reward unless the caller says what else it is: a kill's
/// quest drops that were told to the drop log already, so they carry no source, pass quest_drop).
std::string GameServer::give_story_reward(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                              const aoc::world::StoryReward& reward, std::optional<aoc::drop_log::DropSource> source,
                              aoc::storage::pg::ItemReason otherwise) {
    std::string said;
    std::vector<aoc::world::StoryRewardItem> given;
    const auto back_full = aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::BackFull);
    const aoc::storage::pg::ItemTag tag{source ? aoc::drop_log::arrival_reason(source->kind) : otherwise};
    for (const auto& item : reward.items) {
        const bool crate = item_goes_on_back(item.item);
        const auto failed = crate ? give_story_crate(cs, client_key, state, item.item, item.quantity, item.quality, tag)
                                  : give_recipe_stacks(cs, client_key, item.item, item.quantity, item.quality, tag);
        said += fmt::format("{}{} x{} {}", said.empty() ? "" : ", ", item_display_name(item.item), item.quantity,
                            failed.empty() ? "given" : "NOT given (" + failed + ")");
        if (failed.empty()) {
            given.push_back(item);
            continue;
        }
        // A crate with one on the back already: ICD_CargoActor's own words, as they are. Any other reason a crate
        // does not go onto the back is the server's, not the player's: said in the log too.
        if (crate && failed != back_full)
            spdlog::warn("[Quest] {}'s {} could not be put on the back: {}", state.identity.name,
                         item_display_name(item.item), failed);
        send_trade_callout(cs, client_key,
                           crate && failed == back_full ? failed
                                                        : item_display_name(item.item) + " could not be given: " + failed);
    }
    if (source && drop_log_.running()) drop_log_.record(source->kind, state.identity.id, source->id, source->name, aoc::drop_log::items_of(given));
    const auto adventuring = reward.xp("Adventuring");
    if (adventuring > 0) said += (said.empty() ? "" : "; ") + grant_artisan_xp(state, 0, 0, adventuring, aoc::telemetry::XpSource::Quest);
    for (const auto& x : reward.experience)
        if (x.type != "Adventuring") said += fmt::format("{}{} {} not given (no such XP here)", said.empty() ? "" : "; ",
                                                         x.type, x.amount);
    if (reward.node_xp && story_settings().node_xp) {
        const auto node_xp = node_xp_for_player(reward.node_xp, client_key);
        earn_node_experience(story_node_here(cs), node_xp);
        const bool line = send_node_experience_callout(cs, client_key, story_node_name(cs), node_xp);
        said += fmt::format("{}node XP {} ({})", said.empty() ? "" : "; ", node_xp,
                            line ? "the PlayerNodeExperience line sent" : "its line could not be sent");
    }
    return said.empty() ? std::string("nothing") : said;
}


/// A quest crate's FItemInstance CrateGuid and NodeGuidPurchasedFrom: a GUID of its own and no node, as
/// !givecrate's construction crate has (trading.inl) -- every crate the server makes carries a GUID, which a
/// dropped one's pick-up payload names. Inferred: retail's quest-crate Add is not captured
/// (docs/starter-quests.md 9.4 "The quest crates").
aoc::items::CrateOrigin GameServer::story_crate_origin() { return aoc::items::CrateOrigin{random_item_instance_id(), 0}; }


/// A crate a quest hands over goes onto the back, never into the bags
/// (docs/starter-quests.md 9.4 "The quest crates": 1035's, 1100's, 1101's,
/// 1102's and 1103's, equip slot 53 alone), as !givecrate puts one there:
/// stored, the equipment sync (on the back, half speed), the Add naming slot
/// 53, the traders' Sell Crate. The reason when it cannot -- one is carried
/// already: ICD_CargoActor's "Cannot pickup crate.  Only one crate may be
/// carried." (crate_pickup_callout); a second of the same grant finds the
/// back taken by the first. `tag` is the item ledger's.
std::string GameServer::give_story_crate(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             uint64_t item, uint32_t quantity, uint32_t quality, const aoc::storage::pg::ItemTag& tag) {
    for (uint32_t i = 0; i < quantity; ++i) {
        aoc::items::EquipmentService::SlotGrant grant;
        try {
            const auto held = inventory_repository().load(state.identity.id);
            if (held && held->equipment.contains(aoc::items::EquipSlot::CargoHold))
                return std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::BackFull));
            grant = postgres_inventory().with_reason(tag, [&] {
                return equipment_service().grant_equipped(state.identity.id, state.identity.class_name,
                                                          kBackpackStorage.capacity, item,
                                                          aoc::items::EquipSlot::CargoHold, quality, story_crate_origin(),
                                                          &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        } catch (const std::exception& ex) {
            return ex.what();
        }
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state.identity.id,
                                                                                                     grant.inventory);
        // The crate's Add is bracketed by the Drop Crate button (INFERRED from the node pack and the pickup, docs/trading.md "The Drop Crate button"; retail's quest-crate Add is not captured).
        if (!bracket_crate_add(cs, cs.addr, client_key, state.identity.id, [&] { return send_trade_storage_events(cs, cs.addr, client_key, state, grant.before, grant.inventory); }).added)
            cs.equipment_restore_sent = false;
        sync_trader_sell_crate(cs, client_key, trader_back_of(grant.inventory));
    }
    return {};
}


// ---- the QuestConsumerComponent -------------------------------------------------------------------------

/// Field 3's ReplicationID of an objective's markers.
uint32_t GameServer::story_marker_id(ClientState& cs, const aoc::world::StoryGuid& objective_instance) {
    const auto key = "objective:" + aoc::world::commission_guid_hex(objective_instance);
    const auto it = cs.quests.ids.find(key);
    if (it != cs.quests.ids.end()) return it->second;
    return cs.quests.ids[key] = cs.quests.next_id++;
}


/// Fields 2, 3 and 4 for `changed` (whole items) in one block: each quest's
/// FNarrativeQuestInstance and its variables, and field 3's changes -- the
/// markers of each objective that counts and shows added once, those of one
/// that no longer does deleted.
bool GameServer::send_story_items(ClientState& cs, const std::string& client_key,
                      const std::vector<const aoc::world::StoryQuestInstance*>& changed, size_t& bits,
                      std::string* markers_said) {
    namespace emit = aoc::protocol::emit;
    const auto& catalog = story_catalog();
    const bool map = story_settings().map_markers;
    emit::QuestFastArray<emit::QuestInstanceWire> quests;
    emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
    emit::QuestFastArray<emit::QuestVariablesWire> variables;
    quests.base_key = static_cast<int32_t>(cs.quests.cache_key);
    quests.array_key = cs.quests.cache_key + 1;
    markers.base_key = static_cast<int32_t>(cs.quests.markers_key);
    markers.array_key = cs.quests.markers_key + 1;
    variables.base_key = static_cast<int32_t>(cs.quests.variables_key);
    variables.array_key = cs.quests.variables_key + 1;
    std::vector<std::pair<uint32_t, std::string>> added;
    for (const auto* q : changed) {
        const auto* quest = catalog.quest(q->quest);
        if (!quest) continue;
        const auto id = quest_replication_id(cs, q->instance);
        quests.changed.push_back({id, aoc::world::story_quest_wire(*q, *quest, catalog.types(),
                                                                   &design_catalogs().definitions)});
        variables.changed.push_back({id, aoc::world::story_variables_wire(*q, *quest)});
        for (const auto& s : q->objectives) {
            const auto* o = quest->objective(s.objective);
            if (!o) continue;
            const auto marker = story_marker_id(cs, s.instance);
            const bool shown = map && aoc::world::story_marker_shown(*q, *quest, s.objective);
            const bool held = cs.quests.marker_ids.count(marker) > 0;
            if (shown && !held) {
                markers.changed.push_back({marker, aoc::world::story_marker_wire(*q, *quest, s.objective)});
                added.push_back({marker, o->text.empty() ? o->name : o->text});
            } else if (!shown && held) {
                markers.deleted.push_back(marker);
            }
        }
    }
    const auto f2 = emit::QuestCodec::quest_cache(quests);
    const auto f3 = emit::QuestCodec::marker_cache(markers);
    const auto f4 = emit::QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields{{emit::QuestCodec::kQuestCacheField, &f2}};
    const bool with_markers = !markers.changed.empty() || !markers.deleted.empty();
    if (with_markers) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
    fields.push_back({emit::QuestCodec::kVariablesField, &f4});
    if (!send_quest_fields(cs, client_key, fields, bits)) return false;
    cs.quests.cache_key += 1;
    cs.quests.variables_key += 1;
    if (with_markers) {
        cs.quests.markers_key += 1;
        for (const auto& [marker, name] : added) cs.quests.marker_ids.insert(marker);
        for (const auto marker : markers.deleted) cs.quests.marker_ids.erase(marker);
        if (markers_said) {
            for (const auto& [marker, name] : added) *markers_said += fmt::format("{}\"{}\" on the map", markers_said->empty() ? "" : ", ", name);
            if (!markers.deleted.empty())
                *markers_said += fmt::format("{}{} marker(s) off the map", markers_said->empty() ? "" : ", ",
                                             markers.deleted.size());
        }
    }
    return true;
}


/// A quest's deletes from fields 2 and 4, and its objectives' markers from
/// field 3 (as a completed commission's, pkt575).
bool GameServer::send_story_removed(ClientState& cs, const std::string& client_key, const aoc::world::StoryQuestInstance& q,
                        size_t& bits) {
    namespace emit = aoc::protocol::emit;
    bits = 0;
    cs.story_givers_dirty = true;  // a giver may offer again, or the next quest
    const auto key = aoc::world::commission_guid_hex(q.instance);
    const auto it = cs.quests.ids.find(key);
    if (it == cs.quests.ids.end()) return true;  // the client never held it
    emit::QuestFastArray<emit::QuestInstanceWire> quests;
    emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
    emit::QuestFastArray<emit::QuestVariablesWire> variables;
    quests.base_key = static_cast<int32_t>(cs.quests.cache_key);
    quests.array_key = cs.quests.cache_key + 1;
    quests.deleted = {it->second};
    markers.base_key = static_cast<int32_t>(cs.quests.markers_key);
    markers.array_key = cs.quests.markers_key + 1;
    variables.base_key = static_cast<int32_t>(cs.quests.variables_key);
    variables.array_key = cs.quests.variables_key + 1;
    variables.deleted = {it->second};
    for (const auto& s : q.objectives) {
        const auto marker = cs.quests.ids.find("objective:" + aoc::world::commission_guid_hex(s.instance));
        if (marker != cs.quests.ids.end() && cs.quests.marker_ids.count(marker->second))
            markers.deleted.push_back(marker->second);
    }
    const auto f2 = emit::QuestCodec::quest_cache(quests);
    const auto f3 = emit::QuestCodec::marker_cache(markers);
    const auto f4 = emit::QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields{{emit::QuestCodec::kQuestCacheField, &f2}};
    if (!markers.deleted.empty()) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
    fields.push_back({emit::QuestCodec::kVariablesField, &f4});
    if (!send_quest_fields(cs, client_key, fields, bits)) return false;
    cs.quests.cache_key += 1;
    cs.quests.variables_key += 1;
    if (!markers.deleted.empty()) {
        cs.quests.markers_key += 1;
        for (const auto marker : markers.deleted) cs.quests.marker_ids.erase(marker);
    }
    cs.quests.ids.erase(it);
    return true;
}


// ---- carrying out what the book did ---------------------------------------------------------------------

/// After any operation on the book: the log, the rewards the operation
/// handed out, the quests that ended paid and taken off the journal, the
/// started ones toasted, the changed ones stored and sent, the variables
/// stored.
void GameServer::apply_story_effects(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         aoc::world::StoryQuestBook& book, aoc::world::StoryEffects& fx, const std::string& via) {
    const auto& catalog = story_catalog();
    const std::string& who = state.identity.name;
    // What the givers offer may have changed: their markers are asked again
    // at the next heartbeat (settle_story_givers).
    cs.story_givers_dirty = true;
    for (const auto& line : fx.said) spdlog::info("[Quest] {} ({}): {}", who, via, line);
    // An objective's rewards, a GrantItem's and a dialogue's GiveItems, rolled
    // now -- unless given already, in one stored step with the quest's start
    // or its completion (`story_grants_given_`).
    bool items_given = false;
    for (const auto& grant : fx.grants) {
        if (const auto ahead = story_grants_given_.find(
                std::make_tuple(state.identity.id, grant.quest, grant.objective, grant.table));
            ahead != story_grants_given_.end()) {
            story_grants_given_.erase(ahead);
            const auto* table = catalog.reward_tables().find(grant.table);
            spdlog::info("[Quest] {}'s {} ({:#x}, for {}) was given already, with the rest", who,
                         table ? table->name : std::string("table"), grant.table, grant.why);
            continue;
        }
        const auto* quest = catalog.quest(grant.quest);
        const int32_t level = quest ? quest->level : 1;
        ensure_stat_design();
        const auto rolled = aoc::world::story_roll(catalog.reward_tables(), &design_catalogs().definitions,
                                                   stat_design_.get(), {grant.table}, level,
                                                   static_cast<int32_t>(state.identity.level), story_dice_,
                                                   story_catalog().glint_tiers(),
                                                   story_settings().node_xp ? story_settings().node_xp_amount : 0);
        for (const auto& note : rolled.notes) spdlog::info("[Quest] {}: {}: {}", who, grant.why, note);
        const auto* table = catalog.reward_tables().find(grant.table);
        spdlog::info("[Quest] {} is given {} ({} {:#x}, for {}): {}", who, story_reward_text(rolled.reward),
                     table ? table->name : std::string("table"), grant.table, grant.why,
                     give_story_reward(cs, client_key, state, rolled.reward,
                                       aoc::drop_log::DropSource{aoc::drop_log::Kind::Quest, table ? table->name : std::string("table"), grant.why}));
        items_given = items_given || !rolled.reward.items.empty();
    }
    // A RemoveItem action's items, taken back -- and a quest's own as it leaves
    // the journal (story_quest_items_leave), before the journal's deletes go,
    // as retail's 236 Remove came ahead of them. They go after every grant
    // above (and after those run_story_dialogue_actions paid ahead), so an item
    // a grant of this same step gives and a quest leaving in it lists would be
    // given and taken straight back. No quest's data does that today: none
    // lists an item another quest's tables give, none that repeats lists one,
    // and none gives its own as it completes or fails (test_story_quests holds
    // it). A quest that ever does needs this order looked at first.
    for (const auto& remove : fx.removes)
        spdlog::info("[Quest] {} ({}): {} {}{}: {}", who, via, remove.why, item_display_name(remove.item),
                     remove.all ? " (all)" : fmt::format(" x{}", remove.quantity),
                     take_story_items(cs, client_key, state, remove.item, remove.quantity, remove.all, remove.why));
    for (const auto& text : fx.toasts) send_trade_callout(cs, client_key, text);
    // The population sets an ActivateSpawns or DeactivateSpawns names, in the order the actions ran: what stands for
    // them is world/quest_spawns.h's, the character's own where the objective is instanced. The relay honours the
    // owner: a character's own creature and object are that character's alone (quest_spawns.inl).
    for (const auto& spawn : fx.spawns) spdlog::info("[Quest] {} ({}): {}", who, spawn.why, quest_spawn_run(spawn));
    // The alignments an AssignAlignment or UnassignAlignment of a dialogue's NPC puts on the creature or takes from it:
    // world/creature_alignments.h's, the creature's for every player (creature_alignments.inl).
    for (const auto& change : fx.alignments)
        spdlog::info("[Quest] {} ({}): {}", who, change.why, creature_alignment_run(change));
    // What the quest objects in sight show this player may have changed.
    if (!fx.changed.empty() || !fx.variables.empty()) cs.quest_objects_dirty = true;
    // The quests that ended: paid, toasted, taken off the journal, stored.
    std::vector<aoc::world::StoryQuestInstance> ended;
    book.take_ended(ended);
    for (const auto& q : ended) {
        const auto* quest = catalog.quest(q.quest);
        const std::string title = quest ? quest->title : story_quest_words(q.quest);
        std::string paid = "nothing (it failed)";
        // Paid as its completion was accepted, when that went through a talk
        // (run_story_dialogue_actions); else (a GM's !quest done) now.
        // Paid ahead, the reward was told to the drop log with the grants that paid it (give_story_grants_whole); otherwise it is given, and told, here.
        if (q.status == aoc::world::StoryQuestStatus::Completed)
            paid = story_reward_text(q.reward) + ": " +
                   (story_paid_ahead_.erase(aoc::world::commission_guid_hex(q.instance))
                        ? std::string("paid as it completed")
                        : give_story_reward(cs, client_key, state, q.reward,
                                            aoc::drop_log::DropSource{aoc::drop_log::Kind::Quest, fmt::format("{:#x}", q.quest), title}));
        store_story_quest(state, q);
        const auto [toast, removed, bits] = send_story_quest_end(cs, client_key, state, q, title);
        spdlog::info("[Quest] {} {} {} ({}): reward {}; {} {}; fields 2, 3 and 4 deletes {} ({} bits)", who,
                     q.status == aoc::world::StoryQuestStatus::Completed ? "completes" : "fails",
                     story_quest_words(q.quest), via, paid,
                     q.status == aoc::world::StoryQuestStatus::Completed ? "Quest_Toast_Completed" : "the toast",
                     toast ? "sent" : "not sent", removed ? "sent" : "NOT sent", bits);
    }
    for (const auto quest : fx.started) {
        const auto* q = catalog.quest(quest);
        const auto* running = book.find(quest);
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, aoc::telemetry::Milestone::QuestStart, {}, 0, 0, 0, quest);
        const bool toast = q && running && send_quest_toast(cs, client_key, q->title, "Quest_Toast_Started",
                                                            commission_catalog().toasts().started);
        spdlog::info("[Quest] {} starts {} ({}): instance {}, reward {}; Quest_Toast_Started {}", who,
                     story_quest_words(quest), via,
                     running ? aoc::world::commission_guid_hex(running->instance) : std::string("-"),
                     running ? story_reward_text(running->reward) : std::string("-"), toast ? "sent" : "not sent");
    }
    std::vector<const aoc::world::StoryQuestInstance*> send;
    for (const auto quest : fx.changed)
        if (const auto* q = book.find(quest)) {
            store_story_quest(state, *q);
            send.push_back(q);
        }
    if (!send.empty() && cs.world_bootstrap_complete) {
        size_t bits = 0;
        std::string markers;
        const bool sent = send_story_items(cs, client_key, send, bits, &markers);
        for (const auto* q : send)
            spdlog::info("[Quest] {}'s {} goes to the QuestConsumerComponent ({}, {} bits{}): {}", who,
                         story_quest_words(q->quest), sent ? "fields 2 and 4" : "NOT sent", bits,
                         markers.empty() ? std::string{} : "; " + markers, story_objectives_text(*q));
    }
    for (const auto& name : fx.variables) {
        const auto value = book.variables().count(name) ? std::optional<int64_t>(book.variable(name)) : std::nullopt;
        try {
            story_store().save_variable(state.identity.id, name, value);
        } catch (const std::exception& ex) {
            spdlog::warn("[Quest] {}'s variable {} could not be stored: {}", who, name, ex.what());
        }
    }
    // Items came into the bags (a lost parcel's "Take the parcel", a
    // GrantItem): the Collect objectives asked now, not at the next three-
    // second look.
    if (items_given) refresh_story_holding(cs, client_key, state, book, "items given (" + via + ")");
}


/// What the client and the trackers are told of a quest that ended (completed, failed or abandoned): its toast, the
/// journal removal (fields 2, 3 and 4), the progression milestone and, completed, the Destinies' CompleteQuest tasks.
GameServer::StoryQuestEndSent GameServer::send_story_quest_end(ClientState& cs, const std::string& client_key,
                                                               const aoc::world::CharacterSnapshot& state,
                                                               const aoc::world::StoryQuestInstance& q,
                                                               const std::string& title) {
    const bool completed = q.status == aoc::world::StoryQuestStatus::Completed;
    StoryQuestEndSent sent;
    sent.toast = send_quest_toast(cs, client_key, title, completed ? "Quest_Toast_Completed" : "Quest_Toast_Abandoned",
                                  completed ? commission_catalog().toasts().completed
                                            : commission_catalog().toasts().abandoned);
    sent.removed = send_story_removed(cs, client_key, q, sent.bits);
    // One line: test_telemetry_call_sites reads a hook and its family's check as one statement on one line.
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, completed ? aoc::telemetry::Milestone::QuestComplete : aoc::telemetry::Milestone::QuestFail, {}, 0, 0, 0, q.quest);
    if (completed) destinies_.on_event(client_key, aoc::destinies::event::quest_completed("Quest"));   // CompleteQuest tasks
    return sent;
}

/// Starts `quest` for this character now, its reward rolled; what the book
/// said when it may not.
std::optional<std::string> GameServer::start_story_quest(ClientState& cs, const std::string& client_key,
                                             const aoc::world::CharacterSnapshot& state, aoc::world::StoryQuestBook& book,
                                             const aoc::world::StoryQuest& quest, const std::string& via,
                                             bool check_rule, const aoc::world::StoryGuid& preview,
                                             std::optional<aoc::world::StoryReward> reward) {
    // A treasure hunt starts only bound to its map (treasure_maps.cpp answer_treasure_offer); unbound it could
    // neither be saved nor shown (#356).
    if (aoc::world::story_treasure_scope(quest.id)) return std::string("A treasure hunt starts from its map.");
    auto player = dialogue_context_for(cs, client_key);
    if (check_rule) {
        if (const auto why = book.start_refusal(story_catalog(), quest, &player)) return why;
    } else if (book.find(quest.id)) {
        return std::string("You are on this quest already.");
    }
    std::vector<aoc::world::StoryGuid> guids;
    for (size_t i = 0; i < quest.objectives.size(); ++i) guids.push_back(new_commission_guid());
    if (!reward) reward = roll_story_reward(quest, static_cast<int32_t>(state.identity.level));
    const auto run = story_run(cs, state, &player);
    // What the start hands over (its OnStart's GrantItem, its awake
    // objectives': 1421's Suspicious Bread, 1037's three Healing Salves,
    // 1405's and 1423's extracts) is given first, in one stored step -- or,
    // with no room, the quest does not start: started without them, nothing
    // would give them again, and the hand-over or the use that takes them
    // would be refused for good.
    std::vector<StoryGrantKey> given;
    if (story_settings().refuse_unplaced_rewards) {
        auto trial = book;
        const auto trial_fx = trial.start(run, quest, aoc::world::StoryGuid{}, guids, preview, *reward);
        std::string said;
        if (const auto refused = give_story_grants_whole(cs, client_key, state, trial_fx.grants, given, said))
            return *refused;
        if (!given.empty())
            spdlog::info("[Quest] {} is given {}'s start items as it starts ({}): {}", state.identity.name,
                         story_quest_words(quest.id), via, said);
    }
    auto fx = book.start(run, quest, new_commission_guid(), guids, preview, std::move(*reward));
    apply_story_effects(cs, client_key, state, book, fx, via);
    forget_story_grants_given(given);
    reconcile_story_worn_tool(cs, client_key, state, book, via);
    return std::nullopt;
}


/// Rolls `grants` and gives what they come to in one stored step
/// (give_story_reward_whole), noting each in `story_grants_given_` -- and in
/// `given` -- so apply_story_effects does not give it again when the book
/// hands it out. Why not, with no room: then nothing is given or noted.
/// `with`: given in the same step (a quest object's own gift); `again` and `also`, as
/// give_story_reward_whole's.
std::optional<std::string> GameServer::give_story_grants_whole(ClientState& cs, const std::string& client_key,
                                                   const aoc::world::CharacterSnapshot& state,
                                                   const std::vector<aoc::world::StoryGrantRequest>& grants,
                                                   std::vector<StoryGrantKey>& given, std::string& said,
                                                   const aoc::world::StoryReward* with,
                                                   const std::string& again,
                                                   const std::vector<aoc::world::StoryQuestInstance>* also) {
    const auto& catalog = story_catalog();
    aoc::world::StoryReward whole = with ? *with : aoc::world::StoryReward{};
    std::vector<StoryGrantKey> keys;
    for (const auto& grant : grants) {
        const auto* quest = catalog.quest(grant.quest);
        ensure_stat_design();
        const auto rolled = aoc::world::story_roll(catalog.reward_tables(), &design_catalogs().definitions,
                                                   stat_design_.get(), {grant.table}, quest ? quest->level : 1,
                                                   static_cast<int32_t>(state.identity.level), story_dice_,
                                                   catalog.glint_tiers(),
                                                   story_settings().node_xp ? story_settings().node_xp_amount : 0);
        for (const auto& note : rolled.notes) spdlog::info("[Quest] {}: {}: {}", state.identity.name, grant.why, note);
        whole.items.insert(whole.items.end(), rolled.reward.items.begin(), rolled.reward.items.end());
        whole.experience.insert(whole.experience.end(), rolled.reward.experience.begin(),
                                rolled.reward.experience.end());
        whole.node_xp += rolled.reward.node_xp;
        keys.emplace_back(state.identity.id, grant.quest, grant.objective, grant.table);
    }
    if (keys.empty() && !with) return std::nullopt;
    if (const auto refusal = give_story_reward_whole(cs, client_key, state, whole, said, aoc::drop_log::Kind::Quest, again, also)) return refusal;
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Quest, state.identity.id, with ? "story_reward" : "story_grants", "", aoc::drop_log::items_of(whole.items));
    for (const auto& key : keys) story_grants_given_.insert(key);
    given.insert(given.end(), keys.begin(), keys.end());
    if (said.empty()) said = story_reward_text(whole);
    return std::nullopt;
}


/// The grants noted as given that the book did not hand out after all (a
/// step refused partway): forgotten, so a later one is not taken for them.
void GameServer::forget_story_grants_given(const std::vector<StoryGrantKey>& given) {
    for (const auto& key : given)
        if (const auto it = story_grants_given_.find(key); it != story_grants_given_.end()) story_grants_given_.erase(it);
}


// ---- the heartbeat --------------------------------------------------------------------------------------

/// The character's GoTo objectives asked at the position it stands at now: each counting one whose area it is in
/// succeeds, and what that wakes (a RevealObjective / ActivateObjective in its on_success) counts from here on. The
/// heartbeat asks it every second (settle_story_quests); a dialogue asks it as it opens, so an objective the character
/// has just walked into is done before the talk reads the quest -- Grubfiddle's "Visit Grubfiddle" wakes his "Return
/// Grubfiddle's Notebook", whose hand-over finds no objective waiting when the visit is only counted a heartbeat later.
void GameServer::arrive_story_objectives(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             aoc::world::StoryQuestBook& book) {
    if (!cs.position_current || book.active().empty()) return;
    const auto& at = *cs.position_current;
    auto player = dialogue_context_for(cs, client_key);
    const auto run = story_run(cs, state, &player);
    auto fx = book.arrived(run, at[0], at[1], at[2]);
    if (fx.any()) apply_story_effects(cs, client_key, state, book, fx, "arriving");
}



/// Once the character is in the world: its running quests sent whole (after
/// the commissions' world entry), then every second the zone it stands in
/// (a grant) and its GoTo objectives, every three its Collect objectives'
/// items.
void GameServer::settle_story_quests(ClientState& cs, const std::string& client_key) {
    // A bot never finishes the handshake, but its bags are still recounted
    // (bot_world_view.h). A real player still waits for the handshake.
    if (!aoc::net::story_recount_due(cs.world_bootstrap_complete, cs.bot)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < cs.story_next) return;
    cs.story_next = now + std::chrono::seconds(1);
    if (story_catalog().empty() || !story_settings().story_quests) {
        // No story quest is offered: the givers' markers sent before come
        // down (settle_story_givers with no book).
        const bool marked = std::any_of(cs.quests.givers.begin(), cs.quests.givers.end(),
                                        [](const auto& g) { return g.second.mark.has_value(); });
        if (marked)
            if (const auto state = character_states_.snapshot(client_key))
                settle_story_givers(cs, client_key, state->identity.name, nullptr);
        return;
    }
    // Read only id, name and death flag under WorldState's lock first: skip copying a full CharacterSnapshot
    // every second per player when the book is already loaded and no zone grant or active quest work runs.
    struct Seat { std::string id, name; bool dead = false; };
    const auto seat = character_states_.read(client_key, [](const aoc::world::Character& character) {
        return Seat{character.identity().id, character.identity().name, character.dead()};
    });
    if (!seat || seat->dead) return;
    std::optional<aoc::world::CharacterSnapshot> state;
    const auto ensure_state = [&]() -> const aoc::world::CharacterSnapshot* {
        if (!state) state = character_states_.snapshot(client_key);
        return state && !state->dead ? &*state : nullptr;
    };
    aoc::world::StoryQuestBook* book = nullptr;
    if (cs.story_quests_of == seat->id) {
        book = &story_books_[seat->id];
    } else {
        if (!ensure_state()) return;
        book = story_book(cs, *state);
    }
    if (!book) return;
    const std::string& who = seat->name;
    if (!cs.story_sent) {
        cs.story_sent = true;
        std::vector<const aoc::world::StoryQuestInstance*> all;
        for (const auto& q : book->active()) all.push_back(&q);
        if (!all.empty()) {
            size_t bits = 0;
            std::string markers;
            const bool sent = send_story_items(cs, client_key, all, bits, &markers);
            spdlog::info("[Quest] {}'s {} story quest(s) go to the QuestConsumerComponent (fields 2{} and 4, {} "
                         "bits{})", who, all.size(), markers.empty() ? "" : ", 3", bits, sent ? "" : ", NOT sent");
            if (!sent) cs.story_sent = false;
        }
    }
    settle_story_givers(cs, client_key, who, book);
    if (!cs.position_current) return;
    const auto& at = *cs.position_current;
    // A zone of influence's grant, asked on entering it.
    if (story_settings().zone_grants) {
        const auto& loot = creature_loot();
        const auto zone = loot.has_zone_maps() ? loot.zone_at(at[0], at[1], at[2]) : aoc::items::CreatureZone{};
        const uint64_t zoi = zone.zoi_id;
        if (zoi != cs.story_zoi) {
            // The Destinies' "Travel to Another Settlement" counts a step from one zone into another
            // (aoc::destinies::zone_step): not the zone a character stands in at its first position after a login
            // (until 2026-10-21 a new character was paid its 1000 XP at the gate and started at level 2), and not
            // the gap between painted zones, which is zone 0 (#209: a move into or back out of the gap counted).
            const uint64_t from = cs.story_zoi_last;
            const bool travelled = aoc::destinies::zone_step(cs.story_zoi_last, zoi);
            cs.story_zoi = zoi;
            if (travelled) {
                spdlog::info("[Destinies] {} moves from {} into {} ({}): EnteringNewNode", who, from, zoi,
                             zone.zoi ? zone.zoi->name : std::string("no record"));
                destinies_.on_event(client_key, aoc::destinies::event::notify("EnteringNewNode"));
            }
            if (const auto* grant = story_catalog().grant_of(zoi)) {
                for (const auto quest_id : grant->quests) {
                    const auto* quest = story_catalog().quest(quest_id);
                    if (!quest || book->find(quest_id)) continue;
                    if (!ensure_state()) return;
                    const auto refused = start_story_quest(cs, client_key, *state, *book, *quest,
                                                           "entering " + grant->zoi_name, true);
                    if (refused)
                        spdlog::info("[Quest] {} enters {}, which grants {}: not granted -- {}", who, grant->zoi_name,
                                     story_quest_words(quest_id), *refused);
                    else
                        spdlog::info("[Quest] {} enters {} at ({:.0f}, {:.0f}, {:.0f}): {} is granted (its "
                                     "LocationQuests)", who, grant->zoi_name, at[0], at[1], at[2],
                                     story_quest_words(quest_id));
                }
            }
        }
    }
    if (book->active().empty()) return;
    if (!ensure_state()) return;
    arrive_story_objectives(cs, client_key, *state, *book);
    if (now >= cs.story_items_next) {
        cs.story_items_next = now + std::chrono::seconds(3);
        refresh_story_holding(cs, client_key, *state, *book, "what is held");
        reconcile_story_worn_tool(cs, client_key, *state, *book, "what is worn");
    }
}


/// Field 5, QuestGiverInfos: the marker over each starting-area character
/// that offers this player a quest now, and its point on the map
/// (protocol/emit/quest_codec.h; world/story_quest_state.h
/// story_giver_marks) -- one item a giver, in a block of its own as retail's
/// pkt1105, sent as it changes: a giver marked now and not before sent
/// whole; one that offers nothing any more sent with no map registration,
/// which is what takes the client's marker down (a delete would leave it);
/// one whose marker moves to another quest's map registration taken down
/// first and marked anew in the next block, a second later (the client adds
/// a map registration without dropping the last, story_giver_changes). Asked
/// after the book changed and every five seconds. With `quest_giver_markers`
/// off, or no book (`story_quests` off, no catalog: settle_story_quests),
/// nothing is marked, and what was is taken down.
void GameServer::settle_story_givers(ClientState& cs, const std::string& client_key, const std::string& who,
                         const aoc::world::StoryQuestBook* book) {
    namespace emit = aoc::protocol::emit;
    const auto now = std::chrono::steady_clock::now();
    if (!cs.story_givers_dirty && now < cs.story_givers_next) return;
    cs.story_givers_dirty = false;
    cs.story_givers_next = now + std::chrono::seconds(5);
    const auto& settings = story_settings();
    std::map<uint64_t, aoc::world::StoryGiverMark> wanted;
    if (book && settings.quest_giver_markers) {
        const auto player = dialogue_context_for(cs, client_key);
        wanted = aoc::world::story_giver_marks(*book, story_catalog(), dialogue_catalog(), player, settings);
    }
    uint32_t next_id = cs.quests.giver_next_id;
    const auto changes = aoc::world::story_giver_changes(cs.quests.givers, wanted, next_id,
                                                         cs.quests.refresh_givers.empty() ? nullptr
                                                                                          : &cs.quests.refresh_givers);
    if (changes.empty()) {
        cs.quests.refresh_givers.clear();
        return;
    }
    emit::QuestFastArray<emit::QuestGiverInfoWire> array;
    array.base_key = static_cast<int32_t>(cs.quests.givers_key);
    array.array_key = cs.quests.givers_key + 1;
    std::string said;
    bool then = false;
    for (const auto& c : changes) {
        array.changed.push_back({c.id, aoc::world::story_giver_wire(c, story_catalog().types())});
        said += fmt::format("{}{} {}", said.empty() ? "" : "; ",
                            c.npc_name.empty() ? fmt::format("{:#x}", c.key) : c.npc_name,
                            c.mark   ? fmt::format("marked for {} (map registration {:#x})",
                                                   story_quest_words(c.mark->quest), c.mark->map_registration)
                            : c.then ? fmt::format("taken down, to be marked for {} next",
                                                   story_quest_words(c.then->quest))
                                     : std::string("taken down"));
        then = then || c.then;
    }
    const auto f5 = emit::QuestCodec::giver_infos(array);
    size_t bits = 0;
    if (!send_quest_fields(cs, client_key, {{emit::QuestCodec::kGiverInfosField, &f5}}, bits)) {
        cs.story_givers_dirty = true;  // tried again at the next heartbeat
        spdlog::info("[Quest] {}'s quest-giver markers could not be sent yet; tried again", who);
        return;
    }
    cs.quests.givers_key += 1;
    cs.quests.giver_next_id = next_id;
    cs.quests.refresh_givers.clear();
    aoc::world::story_giver_commit(cs.quests.givers, changes);
    // A marker taken down to move: its new mark goes at the next heartbeat.
    if (then) cs.story_givers_dirty = true;
    spdlog::info("[Quest] {}'s quest-giver markers go to the QuestConsumerComponent (field 5 QuestGiverInfos, {} "
                 "item(s), {} bits): {}", who, changes.size(), bits, said);
}


/// The Collect objectives' counts from what the bags hold now.
void GameServer::refresh_story_holding(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           aoc::world::StoryQuestBook& book, const std::string& via) {
    bool asks = false;
    for (const auto& q : book.active()) {
        const auto* quest = story_catalog().quest(q.quest);
        for (const auto& s : q.objectives) {
            const auto* o = quest ? quest->objective(s.objective) : nullptr;
            if (o && s.counting() && o->type == "Collect" && (!o->collect_items.empty() || !o->collect_tags.empty()))
                asks = true;
        }
    }
    if (!asks) return;
    // The backpack, the quest storage and the worn bags (commissions.inl carried_item_counts): a quest item to
    // collect is in the quest storage.
    const auto carried = carried_item_counts(state);
    if (!carried) return;
    const auto& held = *carried;
    auto player = dialogue_context_for(cs, client_key);
    const auto run = story_run(cs, state, &player);
    const auto& definitions = design_catalogs().definitions;
    auto fx = book.holding(
        run,
        [&](uint64_t item) {
            const auto it = held.find(item);
            return it == held.end() ? int64_t{0} : it->second;
        },
        // A tag filter (1110's ALL( Item.Resource.Raw.Plant )): the held
        // items carrying the tag, or one under it.
        [&](const std::string& tag) {
            int64_t n = 0;
            for (const auto& [item, count] : held) {
                try {
                    for (const auto& t : definitions.at(item).item_type_tags)
                        if (t == tag || t.rfind(tag + ".", 0) == 0) {
                            n += count;
                            break;
                        }
                } catch (const std::exception&) {}
            }
            return n;
        });
    if (fx.any()) apply_story_effects(cs, client_key, state, book, fx, via);
}


/// A gathering tool worn while a ToolEquipped objective is counting (1440-1443's "Equip a Tool") is that
/// objective done: `story_tool_put_on` raises the event only at the moment a tool goes on, so a tool put on
/// before the quest started (or before the objective woke) would wait for an unequip and re-equip. Asked as
/// a quest starts and with the three-second look. A tool on a slot counts as it does when it is put on.
void GameServer::reconcile_story_worn_tool(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, aoc::world::StoryQuestBook& book,
                               const std::string& via) {
    bool asks = false;
    for (const auto& q : book.active()) {
        const auto* quest = story_catalog().quest(q.quest);
        for (const auto& s : q.objectives) {
            const auto* o = quest ? quest->objective(s.objective) : nullptr;
            if (o && s.counting() && o->type == "EventNotification" && o->event == "ToolEquipped") asks = true;
        }
    }
    if (!asks) return;
    bool worn = false;
    try {
        if (const auto inventory = inventory_repository().load(state.identity.id))
            worn = aoc::items::gathering_tool_worn(*inventory);
    } catch (const std::exception& ex) {
        spdlog::warn("[Quest] {}'s worn tools could not be read for an Equip a Tool objective: {}", state.identity.name,
                     ex.what());
        return;
    }
    if (!worn) return;
    auto player = dialogue_context_for(cs, client_key);
    auto fx = book.event(story_run(cs, state, &player), "ToolEquipped");
    if (fx.any()) apply_story_effects(cs, client_key, state, book, fx, via + ", a tool already worn");
}


// ---- kills, attunements ---------------------------------------------------------------------------------

/// A kill (from award_kill, beside the commissions'): each running Kill
/// objective whose sets place the creature's spawn record counts it, and a
/// Collect objective's quest items it drops are rolled into the bags.
void GameServer::credit_story_kill(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       uint64_t actor) {
    if (!actor || story_catalog().empty() || !story_settings().story_quests) return;
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end() || !entry->second.placement.spawn_record) return;
    const auto& placement = entry->second.placement;
    // A creature another character's quest stood is no kill of this one's: it counts for its owner alone, and a stranger
    // cannot reach it anyway (it is not opened to them and their area hits skip it, quest_spawns.inl). Our rule, uncited.
    if (const auto* owner = quest_spawn_actors_.owner_of(actor); owner && *owner != state.identity.id) return;
    auto* book = story_book(cs, state);
    if (!book || book->active().empty()) return;
    const std::string what = fmt::format("kill of {} {} (spawn record {:#x})",
                                         placement.display_name.empty() ? placement.archetype : placement.display_name,
                                         placement.id, placement.spawn_record);
    auto player = dialogue_context_for(cs, client_key);
    const auto run = story_run(cs, state, &player);
    // The drops of the objectives counting when the creature fell, asked
    // before the kill moves them: 1099's Gravehide Seer drops its evidence
    // for the Kill objective the same kill completes.
    const auto drops = book->drops_for_kill(story_catalog(), placement.spawn_record);
    auto fx = book->kill(run, placement.spawn_record);
    if (fx.any()) apply_story_effects(cs, client_key, state, *book, fx, what);
    if (!story_settings().quest_drops) return;
    bool dropped = false;
    const bool on_corpse = story_settings().corpse_quest_drops;
    // A table rolls once per kill, however many objectives name it. The Aelan
    // Ruins goblins' RVR_Aela_GoblinTrash_Levels_1_to_5_QUESTING picks one item
    // of nine (design/story-quests.json, number_to_select 1), and Riddance to
    // Rubbish's Collect and each of Got Goblin Goods' Collects name it: rolled
    // per objective, one goblin dropped six items (#454). Our reading, uncited:
    // no capture shows a kill with two quests sharing a table.
    std::set<uint64_t> rolled_tables;
    for (const auto& [objective, drop] : drops) {
        // A hand-over's quest item (1423's Eastwatch Pendant, off the Ashen
        // Haunt Knight every 10 s) drops while it is not held: nothing moves a
        // TurnIn's count until it is handed over, so it would drop again on
        // every kill.
        if (objective->type == "TurnIn" && !take_story_turn_in(cs, client_key, state, *objective, true)) {
            spdlog::info("[Quest] {}'s {} drops nothing for {} ({}): its item is held already", state.identity.name,
                         what, objective->name, drop->table_name);
            continue;
        }
        if (!rolled_tables.insert(drop->table).second) {
            spdlog::debug("[Quest] {}'s {}: {} for {} rolled already on this kill", state.identity.name, what,
                          drop->table_name, objective->name);
            continue;
        }
        ensure_stat_design();
        const auto rolled = aoc::world::story_roll(story_catalog().reward_tables(), &design_catalogs().definitions,
                                                   stat_design_.get(), {drop->table}, 1,
                                                   static_cast<int32_t>(state.identity.level), story_dice_,
                                               story_catalog().glint_tiers());
        // Rolled onto a corpse (nothing refuses there; the take is corpse_take's) or rolled empty: told now. Given straight to the bags: told by what was given.
        if (drop_log_.running() && (on_corpse || rolled.reward.items.empty())) drop_log_.record(aoc::drop_log::Kind::QuestDrop, state.identity.id, drop->table_name, objective->name, aoc::drop_log::items_of(rolled.reward.items));
        std::string done = "nothing this time";
        if (!rolled.reward.items.empty() && on_corpse) {
            // Onto the corpse, the killer's alone, in its loot window
            // (mob_loot.inl `drop_mob_loot`, which the kill runs next).
            auto& pending = pending_quest_drops_[actor];
            pending.killer = state.identity.id;
            for (const auto& item : rolled.reward.items) pending.items.push_back({item.item, item.quantity, item.quality});
            pending.what += (pending.what.empty() ? "" : ", ") + story_reward_text(rolled.reward) + " for " +
                            objective->name;
            done = "onto the corpse, for its loot window";
        } else if (!rolled.reward.items.empty()) {
            done = give_story_reward(cs, client_key, state, rolled.reward,
                                     aoc::drop_log::DropSource{aoc::drop_log::Kind::QuestDrop, drop->table_name, objective->name});
            dropped = true;
        }
        spdlog::info("[Quest] {}'s {} drops {} for {} ({}): {}", state.identity.name, what,
                     story_reward_text(rolled.reward), objective->name, drop->table_name, done);
    }
    if (dropped) refresh_story_holding(cs, client_key, state, *book, "a quest drop");
}


/// A kill's story-quest drops that found no corpse to lie on (a creature
/// with no loot of its own: drop_mob_loot's early returns): into the
/// killer's bags, as before the corpse had them. From award_kill, after the
/// loot's roll.
void GameServer::settle_quest_drops(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        uint64_t actor) {
    const auto pending = pending_quest_drops_.find(actor);
    if (pending == pending_quest_drops_.end()) return;
    auto drop = std::move(pending->second);
    pending_quest_drops_.erase(pending);
    if (drop.killer != state.identity.id) return;
    aoc::world::StoryReward reward;
    for (const auto& item : drop.items) reward.items.push_back({item.item_id, item.quantity, item.quality});
    spdlog::info("[Quest] {}'s quest drops ({}) found no corpse to lie on; into the bags: {}", state.identity.name,
                 drop.what, give_story_reward(cs, client_key, state, reward, std::nullopt, aoc::storage::pg::ItemReason::QuestDrop));
    if (auto* book = story_book(cs, state)) refresh_story_holding(cs, client_key, state, *book, "a quest drop");
}


/// A home set at Emberspring `name` (config/world/embersprings.json's): an
/// Interact objective waiting for an attunement there succeeds.
void GameServer::credit_story_attunement(ClientState& cs, const std::string& client_key, const std::string& name) {
    if (story_catalog().empty() || !story_settings().story_quests) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto* book = story_book(cs, *state);
    if (!book || book->active().empty()) return;
    auto player = dialogue_context_for(cs, client_key);
    const auto run = story_run(cs, *state, &player);
    auto fx = book->attuned(run, name);
    if (fx.any()) apply_story_effects(cs, client_key, *state, *book, fx, "attuned at the " + name + " Emberspring");
}


// ---- dialogue ---------------------------------------------------------------------------------------------

/// The counting TurnIn objective a dialogue action completes or counts (1407's
/// "Here.", CompleteDialogueObjective on "Deliver Heartwood Roots to Tomumua
/// Rivermint"); null for any other action.
const aoc::world::StoryObjective* GameServer::story_turn_in_of(const aoc::world::StoryQuestBook& book,
                                                   const aoc::world::DialogueAction& action) {
    if (action.type != "CompleteDialogueObjective" && action.type != "IncrementDialogueObjective") return nullptr;
    const auto* running = book.find(action.quest);
    const auto* quest = story_catalog().quest(action.quest);
    const auto* o = quest ? quest->objective(action.objective) : nullptr;
    const auto* s = running ? running->objective(action.objective) : nullptr;
    return o && s && s->counting() && o->type == "TurnIn" ? o : nullptr;
}


/// Hands a turn-in's items over (world/story_quest_state.h
/// story_turn_in_takes): taken from the backpack, the quest storage and the
/// resource bags in one stored step, with the 236 Removes -- 1421's
/// Suspicious Bread from the Quest Items tab. With `dry_run`, only whether it
/// could. Why not, when fewer than the count are held -- then nothing is
/// taken.
std::optional<std::string> GameServer::take_story_turn_in(ClientState& cs, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::StoryObjective& o, bool dry_run) {
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        return std::string("Your bags could not be read: ") + ex.what();
    }
    if (!inventory) return std::string("Your bags could not be read.");
    std::vector<aoc::world::StoryHeldStack> held;
    inventory->for_each_carried([&](const aoc::items::ItemInstance& stack) {
        held.push_back({stack.id, stack.variant.item_id, stack.quantity});
    });
    // What another running quest still asks for is spent last, and a hand-over of every one held leaves it.
    std::map<uint64_t, uint32_t> spared;
    if (const auto* book = story_book(cs, state))
        spared = aoc::world::story_turn_in_spare_others(*book, story_catalog(), o.id, held);
    // A repeatable quest's hand-over takes every piece held, not the count: a hoard is spent on one reward, never
    // handed in 12 at a time (story_turn_in_takes's every_held; the "Riddance to Rubbish" exploit, 2026-11-25).
    bool repeatable = false;
    for (const auto* quest : story_catalog().quests())
        if (quest->objective(o.id)) {
            repeatable = quest->can_repeat();
            break;
        }
    const auto takes = aoc::world::story_turn_in_takes(o, held, repeatable, spared);
    if (!takes) {
        std::string items;
        for (const auto item : o.turn_in_items) items += (items.empty() ? "" : " or ") + item_display_name(item);
        return fmt::format("Bring {} {} to hand over.", o.target(), items.empty() ? std::string("items") : items);
    }
    if (dry_run) return std::nullopt;
    std::vector<aoc::items::InventorySession::Take> list;
    uint32_t count = 0;
    for (const auto& [id, n] : *takes) {
        list.push_back({id, n});
        count += n;
    }
    aoc::items::EquipmentService::CraftResult made;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Quest}, [&] {
            made = equipment_service().craft_items(state.identity.id, state.identity.class_name, kBackpackStorage.capacity,
                                                   list, {}, &GameServer::random_item_instance_id, fdatetime_now_ticks());
        });
    } catch (const std::exception& ex) {
        return std::string("The items could not be taken: ") + ex.what();
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state.identity.id,
                                                                                                 made.inventory);
    const bool events = send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory);
    if (!events) cs.equipment_restore_sent = false;
    spdlog::info("[Quest] {} hands over {} x{} for {} (\"{}\"): taken from {} stack(s){}", state.identity.name,
                 o.turn_in_items.empty() ? std::string("?") : item_display_name(o.turn_in_items.front()), count,
                 o.name, o.text, list.size(), events ? " (236 Removes sent)" : " (the containers go again)");
    return std::nullopt;
}


/// Takes `quantity` of `item` -- or every one held, with `all` -- from the
/// back, the backpack, the quest storage and the resource bags in one stored
/// step, with the 236 Removes (a RemoveItem action: 1101's requisition slip
/// once Lynne has it, 1035's parts crate once Maryl has it, a quest crate at
/// its construction site; a quest object's RemoveItem response). A crate is
/// carried on the back (give_story_crate), so the one there goes first -- off
/// the back, a Remove from slot 53 and the speed back -- then any left in the
/// bags from before crates went on the back. What came of it, for the log;
/// fewer held than asked takes what there is.
/// `also`, when set, is a payment: the full `quantity` must be held (else "not enough held", nothing stored), and
/// `also` runs on the take's own transaction, after the inventory rows, so the take and what it pays for commit
/// together (citizenship.inl: the vouchers and the node row).
std::string GameServer::take_story_items(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             uint64_t item, uint32_t quantity, bool all, const std::string& why,
                             const std::function<void(aoc::storage::pg::Session&)>& also) {
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        return std::string("the bags could not be read: ") + ex.what();
    }
    if (!inventory) return "the bags could not be read";
    std::vector<aoc::items::InventorySession::Take> list;
    uint64_t left = all ? ~0ull : quantity, taken = 0;
    const auto consider = [&](const aoc::items::ItemInstance& stack) {
        if (!left || stack.variant.item_id != item || !stack.quantity) return;
        const auto n = static_cast<uint32_t>(std::min<uint64_t>(stack.quantity, left));
        list.push_back({stack.id, n});
        left -= n;
        taken += n;
    };
    // The crate on the back, handed over whole (craft_items' given_up, as a harbour's sale takes one).
    std::vector<std::string> off_back;
    if (const auto back = inventory->equipment.find(aoc::items::EquipSlot::CargoHold);
        back != inventory->equipment.end() && back->second.variant.item_id == item && left) {
        const uint64_t n = std::max<uint32_t>(1, back->second.quantity);
        off_back.push_back(back->second.id);
        left -= std::min(left, n);
        taken += n;
    }
    // Then wherever else it is: a quest item in the quest storage, one an older build left in the backpack, a resource in a bag.
    inventory->for_each_carried(consider);
    if (list.empty() && off_back.empty()) return "none held";
    if (also && taken < quantity) return "not enough held";
    aoc::items::EquipmentService::CraftResult made;
    try {
        const auto take = [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Quest}, [&] {
                made = equipment_service().craft_items(state.identity.id, state.identity.class_name,
                                                       kBackpackStorage.capacity, list, {},
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks(),
                                                       off_back);
            });
        };
        if (also) postgres_inventory().with_companion(also, take);
        else take();
    } catch (const std::exception& ex) {
        return std::string("not taken: ") + ex.what();
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state.identity.id,
                                                                                                 made.inventory);
    const bool events = send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory);
    if (!events) cs.equipment_restore_sent = false;
    if (!off_back.empty()) sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
    spdlog::info("[Quest] {} gives up {} x{} ({}){}{}", state.identity.name, item_display_name(item), taken, why,
                 off_back.empty() ? "" : ", the one on the back among them",
                 events ? " (236 Removes sent)" : " (the containers go again)");
    return fmt::format("x{} taken{}", taken, off_back.empty() ? "" : " (off the back)");
}


/// An event the client would notify (EPlayerEventNotifyType): each counting
/// EventNotification objective of the type counts it (world/story_quest_
/// state.h `event`) -- a craft at a station (SuccessfulCraft, its recipe),
/// a processing claim, a gathering tool worn, a recipe learned, materials
/// come into the bags. Raised where the server carries the act out.
void GameServer::story_event(ClientState& cs, const std::string& client_key, const std::string& type, uint64_t recipe) {
    if (story_catalog().empty() || !story_settings().story_quests) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto* book = story_book(cs, *state);
    if (!book || book->active().empty()) return;
    auto player = dialogue_context_for(cs, client_key);
    auto fx = book->event(story_run(cs, *state, &player), type, recipe);
    if (fx.any())
        apply_story_effects(cs, client_key, *state, *book, fx,
                            recipe ? fmt::format("{} ({:#x})", type, recipe) : type);
}


/// A gathering tool (pickaxe, axe, sickle, rod, bow) put on -- into an empty
/// tool slot or in place of another tool (items/gathering_tools.h) -- is a
/// story quest's ToolEquipped (1440-1443's "Equip a Tool"). Both ways a tool
/// goes on call it: a drag (ServerRequestStorageEvent, handle_storage_event)
/// and a right-click (ServerActivateItem, handle_item_activation).
void GameServer::story_tool_put_on(ClientState& cs, const std::string& client_key, const aoc::items::InventorySnapshot& before,
                       const aoc::items::InventorySnapshot& after) {
    if (aoc::items::gathering_tool_put_on(before, after)) story_event(cs, client_key, "ToolEquipped");
}


/// Items came into the bags (a purchase, a craft, a claim, loot): the
/// Collect objectives asked now rather than at the next three-second look,
/// and a material among them (Item.Resource.*) is a story quest's
/// MaterialItemAcquisition (1440-1443's "Gather Materials" -- this server has
/// no gathering, so a material bought or looted is what comes by one).
void GameServer::story_items_changed(ClientState& cs, const std::string& client_key, const std::string& via,
                         const std::vector<uint64_t>& acquired) {
    if (story_catalog().empty() || !story_settings().story_quests) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto* book = story_book(cs, *state);
    if (!book || book->active().empty()) return;
    refresh_story_holding(cs, client_key, *state, *book, via);
    for (const auto item : acquired) {
        if (!story_item_is_resource(item)) continue;
        story_event(cs, client_key, "MaterialItemAcquisition");
        break;
    }
}


/// Whether `item` is a material (an Item.Resource.* tag): what a worn
/// resource bag holds, and what MaterialItemAcquisition counts.
bool GameServer::story_item_is_resource(uint64_t item) {
    try {
        for (const auto& tag : design_catalogs().definitions.at(item).item_type_tags)
            if (tag.rfind("Item.Resource", 0) == 0) return true;
    } catch (const std::exception&) {}
    return false;
}


/// A recipe (Item.Consumable.Recipe, which has no activation archetype)
/// used: it teaches the recipe design/recipe-items.json names (the item's
/// LearnableRecipeIds), which joins the character's recipe book
/// (player.known_recipes) in the same transaction that consumes the item --
/// a failed write keeps the item. A recipe the character knows is not
/// consumed ("You already know this recipe."). Nor is one whose record asks
/// a certification above the character's in its profession (#1488: the
/// file's "requirements", FItemRecordBase::RequiredProfessionId +0xA0 and
/// RequiredCertificationLevelId +0xD8; T2 recipe items ask Apprentice, T3
/// Journeyman) -- unless the character meets the taught recipe's own
/// certification instead (#1831, may_learn). An item the file names no recipe for is consumed and teaches
/// nothing, as it did before the book.
/// Learning raises a story quest's ConsumableRecipe (1440-1443's "Learn a
/// Recipe") and sends the whole book (recipe_book.inl). False when the item
/// is no recipe.
bool GameServer::learn_recipe_item(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       const aoc::items::ItemInstance& used) {
    bool recipe = false;
    try {
        for (const auto& tag : design_catalogs().definitions.at(used.variant.item_id).item_type_tags)
            recipe = recipe || tag.rfind("Item.Consumable.Recipe", 0) == 0;
    } catch (const std::exception&) {}
    if (!recipe) return false;
    const auto name = item_display_name(used.variant.item_id);
    const auto taught = catalogs_.recipe_items(config_.design_directory).recipe_of(used.variant.item_id);
    if (!taught) {
        const auto taken = take_story_items(cs, client_key, state, used.variant.item_id, 1, false, "a recipe learned");
        send_trade_callout(cs, client_key, "Learned: " + name);
        spdlog::info("[ItemUse] {} learns {}: {} (design/recipe-items.json names no recipe for it)",
                     state.identity.name, name, taken);
        story_event(cs, client_key, "ConsumableRecipe");
        destinies_.on_event(client_key, aoc::destinies::event::notify("ConsumableRecipe"));
        return true;
    }
    const std::string& id = state.identity.id;
    // The tiers compare as every certification gate here does (station_craft.cpp:629-640, the gathering gate):
    // effective_certification's tier against the one the record names. A profession no catalog resolves is not gated.
    if (const auto need = catalogs_.recipe_items(config_.design_directory).requirement_of(used.variant.item_id)) {
        const auto& levels = leveling_catalog();
        const auto type = certification_leveling_type(need->profession);
        const int needed = levels.tier_of(need->certification).value_or(0);
        const int held = type ? levels.tier_of(effective_certification(id, type)).value_or(0) : needed;
        // Or the taught recipe's own gate, the one its station holds (#1831, may_learn): a tool's recipe item asks the
        // gathering profession that uses the tool (Mining for a pickaxe), its recipe the one that crafts it.
        const auto& recipes = catalogs_.crafting_recipes(config_.design_directory);
        const auto* recipe = recipes.find(*taught);
        std::optional<aoc::world::LearnGate> by_recipe;
        if (recipe)
            if (const auto recipe_type = recipes.leveling_type_of(*recipe))
                by_recipe = aoc::world::LearnGate{levels.tier_of(effective_certification(id, *recipe_type)).value_or(0),
                                                  recipe->certification_tier};
        if (!aoc::world::may_learn({held, needed}, by_recipe)) {
            // Names what it asks (#1823), and the recipe's own tier beside it when that differs; retail's words are in
            // no source (learn_refusal).
            const auto* tier = levels.certification(need->certification);
            const auto profession = item_activations().profession_name(need->profession);
            std::string recipe_tier;
            if (by_recipe)
                for (const auto& record : levels.certifications())
                    if (record.tier == by_recipe->needed) recipe_tier = record.name;
            const auto recipe_profession = by_recipe ? item_activations().profession_name(recipe->profession) : std::string{};
            send_trade_callout(cs, client_key, aoc::world::learn_refusal(tier ? tier->name : std::string{}, profession,
                                                                         recipe_tier, recipe_profession));
            spdlog::info("[ItemUse] {} cannot learn {} ({:#x}): it needs certification tier {} in {:#x} ({}), the character holds {}; "
                         "or the recipe's tier {} in {}, held {}; the item is kept", state.identity.name, name, *taught, needed,
                         need->profession, profession.empty() ? "unnamed" : profession, held,
                         by_recipe ? by_recipe->needed : -1, recipe_profession.empty() ? "unknown" : recipe_profession,
                         by_recipe ? by_recipe->held : -1);
            return true;
        }
    }
    if (!stored_.known_recipes_restored(id)) {
        send_trade_callout(cs, client_key, "Your recipe book could not be read; the recipe was not learned.");
        spdlog::warn("[ItemUse] {} cannot learn {} ({:#x}): the stored recipe book was not read this session",
                     state.identity.name, name, *taught);
        return true;
    }
    const auto& book = stored_.known_recipes(id);
    if (std::find(book.begin(), book.end(), *taught) != book.end()) {
        send_trade_callout(cs, client_key, "You already know this recipe.");
        spdlog::info("[ItemUse] {} knows {:#x} already; {} is kept", state.identity.name, *taught, name);
        return true;
    }
    const auto taken = take_story_items(cs, client_key, state, used.variant.item_id, 1, false, "a recipe learned",
                                        stored_.known_recipe_companion(id, *taught));
    if (taken.find(aoc::net::CharacterPersistence::kRecipeAlreadyStored) != std::string::npos) {
        // Another session of this character learned it: the store has the row, the item stays, the book catches up.
        stored_.adopt_known_recipe(id, *taught);
        replicate_known_recipes(cs, cs.addr, client_key, state);
        send_trade_callout(cs, client_key, "You already know this recipe.");
        spdlog::info("[ItemUse] {}'s book already held {:#x} in the store; {} is kept", state.identity.name, *taught, name);
        return true;
    }
    if (taken.rfind("x", 0) != 0) {
        send_trade_callout(cs, client_key, "The recipe could not be learned.");
        spdlog::warn("[ItemUse] {} did not learn {:#x} from {}: {}; the item is kept", state.identity.name, *taught,
                     name, taken);
        return true;
    }
    stored_.adopt_known_recipe(id, *taught);
    send_trade_callout(cs, client_key, "Learned: " + name);
    spdlog::info("[ItemUse] {} learns {} -> recipe {:#x}: {}", state.identity.name, name, *taught, taken);
    replicate_known_recipes(cs, cs.addr, client_key, state);
    story_event(cs, client_key, "ConsumableRecipe");
    destinies_.on_event(client_key, aoc::destinies::event::notify("ConsumableRecipe"));
    return true;
}


/// Before a dialogue choice is carried out: why a turn-in among its actions
/// cannot be (the items are not held), so the dialogue does not go on as if
/// it had. Nothing when it can, or none is among them.
std::optional<std::string> GameServer::story_turn_in_refusal(ClientState& cs, const std::string& client_key,
                                                 const std::vector<const aoc::world::DialogueAction*>& actions) {
    if (actions.empty()) return std::nullopt;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return std::nullopt;
    for (const auto* action : actions) {
        if (action->response_type == "SpawnRelic") {
            const auto carried = carried_item_counts(*state);
            if (!carried) return std::string("Your inventory could not be read.");
            for (const auto& r : action->remove) {
                const auto it = carried->find(r.item);
                const int64_t held = it == carried->end() ? 0 : it->second;
                if (held < static_cast<int64_t>(r.quantity))
                    return "You need " + item_display_name(r.item) + ".";
            }
            if (relic_world_spawns_.rules().enabled) {
                if (!node_relics_ || !node_relics_->available())
                    return std::string("Node relics are not available right now.");
                for (const auto& g : action->grant_items) {
                    if (const auto* relic = node_relics_->catalog().by_item_id(g.item)) {
                        if (relic->quantity_limit > 0 && relic_instances_available(relic->name) <= 0)
                            return (!relic->display_name.empty() ? relic->display_name : item_display_name(g.item)) +
                                   " cannot be summoned right now; all of its relics are already in the world.";
                    }
                }
            } else {
                for (const auto& g : action->grant_items) {
                    if (item_goes_on_back(g.item)) {
                        try {
                            const auto inventory = inventory_repository().load(state->identity.id);
                            if (inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold))
                                return std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::BackFull));
                        } catch (const std::exception&) {}
                    }
                }
            }
        }
    }
    if (story_catalog().empty()) return std::nullopt;
    auto* book = story_book(cs, *state);
    if (!book) return std::nullopt;
    for (const auto* action : actions)
        if (const auto* o = story_turn_in_of(*book, *action))
            if (auto why = take_story_turn_in(cs, client_key, *state, *o, true)) return why;
    return std::nullopt;
}


/// Consumes an altar/pedestal's key items (`SpawnRelic`) and starts the world relic rally timer
/// instead of placing the relic on the player's back (docs/node-relic-wire.md).
std::optional<std::string> GameServer::trigger_pedestal_relic_rally(ClientState& cs, const std::string& client_key,
                                                        const aoc::world::CharacterSnapshot& state,
                                                        const aoc::world::DialogueAction& action,
                                                        std::string& said) {
    if (!node_relics_ || !node_relics_->available())
        return std::string("Node relics are not available right now.");
    if (transient_inventories_ && transient_inventories_->holds(state.identity.id))
        return std::string("A test character has no durable inventory for a relic exchange.");
    std::vector<std::pair<const aoc::world::NodeRelicDef*, uint32_t>> relics;
    for (const auto& g : action.grant_items) {
        const auto* relic = node_relics_->catalog().by_item_id(g.item);
        if (!relic) return "Unknown relic item " + item_display_name(g.item) + ".";
        relics.emplace_back(relic, std::max(1u, g.quantity));
    }
    if (relics.empty()) return std::string("This pedestal grants no relic.");

    aoc::items::EquipmentService::CraftResult made;
    try {
        const auto consume = [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Quest}, [&] {
                made = aoc::net::exchange_relic_pedestal_items(
                    equipment_service(), inventory_repository(), state.identity.id, state.identity.class_name,
                    kBackpackStorage.capacity, action.remove, {}, &GameServer::random_item_instance_id,
                    fdatetime_now_ticks());
            });
        };
        postgres_inventory().with_companion(
            [&](aoc::storage::pg::Session& session) {
                std::map<uint64_t, uint64_t> requested;
                for (const auto& [relic, count] : relics) {
                    const uint64_t next = (requested[relic->item_id] += count);
                    if (relic->quantity_limit > 0) {
                        aoc::storage::pg::NodeRelicStore::check_quantity(
                            session, relic->relic_id, relic->item_id, relic->quantity_limit,
                            runtime_relic_item_count(relic->item_id) + next);
                    }
                }
            },
            consume);
    } catch (const std::exception& ex) {
        reconcile_relic_inventory(cs, client_key, state);
        return "The relic could not be summoned (" + std::string(ex.what()) + ").";
    }

    if (!action.remove.empty()) {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(
            state.identity.id, made.inventory);
        if (!send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory))
            cs.equipment_restore_sent = false;
        sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
    }

    double x_cm = 0.0, y_cm = 0.0, z_cm = 0.0, yaw_deg = 0.0;
    if (cs.position_current) {
        x_cm = (*cs.position_current)[0];
        y_cm = (*cs.position_current)[1];
        z_cm = (*cs.position_current)[2];
        yaw_deg = cs.facing_deg;
    } else if (cs.dialogue.active && cs.dialogue.active->npc) {
        const uint64_t actor = cs.dialogue.active->npc;
        if (const auto qit = quest_object_by_actor_.find(actor); qit != quest_object_by_actor_.end()) {
            const auto& site = quest_object_sites_[qit->second];
            x_cm = site.actor.x_cm;
            y_cm = site.actor.y_cm;
            z_cm = site.actor.z_cm;
        } else if (const auto* npc = npc_combat().find(actor)) {
            x_cm = npc->x;
            y_cm = npc->y;
            z_cm = npc->z;
        }
    }

    const std::string source = (cs.dialogue.active && !cs.dialogue.active->npc_name.empty())
                                   ? cs.dialogue.active->npc_name
                                   : (!action.response_name.empty() ? action.response_name : std::string("Relic Altar"));
    said.clear();
    for (const auto& [relic, count] : relics) {
        for (uint32_t i = 0; i < count; ++i) {
            start_relic_world_rally(*relic, 1u, x_cm, y_cm, z_cm, yaw_deg, source);
        }
        const std::string rname = !relic->display_name.empty() ? relic->display_name : item_display_name(relic->item_id);
        said += (said.empty() ? "" : ", ") + fmt::format("{} rally started ({} s)", rname,
                                                         relic_world_spawns_.rules().rally_seconds);
    }
    return std::nullopt;
}


/// A dialogue's actions -- a node's OnEnter as it shows, a choice's as it is
/// taken -- on this character's quests. GiveItems rolls its tables; one that
/// completes a turn-in takes its items first, and is not done without them.
///
/// Actions that would complete a quest (every story quest here completes at
/// a talk or a hand-over whose objective has bShowQuestCompletionDialogue)
/// are held for the quest's QuestComplete window (`queue_story_completion`)
/// unless `confirmed` -- its Accept runs them -- and, as a commission's
/// completion is, refused while the quest's reward cannot be placed: paid
/// first in one stored step, and without room nothing is given, nothing is
/// completed, and talking again after making room completes it. True when
/// the actions were held or refused rather than run.
bool GameServer::run_story_dialogue_actions(ClientState& cs, const std::string& client_key,
                                const std::vector<const aoc::world::DialogueAction*>& actions, const std::string& where,
                                bool confirmed) {
    if (actions.empty() || story_catalog().empty()) return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return false;
    auto* book = story_book(cs, *state);
    if (!book) return false;
    auto player = dialogue_context_for(cs, client_key);
    // What the actions would complete, asked of a copy of the book -- and
    // what they would hand out on the way (an objective's rewards: 1401's
    // ram; a GrantItem), paid with the quest's reward in one stored step.
    std::vector<aoc::world::StoryQuestInstance> completing;
    std::vector<aoc::world::StoryGrantRequest> trial_grants;
    std::vector<StoryGrantKey> given;
    uint64_t completing_objective = 0;
    {
        auto trial = *book;
        std::vector<aoc::world::StoryQuestInstance> discard;
        trial.take_ended(discard);
        for (const auto* action : actions) {
            if (action->type == "GiveItems" || action->story_response()) continue;
            auto fx = trial.dialogue_action(story_run(cs, *state, &player), action->type, action->quest,
                                            action->objective);
            if (!fx.completed.empty() && !completing_objective) completing_objective = action->objective;
            trial_grants.insert(trial_grants.end(), fx.grants.begin(), fx.grants.end());
        }
        trial.take_ended(completing);
        completing.erase(std::remove_if(completing.begin(), completing.end(),
                                        [](const auto& q) { return q.status != aoc::world::StoryQuestStatus::Completed; }),
                         completing.end());
    }
    if (!completing.empty()) {
        // A hand-over's items must be there before anything is paid.
        if (const auto why = story_turn_in_refusal(cs, client_key, actions)) {
            send_trade_callout(cs, client_key, *why);
            spdlog::info("[Quest] {} ({}): {} is not completed -- {}", state->identity.name, where,
                         story_quest_words(completing.front().quest), *why);
            return true;
        }
        const auto* quest = story_catalog().quest(completing.front().quest);
        const auto* objective = quest ? quest->objective(completing_objective) : nullptr;
        if (!confirmed && story_settings().completion_sub_dialogue && cs.dialogue.active && objective &&
            objective->completion_dialogue) {
            // One window: the first quest's. A talk that completes more
            // than one pays the others on the same Accept, without a window
            // of their own (none of the chains' talks does; said if one does).
            if (completing.size() > 1)
                spdlog::info("[Quest] {} ({}): {} quests complete by this talk; the QuestComplete window shows {}, "
                             "the rest are paid on its Accept", state->identity.name, where, completing.size(),
                             story_quest_words(completing.front().quest));
            queue_story_completion(cs, client_key, completing.front(), completing_objective, actions, where);
            return true;
        }
        if (story_settings().refuse_unplaced_rewards) {
            bool grants_paid = false;
            for (const auto& q : completing) {
                // Paid already, by a talk refused later for another quest's
                // reward: not paid twice.
                if (story_paid_ahead_.count(aoc::world::commission_guid_hex(q.instance))) continue;
                // The grants on the way go with the first reward paid: the
                // ram 1401's last objective gives must fit with the rest, or
                // nothing is given and nothing completes.
                std::string said;
                // The quest is recorded as Completed in the transaction that pays it, so a store that fails pays nothing.
                const std::vector<aoc::world::StoryQuestInstance> recorded{q};
                const auto refusal = give_story_grants_whole(
                    cs, client_key, *state,
                    grants_paid ? std::vector<aoc::world::StoryGrantRequest>{} : trial_grants, given, said, &q.reward,
                    "speak with them again", &recorded);
                if (refusal) {
                    send_trade_callout(cs, client_key, *refusal);
                    spdlog::info("[Quest] {} ({}): {} is not completed, its reward {} cannot be placed -- {}; it "
                                 "completes when the player comes back with room", state->identity.name, where,
                                 story_quest_words(q.quest), story_reward_text(q.reward), *refusal);
                    forget_story_grants_given(given);
                    return true;
                }
                story_paid_ahead_.insert(aoc::world::commission_guid_hex(q.instance));
                spdlog::info("[Quest] {} is paid {}'s reward as it completes ({}{}): {}", state->identity.name,
                             story_quest_words(q.quest), story_reward_text(q.reward),
                             grants_paid || trial_grants.empty()
                                 ? std::string{}
                                 : fmt::format(", with {} grant(s) its completion hands out", trial_grants.size()),
                             said);
                grants_paid = true;
            }
        }
    }
    for (const auto* action : actions) {
        if (action->type == "GiveItems") {
            aoc::world::StoryEffects fx;
            for (const auto table : action->rewards) fx.grants.push_back({0, 0, table, "GiveItems at " + where});
            apply_story_effects(cs, client_key, *state, *book, fx, where);
            continue;
        }
        if (action->story_response()) {
            // An action response: its items taken (a RemoveItem: the goblin
            // goods at "Turn over the goods."), its objectives revealed, or
            // the dialogue's NPC given or relieved of an alignment.
            const auto why = (action->response_name.empty() ? std::string("an action response") : action->response_name) +
                             " at " + where;
            if (action->changes_npc_alignment()) {
                // AssignAlignment, UnassignAlignment: on the dialogue's NPC (world/creature_alignments.h).
                aoc::world::StoryEffects fx;
                fx.alignments.push_back({cs.dialogue.active ? cs.dialogue.active->npc : 0, action->alignment,
                                         action->assigns_alignment(), why});
                apply_story_effects(cs, client_key, *state, *book, fx, where);
                continue;
            }
            bool items_exchanged = false;
            if (action->response_type == "SpawnRelic" && relic_world_spawns_.rules().enabled &&
                !action->grant_items.empty()) {
                std::string said;
                if (const auto refusal = trigger_pedestal_relic_rally(cs, client_key, *state, *action, said)) {
                    send_trade_callout(cs, client_key, *refusal);
                    spdlog::info("[Quest] {} ({}): {} refused -- {}", state->identity.name, where, why, *refusal);
                    continue;
                }
                items_exchanged = true;
                spdlog::info("[Quest] {} ({}): {}: {}", state->identity.name, where, why, said);
            } else if (!action->grant_items.empty()) {
                aoc::world::StoryReward reward;
                for (const auto& g : action->grant_items) reward.items.push_back({g.item, g.quantity, 1});
                std::string said;
                const auto* consumes = action->response_type == "SpawnRelic" ? &action->remove : nullptr;
                if (const auto refusal = give_story_reward_whole(cs, client_key, *state, reward, said, aoc::drop_log::Kind::QuestAction, "use it again",
                                                               nullptr, nullptr, consumes)) {
                    send_trade_callout(cs, client_key, *refusal);
                    spdlog::info("[Quest] {} ({}): {} refused -- {}", state->identity.name, where, why, *refusal);
                    continue;
                }
                if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::QuestAction, state->identity.id, why, where, aoc::drop_log::items_of(reward.items));
                items_exchanged = consumes != nullptr;
                spdlog::info("[Quest] {} ({}): {}: {}", state->identity.name, where, why, said);
            }
            // Items a counting hand-over takes whole are left to it
            // (story_turn_in_covers): Safe, Fast, Sure's parcels.
            std::vector<uint64_t> taken;
            for (const auto& r : action->remove) taken.push_back(r.item);
            aoc::world::StoryEffects fx;
            // SpawnRelic's keys were taken by the same save that put the relic on the back.
            if (!items_exchanged) {
                if (aoc::world::story_turn_in_covers(*book, story_catalog(), taken))
                    fx.said.push_back(why + ": its items are left for the hand-over that takes them");
                else
                    for (const auto& r : action->remove) fx.removes.push_back({r.item, r.quantity, r.all, why});
            }
            apply_story_effects(cs, client_key, *state, *book, fx, where);
            for (const auto objective : action->reveal) {
                auto revealed = book->objective_action(story_run(cs, *state, &player), "RevealObjective", objective);
                if (revealed.any()) apply_story_effects(cs, client_key, *state, *book, revealed, why);
            }
            continue;
        }
        if (const auto* turn_in = story_turn_in_of(*book, *action)) {
            if (const auto why = take_story_turn_in(cs, client_key, *state, *turn_in, false)) {
                send_trade_callout(cs, client_key, *why);
                spdlog::info("[Quest] {} ({} at {}): {} is not handed over -- {}", state->identity.name, action->type,
                             where, turn_in->name, *why);
                continue;
            }
        }
        const auto run = story_run(cs, *state, &player);
        auto fx = book->dialogue_action(run, action->type, action->quest, action->objective);
        apply_story_effects(cs, client_key, *state, *book, fx, action->type + " at " + where);
    }
    forget_story_grants_given(given);
    return false;
}


/// A walk passed Automatic nodes on its way (`landing`): the actions of the
/// choices they took (DialogueCatalog::hop_actions: Bindur Flatfoot's
/// "Completes 0010", a legacy side quest's talk objective counted as the
/// greeting passes) run as it passes them, before the node it lands on
/// shows. True when they were held or refused.
bool GameServer::story_hops_taken(ClientState& cs, const std::string& client_key, const aoc::world::DialogueLanding& landing,
                      const std::string& where) {
    const auto actions = dialogue_catalog().hop_actions(landing);
    if (actions.empty()) return false;
    return run_story_dialogue_actions(cs, client_key, actions, where + " (its Automatic nodes)");
}


/// The node `node_id` shows: the dialogue visits it (its OnExit runs when the dialogue ends, `story_dialogue_exited`),
/// then its OnEnter actions run (or are held for the quest's QuestComplete window). `enter` is false when the actions
/// that led here were held or refused (the Automatic nodes' choices it passed, a choice's own): the node shows all the
/// same, so it is visited, but its OnEnter does not run. True when the OnEnter actions were held or refused.
bool GameServer::story_node_shown(ClientState& cs, const std::string& client_key, uint64_t node_id, bool enter) {
    // Visited first: Villager03_4 and Villager02_4, the nodes whose OnExit matters most, have no OnEnter to run.
    if (cs.dialogue.active) cs.dialogue.active->visit(node_id);
    const auto* node = dialogue_catalog().node(node_id);
    if (!enter || !node || node->on_enter.empty()) return false;
    std::vector<const aoc::world::DialogueAction*> actions;
    for (const auto& a : node->on_enter)
        if (a.quest_action()) actions.push_back(&a);
    return run_story_dialogue_actions(cs, client_key, actions, node->name);
}


/// The dialogue ended (`close_dialogue`, after its reset): the OnExit actions of the nodes it showed run, once each,
/// in the order they were first shown, through the handler a node's OnEnter goes through. The rule is ours, approved
/// on 2026-10-17 (#46 round 4): no capture shows when retail runs an OnExit (world/dialogue_exit.h). No
/// dialogue is open any more, so a completion they bring is paid at once, with no QuestComplete window to hold it.
void GameServer::story_dialogue_exited(ClientState& cs, const std::string& client_key, const std::vector<uint64_t>& visited) {
    const auto actions = aoc::world::exit_actions(dialogue_catalog(), visited);
    if (actions.empty()) return;
    run_story_dialogue_actions(cs, client_key, actions, "the end of the dialogue (OnExit)");
}


/// Pays a completed quest's reward in one stored step, as a commission's is
/// (commissions.inl complete_commission): every item where it belongs, then
/// the Adventuring XP and the node XP's line. Why not, when the bags have no
/// room -- then nothing is given, and the words end by telling the player to
/// make room and `again` ("speak with them again"; a quest object's "use it
/// again"). A crate goes onto the back or not at all (give_story_crate): with
/// one carried already, nothing is given and the words are retail's "Cannot
/// pickup crate.  Only one crate may be carried."; refused for any other
/// reason, a warning in the log and words that do not send the player to make
/// room, which cannot help. `said` gets what was given.
/// `also`: quests this reward completes, stored in the same transaction as the items (the inventory save's companion): a write that
/// fails gives nothing and refuses, never the reward given and the quest still open after a restart.
/// `kind`: what the reward is told to the drop log as; the item ledger's reason is its arrival_reason.
/// `stored`: any other rows that say the reward was given (the Destinies' paid markers, DestinyRelay::pay), written the same way, in the
/// inventory save's transaction, or alone in a transaction of their own when no item is given.
std::optional<std::string> GameServer::give_story_reward_whole(ClientState& cs, const std::string& client_key,
                                                   const aoc::world::CharacterSnapshot& state,
                                                   const aoc::world::StoryReward& reward, std::string& said,
                                                   aoc::drop_log::Kind kind,
                                                   const std::string& again,
                                                   const std::vector<aoc::world::StoryQuestInstance>* also,
                                                   const std::function<void(aoc::storage::pg::Session&)>* stored,
                                                   const std::vector<aoc::world::DialogueAction::Remove>* consumes) {
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    bool crate = false;
    for (const auto& item : reward.items) {
        aoc::items::EquipmentService::CraftOutput made;
        made.item_id = item.item;
        made.quantity = item.quantity;
        made.quality = item.quality;
        if (item_goes_on_back(item.item)) {
            // One at a time into the CargoHold, each with a crate GUID of its own: a second finds it taken.
            crate = true;
            made.quantity = 1;
            made.equip = aoc::items::EquipSlot::CargoHold;
            made.equip_only = true;
            for (uint32_t i = 1; i < item.quantity; ++i) {
                made.origin = story_crate_origin();
                outputs.push_back(made);
            }
            made.origin = story_crate_origin();
        }
        outputs.push_back(made);
    }
    // Each item said where it goes: a crate onto the back, a quest item into
    // the quest storage, a resource (Item.Resource.*) into a worn resource
    // bag, the rest into the backpack -- a refusal names only those that want
    // the room it lacks (1404's "resource bags have no room for Adventurer's
    // Shoulder Box" sent the player to the wrong bags).
    std::string items, resources, others, crates, quests;
    for (const auto& item : reward.items) {
        const auto words = fmt::format("{} x{}", item_display_name(item.item), item.quantity);
        items += (items.empty() ? "" : ", ") + words;
        auto& kind = item_goes_on_back(item.item)                       ? crates  // wants no room in the bags
                   : equipment_service().is_quest_item({item.item, 0}) ? quests
                   : story_item_is_resource(item.item)                  ? resources
                                                                        : others;
        kind += (kind.empty() ? "" : ", ") + words;
    }
    // Onto an equal stack held first, as retail's server adds an item: a
    // reward scroll joins the ones carried (docs/inventory-domain.md "Grants
    // top up an equal stack").
    for (auto& output : outputs) output.top_up = true;
    if (!outputs.empty()) {
        aoc::items::EquipmentService::CraftResult made;
        try {
            if (consumes && (!node_relics_ || !node_relics_->available()))
                throw std::runtime_error("Node relics are not available");
            if (consumes && transient_inventories_ && transient_inventories_->holds(state.identity.id))
                throw std::runtime_error("A test character has no durable inventory for a relic exchange");
            const auto craft = [&] {
                postgres_inventory().with_reason({aoc::drop_log::arrival_reason(kind)}, [&] {
                    if (consumes)
                        made = aoc::net::exchange_relic_pedestal_items(equipment_service(), inventory_repository(),
                                                                     state.identity.id, state.identity.class_name,
                                                                     kBackpackStorage.capacity, *consumes, outputs,
                                                                     &GameServer::random_item_instance_id, fdatetime_now_ticks());
                    else
                        made = equipment_service().craft_items(state.identity.id, state.identity.class_name,
                                                               kBackpackStorage.capacity, {}, outputs,
                                                               &GameServer::random_item_instance_id, fdatetime_now_ticks());
                });
            };
            if (also || stored || consumes)
                postgres_inventory().with_companion(
                    [&](aoc::storage::pg::Session& session) {
                        if (consumes) {
                            for (const auto& item : reward.items) {
                                const auto* relic = node_relics_->catalog().by_item_id(item.item);
                                if (relic && relic->quantity_limit > 0)
                                    aoc::storage::pg::NodeRelicStore::check_quantity(
                                        session, relic->relic_id, relic->item_id, relic->quantity_limit,
                                        runtime_relic_item_count(relic->item_id));
                            }
                        }
                        if (also)
                            for (const auto& q : *also) aoc::storage::pg::StoryQuestStore::save(session, state.identity.id, q);
                        if (stored) (*stored)(session);
                    },
                    craft);
            else
                craft();
        } catch (const std::exception& ex) {
            if (consumes) {
                reconcile_relic_inventory(cs, client_key, state);
            }
            // craft_items' three: "No room in the worn resource bags", "Backpack full", "Quest items full";
            // and a crate's "The equipment slot it goes into is taken" -- ICD_CargoActor's own FailMessage.
            const std::string what = ex.what();
            if (crate && what == "The equipment slot it goes into is taken")
                return std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::BackFull));
            if (what.find("Quest items") != std::string::npos)
                return fmt::format("Your quest items have no room for {}. Make room, then {}.",
                                   quests.empty() ? items : quests, again);
            if (what.find("resource bag") != std::string::npos)
                return fmt::format("Your resource bags have no room for {}. Make room, then {}.",
                                   resources.empty() ? items : resources, again);
            if (what.find("Backpack") != std::string::npos)
                return fmt::format("Your backpack has no room for {}. Make room, then {}.",
                                   others.empty() ? items : others, again);
            if (crate) {
                // Anything else a crate's equip_only output meets -- "It can only go into its equipment slot":
                // the CargoHold not permitted, or a rule that sends the item elsewhere first -- is the server's
                // fault, and no room the player makes helps.
                spdlog::warn("[Quest] {}: {} cannot be put on the back: {}", state.identity.name, crates, what);
                return "Cannot pickup crate: it could not be put on your back (" + what + ").";
            }
            return "The reward could not be given (" + what + "). Make room, then " + again + ".";
        }
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state.identity.id,
                                                                                                     made.inventory);
        // A reward with a crate has its Adds bracketed by the Drop Crate button (INFERRED from the node pack and the pickup; retail's quest-crate Add is not captured).
        const auto send_adds = [&] { return send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory); };
        if (!(crate ? bracket_crate_add(cs, cs.addr, client_key, state.identity.id, send_adds).added : send_adds()))
            cs.equipment_restore_sent = false;
        if (crate) sync_trader_sell_crate(cs, client_key, trader_back_of(made.inventory));
        said = items + (crate ? " given (the crate on the back)" : " given");
    } else if (also || stored) {
        // No item to carry the companion: the quests and the rows are recorded alone, before anything else is given.
        try {
            if (also)
                for (const auto& q : *also) story_store().save(state.identity.id, q);
            if (stored) {
                auto session = config_.require_database().session();
                aoc::storage::pg::Transaction transaction(session);
                (*stored)(session);
                transaction.commit();
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Quest] {}'s completion could not be stored: {}", state.identity.name, ex.what());
            return "The quest could not be recorded (" + std::string(ex.what()) + "); " + again + " in a moment.";
        }
    }
    const auto adventuring = reward.xp("Adventuring");
    if (adventuring > 0) said += (said.empty() ? "" : "; ") + grant_artisan_xp(state, 0, 0, adventuring, aoc::telemetry::XpSource::Quest);
    if (reward.node_xp && story_settings().node_xp) {
        const auto node_xp = node_xp_for_player(reward.node_xp, client_key);
        earn_node_experience(story_node_here(cs), node_xp);
        const bool line = send_node_experience_callout(cs, client_key, story_node_name(cs), node_xp);
        said += fmt::format("{}node XP {} ({})", said.empty() ? "" : "; ", node_xp,
                            line ? "the PlayerNodeExperience line sent" : "its line could not be sent");
    }
    return std::nullopt;
}


/// The name of the node the character stands in, for the node-XP line:
/// the city node of its zone of influence (design/city-nodes.json's
/// node_name: "Lionhold", "Bonfire").
std::string GameServer::story_node_name(const ClientState& cs) { return story_node_name(story_node_here(cs)); }

/// The name of `node` (design/city-nodes.json's node_name), "the node" for 0 or one the file does not name.
std::string GameServer::story_node_name(uint64_t node) {
    if (!node) return "the node";
    const auto& names = city_nodes_for_story();
    const auto found = names.find(node);
    return found == names.end() ? std::string("the node") : found->second;
}

/// design/city-nodes.json's names by node GUID, read once.
const std::map<uint64_t, std::string>& GameServer::city_nodes_for_story() {
    static const std::map<uint64_t, std::string> names = [this] {
        std::map<uint64_t, std::string> out;
        try {
            std::ifstream in(config_.design_directory / "city-nodes.json");
            if (!in) return out;
            const auto document = nlohmann::json::parse(in);
            for (const auto& r : document.at("records")) {
                const auto guid = std::stoull(r.at("guid").get<std::string>(), nullptr, 0);
                auto name = r.value("node_name", std::string{});
                // "Lionhold_0" and the like: the display name before its index.
                if (const auto cut = name.rfind('_'); cut != std::string::npos &&
                    name.find_first_not_of("0123456789", cut + 1) == std::string::npos)
                    name = name.substr(0, cut);
                out[guid] = name;
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Quest] design/city-nodes.json could not be read for node names: {}", ex.what());
        }
        return out;
    }();
    return names;
}


/// The QuestComplete window over what shows (ESubDialogueType 1, inferred:
/// no capture holds an NPC's): the quest, its instance and the objective the
/// talk completes, its reward as the journal shows it; the actions that
/// complete it held until its Accept (answer_story_sub_dialogue).
void GameServer::queue_story_completion(ClientState& cs, const std::string& client_key, const aoc::world::StoryQuestInstance& q,
                            uint64_t objective, const std::vector<const aoc::world::DialogueAction*>& actions,
                            const std::string& where) {
    namespace emit = aoc::protocol::emit;
    if (!cs.dialogue.active) return;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto& shown = cs.dialogue.sent;
    ClientState::DialogueReplication::Active::Pending pending;
    pending.type = emit::DialogueCodec::kSubQuestComplete;
    pending.node = shown.response_node;
    pending.quest = q.quest;
    pending.preview = q.instance;
    pending.before = shown;
    pending.where = where;
    for (const auto* a : actions) pending.actions.push_back(*a);
    emit::SubDialogueWire sub;
    sub.type = pending.type;
    sub.node = shown.response_node;
    sub.previous = shown.previous_node;
    sub.preview_instance = q.instance;
    sub.preview_quest = q.quest;
    sub.base_rewards = aoc::world::story_reward_wire(q.reward, story_catalog().types(), q.instance,
                                                     aoc::world::commission_ticks(q.started_at),
                                                     &design_catalogs().definitions);
    sub.node_id = static_cast<int64_t>(q.node);
    sub.quest_guid = q.instance;
    sub.quest = q.quest;
    sub.objectives = {objective};
    auto next = shown;
    next.sub_dialogues = {sub};
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, next, bits)) {
        spdlog::warn("[Dialogue] {}'s QuestComplete window for {} could not be sent; completed at once", who,
                     story_quest_words(q.quest));
        run_story_dialogue_actions(cs, client_key, actions, where, true);
        return;
    }
    cs.dialogue.active->pending = pending;
    spdlog::info("[Dialogue] {} is shown {}'s completion by {} (QueuedSubDialogues, SubDialogueType 1 QuestComplete, "
                 "objective {:#x}, reward {}; {} bits); Accept completes it", who, story_quest_words(q.quest),
                 cs.dialogue.active->npc_name, objective, story_reward_text(q.reward), bits);
}


/// F on a starting-area character, or the use of a quest object that opens
/// a dialogue (quest_objects.inl): what a quest has for `spawn`, before its
/// greeting -- a talk objective whose source it is, else a quest it offers
/// whose rule passes -- opened on the dynamic node. False when neither (the
/// greeting opens as before). A dialogue the client holds is closed first, its
/// OnExit actions run, before the character's state, the book, the context and
/// the talk are asked: they would show a quest the close is about to move
/// (Lenya's offer after Villager02_4 finishes IsLionholdSafe; #46 round
/// 4, review F3; test_dialogue_reopen).
bool GameServer::open_story_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& actor, uint64_t spawn,
                         const std::string& name, uint64_t dialogue_root, double reach_cm) {
    namespace emit = aoc::protocol::emit;
    if (story_catalog().empty() || !story_settings().story_quests || !spawn) return false;
    if (!cs.dialogue.sent.empty()) close_dialogue(cs, client_key, "it opens again");
    const auto state = character_states_.snapshot(client_key);
    if (!state) return false;
    auto* book = story_book(cs, *state);
    if (!book) return false;
    arrive_story_objectives(cs, client_key, *state, *book);
    auto player = dialogue_context_for(cs, client_key);
    // A talk objective or a turn-in that counts, whose source this character
    // is; else a quest it offers (world/story_quest_state.h story_talk, which
    // test_quest_chains walks every chain through).
    const auto talk = aoc::world::story_talk(*book, story_catalog(), dialogue_catalog(), spawn, player,
                                             story_settings());
    if (!talk) return false;
    const uint64_t node = talk->node;
    uint8_t type = talk->offer ? emit::DialogueCodec::kChoiceQuestOffer : emit::DialogueCodec::kChoiceObjective;
    const std::string& why = talk->why;
    if (!story_settings().dynamic_choice_types) type = 0;
    // A dynamic node that is itself an offer's AcceptQuest (1111's, 1102's) or
    // a hand-over: opened straight into its sub-dialogue, over an instance
    // naming the character and nothing else.
    if (const auto landing = dialogue_catalog().land(node, &player)) {
        if (const auto* landed = dialogue_catalog().node(landing->node); landed && landed->needs_sub_dialogue()) {
            cs.dialogue.active = ClientState::DialogueReplication::Active{actor.ObjectId, name, dialogue_root,
                                                                          "", reach_cm, false};
            cs.dialogue.active->spawn = spawn;
            emit::DialogueInstanceWire base;
            base.source = actor;
            base.in_greeting = true;
            spdlog::info("[Dialogue] {} talks to {}: {} -- the dynamic node {} is the {} node itself", who, name,
                         why, dialogue_node_text(landing->node), landed->type);
            story_hops_taken(cs, client_key, *landing, name);
            queue_story_sub_dialogue(cs, client_key, who, base, landing->node);
            return true;
        }
    }
    auto instance = dialogue_catalog().dynamic_instance(node, actor, type, &player);
    if (!instance) {
        spdlog::info("[Dialogue] {} talks to {}: {} opens on node {}, which lands nowhere for this player; the "
                     "greeting instead", who, name, why, dialogue_node_text(node));
        return false;
    }
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, *instance, bits)) {
        spdlog::warn("[Dialogue] {}'s dialogue with {} could not be sent: the controller channel takes nothing yet",
                     who, name);
        return true;
    }
    cs.dialogue.active = ClientState::DialogueReplication::Active{actor.ObjectId, name, dialogue_root, "",
                                                                  reach_cm, false};
    cs.dialogue.active->spawn = spawn;
    spdlog::info("[Dialogue] {} talks to {}: {} -- the dynamic node {}; offers {} as {} ({} bits)", who, name, why,
                 dialogue_node_text(instance->response_node), dialogue_choices_text(*instance),
                 type == emit::DialogueCodec::kChoiceObjective ? "Objective (6)"
                 : type == emit::DialogueCodec::kChoiceQuestOffer ? "QuestOffer (7)" : "Default (0)", bits);
    const auto hops = dialogue_catalog().land(node, &player);
    story_node_shown(cs, client_key, instance->response_node, !hops || !story_hops_taken(cs, client_key, *hops, name));
    return true;
}


/// The walk reached a Confirmation, AcceptQuest or TurnIn node: queued as a
/// sub-dialogue (QueuedSubDialogues, the treasure map's pkt63 layout) over
/// what shows, or -- with its switch off, or for a TurnIn -- taken at once.
void GameServer::queue_story_sub_dialogue(ClientState& cs, const std::string& client_key, const std::string& who,
                              const aoc::protocol::emit::DialogueInstanceWire& shown, uint64_t node_id,
                              const std::vector<const aoc::world::DialogueAction*>& after) {
    namespace emit = aoc::protocol::emit;
    const auto* node = dialogue_catalog().node(node_id);
    if (!node || !cs.dialogue.active) return;
    // A Confirmation taken at once (its switch off) lands on the next node,
    // which may be one again: a loop in the data stops here.
    struct Depth {
        int& n;
        explicit Depth(int& at) : n(++at) {}
        ~Depth() { --n; }
    } depth(story_sub_depth_);
    if (depth.n > 8) {
        close_dialogue(cs, client_key, "sub-dialogues lead to sub-dialogues eight deep at " + node->name);
        return;
    }
    const std::string npc = cs.dialogue.active->npc_name;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto player = dialogue_context_for(cs, client_key);
    ClientState::DialogueReplication::Active::Pending pending;
    pending.node = node_id;
    pending.next = node->on_success;
    pending.before = shown;
    emit::SubDialogueWire sub;
    sub.node = node_id;
    sub.previous = shown.response_node;
    sub.pending_next = node->on_success;
    if (node->type == "Confirmation") {
        pending.type = emit::DialogueCodec::kSubConfirmation;
        if (!story_settings().confirmation_sub_dialogue) {
            spdlog::info("[Dialogue] {}'s walk with {} reaches the Confirmation {} (\"{}\"); taken as Yes "
                         "(confirmation_sub_dialogue is off)", who, npc, node->name, node->confirm_header);
            cs.dialogue.active->pending = pending;
            answer_story_sub_dialogue(cs, client_key, true, "the switch");
            return;
        }
    } else if (node->type == "AcceptQuest") {
        pending.type = emit::DialogueCodec::kSubQuestAccept;
        pending.quest = node->quest;
        const auto* quest = story_catalog().quest(node->quest);
        // The Sheriff's "Where can I go to vote": CSQ_0150, a quest this server does not run, stands between the question and
        // its answer. The way a Confirmation's Yes goes (below), on to the node's OnSuccess, the Citizenship UI line.
        if (!quest && node_id == aoc::elections::MayorElections::kVoteQuestOfferNode) {
            pending.type = emit::DialogueCodec::kSubConfirmation;
            cs.dialogue.active->pending = pending;
            answer_story_sub_dialogue(cs, client_key, true, "CSQ_0150 is not run");
            return;
        }
        if (!quest) {
            send_trade_callout(cs, client_key, "That quest is not available yet.");
            close_dialogue(cs, client_key, fmt::format("the AcceptQuest node {} offers quest {:#x}, which is not in "
                                                       "design/story-quests.json", node->name, node->quest));
            return;
        }
        // A quest this server cannot see through is not offered, whichever
        // way the walk comes to it (a greeting's AcceptQuest node as much as
        // a giver's offer node, story_talk).
        if (quest->side && !story_settings().side_quests) {
            close_dialogue(cs, client_key, fmt::format("the AcceptQuest node {} offers the side quest {}, and "
                                                       "side_quests is off", node->name, story_quest_words(quest->id)));
            return;
        }
        if (!aoc::world::story_quest_offerable(*quest, story_settings())) {
            close_dialogue(cs, client_key, fmt::format("the AcceptQuest node {} offers {}, which cannot be finished "
                                                       "here (offer_unplayable is off)", node->name,
                                                       story_quest_words(quest->id)));
            return;
        }
        auto* book = story_book(cs, *state);
        const auto refused = book ? book->start_refusal(story_catalog(), *quest, &player)
                                  : std::optional<std::string>("the quests could not be read");
        if (refused) {
            send_trade_callout(cs, client_key, *refused);
            close_dialogue(cs, client_key, "the offer of " + quest->name + " is refused: " + *refused);
            return;
        }
        pending.preview = new_commission_guid();
        const auto reward = roll_story_reward(*quest, static_cast<int32_t>(state->identity.level));
        // One offer waits at a time: the one before, never answered (the
        // window shut, the player walked off), is let go.
        cs.story_offers.clear();
        cs.story_offers[aoc::world::commission_guid_hex(pending.preview)] = {quest->id, reward};
        if (!story_settings().accept_sub_dialogue) {
            spdlog::info("[Dialogue] {}'s walk with {} reaches the AcceptQuest {}; {} is taken at once "
                         "(accept_sub_dialogue is off)", who, npc, node->name, quest->name);
            cs.dialogue.active->pending = pending;
            answer_story_sub_dialogue(cs, client_key, true, "the switch");
            return;
        }
        sub.preview_instance = pending.preview;
        sub.preview_quest = quest->id;
        for (const auto& o : quest->objectives)
            if (o.awake && !o.hidden) sub.initial_objectives.push_back(o.id);
        sub.base_rewards = aoc::world::story_reward_wire(reward, story_catalog().types(), pending.preview,
                                                         aoc::world::commission_ticks(synchronized_seconds()),
                                                         &design_catalogs().definitions);
        sub.quest = quest->id;
    } else if (node->type == "TurnIn") {
        // A hand-over (Ash's "Ironface?" leads to one): the node's own words
        // with the quest's completion window over them, whose Accept takes
        // the items and does the objective (hand_in_at_story_node).
        hand_in_at_story_node(cs, client_key, who, shown, *node, after);
        return;
    } else {
        close_dialogue(cs, client_key, "the walk reaches the " + node->type + " node " + node->name +
                                           ", which this server does not show");
        return;
    }
    sub.type = pending.type;
    auto next = shown;
    next.sub_dialogues = {sub};
    if (pending.type == emit::DialogueCodec::kSubQuestAccept) {
        // The node's own text is what the window shows over the offer
        // (the widget reads SubDialogueNodeId's Text, exe protocol-ref).
        next.previous_node = shown.current_node;
        next.previous_choice_node = shown.response_node;
        next.current_node = node_id;
        next.response_node = node_id;
        next.choices.clear();
        next.in_greeting = false;
    }
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, next, bits)) {
        spdlog::warn("[Dialogue] {}'s sub-dialogue with {} could not be sent", who, npc);
        return;
    }
    cs.dialogue.active->pending = pending;
    spdlog::info("[Dialogue] {} is shown {} by {}: {} (QueuedSubDialogues, SubDialogueType {}{}; {} bits)", who,
                 pending.type == emit::DialogueCodec::kSubConfirmation ? "a Confirmation" : "a quest to accept",
                 npc, dialogue_node_text(node_id), pending.type,
                 pending.type == emit::DialogueCodec::kSubConfirmation
                     ? fmt::format(", \"{}\" {}/{}", node->confirm_header, node->confirm_text, node->deny_text)
                     : fmt::format(", {} preview {} reward {}", story_quest_words(pending.quest),
                                   aoc::world::commission_guid_hex(pending.preview),
                                   story_reward_text(cs.story_offers[aoc::world::commission_guid_hex(pending.preview)]
                                                         .second)),
                 bits);
}


/// A quest's completion window accepted (`answer_story_sub_dialogue`, #1084): when the dialogue then offers
/// nothing more -- the NPC's last words with no choice, or closed after a hand-over -- and `speaker` has a next part
/// for the player now (a talk objective whose source it is, a quest it offers: story_talk, as F asks), that part opens
/// in the same conversation, through `open_story_dialogue` as F on the NPC would open it. Before, the conversation
/// stopped on the last words and the next quest of a chain (Helmlord Avenmoor's A Shadow of Proof after Emberbound)
/// showed only once the player pressed F again. Nothing changes when the dialogue still offers a choice or waits on
/// another window, when the speaker is no story character (an item's dialogue), or with `continue_after_completion`
/// off (config/story-quests.json). Ours: no capture shows what retail does after the window.
void GameServer::continue_story_talk(ClientState& cs, const std::string& client_key,
                         const ClientState::DialogueReplication::Active& speaker,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& source) {
    if (!story_settings().continue_after_completion || !speaker.spawn || speaker.item) return;
    if (cs.dialogue.active && (cs.dialogue.active->pending || !cs.dialogue.sent.choices.empty())) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    auto* book = story_book(cs, *state);
    if (!book) return;
    const auto player = dialogue_context_for(cs, client_key);
    const auto talk = aoc::world::story_talk(*book, story_catalog(), dialogue_catalog(), speaker.spawn, player,
                                             story_settings());
    if (!talk) return;
    spdlog::info("[Dialogue] {}'s completion window at {} is accepted and nothing more is offered: {} opens next",
                 state->identity.name, speaker.npc_name, talk->why);
    open_story_dialogue(cs, client_key, state->identity.name, source, speaker.spawn, speaker.npc_name, speaker.root,
                        speaker.reach_cm);
}


/// 834 SubDialogue Accept or Decline, the answer to the queued one: a
/// Confirmation's Yes goes on to its OnSuccessNode, an AcceptQuest's Accept
/// starts the quest with the reward its offer showed; No or Decline shows
/// again what showed before it.
void GameServer::answer_story_sub_dialogue(ClientState& cs, const std::string& client_key, bool accept, const std::string& via) {
    namespace emit = aoc::protocol::emit;
    if (!cs.dialogue.active || !cs.dialogue.active->pending) {
        spdlog::info("[Dialogue] {}: a sub-dialogue answer ({}), and none waits; ignored", client_key, via);
        return;
    }
    const auto pending = *cs.dialogue.active->pending;
    cs.dialogue.active->pending.reset();
    const std::string npc = cs.dialogue.active->npc_name;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const std::string& who = state->identity.name;
    const auto* node = dialogue_catalog().node(pending.node);
    auto player = dialogue_context_for(cs, client_key);
    // #356: a treasure map's offer (treasure_maps.cpp) -- the hunt starts bound to the map, or is refused.
    if (pending.type == emit::DialogueCodec::kSubQuestAccept && !pending.node &&
        answer_treasure_offer(cs, client_key, *state, pending.quest, accept, via))
        return;
    if (pending.type == emit::DialogueCodec::kSubQuestComplete) {
        // Who is spoken to, out of the dialogue before a hand-over's end may close it: the next part opens with them.
        const auto speaker = *cs.dialogue.active;
        const auto source = cs.dialogue.sent.source;
        // The QuestComplete window: Accept runs the actions it held -- the
        // reward paid in one step, or refused for want of room -- and what
        // showed before shows again without the window; Decline completes
        // nothing, and talking again brings the window back.
        bool held = false;
        if (accept) {
            std::vector<const aoc::world::DialogueAction*> actions;
            for (const auto& a : pending.actions) actions.push_back(&a);
            held = run_story_dialogue_actions(cs, client_key, actions, pending.where, true);
        }
        spdlog::info("[Dialogue] {} {} {}'s completion at {}{}", who, accept ? "accepts" : "declines",
                     story_quest_words(pending.quest), npc,
                     accept && held ? " (refused: see above)" : accept ? "" : "; nothing is completed");
        if (!cs.dialogue.active) return;
        if (pending.then_close) {
            // The choice teleports too: the player is moved now, which closes
            // the dialogue (action_teleports.inl).
            if (const auto* teleport = pending.then_teleport ? action_teleports().response(pending.then_teleport)
                                                             : nullptr) {
                run_action_teleport(cs, client_key, who, *teleport,
                                    fmt::format("{} of {}, its completion window {},", pending.where, npc,
                                                accept ? "accepted" : "declined"));
                return;
            }
            close_dialogue(cs, client_key, accept ? "the completion window is answered, after a closing choice"
                                                  : "the completion window is declined, after a closing choice");
            return;
        }
        // A hand-over at a TurnIn node, accepted and done: what follows the
        // node shows (its OnSuccessNode, or the dialogue closes).
        if (pending.after_hand_in && accept && !held)
            if (const auto* turn_in = dialogue_catalog().node(pending.after_hand_in)) {
                show_after_hand_in(cs, client_key, who, pending.before, *turn_in, true);
                continue_story_talk(cs, client_key, speaker, source);
                return;
            }
        auto again = pending.before;
        again.sub_dialogues.clear();
        size_t bits = 0;
        if (!send_dialogue(cs, client_key, again, bits)) {
            close_dialogue(cs, client_key, "the dialogue could not go on after the completion window");
            return;
        }
        // Held from a choice: the node it led to has its OnEnter now (a
        // chain's next quest offered there, say).
        if (accept && !held && pending.then_node) story_node_shown(cs, client_key, pending.then_node);
        if (accept && !held) continue_story_talk(cs, client_key, speaker, source);
        return;
    }
    if (!accept) {
        if (pending.type == emit::DialogueCodec::kSubQuestAccept)
            cs.story_offers.erase(aoc::world::commission_guid_hex(pending.preview));
        // An offer the dialogue opened straight into (a dynamic node that is
        // its AcceptQuest) has nothing before it to show again.
        if (!pending.before.response_node) {
            close_dialogue(cs, client_key, "declined, with nothing before it");
            return;
        }
        size_t bits = 0;
        const bool sent = send_dialogue(cs, client_key, pending.before, bits);
        spdlog::info("[Dialogue] {} declines {} of {}: the node before shows again ({}, {} bits)", who,
                     node ? node->name : std::string("the sub-dialogue"), npc, sent ? "sent" : "NOT sent", bits);
        return;
    }
    if (pending.type == emit::DialogueCodec::kSubQuestAccept) {
        const auto offer = cs.story_offers.find(aoc::world::commission_guid_hex(pending.preview));
        const auto* quest = story_catalog().quest(pending.quest);
        auto* book = story_book(cs, *state);
        std::optional<std::string> refused;
        if (!quest) refused = "the quest is not known";
        else if (!book) refused = "your quests could not be read; try again shortly";
        else
            refused = start_story_quest(cs, client_key, *state, *book, *quest,
                                        "accepted from " + npc + " (" + via + ")", true, pending.preview,
                                        offer != cs.story_offers.end() ? std::optional(offer->second.second)
                                                                       : std::nullopt);
        if (offer != cs.story_offers.end()) cs.story_offers.erase(offer);
        if (refused) {
            send_trade_callout(cs, client_key, *refused);
            spdlog::info("[Dialogue] {} accepts {} from {}: refused -- {}", who,
                         quest ? quest->name : std::string("?"), npc, *refused);
        }
    }
    // On to the OnSuccessNode, or the dialogue closes.
    const auto landing = pending.next ? dialogue_catalog().land(pending.next, &player) : std::nullopt;
    if (!landing) {
        close_dialogue(cs, client_key, pending.type == emit::DialogueCodec::kSubQuestAccept
                                           ? "the quest is accepted" : "Yes, and nothing follows");
        return;
    }
    if (const auto* landed = dialogue_catalog().node(landing->node); landed && landed->needs_sub_dialogue()) {
        story_hops_taken(cs, client_key, *landing, npc);
        queue_story_sub_dialogue(cs, client_key, who, pending.before, landing->node);
        return;
    }
    auto next = dialogue_catalog().advanced_instance(pending.before, 0, *landing, &player);
    next.sub_dialogues.clear();
    next.previous_node = pending.before.response_node;
    next.previous_choice_node = pending.node;
    next.previous_choice_index = 0;
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, next, bits)) {
        spdlog::warn("[Dialogue] {}'s dialogue with {} could not go on after {}", who, npc,
                     node ? node->name : std::string("the sub-dialogue"));
        return;
    }
    spdlog::info("[Dialogue] {} answers Yes to {} of {}: on to node {}; offers {} ({} bits)", who,
                 node ? node->name : std::string("the sub-dialogue"), npc, dialogue_node_text(next.response_node),
                 dialogue_choices_text(next), bits);
    story_node_shown(cs, client_key, next.response_node, !story_hops_taken(cs, client_key, *landing, npc));
}


/// The walk reached a TurnIn node (retail's ItemTurnIn sub-dialogue, whose
/// window no capture holds): each counting TurnIn objective the node names is
/// handed over here -- its items taken (take_story_turn_in), the objective
/// completed as a dialogue would, behind the quest's QuestComplete window
/// when that completes it -- then the node's OnSuccessNode shows, or the
/// node's own words (Ash: "Leave 'em with me..."), or the dialogue closes.
/// Without the items: said with a callout, nothing taken, the dialogue closed.
void GameServer::hand_in_at_story_node(ClientState& cs, const std::string& client_key, const std::string& who,
                           const aoc::protocol::emit::DialogueInstanceWire& shown, const aoc::world::DialogueNode& node,
                           const std::vector<const aoc::world::DialogueAction*>& after) {
    const auto state = character_states_.snapshot(client_key);
    auto* book = state ? story_book(cs, *state) : nullptr;
    if (!book || !cs.dialogue.active) {
        close_dialogue(cs, client_key, "the quests could not be read for the hand-over at " + node.name);
        return;
    }
    const std::string npc = cs.dialogue.active->npc_name;
    std::vector<aoc::world::DialogueAction> actions;
    for (const auto objective : node.objectives) {
        aoc::world::DialogueAction action;
        action.type = "CompleteDialogueObjective";
        action.quest = node.quest;
        action.objective = objective;
        if (story_turn_in_of(*book, action)) actions.push_back(action);
    }
    if (actions.empty()) {
        // Nothing to hand over: the choice's actions held for it run as they would have before it.
        if (!after.empty()) run_story_dialogue_actions(cs, client_key, after, node.name);
        close_dialogue(cs, client_key, fmt::format("the walk reaches the TurnIn node {}, and no hand-over of {} waits "
                                                   "for this player", node.name, story_quest_words(node.quest)));
        return;
    }
    std::vector<const aoc::world::DialogueAction*> pointers;
    for (const auto& a : actions) pointers.push_back(&a);
    pointers.insert(pointers.end(), after.begin(), after.end());
    if (const auto refused = story_turn_in_refusal(cs, client_key, pointers)) {
        send_trade_callout(cs, client_key, *refused);
        close_dialogue(cs, client_key, "the hand-over at " + node.name + " is refused: " + *refused);
        return;
    }
    // A hand-over that completes its quest shows the quest's QuestComplete
    // window, as a talk's completion does (1034's "Ironface?", 1036's
    // "Pulverize these.", 1021's gear, 1410's intel: each objective has
    // bShowQuestCompletionDialogue): the node's own words show, the window
    // over them, and its Accept takes the items and pays the reward; then
    // what follows the node shows (`show_after_hand_in`). Declined, nothing
    // is taken, and talking again brings it back.
    if (story_settings().completion_sub_dialogue) {
        auto view = shown;
        if (!node.text.empty()) {
            view.previous_node = shown.current_node;
            view.previous_choice_node = shown.response_node;
            view.current_node = node.id;
            view.response_node = node.id;
            view.choices.clear();
            view.in_greeting = false;
        }
        view.sub_dialogues.clear();
        size_t bits = 0;
        if (view.response_node && send_dialogue(cs, client_key, view, bits)) {
            const bool held = run_story_dialogue_actions(cs, client_key, pointers, node.name, false);
            if (held && cs.dialogue.active && cs.dialogue.active->pending &&
                cs.dialogue.active->pending->type == aoc::protocol::emit::DialogueCodec::kSubQuestComplete) {
                cs.dialogue.active->pending->after_hand_in = node.id;
                spdlog::info("[Dialogue] {} hands {}'s items to {} at the TurnIn node {}: its completion window "
                             "first; Accept hands them over", who, story_quest_words(node.quest), npc, node.name);
                return;
            }
            if (held) {
                close_dialogue(cs, client_key, "the hand-over at " + node.name + " is refused");
                return;
            }
            spdlog::info("[Dialogue] {} hands {}'s items to {} at the TurnIn node {}", who,
                         story_quest_words(node.quest), npc, node.name);
            show_after_hand_in(cs, client_key, who, view, node, !node.text.empty());
            return;
        }
    }
    spdlog::info("[Dialogue] {} hands {}'s items to {} at the TurnIn node {}", who, story_quest_words(node.quest), npc,
                 node.name);
    // With the window off, the hand-over is done at once -- but a reward
    // with no room refuses it, and nothing is taken.
    if (run_story_dialogue_actions(cs, client_key, pointers, node.name, true)) {
        close_dialogue(cs, client_key, "the hand-over at " + node.name + " is refused");
        return;
    }
    show_after_hand_in(cs, client_key, who, shown, node);
}


/// What shows after a hand-over at TurnIn node `node` (over `shown`): the
/// node's OnSuccessNode -- a sub-dialogue queued, or the node it lands on --
/// or the node's own words with its choices, or, with neither, the dialogue
/// closes. With `words_shown` (the completion window showed over them), a
/// node with no choices and nothing after it closes rather than showing its
/// words again (the Fire Tender's "Have you got some more trash for the
/// fire?" after the quest is done).
void GameServer::show_after_hand_in(ClientState& cs, const std::string& client_key, const std::string& who,
                        const aoc::protocol::emit::DialogueInstanceWire& shown, const aoc::world::DialogueNode& node,
                        bool words_shown) {
    if (!cs.dialogue.active) return;
    const std::string npc = cs.dialogue.active->npc_name;
    auto player = dialogue_context_for(cs, client_key);
    const auto landing = node.on_success ? dialogue_catalog().land(node.on_success, &player) : std::nullopt;
    if (landing) {
        if (const auto* landed = dialogue_catalog().node(landing->node); landed && landed->needs_sub_dialogue()) {
            story_hops_taken(cs, client_key, *landing, npc);
            queue_story_sub_dialogue(cs, client_key, who, shown, landing->node);
            return;
        }
    }
    aoc::protocol::emit::DialogueInstanceWire next;
    if (landing) {
        next = dialogue_catalog().advanced_instance(shown, 0, *landing, &player);
    } else if (!node.text.empty()) {
        next = shown;
        if (shown.response_node != node.id) {
            next.previous_node = shown.current_node;
            next.previous_choice_node = shown.response_node;
            next.current_node = node.id;
            next.response_node = node.id;
        }
        next.choices = dialogue_catalog().choices_of(node.id, &player);
        next.in_greeting = false;
        if (words_shown && next.choices.empty()) {
            close_dialogue(cs, client_key, "the hand-over at " + node.name + " is done (its words were shown)");
            return;
        }
    } else {
        close_dialogue(cs, client_key, "the hand-over at " + node.name + " is done");
        return;
    }
    next.sub_dialogues.clear();
    size_t bits = 0;
    if (!send_dialogue(cs, client_key, next, bits)) {
        spdlog::warn("[Dialogue] {}'s dialogue with {} could not go on after the hand-over at {}", who, npc, node.name);
        return;
    }
    spdlog::info("[Dialogue] {} talks to {}: after the hand-over, node {}; offers {} ({} bits)", who, npc,
                 dialogue_node_text(next.response_node), dialogue_choices_text(next), bits);
    if (landing)
        story_node_shown(cs, client_key, next.response_node, !story_hops_taken(cs, client_key, *landing, npc));
}


// ---- 374 abandon ------------------------------------------------------------------------------------------

/// 374 names `instance`, which is no commission: a story quest's, abandoned
/// when it may be -- and its quest items taken (story_quest_items_leave), as
/// retail answered the treasure hunt's 374 with a 236 Remove of its map. A
/// sub quest and the running quest that waits for it go together
/// (StoryQuestBook::abandoned_with), and neither goes when one of them cannot
/// be abandoned. True when it named one.
bool GameServer::abandon_story_quest(ClientState& cs, const std::string& client_key, const aoc::world::StoryGuid& instance,
                         const std::string& via) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return false;
    auto* book = story_book(cs, *state);
    if (!book) return false;
    const aoc::world::StoryQuestInstance* found = nullptr;
    for (const auto& q : book->active())
        if (q.instance == instance) found = &q;
    if (!found) return false;
    // #356: a treasure hunt takes its map with it, in the same stored step (treasure_maps.cpp).
    if (abandon_treasure_hunt(cs, client_key, *state, *found, via)) return true;
    const uint64_t asked = found->quest;
    const auto* quest = story_catalog().quest(asked);
    const std::string& who = state->identity.name;
    const auto together = book->abandoned_with(story_catalog(), asked);
    for (const auto id : together) {
        const auto* kept = story_catalog().quest(id);
        if (!kept || kept->can_abandon) continue;
        const std::string title = quest ? quest->title : std::string("This quest");
        send_trade_callout(cs, client_key, id == asked ? title + " cannot be abandoned."
                                                       : title + " cannot be abandoned without " + kept->title +
                                                             ", which cannot be.");
        spdlog::info("[Quest] {} asks to abandon {} ({}): refused, {} cannot be abandoned (bCanAbandon 0)", who,
                     story_quest_words(asked), via, id == asked ? std::string("it") : story_quest_words(id));
        // The client took it off its list; it goes back.
        size_t bits = 0;
        send_story_items(cs, client_key, {found}, bits);
        return true;
    }
    for (const auto id : together) {
        const auto* def = story_catalog().quest(id);
        const auto gone = book->abandon(id);
        if (!gone) continue;
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state->identity.id, aoc::telemetry::Milestone::QuestAbandon, {}, 0, 0, 0, gone->quest);
        const std::string how = id == asked ? via : via + ", with " + story_quest_words(asked);
        try {
            story_store().remove(state->identity.id, gone->quest);
        } catch (const std::exception& ex) {
            spdlog::warn("[Quest] {}'s abandoned {} could not be deleted from the store ({}); the next read brings it back",
                         who, story_quest_words(gone->quest), ex.what());
        }
        if (def) {
            // The sets stay on, but the character's own forget which creatures they stood: a retaken quest stands its ambush anew
            // (QuestSpawns::forget_stood; #46 round 7).
            if (quest_spawns_) quest_spawns_->forget_stood(state->identity.id, *def);
            aoc::world::StoryEffects fx;
            aoc::world::story_quest_items_leave(*def, "is abandoned", fx);
            if (fx.any()) apply_story_effects(cs, client_key, *state, *book, fx, how);
        }
        size_t bits = 0;
        const bool removed = send_story_removed(cs, client_key, *gone, bits);
        const bool toast = def && send_quest_toast(cs, client_key, def->title, "Quest_Toast_Abandoned",
                                                   commission_catalog().toasts().abandoned);
        spdlog::info("[Quest] {} abandons {} ({}): fields 2, 3 and 4 deletes {} ({} bits), Quest_Toast_Abandoned {}", who,
                     story_quest_words(gone->quest), how, removed ? "sent" : "NOT sent", bits, toast ? "sent" : "not sent");
    }
    return true;
}


// ---- GM commands (docs/chat-commands.md) --------------------------------------------------------------------

/// `!quest`.
void GameServer::add_story_quest_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!quest", "[list | grant <name> | step [n] <name> | done <name> | abandon <name> | reset <name|all> | "
                         "where [name] | vars]",
               "your story quests (docs/starter-quests.md): lists them with their objectives; grants one whatever "
               "its rule; moves its first counting objective on n (a kill, a talk, an attunement...); succeeds its "
               "counting objectives until it completes; abandons it; forgets it (or all, with the variables) and "
               "takes its quest items; shows where its active objectives are, with !goto; lists the player variables",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto state = character_states_.snapshot(client_key);
                   if (!state) return in.reply("Character is no longer in the world");
                   const auto& catalog = story_catalog();
                   if (catalog.empty()) return in.reply("No story quests are loaded (design/story-quests.json)");
                   auto* book = story_book(cs, *state);
                   if (!book) return in.reply("Your quests could not be read; try again in 30 s");
                   const std::string verb = in.empty() ? "list" : aoc::world::crafting_word(in.arguments[0]);
                   const auto pick = [&](const std::string& words) -> const aoc::world::StoryQuest* {
                       const auto named = catalog.named(words);
                       for (const auto* q : named)
                           if (book->find(q->id)) return q;
                       return named.empty() ? nullptr : named.front();
                   };
                   if (verb == "list") {
                       in.reply(fmt::format("{} story quest(s) running, {} completed:", book->active().size(),
                                            book->completed().size()));
                       for (const auto& q : book->active())
                           in.reply(story_quest_words(q.quest) + ": " + story_objectives_text(q));
                       auto player = dialogue_context_for(cs, client_key);
                       // What F on the giver would offer (story_offer_open): its `after` quests done too.
                       std::string open;
                       for (const auto* q : catalog.quests())
                           for (const auto& giver : q->givers)
                               if (aoc::world::story_offer_open(*book, catalog, *q, giver, player, story_settings())) {
                                   open += fmt::format("{}{} (from {})", open.empty() ? "" : ", ", q->title,
                                                       giver.npc_name);
                                   break;
                               }
                       if (!open.empty()) in.reply("Offered to you now: " + open);
                       // The markers the client holds (field 5, settle_story_givers).
                       std::string marked;
                       for (const auto& [key, sent] : cs.quests.givers)
                           if (sent.mark)
                               marked += fmt::format("{}{} ({})", marked.empty() ? "" : ", ", sent.npc_name,
                                                     catalog.quest(sent.mark->quest)
                                                         ? catalog.quest(sent.mark->quest)->title
                                                         : std::string("?"));
                       in.reply(!story_settings().quest_giver_markers
                                    ? std::string("Quest-giver markers are off (config/story-quests.json "
                                                  "quest_giver_markers)")
                                    : marked.empty() ? std::string("No quest giver is marked for you")
                                                     : "Marked for you: " + marked);
                       return;
                   }
                   if (verb == "vars") {
                       if (book->variables().empty()) return in.reply("No player variables are set");
                       for (const auto& [name, value] : book->variables()) in.reply(fmt::format("{} = {}", name, value));
                       return;
                   }
                   if (verb == "grant") {
                       const auto* quest = pick(in.join(1));
                       if (!quest) return in.reply("No story quest is called that; !quest list");
                       if (const auto refused = start_story_quest(cs, client_key, *state, *book, *quest,
                                                                  "!quest grant", false))
                           return in.reply(*refused);
                       return in.reply(quest->title + " granted");
                   }
                   if (verb == "step" || verb == "done") {
                       uint32_t n = 1;
                       size_t from = 1;
                       if (verb == "step" && in.count_before_name(1)) {
                           n = *in.count_before_name(1);
                           from = 2;
                       }
                       const auto* quest = pick(in.join(from));
                       const auto* running = quest ? book->find(quest->id) : nullptr;
                       if (!running) return in.reply("You are on no such quest; !quest list");
                       auto player = dialogue_context_for(cs, client_key);
                       for (int guard = 0; guard < 32; ++guard) {
                           running = book->find(quest->id);
                           if (!running) break;
                           uint64_t objective = 0;
                           uint32_t need = 0;
                           for (const auto& s : running->objectives) {
                               const auto* o = quest->objective(s.objective);
                               if (o && s.counting()) {
                                   objective = o->id;
                                   need = o->target() - std::min(s.count, o->target());
                                   break;
                               }
                           }
                           if (!objective) break;
                           const auto run = story_run(cs, *state, &player);
                           auto fx = book->progress(run, quest->id, objective, verb == "done" ? need : n);
                           apply_story_effects(cs, client_key, *state, *book, fx, "!quest " + verb);
                           if (verb == "step") break;
                       }
                       const auto* now = book->find(quest->id);
                       return in.reply(now ? story_quest_words(quest->id) + ": " + story_objectives_text(*now)
                                           : quest->title + (book->was_completed(quest->id) ? " is completed"
                                                                                             : " has ended"));
                   }
                   if (verb == "abandon") {
                       const auto* quest = pick(in.join(1));
                       const auto* running = quest ? book->find(quest->id) : nullptr;
                       if (!running) return in.reply("You are on no such quest");
                       abandon_story_quest(cs, client_key, running->instance, "!quest abandon");
                       return in.reply(book->find(quest->id) ? quest->title + " stays (it cannot be abandoned)"
                                                             : quest->title + " abandoned");
                   }
                   if (verb == "reset") {
                       cs.story_givers_dirty = true;  // what the givers offer is asked again
                       const std::string what = in.join(1);
                       if (aoc::world::crafting_word(what) == "all") {
                           std::vector<aoc::world::StoryQuestInstance> all(book->active().begin(), book->active().end());
                           // Forgotten as if never taken: the quest items of every quest the book knew go too
                           // (story_quest_items_leave) -- a Collect objective would take one still held for done.
                           std::set<uint64_t> known;
                           for (const auto& q : all) known.insert(q.quest);
                           for (const auto& [quest, at] : book->completed()) known.insert(quest);
                           for (const auto& [quest, at] : book->failed()) known.insert(quest);
                           aoc::world::StoryEffects fx;
                           for (const auto quest : known)
                               if (const auto* q = catalog.quest(quest)) {
                                   aoc::world::story_quest_items_leave(*q, "is forgotten", fx);
                                   // Its sets forget what they stood: a retaken quest stands its ambush anew (#46 round 7).
                                   if (quest_spawns_) quest_spawns_->forget_stood(state->identity.id, *q);
                               }
                           if (fx.any()) apply_story_effects(cs, client_key, *state, *book, fx, "!quest reset all");
                           for (const auto& q : all) {
                               size_t bits = 0;
                               send_story_removed(cs, client_key, q, bits);
                           }
                           book->clear();
                           int rows = 0;
                           try {
                               rows = story_store().remove_all(state->identity.id);
                           } catch (const std::exception& ex) {
                               spdlog::warn("[Quest] {}'s story quests could not be deleted: {}", state->identity.name,
                                            ex.what());
                           }
                           cs.story_zoi = 0;  // the zone is asked again, and grants again
                           spdlog::info("[Quest] {}'s story quests and variables are reset (!quest reset all): {} "
                                        "rows", state->identity.name, rows);
                           return in.reply(fmt::format("{} quest row(s) and every variable forgotten; the zone you "
                                                       "stand in grants again", rows));
                       }
                       const auto* quest = pick(what);
                       if (!quest) return in.reply("No story quest is called that");
                       // Its quest items go with it, running or done (story_quest_items_leave).
                       aoc::world::StoryEffects fx;
                       aoc::world::story_quest_items_leave(*quest, "is forgotten", fx);
                       if (fx.any()) apply_story_effects(cs, client_key, *state, *book, fx, "!quest reset");
                       // Its sets forget what they stood: a retaken quest stands its ambush anew (#46 round 7).
                       if (quest_spawns_) quest_spawns_->forget_stood(state->identity.id, *quest);
                       if (const auto* running = book->find(quest->id)) {
                           size_t bits = 0;
                           send_story_removed(cs, client_key, *running, bits);
                       }
                       book->forget(quest->id);
                       try {
                           story_store().remove(state->identity.id, quest->id);
                       } catch (const std::exception&) {}
                       return in.reply(quest->title + " forgotten (its variables stay: !quest reset all)");
                   }
                   if (verb == "where") {
                       size_t shown = 0;
                       for (const auto& q : book->active()) {
                           const auto* quest = catalog.quest(q.quest);
                           if (!quest || (in.size() > 1 && quest != pick(in.join(1)))) continue;
                           for (const auto& s : q.objectives) {
                               const auto* o = quest->objective(s.objective);
                               if (!o || !s.counting()) continue;
                               for (const auto& m : o->markers) {
                                   in.reply(fmt::format("{}: {} -- !goto {:.0f} {:.0f} {:.0f}", quest->title,
                                                        o->text.empty() ? o->name : o->text, m.center[0], m.center[1],
                                                        m.center[2] + 200));
                                   ++shown;
                               }
                           }
                       }
                       if (!shown) in.reply("No active objective has a place to show");
                       return;
                   }
                   in.reply("Usage: !quest [list | grant <name> | step [n] <name> | done <name> | abandon <name> | "
                            "reset <name|all> | where [name] | vars]");
               }});
}

