// Out-of-line GameServer members split from consumables.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "abilities/pet_landings.h"
#include "items/loot_box_open.h"
#include "items/item_rarity.h"


/// design/item-activations.json, read once. Missing, nothing an item casts
/// is loaded and a use is logged and ignored, as before.
const aoc::items::ItemActivationCatalog& GameServer::item_activations() {
    std::call_once(item_activations_once_, [this] {
        const auto path = config_.design_directory / "item-activations.json";
        try {
            std::ifstream in(path);
            if (!in) {
                spdlog::warn("[ItemUse] {} is missing: no item's use casts anything", path.string());
                return;
            }
            item_activations_ = aoc::items::ItemActivationCatalog::from_json(nlohmann::json::parse(in));
            const auto corrections = aoc::util::resolve_config_file(
                "design-corrections.json", path.parent_path().parent_path() / "config");
            const auto overridden = item_activations_.apply_design_corrections(corrections);
            spdlog::info("[ItemUse] {} item activations read from {}{}", item_activations_.size(), path.string(),
                         overridden ? fmt::format(" ({} cast override(s))", overridden) : std::string());
        } catch (const std::exception& ex) {
            spdlog::error("[ItemUse] {} could not be read: {}", path.string(), ex.what());
        }
    });
    return item_activations_;
}


/// design/reward-tables.json, read once. Missing, a loot box does not open.
const aoc::items::RewardTableCatalog& GameServer::reward_tables() {
    std::call_once(reward_tables_once_, [this] {
        const auto path = config_.design_directory / "reward-tables.json";
        try {
            std::ifstream in(path);
            if (!in) {
                spdlog::warn("[Loot] {} is missing: no loot box opens", path.string());
                return;
            }
            reward_tables_ = aoc::items::RewardTableCatalog::from_json(nlohmann::json::parse(in));
            spdlog::info("[Loot] {} reward tables read from {}", reward_tables_.size(), path.string());
        } catch (const std::exception& ex) {
            spdlog::error("[Loot] {} could not be read: {}", path.string(), ex.what());
        }
    });
    return reward_tables_;
}


// ---- What the client is told to load ------------------------------------------

/// Open_Lootbox and the casts of what the character carries, added to what
/// it is told to load (`loadout_for`).
std::vector<uint64_t> GameServer::with_item_cast_records(std::vector<uint64_t> records,
                                             const aoc::world::CharacterSnapshot& state) {
    const auto& catalog = item_activations();
    if (catalog.empty()) return records;
    const auto add = [&](uint64_t ability) {
        if (ability && ability_catalog().find(ability) &&
            std::find(records.begin(), records.end(), ability) == records.end())
            records.push_back(ability);
    };
    add(aoc::items::ItemActivationCatalog::kOpenLootbox);
    for (const auto cast : catalog.casts_of(state.carried_items)) add(cast);
    // Sport fishing's eight (retail's RecordsToLoad: the casts and the five counters), whatever is
    // carried (sport_fishing.inl; config/sport-fishing.json grant_records_to_load).
    for (const auto id : sport_fishing_records_to_load()) add(id);
    return records;
}


/// The list again when what the character carries has changed: a coffer
/// claimed from a commission, a springroll from the cooking station, a
/// salve bought. Every inventory change of an online character reaches
/// `CharacterEquipmentSync`, which keeps the carried records on the
/// character, so this asks the character and never the store; the list
/// itself is sent only when it differs (`send_changed_abilities`).
void GameServer::refresh_item_casts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!cs.known_abilities_sent) return;
    // Compared on the seat, and copied only when it changed: asked every pass, so not a whole snapshot's copy.
    const auto changed = character_states_.read(client_key, [&](const aoc::world::Character& character) {
        const auto& carried = character.carried_items();
        return cs.item_casts_carried && *cs.item_casts_carried == carried ? std::optional<std::vector<uint64_t>>()
                                                                          : std::optional<std::vector<uint64_t>>(carried);
    });
    if (!changed || !*changed) return;
    cs.item_casts_carried = std::move(**changed);
    resend_known_abilities(cs, addr, client_key, "a change of what is carried");
}


// ---- The use ----------------------------------------------------------------------

