// Included inside GameServer (game_server.h), after commissions.inl.
//
// Consumables and reward chests (docs/crafting.md, "Consumables and reward
// chests"; design/item-activations.json, design/reward-tables.json):
//
// * What a character is told to load: every item's use that casts an ability
//   goes through the ability the item names (FItemRecordBase::
//   ActivationCastId), and the client triggers it only once that record is in
//   ReplicatedRecordsToLoad -- until then it answers "Ability not loaded"
//   (EAbilityFailureType 35) and sends ServerItemUsed alone, which is the
//   Blackberry Springroll reported live on 2026-09-30. So the casts of what
//   the character carries join the loadout (`with_item_cast_records`), with
//   Open_Lootbox always, as retail's own list has it (research/fixtures/
//   records_to_load_open_lootbox_tank.json), and a change of what is carried
//   sends the list again (`refresh_item_casts`).
// * The use: ServerItemUsed names the stack (`note_item_use`); the
//   ServerTriggerAbility beside it in the same packet casts from it and goes
//   through every gate an ability does -- dead, stunned, the record's own
//   activation requirement (`!IsInCombat(GetInstigator())` for food), its
//   cooldown -- plus the item's own (`item_cast_for`): the archetype's
//   bDisabledInCombat and bDisabledWhileMounted, and the shared cooldown tag
//   ("Potion"). Then `use_item_cast`: one taken off the stack when the
//   archetype consumes on use (a Remove with the stack as it was and 1 in the
//   slot, no toast -- retail's own, research pkt113 of the food capture), the
//   item's stats kept for `GetConsumedItemStat`, and the ability's effect
//   notifies and hit notifies put on the caster through the effect engine at
//   their montage times (`settle_item_casts`), so a buff ticks, moves its
//   stats, stacks by its group (a second food replaces the first,
//   Consumable_Food's OverrideOldest with a limit of one) and shows.
// * A loot box casts Open_Lootbox, and its AoCOpenLootBox notify at 1.5774 s
//   opens it (`open_loot_box`): room checked, the table rolled
//   (items/loot_tables.h), one box taken and the reward granted in one stored
//   step, the Add ("Acquired") and Remove ("Removed") events sent.
// * A Glint certificate is a TierUpItem: a full stack of 10 right-clicked
//   becomes one of the next tier, Dull to Dim to Glowing to Bright to
//   Illustrious to Radiant (`tier_up_item`), with retail's Remove and Add.

std::once_flag item_activations_once_;
aoc::items::ItemActivationCatalog item_activations_;
std::once_flag reward_tables_once_;
aoc::items::RewardTableCatalog reward_tables_;
std::mt19937_64 loot_dice_{aoc::util::random_seed64()};
/// The owner's marked copies of a retail consumable (config/items-tuning.json "custom_items", items/items_tuning.h):
/// read with the design catalogs, native mode only -- empty in replay, where every copy is retail.
std::vector<aoc::items::CustomItem> custom_items_;
const aoc::items::ItemActivationCatalog& item_activations();
const aoc::items::RewardTableCatalog& reward_tables();
std::vector<uint64_t> with_item_cast_records(std::vector<uint64_t> records,
                                             const aoc::world::CharacterSnapshot& state);
void refresh_item_casts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void note_item_use(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   const aoc::items::ItemInstance& used);
void use_guild_seal(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                    const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation);
void tier_up_item(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation);
bool send_tier_up_events(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const aoc::items::EquipmentService::TierUpResult& made);
void open_reward_selection(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::items::ItemInstance& chest, const aoc::items::ItemActivation& activation);
void handle_select_reward(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                          size_t pos, uint64_t payload_bits);
void handle_cancel_select_reward(ClientState& cs, const std::string& client_key);