/// ServerItemUsed for an item that is not a mount: what the item's archetype
/// says a use is. A cast waits for the ServerTriggerAbility that retail
/// sends in the same packet (`item_cast_for`).
void GameServer::note_item_use(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   const aoc::items::ItemInstance& used) {
    // The Guild Creation scroll: activation action 13, OpenGuildCreationMenu (guild.inl); it is not in item-activations.json.
    if (used.variant.item_id == aoc::guilds::kCreationScroll) return guild_item_used(client_key);
    // The Caravan Master's deploy item, Caravan_Spawn_Item: it has no activation archetype either. Its use is the placement preview of the vehicle that was launched with it
    // (features/caravans/net/caravan_deploy.h, docs/caravans.md M7.4 slice 4); a use that is no vehicle's does nothing and says why.
    if (used.variant.item_id == aoc::net::CaravanDeploy::kItem) return caravan_deploy_.use(cs, client_key, used.id);
    // Caravan Request Beacon (`Caravan_Spawn_Item_Empty`): opens WBP_SummonCaravanMenu for choosing and summoning one of the character's empty stabled caravans.
    if (used.variant.item_id == aoc::net::CaravanDeploy::kEmptyItem) return caravan_deploy_.use_beacon(cs, client_key, used.id);
    // A Rooting Ball (design/freehold-plantables.json, docs/freeholds.md "Planting"): it has no activation archetype either. Its use shows a placement ghost (the plant's own, or the stand-in of its kind), or says why not (features/freeholds/net/freehold_planting.h); FreeholdPlanting::use is false for every other item, which goes on down this chain.
    if (freehold_planting_.use(cs, client_key, used)) return;
    // A Deconstruction Kit (design/item-deconstruction.json) is used in silence. The client turns its own HUD into the deconstruct mode
    // as the use returns, "no answer from the server is involved", and the server's part is "to ignore the kit's ServerItemUsed
    // without complaint, and answer 462 with 243" (docs/item-deconstruction.md:59-69 and :92-93, "What the player does"). The kit is
    // spent by that 462 (features/deconstruction/net/deconstruction_service.h), not by this use. Decided before the lookups below: a kit
    // has no row in item-activations.json (it keeps five actions and DeconstructItem is not one of them), so it would be offered to
    // learn_recipe_item and end at "does nothing when used".
    if (catalogs_.deconstruction(config_.design_directory).kit(used.variant.item_id)) return;
    // An enchanting scroll: activation action 12, OpenEnchantmentMenu, is absent from item-activations.json.
    // Its catalog scroll def identifies it (docs/enchanting.md section 1); the attempt takes it, not this use (section 5).
    if (enchanting()->on_item_used(client_key, used.variant.item_id, used.id)) return;
    const auto* activation = item_activations().find(used.variant.item_id);
    const auto name = item_display_name(used.variant.item_id);
    // A Dialogue item (Hymn 7:7, Varnok's Journal) opens its dialogue, the item its source (features/item_dialogue).
    if (activation && item_dialogue_.on_item_used(client_key, state.identity.name, used, *activation, name)) return;
    // #356: a Restored Treasure Map (*OfferQuest) offers its hunt, the map its source (treasure_maps.cpp).
    if (activation && offer_treasure_map(cs, client_key, state, used, *activation, name)) return;
    if (!activation) {
        // A recipe (Item.Consumable.Recipe) has no activation archetype: it is
        // consumed to learn it -- what a story quest's ConsumableRecipe waits
        // for (1440-1443's "Learn a Recipe", story_quests.inl). It teaches
        // the recipe design/recipe-items.json names, into the character's
        // recipe book (recipe_book.inl).
        if (learn_recipe_item(cs, client_key, state, used)) return;
        spdlog::info("[ItemUse] {}'s {} does nothing when used", state.identity.name, name);
        return;
    }
    // A mayoral mount casts Summon_Mount, which has its own path.
    if (activation->casts() && !item_activations().is_item_cast(activation->cast_ability)) return;
    if (activation->casts()) {
        cs.pending_item_use = ClientState::PendingItemUse{used.variant.item_id, used.id, std::chrono::steady_clock::now()};
        // Loaded or not decides whether the trigger comes at all. It should
        // always be by now (`refresh_item_casts`); if it is not, it is sent,
        // and this use is the one the client already refused.
        if (std::find(cs.records_to_load.begin(), cs.records_to_load.end(), activation->cast_ability) ==
            cs.records_to_load.end()) {
            spdlog::warn("[ItemUse] {}'s {} casts {}, which the client had not been told to load; sent now, the "
                         "next use casts", state.identity.name, name, activation->cast_name);
            cs.item_casts_carried.reset();
            refresh_item_casts(cs, cs.addr, client_key);
        }
        return;
    }
    if (activation->offers_reward_selection()) return open_reward_selection(cs, client_key, state, used, *activation);
    if (activation->is_tier_up()) return tier_up_item(cs, client_key, state, used, *activation);
    if (activation->action == "GrantRewardExperience") return use_guild_seal(cs, client_key, state, used, *activation);
    // A testing vendor's gear set, kit or scroll: its action responses in order (item_actions.inl, features/item_actions).
    if (activation->action == "ActivateActionResponses") return use_action_responses(client_key, state, used, *activation);
    spdlog::info("[ItemUse] {}'s {} is {} ({}), which this server does not do yet", state.identity.name, name,
                 activation->action, activation->archetype);
}


// ---- A guild seal: one used, its experience to the guild ------------------------------

/// GrantRewardExperience (AA_IsGUildMember_GrantXPReward, consume_on_use, item-activations.json): a guild seal is used up and the experience
/// its reward table names goes to the user's guild. Seal of Valor T1-T6 are plain numbers (1, 10 ... 100000). Medallion, Trophy and Lawless
/// Valor are GetActivatedItemRarity() on their experience-context curves. The archetype's requirement is that the user is in a guild; one
/// that is in none, or a seal this server cannot price, keeps the seal.
void GameServer::use_guild_seal(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                    const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation) {
    const auto name = item_display_name(used.variant.item_id);
    // IsGuildMember: a character in no guild keeps the seal. consume_on_use does not run.
    if (!guild_service_ || !guild_registry_.guild_of(state.identity.id)) {
        send_trade_callout(cs, client_key, "You must be in a guild to use this.");
        spdlog::info("[Guild] {} cannot use {}: it is in no guild (or guilds are off)", state.identity.name, name);
        return;
    }
    const uint32_t quality = used.creation ? used.creation->quality : 1;
    uint8_t rarity = 0;
    try {
        rarity = design_catalogs().definitions.rarity(used.variant.item_id, quality);
    } catch (const std::invalid_argument&) {
        rarity = aoc::items::rarity_tier_of_quality(quality);
    }
    aoc::items::LootRoller roller(reward_tables(), &design_catalogs().definitions, loot_dice_);
    std::vector<aoc::items::RolledExperience> experience;
    for (const auto table : activation.experience_rewards) {
        const auto roll = roller.roll(table);
        experience.insert(experience.end(), roll.experience.begin(), roll.experience.end());
    }
    // Price every GuildActivity entry before the seal is taken. One this server cannot price keeps the item.
    bool priced = false;
    for (const auto& entry : experience) {
        if (entry.type != "GuildActivity") continue;
        priced = true;
        if (!aoc::guilds::guild_activity_amount(entry.value, entry.context, rarity)) {
            spdlog::warn("[Guild] {}'s {} names guild experience as \"{}\", which this server cannot price; the seal stays",
                         state.identity.name, name, entry.value);
            return;
        }
    }
    if (!priced) {
        spdlog::warn("[Guild] {}'s {} names no guild experience; the seal stays", state.identity.name, name);
        return;
    }
    const std::string& id = state.identity.id;
    aoc::items::EquipmentService::CraftResult made;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Consume}, [&] {
            stored_.store_with_money(postgres_inventory(), id, std::vector<aoc::net::CharacterPersistence::MoneyChange>{}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity, {{used.id, 1}}, {},
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        });
    } catch (const std::exception& ex) {
        spdlog::warn("[Guild] {}'s {} could not be used up: {}", state.identity.name, name, ex.what());
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (!send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory)) cs.equipment_restore_sent = false;
    for (const auto& entry : experience)
        if (!guild_activity_experience(client_key, entry.type, entry.value, name, entry.context, rarity))
            spdlog::info("[Guild] {}'s {} also names {} experience ({}), which a seal does not grant here", state.identity.name, name, entry.type,
                         entry.value);
}


// ---- Glint: a full stack condensed into one of the next tier ---------------------

/// TierUpItem (docs/crafting.md "Glint"): the right-click on a full stack of
/// a Glint tier -- ServerItemUsed from the resource bag, with a
/// ServerActivateItem beside it that equips nothing -- takes the stack and
/// makes one of the next tier (item-activations.json "tier_up": the item's
/// RelevantTierId, Certificate_Glint_CurrencyTier, at TieredConversionRate
/// 10), in one stored step. Retail's answer follows: the stack's Remove with
/// no toast and the new one's Add with "Acquired" (`send_tier_up_events`).
/// A stack short of the rate, and Radiant Glint, the last tier, change
/// nothing: no protocol observations shows either, and the client's own text offers
/// the condense for a full stack only. With nowhere for the new one, the
/// bag-full callout, and the stack stays.
void GameServer::tier_up_item(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation) {
    using Status = aoc::items::EquipmentService::TierUpResult::Status;
    const auto name = item_display_name(used.variant.item_id);
    if (!activation.tiers_up()) {
        spdlog::info("[ItemUse] {}'s {} is the last tier of {}: there is nothing to condense it into",
                     state.identity.name, name,
                     activation.tier_up ? activation.tier_up->currency_tier_name : std::string("its currency"));
        return;
    }
    const auto& up = *activation.tier_up;
    const auto into = item_display_name(up.into);
    if (used.quantity < up.rate) {
        spdlog::info("[ItemUse] {} cannot combine {} {} into {}: it takes a full stack of {}", state.identity.name,
                     used.quantity, name, into, up.rate);
        return;
    }
    const std::string& id = state.identity.id;
    aoc::items::EquipmentService::TierUpResult made;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Consume}, [&] {
            made = equipment_service().tier_up(id, state.identity.class_name, kBackpackStorage.capacity, used.id, up.rate,
                                               up.into, &GameServer::random_item_instance_id, fdatetime_now_ticks());
        });
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] {}'s {} could not be combined into {}: {}", state.identity.name, name, into, ex.what());
        return;
    }
    if (made.status == Status::NoRoom) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[ItemUse] {} cannot combine {} {} into {}: no worn bag has room for it", state.identity.name,
                     up.rate, name, into);
        return;
    }
    if (made.status != Status::Done) {
        spdlog::info("[ItemUse] {} cannot combine {} {} into {}: {}", state.identity.name, up.rate, name, into,
                     made.status == Status::NotHeld ? "the stack is gone" : "the stack is short");
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (!send_tier_up_events(cs, client_key, state, made)) cs.equipment_restore_sent = false;
    const auto where = made.to.kind == aoc::items::ContainerKind::Backpack ? fmt::format("backpack slot {}", made.to_slot)
                     : made.to.kind == aoc::items::ContainerKind::Quest  ? fmt::format("quest storage slot {}", made.to_slot)
                                                                         : fmt::format("Resource{} cell {}",
                                                                                       aoc::items::resource_bag_index(made.to.bag),
                                                                                       made.to_slot);
    spdlog::info("[ItemUse] {} combines {} {} into {} ({}{})", state.identity.name, up.rate, name, into, where,
                 made.merged ? fmt::format(", onto its stack, now {}", made.stack_after) : std::string(", a new stack"));
}


/// Retail's two 236s for a condense, with the player's own character as the
/// instigator: the Remove of the stack as it was (10 in the item and the
/// slot, no toast), then the Add of the new instance x1 with "Acquired"
/// (StorageEventReplies::tier_up). False when either could not be described
/// or sent; the caller then has the containers delivered again.
bool GameServer::send_tier_up_events(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const aoc::items::EquipmentService::TierUpResult& made) {
    namespace emit = aoc::protocol::emit;
    const std::string instigator = emit::CharacterGuidCodec::parse(state.identity.id) ? state.identity.id : "";
    std::vector<emit::BunchWriter> encoded;
    try {
        auto events = storage_event_replies(cs, client_key)
                          .tier_up(made.from, made.from_slot, made.taken, made.taken_quantity, made.to, made.to_slot,
                                   made.made, instigator);
        events.back().loot = loot_toast(*events.back().item, emit::LootCalloutWire::kLoot);
        for (const auto& event : events) encoded.push_back(emit::ItemStorageEventCodec::encode(event));
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] The combined glint of {} cannot be described as storage events: {}",
                     state.identity.name, ex.what());
        return false;
    }
    for (const auto& parameters : encoded)
        if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, parameters)) return false;
    return true;
}


// ---- A pick-one reward chest -------------------------------------------------------

/// OpenRewardSelection: the chest's table rolled and every item it came to
/// offered (ClientOpenRewardSelection, 202), as retail's Wanderers chest
/// offered its four weapons. Every rolled item is offered, two of one display
/// name too (Lost Hands' Box's Light and Heavy "Lost Gloves"; issue #161):
/// ServerSelectReward's index names a row of `pending.offers`, an item id,
/// never a name. The pick is `handle_select_reward`'s.
void GameServer::open_reward_selection(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::items::ItemInstance& chest, const aoc::items::ItemActivation& activation) {
    namespace emit = aoc::protocol::emit;
    const auto chest_name = item_display_name(chest.variant.item_id);
    const auto& definitions = design_catalogs().definitions;
    aoc::items::LootRoller roller(reward_tables(), &definitions, loot_dice_);
    const auto roll = roller.roll(activation.reward_selection);
    for (const auto& note : roll.notes) spdlog::warn("[Loot] {}: {}", chest_name, note);
    ClientState::PendingRewardSelection pending{chest.variant.item_id, chest.id, {}};
    emit::SelectableRewardWire wire;
    wire.activated_item = chest.id;
    wire.source_reward_tables.emplace_back(activation.reward_selection, emit::RewardSelectionCodec::kRewardTableType);
    const aoc::items::ItemCreationRules rules(definitions);
    std::string offered;
    try {
        for (const auto& item : roll.items) {
            const auto creation = rules.create(item.item_id, fdatetime_now_ticks(), item.quality);
            if (!creation) continue;
            wire.items.push_back(emit::ItemInstanceCodec::from_owned(
                aoc::items::ItemInstance{random_item_instance_id(), {item.item_id, 0}, *creation, item.quantity}));
            pending.offers.push_back({item.item_id, item.quantity, item.quality});
            offered += (offered.empty() ? "" : ", ") + item_display_name(item.item_id);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Loot] {}'s {} offers what cannot be described: {}", state.identity.name, chest_name, ex.what());
        return;
    }
    if (pending.offers.empty()) {
        spdlog::info("[Loot] {}'s {} rolled nothing to choose from", state.identity.name, chest_name);
        return;
    }
    if (!send_controller_rpc(cs, cs.addr, client_key, emit::RewardSelectionCodec::kClientOpenRewardSelection,
                             emit::RewardSelectionCodec::encode(wire))) {
        spdlog::warn("[Loot] The choice in {}'s {} could not be sent", state.identity.name, chest_name);
        return;
    }
    cs.pending_reward_selection = std::move(pending);
    spdlog::info("[Loot] {} opens {}: a choice of {} (ClientOpenRewardSelection 202)", state.identity.name, chest_name,
                 offered);
}