/// The item a trigger of an item's cast is cast from, and the item's own
/// gates. The stack is the one the ServerItemUsed beside it named; else a
/// carried record whose id the trigger's ItemData carries; else the first
/// carried stack that casts this ability. Nothing when the character holds
/// none, or the item refuses -- said once in the log either way.
struct ItemCastUse {
    const aoc::items::ItemActivation* activation = nullptr;
    aoc::items::ItemInstance item;
};
std::optional<ItemCastUse> item_cast_for(ClientState& cs, const std::string& client_key,
                                         const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                                         const uint8_t* data, size_t data_len, size_t payload_start,
                                         uint64_t payload_bits);
bool send_consumed_storage_events(ClientState& cs, const std::string& client_key,
                                  const aoc::world::CharacterSnapshot& state, const aoc::items::InventorySnapshot& before,
                                  const aoc::items::InventorySnapshot& after);
aoc::world::ConsumedItem consumed_item_of(uint64_t ability_id, const aoc::items::ItemInstance& item);
void use_item_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, const ItemCastUse& use, int32_t animation_index);
void branch_meal_out(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint64_t ability);
void settle_item_casts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void take_off_item_effect(const std::string& client_key, const aoc::world::CharacterSnapshot& state, uint64_t actor,
                          uint64_t effect_id, std::chrono::steady_clock::time_point now);
void interrupt_item_casts(ClientState& cs, const std::string& client_key, uint64_t by_ability);
void open_loot_box(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   const ClientState::PendingLootOpen& open);

/// What `give_custom_item` came to: the copy is in the backpack at `slot`, or why it is not.
struct CustomGiven {
    enum class Outcome { Given, NoPolicy, Unreadable, Full } outcome = Outcome::Given;
    uint32_t slot = 0;
};

/// One copy of the owner's custom item `custom` (config/items-tuning.json "custom_items") into the first free backpack
/// slot of character `id`: the base item's creation policy, a fresh instance carrying {CraftedBy, label}, the equipment
/// sync. `companion`, when set, runs in the transaction of the inventory save (PostgresInventoryRepository::
/// with_companion), so a row that says the copy was given commits with it or not at all; what it throws, and a store
/// failure, leave through here with nothing stored. The caller sends the containers again (`equipment_restore_sent`).
/// `!givecustom` and the item givers (features/item_givers) both give through this, each under its own item ledger tag: a giver's claim is `giver`, the command a
/// game master's `gm_give` naming the character that typed it.
CustomGiven give_custom_item(const std::string& id, const std::string& class_name, const aoc::items::CustomItem& custom,
                             const aoc::storage::pg::ItemTag& tag, const std::function<void(aoc::storage::pg::Session&)>& companion = {}) {
    using Outcome = CustomGiven::Outcome;
    const auto& definitions = design_catalogs().definitions;
    const auto creation = aoc::items::ItemCreationRules(definitions).create(custom.base_item_id, fdatetime_now_ticks());
    if (!creation) return {Outcome::NoPolicy, 0};
    const auto inventory = inventory_repository().load(id);
    if (!inventory) return {Outcome::Unreadable, 0};
    uint32_t slot = 0;
    try {
        slot = inventory->first_free_backpack_slot();
    } catch (const std::invalid_argument&) {
        return {Outcome::Full, 0};
    }
    const aoc::items::ItemInstance item{random_item_instance_id(), {custom.base_item_id, 0}, *creation, 1, std::nullopt,
                                        {{aoc::items::kCustomItemMarker, custom.label}}};
    const auto place = [&] {
        return equipment_service().place_item(id, class_name, kBackpackStorage.capacity, item,
                                              aoc::items::EquipmentService::StorageKind::Backpack, slot);
    };
    std::optional<aoc::items::EquipmentService::SlotGrant> placed;
    postgres_inventory().with_reason(tag, [&] {
        if (companion) postgres_inventory().with_companion(companion, [&] { placed = place(); });
        else placed = place();
    });
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, placed->inventory);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::Giver, id, custom.label, custom.name, aoc::drop_log::items_of(item));
    return {Outcome::Given, slot};
}