/// ServerSelectReward (835): the chosen item onto an equal stack held, else
/// as a new stack, and the chest gone, in one stored step, with the Add
/// ("Acquired") and the Remove ("Removed") retail sends.
void GameServer::handle_select_reward(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                          size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    int32_t index = 0;
    try {
        index = emit::RewardSelectionCodec::decode_select(data, std::min<size_t>(data_len * 8, pos + payload_bits), pos);
    } catch (const std::exception& ex) {
        spdlog::warn("[Loot] {}'s ServerSelectReward (835) could not be read: {}", state->identity.name, ex.what());
        return;
    }
    const auto pending = std::exchange(cs.pending_reward_selection, std::nullopt);
    if (!pending || index < 0 || static_cast<size_t>(index) >= pending->offers.size()) {
        spdlog::info("[Loot] {} chooses reward {} with {} open", state->identity.name, index,
                     pending ? "no such choice" : "no chest");
        return;
    }
    if (refused_while_dead(cs, client_key, "choose a reward")) return;
    const auto& offer = pending->offers[static_cast<size_t>(index)];
    const auto chest_name = item_display_name(pending->item_id);
    const std::string& id = state->identity.id;
    // Onto an equal stack held first, as retail's server adds an item
    // (docs/inventory-domain.md "Grants top up an equal stack").
    aoc::items::EquipmentService::CraftOutput chosen;
    chosen.item_id = offer.item_id;
    chosen.quantity = offer.quantity;
    chosen.quality = offer.quality;
    chosen.top_up = true;
    aoc::items::EquipmentService::CraftResult made;
    try {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::RewardChoice}, [&] {
            made = equipment_service().craft_items(id, state->identity.class_name, kBackpackStorage.capacity,
                                                   {{pending->instance, 1}}, {chosen},
                                                   &GameServer::random_item_instance_id, fdatetime_now_ticks());
        });
    } catch (const std::exception& ex) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[Loot] {} cannot take {} from {}: {}", state->identity.name, item_display_name(offer.item_id),
                     chest_name, ex.what());
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (!send_trade_storage_events(cs, cs.addr, client_key, *state, made.before, made.inventory))
        cs.equipment_restore_sent = false;
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::RewardChoice, id, chest_name, chest_name, aoc::drop_log::items_of(made.made));
    spdlog::info("[Loot] {} opens {}: {} x{} (quality {}), chosen", state->identity.name, chest_name,
                 item_display_name(offer.item_id), offer.quantity, offer.quality);
    story_items_changed(cs, client_key, "a reward chosen", {offer.item_id});
}


/// ServerCancelSelectReward (418): the chest closed unchosen, and kept.
void GameServer::handle_cancel_select_reward(ClientState& cs, const std::string& client_key) {
    if (!cs.pending_reward_selection) return;
    spdlog::info("[Loot] {} closes {} without choosing", client_key,
                 item_display_name(cs.pending_reward_selection->item_id));
    cs.pending_reward_selection.reset();
}

std::optional<GameServer::ItemCastUse> GameServer::item_cast_for(ClientState& cs, const std::string& client_key,
                                         const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                                         const uint8_t* data, size_t data_len, size_t payload_start,
                                         uint64_t payload_bits) {
    const auto& catalog = item_activations();
    const auto* definition = ability_catalog().find(ability_id);
    const std::string ability = definition ? definition->name : fmt::format("{:#x}", ability_id);
    std::optional<aoc::items::InventorySnapshot> inventory;
    try { inventory = inventory_repository().load(state.identity.id); }
    catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] Inventory of {} not read for {}: {}", state.identity.name, ability, ex.what());
        return std::nullopt;
    }
    if (!inventory) return std::nullopt;
    std::vector<const aoc::items::ItemInstance*> held;
    inventory->for_each_carried([&](const aoc::items::ItemInstance& item) { held.push_back(&item); });
    const auto casts_this = [&](uint64_t item_id) {
        const auto* activation = catalog.find(item_id);
        return activation && activation->casts() && activation->cast_ability == ability_id;
    };
    const aoc::items::ItemInstance* used = nullptr;
    const auto pending = std::exchange(cs.pending_item_use, std::nullopt);
    if (pending && std::chrono::steady_clock::now() - pending->at < std::chrono::seconds(2) && casts_this(pending->item_id))
        for (const auto* item : held)
            if (item->id == pending->instance) { used = item; break; }
    if (!used) {
        std::set<uint64_t> owned;
        for (const auto* item : held)
            if (casts_this(item->variant.item_id)) owned.insert(item->variant.item_id);
        std::optional<uint64_t> named;
        for (size_t bit = payload_start; !owned.empty() && bit + 64 <= payload_start + payload_bits; ++bit)
            if (const auto value = ue5::read_bits_at(data, data_len, bit, 64); owned.count(value)) { named = value; break; }
        for (const auto* item : held)
            if (casts_this(item->variant.item_id) && (!named || item->variant.item_id == *named)) { used = item; break; }
    }
    if (!used) {
        spdlog::info("[ItemUse] {} casts {} and holds none of the items that cast it; refused", state.identity.name,
                     ability);
        return std::nullopt;
    }
    const auto* activation = catalog.find(used->variant.item_id);
    const auto name = item_display_name(used->variant.item_id);
    // The slot lock of a trade (docs/player-trade.md:3316-3335): the cast from a copy in the offer of the player's trade is refused, and the trigger is ended like any refused cast
    // (run_admitted_trigger). Retail answers ItemIsTraded to the cast of an ability that an offered item starts, and the client's cast ends with ClientEndAbility
    // (docs/player-trade.md:1773-1790). Asked of the copy chosen above, however it was chosen.
    if (trade_service_.offered(client_key, used->id)) {
        spdlog::info("[ItemUse] {} cannot use {}: it is in the offer of its trade", state.identity.name, name);
        return std::nullopt;
    }
    if (activation->disabled_in_combat && player_in_combat(client_key)) {
        spdlog::info("[ItemUse] {} cannot use {} in combat", state.identity.name, name);
        return std::nullopt;
    }
    if (activation->disabled_while_mounted && cs.active_mount && cs.active_mount->ridden) {
        spdlog::info("[ItemUse] {} cannot use {} while mounted", state.identity.name, name);
        return std::nullopt;
    }
    // A shared cooldown: a salve drunk puts every other "Potion" on its clock
    // too, and the client, which reads the tag off the same records, greys
    // them out itself. A sharer whose clock is this item's own running entry
    // (`cooldown_key`) is passed over: a second press of the same item goes on
    // to the cost gate's charge refusal, as before tags shared on the ability
    // path.
    for (const auto other : catalog.sharing_cooldown(ability_id))
        if (cooldown_key(cs, other) != ability_id && !cooldown_ready(cs, other)) {
            // Named by the item whose entry runs, not the first sharer that resolves to it.
            const auto holder = cooldown_key(cs, other);
            spdlog::info("[ItemUse] {} cannot use {}: {} shares its {} cooldown and is still cooling",
                         state.identity.name, name, cooldown_entry_name(holder, fmt::format("{:#x}", holder)),
                         catalog.cast(ability_id)->shared_cooldown_tag);
            return std::nullopt;
        }
    if (activation->opens_loot_box() && cs.pending_loot_open) {
        spdlog::info("[Loot] {} is already opening a box; {} waits", state.identity.name, name);
        return std::nullopt;
    }
    // Chum items share Economy_SportFishingChum; enforce the specific chum item's Water.Salt / Water.Fresh
    // tag requirement before use_item_cast consumes the stack (CacheDB t249 Artisanship_Fishing_*_Chum).
    if (definition)
        if (const auto chum = sport_fishing_requirement(client_key, state, *definition, used->variant.item_id);
            chum && !*chum) {
            note_refusal(client_key, state.identity.name, definition->name, aoc::abilities::Refusal::Requirement,
                         "not in a matching fishing ground that can be chummed");
            return std::nullopt;
        }
    return ItemCastUse{activation, *used};
}


/// The storage events of a use that took one off a stack: a Remove with the
/// stack as it was in ItemData and the count taken in the slot reference,
/// and no toast -- retail's own for a food (research: the food capture's
/// pkt113) and a scroll (5 in the item, 1 in the slot). An enchant's scroll
/// and charm take the same path (EnchantingRelay::send_stack_change).
bool GameServer::send_consumed_storage_events(ClientState& cs, const std::string& client_key,
                                  const aoc::world::CharacterSnapshot& state, const aoc::items::InventorySnapshot& before,
                                  const aoc::items::InventorySnapshot& after) {
    namespace emit = aoc::protocol::emit;
    const std::string instigator = emit::CharacterGuidCodec::parse(state.identity.id) ? state.identity.id : "";
    std::vector<emit::BunchWriter> encoded;
    try {
        for (const auto& event : storage_event_replies(cs, client_key).events(before, after, instigator, true))
            encoded.push_back(emit::ItemStorageEventCodec::encode(event));
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] What {} used cannot be described as storage events: {}", state.identity.name, ex.what());
        return false;
    }
    for (const auto& parameters : encoded)
        if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, parameters)) return false;
    return true;
}


/// The item's stats at its quality, which is what `GetConsumedItemStat`
/// reads (ItemDefinitionCatalog::stat_value).
aoc::world::ConsumedItem GameServer::consumed_item_of(uint64_t ability_id, const aoc::items::ItemInstance& item) {
    aoc::world::ConsumedItem out;
    out.ability_id = ability_id;
    out.item_id = item.variant.item_id;
    out.quality = item.creation ? item.creation->quality : 1;
    out.stats = aoc::items::consumed_stats(design_catalogs().definitions, custom_items_, item, out.quality);
    if (const auto* custom = aoc::items::custom_item_of(custom_items_, item)) out.xp_multiplier = custom->xp_multiplier;
    return out;
}


/// A confirmed cast of an item's ability: the item consumed, what the
/// ability puts on its caster queued at its montage times, and a loot box's
/// open. Called from `handle_ability_trigger` in place of the ability path's
/// own effects and strikes, which an item's cast has none of its own.
void GameServer::use_item_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, const ItemCastUse& use, int32_t animation_index) {
    (void)addr;
    const auto& activation = *use.activation;
    const uint64_t ability_id = activation.resolved_cast_ability();
    const auto* definition = ability_catalog().find(ability_id);
    const std::string ability = definition ? definition->name : activation.resolved_cast_name();
    const auto item_name = item_display_name(use.item.variant.item_id);
    const auto now = std::chrono::steady_clock::now();
    const auto began = cs.ability_start.time_since_epoch().count() ? cs.ability_start : now;
    const std::string& id = state.identity.id;

    // #356: an Excavation Kit's cast is a dig for a treasure hunt (treasure_maps.cpp); it does nothing else.
    if (treasure_dig(cs, client_key, state, use.item)) return;

    // The owner's custom item (items/items_tuning.h) is kept on use and toggles: used while its buff stands, the buff
    // comes off and that is all; otherwise it lands below with no end. The effect it would put on is found the way
    // the landing finds it, through the ability's hits.
    const auto* custom_item = aoc::items::custom_item_of(custom_items_, use.item);
    const bool custom = custom_item != nullptr;
    if (custom) {
        const auto actor = character_actor(client_key);
        bool taken_off = false;
        if (const auto* hits = ability_hits().find(ability_id))
            for (const auto& named : hits->hits)
                if (const auto* record = effect_records().hit_by_id(named.second))
                    for (const auto& applied : record->effects)
                        if (applied.effect_id && effects().standing_effect(actor, applied.effect_id)) {
                            take_off_item_effect(client_key, state, actor, applied.effect_id, now);
                            taken_off = true;
                        }
        if (taken_off) {
            spdlog::info("[ItemUse] {} toggles {} off: custom item \"{}\": XP x{} off", state.identity.name, item_name,
                         custom_item->label, custom_item->xp_multiplier);
            return;
        }
    }

    character_states_.set_consumed_item(id, consumed_item_of(ability_id, use.item));

    // One off the stack, where the archetype consumes on use. A loot box's
    // archetype does not: the open takes it (`open_loot_box`). A custom item
    // is kept (toggled above).
    if (activation.consume_on_use && !custom) {
        aoc::items::EquipmentService::CraftResult made;
        try {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Consume}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity,
                                                       {{use.item.id, 1}}, {}, &GameServer::random_item_instance_id,
                                                       fdatetime_now_ticks());
            });
        } catch (const std::exception& ex) {
            spdlog::warn("[ItemUse] {}'s {} could not be taken: {}", state.identity.name, item_name, ex.what());
            return;
        }
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
        if (!send_consumed_storage_events(cs, client_key, state, made.before, made.inventory))
            cs.equipment_restore_sent = false;
    }

    // What the ability puts on its caster, when its montage says so.
    const auto* cast = item_activations().cast(ability_id);
    const bool cancel_on_move = cast && cast->cancel_on_move;
    std::vector<std::string> effects_said;
    const auto* timing = definition ? timing_catalog().find(definition->name) : nullptr;
    const auto rate = definition ? montage_speed(client_key, definition, animation_index) : 1.0;
    const auto at_wall = [&](float montage) {
        const double seconds = timing && rate > 0 ? timing->at_wall(montage, rate, 0.0) : montage;
        return began + std::chrono::milliseconds(static_cast<int>(std::lround(seconds * 1000.0)));
    };
    const auto* keys = ability_hits().find(ability_id);
    const auto* listed = ability_effect_catalog().find(ability_id);
    std::vector<aoc::abilities::AbilityEvent> effect_notifies, hit_notifies;
    float montage_end = 0;
    if (timing && !timing->steps.empty()) {
        const auto index = animation_index > 0 && static_cast<size_t>(animation_index) < timing->steps.size()
                               ? static_cast<size_t>(animation_index) : size_t{0};
        effect_notifies = timing->steps[index].effects;
        hit_notifies = timing->steps[index].hits;
        montage_end = timing->steps[index].anim_end;
    } else if (timing) {
        hit_notifies = timing->hits;
        montage_end = timing->anim_end;
    } else if (keys) {
        // No montage read for it: every hit it names, at once.
        for (const auto& [key, record] : keys->hits)
            if (record) hit_notifies.push_back({0.0f, key});
    }
    for (const auto& notify : effect_notifies) {
        if (!listed) break;
        for (const auto& entry : listed->effects) {
            if (entry.key != notify.key || !entry.id) continue;
            // A record that never runs out -- General_Rest, the sitting a
            // meal is eaten in -- stands while the montage plays: on at its
            // notify with no clock, as retail shows it, and off at the
            // montage's end or when a move cuts the meal short.
            const auto* record = effect_records().find_by_id(entry.id);
            const bool held = record && record->infinite_duration && montage_end > notify.at;
            ClientState::PendingItemLanding landing;
            landing.began = began;
            landing.due = at_wall(notify.at);
            landing.ability_id = ability_id;
            landing.effect_id = entry.id;
            landing.duration = held ? std::string() : entry.duration;
            landing.cancel_on_move = cancel_on_move;
            cs.pending_item_landings.push_back(landing);
            if (held) {
                auto off = landing;
                off.take_off = true;
                off.due = at_wall(montage_end);
                cs.pending_item_landings.push_back(off);
            }
            effects_said.push_back(held ? fmt::format("{} from {:.2f}s to {:.2f}s", entry.name, notify.at, montage_end)
                                        : fmt::format("{} at {:.2f}s", entry.name, notify.at));
        }
    }
    for (const auto& notify : hit_notifies) {
        if (!keys) break;
        // A hit aimed through `Default_TargetPet*` (such as Consumable_Regen_Meal's
        // key 2, Summoner_Pet_Rest_Hit) is for the Summoner's pet, not the caster.
        const int targeting_key = notify.targeting ? notify.targeting : notify.key;
        if (aoc::abilities::aimed_at_pet(ability_hits().targeting_of(ability_id, notify.key)) ||
            aoc::abilities::aimed_at_pet(ability_hits().targeting_of(ability_id, targeting_key)))
            continue;
        const auto named = keys->hits.find(notify.key);
        if (named == keys->hits.end() || !named->second) continue;
        const auto* record = effect_records().hit_by_id(named->second);
        if (!record) continue;
        ClientState::PendingItemLanding landing;
        landing.began = began;
        landing.due = at_wall(notify.at);
        landing.ability_id = ability_id;
        landing.hit_record = named->second;
        landing.cancel_on_move = cancel_on_move;
        landing.endless = custom;
        cs.pending_item_landings.push_back(landing);
        std::string applies;
        for (const auto& applied : record->effects) applies += (applies.empty() ? "" : ", ") + applied.effect;
        effects_said.push_back(fmt::format("{}{} at {:.2f}s", record->name,
                                           applies.empty() ? std::string() : " (" + applies + ")", notify.at));
    }
    std::string effects;
    for (const auto& said : effects_said) effects += (effects.empty() ? "" : "; ") + said;
    if (activation.consume_on_use && !custom)
        spdlog::info("[ItemUse] {} consumes {}: {} -> {}", state.identity.name, item_name, ability,
                     effects.empty() ? std::string("nothing it puts on") : effects);
    else
        spdlog::info("[ItemUse] {} uses {}: {} -> {}", state.identity.name, item_name, ability,
                     effects.empty() ? std::string("nothing it puts on") : effects);

    if (custom)
        spdlog::info("[ItemUse] {} uses {}: custom item \"{}\": XP x{} on", state.identity.name, item_name,
                     custom_item->label, custom_item->xp_multiplier);

    // A chum thrown: its ground goes active when it lands (sport_fishing.inl).
    sport_fishing_chum_thrown(cs, client_key, state, ability_id, use.item.variant.item_id);

    if (activation.opens_loot_box()) {
        const double open_at = aoc::items::RewardTableCatalog::kOpenLootBoxNotify;
        cs.pending_loot_open = ClientState::PendingLootOpen{
            began + std::chrono::milliseconds(static_cast<int>(std::lround(open_at * 1000.0))),
            use.item.variant.item_id, use.item.id};
        spdlog::info("[Loot] {} begins opening {}: its notify opens it {:.2f}s in", state.identity.name, item_name,
                     open_at);
    }
}


/// A meal walked away from leaves its sit, now. In retail the server decides this branch, not the client:
/// `Consumable_Food_CancelOnMoveOrDamage` is not predicted on the owner's client
/// (`bPredictedOnAutonomousClient` False, against `General_Rest_Cancel`'s True), and the client moves a montage it did
/// not predict only when the server sends the use's item again with a montage position and the flag 0. This server
/// sent nothing at a move, so the player kept the sit loop on while walking until `release_cast`'s safety net moved
/// the montage on at the cast end (live, 2026-10-07: "stuck in the crouch animation"; docs/open-defects.md,
/// "eating cancelled by movement"). The montage goes to the branch record's section, `SpeedEnd` (the stand-up
/// tail), exactly the jump `release_cast` sends -- `send_cast_jump`. Only for the use the client last triggered, the one
/// `cast_jump_item` describes; `cast_released` is set so the safety net does not send the same jump again at the end.
/// What retail's `AoCEffect` windows do to the meal's own buff when the montage is cut is not read out (the handler
/// `HandleEffectNotifyStateEnd` is not dumped), so the buff is left as it was.
void GameServer::branch_meal_out(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint64_t ability) {
    if (!cs.ability_sync || cs.cast_released || cs.last_trigger_ability != ability) return;
    const auto item = cs.active_ability_items.find(ability);
    const auto* definition = ability_catalog().find(ability);
    if (item == cs.active_ability_items.end() || !definition) return;
    const int step = cs.last_trigger_animation;
    const auto resume = cast_sections().resume_at(definition->name, step);
    if (!(resume > 0)) return;
    cs.cast_released = true;
    if (const auto key = send_cast_jump(cs, addr, client_key, definition, step, resume, item->second))
        spdlog::info("[ItemUse] {} stands up from {} at montage {:.4f}s (key {})", client_key, definition->name,
                     resume, key);
    else
        spdlog::warn("[ItemUse] The stand-up of {} could not be sent to {}", definition->name, client_key);
}


/// The heartbeat's part: an item cast's landings that are due, and a loot
/// box whose notify has come.
void GameServer::settle_item_casts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (cs.pending_item_landings.empty() && !cs.pending_loot_open) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const auto now = std::chrono::steady_clock::now();
    if (state->dead) {
        cs.pending_item_landings.clear();
        cs.pending_loot_open.reset();
        return;
    }
    // A meal walked away from or interrupted by combat is not eaten: its
    // montage branches out (Consumable_Food_CancelOnMoveOrDamage), and what
    // it had still to put on never lands. The moment of the use itself is let
    // through -- the last step of a run that stopped to eat.
    const bool in_combat = player_in_combat(client_key);
    std::set<uint64_t> cancelled;
    for (const auto& landing : cs.pending_item_landings)
        if (landing.cancel_on_move &&
            (in_combat || cs.last_moved_at > landing.began + std::chrono::milliseconds(300)))
            cancelled.insert(landing.ability_id);
    for (const auto ability : cancelled) {
        const auto* definition = ability_catalog().find(ability);
        spdlog::info("[ItemUse] {} {}: the rest of {} does not land", state->identity.name,
                     in_combat ? "entered combat" : "moved",
                     definition ? definition->name : fmt::format("{:#x}", ability));
        branch_meal_out(cs, addr, client_key, ability);
    }
    auto queue = std::move(cs.pending_item_landings);
    cs.pending_item_landings.clear();
    const auto actor = character_actor(client_key);
    for (const auto& landing : queue) {
        // A cut-short meal lands nothing more, but what it has on for the
        // montage's length comes off now.
        const bool cut = cancelled.count(landing.ability_id) != 0;
        if (cut && !landing.take_off) continue;
        if (!cut && landing.due > now) { cs.pending_item_landings.push_back(landing); continue; }
        if (landing.take_off) {
            take_off_item_effect(client_key, *state, actor, landing.effect_id, now);
            continue;
        }
        std::optional<aoc::net::EffectEngine::EndlessLanding> endless;
        if (landing.endless) endless.emplace(effects());
        if (landing.effect_id) {
            const bool stands = effects().put_on_caster(client_key, actor, landing.ability_id, landing.effect_id,
                                                        landing.duration, now);
            const auto* record = effect_records().find_by_id(landing.effect_id);
            spdlog::info("[ItemUse] {} on {}{}", record ? record->name : fmt::format("{:#x}", landing.effect_id),
                         state->identity.name, stands ? "" : ": it did not go on");
        } else if (landing.hit_record) {
            // As a Self hit lands (`land_on_self`): on the caster, from the
            // caster, what the hit applies and moves through the engine.
            land_effects(cs, addr, client_key, state, actor, landing.ability_id, landing.hit_record, 1.0f, actor);
            // And the Health it restores, which `land` leaves to a landing
            // heal an item cast does not have (a health potion's hit).
            effects().heal_item_landing(client_key, *state, actor, landing.ability_id, landing.hit_record);
            const auto* record = effect_records().hit_by_id(landing.hit_record);
            spdlog::info("[ItemUse] {} lands on {}", record ? record->name : fmt::format("{:#x}", landing.hit_record),
                         state->identity.name);
        }
    }
    if (cs.pending_loot_open && cs.pending_loot_open->due <= now) {
        const auto open = *cs.pending_loot_open;
        cs.pending_loot_open.reset();
        open_loot_box(cs, client_key, *state, open);
    }
}


/// An effect a meal holds for its montage, taken off the way one that ran
/// out is (`EffectEngine::take_off`).
void GameServer::take_off_item_effect(const std::string& client_key, const aoc::world::CharacterSnapshot& state, uint64_t actor,
                          uint64_t effect_id, std::chrono::steady_clock::time_point now) {
    const auto standing = effects().standing_effect(actor, effect_id);
    if (!standing) return;
    effects().take_off(actor, *standing, now);
    spdlog::info("[ItemUse] {} comes off {}", standing->name, state.identity.name);
    (void)client_key;
}


/// Another use -- another meal included -- gets a character who sat down to
/// eat back up: what the meal had still to put on does not land, and what it
/// holds for its montage comes off. A potion or a scroll, which a player
/// drinks or reads on the move, is not interrupted.
void GameServer::interrupt_item_casts(ClientState& cs, const std::string& client_key, uint64_t by_ability) {
    if (cs.pending_item_landings.empty()) return;
    const bool sitting = std::any_of(cs.pending_item_landings.begin(), cs.pending_item_landings.end(),
                                     [](const auto& landing) { return landing.cancel_on_move; });
    if (!sitting) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const auto actor = character_actor(client_key);
    const auto now = std::chrono::steady_clock::now();
    std::vector<ClientState::PendingItemLanding> kept;
    for (const auto& landing : cs.pending_item_landings) {
        if (!landing.cancel_on_move) { kept.push_back(landing); continue; }
        if (landing.take_off) take_off_item_effect(client_key, *state, actor, landing.effect_id, now);
    }
    cs.pending_item_landings = std::move(kept);
    const auto* by = ability_catalog().find(by_ability);
    spdlog::info("[ItemUse] {} gets up to use {}: the meal's rest does not land", state->identity.name,
                 by ? by->name : fmt::format("{:#x}", by_ability));
}


// ---- A loot box ---------------------------------------------------------------------

/// Open_Lootbox's notify: the box still where it was, room for what it holds,
/// the table rolled, one box taken and the reward granted in one stored step
/// -- onto an equal stack held first -- and the events: each item's Add with
/// "Acquired", the box's Remove with "Removed" (`send_trade_storage_events`).
/// A refusal leaves the box.
void GameServer::open_loot_box(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   const ClientState::PendingLootOpen& open) {
    const auto* activation = item_activations().find(open.item_id);
    const auto box_name = item_display_name(open.item_id);
    const std::string& id = state.identity.id;
    if (!activation || !activation->opens_loot_box()) return;
    std::optional<aoc::items::InventorySnapshot> inventory;
    try { inventory = inventory_repository().load(id); }
    catch (const std::exception& ex) {
        spdlog::warn("[Loot] Inventory of {} not read to open {}: {}", state.identity.name, box_name, ex.what());
        return;
    }
    if (!inventory || !owns_instance(*inventory, open.instance)) {
        spdlog::info("[Loot] {}'s {} is gone before it opened", state.identity.name, box_name);
        return;
    }
    if (const auto no_room = aoc::items::loot_box_room_refusal(equipment_service(), *inventory, *activation->loot_box)) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[Loot] {} cannot open {}: {}", state.identity.name, box_name, *no_room);
        return;
    }
    const auto& definitions = design_catalogs().definitions;
    aoc::items::LootRoller roller(reward_tables(), &definitions, loot_dice_);
    const auto roll = roller.roll(activation->loot_box->table);
    for (const auto& note : roll.notes) spdlog::warn("[Loot] {}: {}", activation->loot_box->table_name, note);
    if (const auto refusal = aoc::items::loot_box_refusal(roll, definitions)) {
        send_trade_callout(cs, client_key, "The box could not be opened.");
        spdlog::info("[Loot] {} cannot open {}: {}", state.identity.name, box_name, *refusal);
        return;
    }
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    std::string granted;
    for (const auto& item : roll.items) {
        aoc::items::EquipmentService::CraftOutput output;
        output.item_id = item.item_id;
        output.quantity = item.quantity;
        output.quality = item.quality;
        // Onto an equal stack held first: a coffer's Commission scroll or
        // Seal of Valor joins the ones already carried, as retail's reward
        // Adds do (docs/inventory-domain.md "Grants top up an equal stack").
        output.top_up = true;
        outputs.push_back(output);
        granted += (granted.empty() ? "" : ", ") + fmt::format("{} x{} (quality {})", item_display_name(item.item_id),
                                                              item.quantity, item.quality);
    }
    // The box taken, the items given and the currency it pays (a coffer's Node_Currency, a PTR chest's gold) in ONE
    // transaction (docs/persistence.md "Database functions"): economy.adjust rides the inventory save, so a box
    // never opens for the items without the coin or the coin without the items. The wallet takes the stored
    // balances after the commit.
    std::vector<aoc::net::CharacterPersistence::MoneyChange> payout;
    for (const auto& currency : roll.currencies)
        if (currency.amount) payout.push_back({currency.currency, static_cast<int64_t>(currency.amount), {aoc::storage::pg::MoneyReason::LootBox}});
    aoc::items::EquipmentService::CraftResult made;
    try {
        stored_.store_with_money(postgres_inventory(), id, payout, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Box}, [&] {
                made = equipment_service().craft_items(id, state.identity.class_name, kBackpackStorage.capacity,
                                                       {{open.instance, 1}}, outputs, &GameServer::random_item_instance_id,
                                                       fdatetime_now_ticks());
            });
        });
    } catch (const std::exception& ex) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[Loot] {} cannot open {}: the bags refused the reward ({})", state.identity.name, box_name,
                     ex.what());
        return;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (!send_trade_storage_events(cs, cs.addr, client_key, state, made.before, made.inventory))
        cs.equipment_restore_sent = false;
    // Scrip has no Add to show it, so a coffer that pays only scrip would say nothing but "Removed" (#638). Retail's
    // path is in no source; this is the 266 of the captured payouts (docs/crafting.md, "A box that pays only scrip").
    namespace emit = aoc::protocol::emit;
    for (const auto& currency : roll.currencies) {
        granted += (granted.empty() ? "" : ", ") + fmt::format("{} {}", currency.amount, currency.name);
        if (currency.currency == emit::ConstructionCodec::kRewardCurrency && currency.amount > 0 &&
            !send_controller_rpc(cs, cs.addr, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                 emit::VendorCodec::currency_callout_parameters(emit::ConstructionCodec::kRewardTier, currency.amount)))
            spdlog::warn("[Loot] The 266 for {}'s {} scrip could not be sent", client_key, currency.amount);
    }
    if (!payout.empty())
        if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(cs, cs.addr, client_key, *now);
    for (const auto& experience : roll.experience)
        if (!guild_activity_experience(client_key, experience.type, experience.value, box_name, experience.context))
            spdlog::info("[Loot] {}'s {} names {} experience ({}), which boxes do not grant here yet", state.identity.name,
                         box_name, experience.type, experience.value);
    const auto joined = aoc::items::joined_stacks(made);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Box, id, box_name, box_name, aoc::drop_log::items_of(made.made));
    spdlog::info("[Loot] {} opens {}: {}{}", state.identity.name, box_name, granted.empty() ? "nothing" : granted,
                 joined ? fmt::format(" ({} onto a stack already held)", joined) : std::string());
    // What came out counts for the story quests now (a coffer's herbs for a
    // Collect objective), not at their next three-second look.
    std::vector<uint64_t> landed;
    for (const auto& item : roll.items) landed.push_back(item.item_id);
    if (!landed.empty()) story_items_changed(cs, client_key, "a box opened", landed);
}
