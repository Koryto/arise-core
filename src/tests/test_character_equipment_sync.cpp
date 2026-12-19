// Character equipment sync turns inventory snapshots into appearance, held items and worn stats.
#include "net/world_state/character_equipment_sync.h"
#include "items/appearance_rules.h"
#include "items/design_catalogs.h"
#include "items/equipment_service.h"
#include "net/world_state/world_state.h"
#include "protocol/emit/appearance_replication_codec.h"
#include "protocol/emit/held_items_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "world/appearance.h"
#include "world/attributes.h"
#include "world/character.h"
#include <nlohmann/json.hpp>
#undef NDEBUG
#include <cassert>
#include <array>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace aoc;

struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return std::nullopt; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<world::CharacterIdentity> find(const std::string& id) const override {
        if (id == "bard") return world::CharacterIdentity{id, "world", "LegaBard", "Bard", 17747, 1};
        if (id == "cleric") return world::CharacterIdentity{id, "world", "LegaCleric", "Cleric", 17748, 1};
        return std::nullopt;
    }
};

struct InventoryRepository final : items::IInventoryRepository {
    std::optional<items::InventorySnapshot> state;
    std::optional<items::InventorySnapshot> load(const std::string&) const override { return state; }
    void save(const items::InventorySnapshot& snapshot) override { state = snapshot; }
};

int main() {
    // Unknown character returns false and leaves world state completely unchanged.
    Repository repository;
    net::world_state::WorldState state(repository);
    net::world_state::CharacterEquipmentSync sync(state, nullptr);

    items::InventorySnapshot inventory;
    inventory.owner_id = "nobody";
    inventory.class_name = "Bard";
    inventory.backpack_capacity = 70;
    inventory.equipment[items::EquipSlot::Chest] = items::ItemInstance{"chest", {0x5429e50c59040156ULL, 0}};

    const bool applied_unknown = sync.apply("nobody", inventory);
    assert(!applied_unknown);
    assert(!state.find("nobody").has_value());

    // Known character with an empty inventory declares an empty appearance, and held items that are only the
    // empty tool slots.
    assert(state.login("conn", "bard"));
    const auto initial_snap = *state.snapshot("conn");
    assert(!initial_snap.appearance_declared && initial_snap.appearance.empty());
    assert(!initial_snap.held_items_declared && initial_snap.held_items.empty());

    items::InventorySnapshot empty_inventory;
    empty_inventory.owner_id = "bard";
    empty_inventory.class_name = "Bard";
    empty_inventory.backpack_capacity = 70;

    const bool applied_empty = sync.apply("bard", empty_inventory);
    assert(applied_empty);

    const auto empty_snap = *state.snapshot("conn");
    assert(empty_snap.appearance_declared && empty_snap.appearance.empty());
    // No weapon, and every held tool slot (26-39, 41) as 0: retail sends the held slots it does not fill (sf45).
    assert(empty_snap.held_items_declared && empty_snap.held_items.size() == 15);
    for (const auto& held : empty_snap.held_items) assert(items::tool_slot(held.equip_slot) && held.record_guid == 0);
    assert(!empty_snap.equipment_stats_declared && empty_snap.equipment_stats.empty());
    // apply() is two mutations here, the appearance and then the held items (no service, so no worn stats): "one mutation, one
    // revision" (world_state.h).
    assert(empty_snap.revision == initial_snap.revision + 2);

    // Empty appearance bitstream carries checksum bit 0, handle 3, count 0, and two terminators.
    const auto empty_app_block = protocol::emit::AppearanceReplicationCodec::properties(empty_snap.appearance);
    const auto* empty_app_data = empty_app_block.data();
    const size_t empty_app_len = (empty_app_block.bit_pos() + 7) / 8;
    size_t empty_app_pos = 0;
    assert(ue5::read_bits(empty_app_data, empty_app_len, empty_app_pos, 1) == 0);
    assert(ue5::read_sip(empty_app_data, empty_app_len, empty_app_pos) == protocol::emit::AppearanceReplicationCodec::kAppearanceIds);
    assert(ue5::read_bits(empty_app_data, empty_app_len, empty_app_pos, 16) == 0);
    assert(ue5::read_sip(empty_app_data, empty_app_len, empty_app_pos) == 0);
    assert(ue5::read_sip(empty_app_data, empty_app_len, empty_app_pos) == 0);
    assert(empty_app_pos == empty_app_block.bit_pos());

    // Empty held items component carries FastArray header with count 0.
    const auto empty_held_block = protocol::emit::HeldItemsReplicationCodec::component({}, 0x1000015, 1);
    const auto* empty_held_data = empty_held_block.data();
    const size_t empty_held_len = (empty_held_block.bit_pos() + 7) / 8;
    size_t empty_held_pos = 0;
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 1) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 1) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 64) == 0x1000015);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 1) == 1);
    const auto empty_held_fields = ue5::read_sip(empty_held_data, empty_held_len, empty_held_pos);
    assert(empty_held_pos + empty_held_fields == empty_held_block.bit_pos());
    assert(ue5::read_serialize_int(empty_held_data, empty_held_len, empty_held_pos, protocol::emit::HeldItemsReplicationCodec::kFieldMax) == protocol::emit::HeldItemsReplicationCodec::kFieldIndex);
    const auto empty_held_payload = ue5::read_sip(empty_held_data, empty_held_len, empty_held_pos);
    assert(empty_held_pos + empty_held_payload == empty_held_block.bit_pos());
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 1) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 1);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 0xffffffffu);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 0);
    assert(ue5::read_bits(empty_held_data, empty_held_len, empty_held_pos, 32) == 0);
    assert(empty_held_pos == empty_held_block.bit_pos());

    // Equipped items filter out jewelry (10-14), artisan clothing (19-21), and held items (15-18, 33).
    items::InventorySnapshot equipped_inv;
    equipped_inv.owner_id = "bard";
    equipped_inv.class_name = "Bard";
    equipped_inv.backpack_capacity = 70;
    equipped_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"chest", {0x5429e50c59040156ULL, 0}};
    equipped_inv.equipment[items::EquipSlot::Legs] = items::ItemInstance{"legs", {0x5429e50c5907017cULL, 0}};
    equipped_inv.equipment[items::EquipSlot::RingRight] = items::ItemInstance{"ring", {0x5429e50c59014444ULL, 0}};
    equipped_inv.equipment[items::EquipSlot::Shirt] = items::ItemInstance{"shirt", {0x5429e6e304340010ULL, 0}};
    equipped_inv.equipment[items::EquipSlot::Primary] = items::ItemInstance{"sword", {0x5429e5e1ea100004ULL, 0}};
    equipped_inv.equipment[items::EquipSlot::Sickle] = items::ItemInstance{"sickle", {0x5429e50c5901bbbbULL, 0}};

    assert(sync.apply("bard", equipped_inv));
    const auto equipped_snap = *state.snapshot("conn");
    assert(equipped_snap.appearance.size() == 2);
    assert((equipped_snap.appearance[0] == world::AppearanceEntry{0x5429e50c59040156ULL, items::kItemDesignTypeId, 0, 2}));
    assert((equipped_snap.appearance[1] == world::AppearanceEntry{0x5429e50c5907017cULL, items::kItemDesignTypeId, 0, 5}));
    assert(equipped_snap.held_items.size() == 1 + 15);
    assert((equipped_snap.held_items[0] == world::HeldItemEntry{15, 0x5429e5e1ea100004ULL, 0}));
    for (size_t i = 1; i < equipped_snap.held_items.size(); ++i)   // the Sickle (33) worn, the other tool slots 0
        assert(equipped_snap.held_items[i].record_guid ==
               (equipped_snap.held_items[i].equip_slot == 33 ? 0x5429e50c5901bbbbULL : 0));
    assert(equipped_snap.revision == empty_snap.revision + 2);   // the appearance and the held items again: two mutations

    // Filtered appearance bitstream decodes two entries and matches exact bit count.
    const auto app_block = protocol::emit::AppearanceReplicationCodec::properties(equipped_snap.appearance);
    const auto* app_data = app_block.data();
    const size_t app_len = (app_block.bit_pos() + 7) / 8;
    size_t app_pos = 0;
    assert(ue5::read_bits(app_data, app_len, app_pos, 1) == 0);
    assert(ue5::read_sip(app_data, app_len, app_pos) == protocol::emit::AppearanceReplicationCodec::kAppearanceIds);
    assert(ue5::read_bits(app_data, app_len, app_pos, 16) == 2);
    for (size_t i = 0; i < equipped_snap.appearance.size(); ++i) {
        assert(ue5::read_sip(app_data, app_len, app_pos) == i + 1);
        assert(ue5::read_bits(app_data, app_len, app_pos, 64) == equipped_snap.appearance[i].type_id);
        assert(ue5::read_bits(app_data, app_len, app_pos, 64) == equipped_snap.appearance[i].record_guid);
        assert(ue5::read_bits(app_data, app_len, app_pos, 8) == equipped_snap.appearance[i].enchantment_level);
        assert(ue5::read_bits(app_data, app_len, app_pos, 8) == equipped_snap.appearance[i].equip_slot);
    }
    assert(ue5::read_sip(app_data, app_len, app_pos) == 0);
    assert(ue5::read_sip(app_data, app_len, app_pos) == 0);
    assert(app_pos == app_block.bit_pos());

    // Single held weapon bitstream decodes entry 15 and matches exact bit count.
    const auto held_block = protocol::emit::HeldItemsReplicationCodec::component({equipped_snap.held_items[0]}, 0x1000015, 7);
    const auto* held_data = held_block.data();
    const size_t held_len = (held_block.bit_pos() + 7) / 8;
    size_t held_pos = 0;
    assert(ue5::read_bits(held_data, held_len, held_pos, 1) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 1) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 64) == 0x1000015);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 1) == 1);
    const auto held_fields = ue5::read_sip(held_data, held_len, held_pos);
    assert(held_pos + held_fields == held_block.bit_pos());
    assert(ue5::read_serialize_int(held_data, held_len, held_pos, protocol::emit::HeldItemsReplicationCodec::kFieldMax) == protocol::emit::HeldItemsReplicationCodec::kFieldIndex);
    const auto held_payload = ue5::read_sip(held_data, held_len, held_pos);
    assert(held_pos + held_payload == held_block.bit_pos());
    assert(ue5::read_bits(held_data, held_len, held_pos, 1) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 7);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 0xffffffffu);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 0);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 1);
    assert(ue5::read_bits(held_data, held_len, held_pos, 32) == 15 + 1u);
    assert(ue5::read_bits(held_data, held_len, held_pos, protocol::emit::HeldItemsReplicationCodec::kEquipSlotBits) == 15);
    assert(ue5::read_bits(held_data, held_len, held_pos, 64) == 0x5429e5e1ea100004ULL);
    assert(ue5::read_bits(held_data, held_len, held_pos, 8) == 0);
    assert(held_pos == held_block.bit_pos());

    // Helmet and cape visibility toggles selectively omit slots 1, 8 and 79 without disturbing chest or legs.
    items::InventorySnapshot dressed_inv = equipped_inv;
    dressed_inv.equipment[items::EquipSlot::Helmet] = items::ItemInstance{"helm", {0x5429e50c59011111ULL, 0}};
    dressed_inv.equipment[items::EquipSlot::Back] = items::ItemInstance{"cape", {0x5429e50c59012222ULL, 0}};
    dressed_inv.equipment[items::EquipSlot::CloakCosmetic] = items::ItemInstance{"cloak", {0x5429e50c59013333ULL, 0}};

    // Combination 1: helmet visible, cape visible.
    assert(sync.apply("bard", dressed_inv));
    const auto both_snap = *state.snapshot("conn");
    assert(both_snap.appearance.size() == 5);
    assert(both_snap.appearance[0].equip_slot == 1);
    assert(both_snap.appearance[1].equip_slot == 2);
    assert(both_snap.appearance[2].equip_slot == 5);
    assert(both_snap.appearance[3].equip_slot == 8);
    assert(both_snap.appearance[4].equip_slot == 79);

    // Combination 2: helmet hidden, cape visible.
    assert(state.set_helmet_visible("bard", false));
    assert(sync.apply("bard", dressed_inv));
    const auto no_helm_snap = *state.snapshot("conn");
    assert(no_helm_snap.appearance.size() == 4);
    assert(no_helm_snap.appearance[0].equip_slot == 2);
    assert(no_helm_snap.appearance[1].equip_slot == 5);
    assert(no_helm_snap.appearance[2].equip_slot == 8);
    assert(no_helm_snap.appearance[3].equip_slot == 79);

    // Combination 3: helmet hidden, cape hidden (Back 8 and CloakCosmetic 79 both omitted).
    assert(state.set_cape_visible("bard", false));
    assert(sync.apply("bard", dressed_inv));
    const auto neither_snap = *state.snapshot("conn");
    assert(neither_snap.appearance.size() == 2);
    assert(neither_snap.appearance[0].equip_slot == 2);
    assert(neither_snap.appearance[1].equip_slot == 5);

    // Combination 4: helmet visible, cape hidden.
    assert(state.set_helmet_visible("bard", true));
    assert(sync.apply("bard", dressed_inv));
    const auto no_cape_snap = *state.snapshot("conn");
    assert(no_cape_snap.appearance.size() == 3);
    assert(no_cape_snap.appearance[0].equip_slot == 1);
    assert(no_cape_snap.appearance[1].equip_slot == 2);
    assert(no_cape_snap.appearance[2].equip_slot == 5);

    // Restoring cape visibility returns all 5 items to the replicated appearance.
    assert(state.set_cape_visible("bard", true));
    assert(sync.apply("bard", dressed_inv));
    assert(state.snapshot("conn")->appearance.size() == 5);

    // Cosmetic weapon skins replace the hand appearance only when a weapon is equipped in the corresponding slot.
    items::InventorySnapshot skin_inv = equipped_inv;
    skin_inv.equipment[items::EquipSlot::Secondary] = items::ItemInstance{"dagger", {0x5429e57c5a600000ULL, 0}};
    skin_inv.equipment[items::EquipSlot::PrimaryCosmetic] = items::ItemInstance{"sword_skin", {0x5429e925e3620004ULL, 0}};
    skin_inv.equipment[items::EquipSlot::RangedCosmetic] = items::ItemInstance{"bow_skin", {0x5429e925e3620005ULL, 0}};

    assert(sync.apply("bard", skin_inv));
    const auto skinned_snap = *state.snapshot("conn");
    assert(skinned_snap.held_items.size() == 2 + 15);   // two weapons and the tool slots
    assert(skinned_snap.held_items[0].equip_slot == 15);
    assert(skinned_snap.held_items[0].record_guid == 0x5429e925e3620004ULL);
    assert(skinned_snap.held_items[1].equip_slot == 16);
    assert(skinned_snap.held_items[1].record_guid == 0x5429e57c5a600000ULL);

    // Cosmetic skin without weapon in slot 15 emits no held item for that slot.
    skin_inv.equipment.erase(items::EquipSlot::Primary);
    assert(sync.apply("bard", skin_inv));
    const auto unweaponed_snap = *state.snapshot("conn");
    assert(unweaponed_snap.held_items.size() == 1 + 15);
    assert(unweaponed_snap.held_items[0].equip_slot == 16);
    assert(unweaponed_snap.held_items[0].record_guid == 0x5429e57c5a600000ULL);

    // An item with record GUID 0 throws invalid_argument on appearance validation.
    items::InventorySnapshot bad_app_inv;
    bad_app_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"zero_chest", {0, 0}};
    bool caught = false;
    try { sync.apply("bard", bad_app_inv); } catch (const std::invalid_argument&) { caught = true; }
    assert(caught);

    // Just inside the limit: non-zero record GUID 1 does not throw.
    items::InventorySnapshot good_app_inv;
    good_app_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"unit_chest", {1, 0}};
    caught = false;
    try { sync.apply("bard", good_app_inv); } catch (const std::invalid_argument&) { caught = true; }
    assert(!caught);

    // A weapon with record GUID 0 is a held slot with nothing in it -- the 0 retail sends for every held slot it
    // does not fill (sf45) -- so held item validation lets it through.
    items::InventorySnapshot bad_weapon_inv;
    bad_weapon_inv.equipment[items::EquipSlot::Primary] = items::ItemInstance{"zero_weapon", {0, 0}};
    caught = false;
    try { sync.apply("bard", bad_weapon_inv); } catch (const std::invalid_argument&) { caught = true; }
    assert(!caught);
    assert((state.snapshot("conn")->held_items[0] == world::HeldItemEntry{15, 0, 0}));

    // Just inside the limit: non-zero record GUID 1 in a weapon slot does not throw.
    items::InventorySnapshot good_weapon_inv;
    good_weapon_inv.equipment[items::EquipSlot::Primary] = items::ItemInstance{"unit_weapon", {1, 0}};
    caught = false;
    try { sync.apply("bard", good_weapon_inv); } catch (const std::invalid_argument&) { caught = true; }
    assert(!caught);

    // EquipmentService folds worn attribute stats into AttributeSet and populates equipment stats.
    const items::StartingEquipmentCatalog equipment_catalog({
        {"Bard", {
            {items::EquipSlot::Chest, {0x5429e50c59040156ULL, 0}},
            {items::EquipSlot::Legs, {0x5429e50c5907017cULL, 0}},
            {items::EquipSlot::Primary, {0x5429e5e1ea100004ULL, 0}},
            {items::EquipSlot::Secondary, {0x5429e57c5bf7000cULL, 0}}
        }}
    });

    const nlohmann::json definitions_document = {
        {"items", {
            {
                {"item_id", "0x5429e50c59040156"},
                {"name", "Gear_Armor_Light_Starter_Chest"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", {
                    {
                        {"stat_id", "0x634d499c567a"},
                        {"rarity_min_max", {10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 10.0}}
                    },
                    {
                        {"stat_id", "0x631f5d125679"},
                        {"rarity_min_max", {50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0}}
                    }
                }},
                {"equip_slots", {2}},
                {"item_type_tags", {"Item.Gear.Armor.Chest"}}
            },
            {
                {"item_id", "0x5429e50c5907017c"},
                {"name", "Gear_Armor_Light_Starter_Legs"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", {
                    {
                        {"stat_id", "0x634d499c567a"},
                        {"rarity_min_max", {5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0, 5.0}}
                    },
                    {
                        {"stat_id", "0x634d499c567c"},
                        {"rarity_min_max", {8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0, 8.0}}
                    },
                    {
                        {"stat_id", "0x5429e45906750000"},
                        {"rarity_min_max", {100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0}}
                    }
                }},
                {"equip_slots", {5}},
                {"item_type_tags", {"Item.Gear.Armor.Legs"}}
            },
            {
                {"item_id", "0x5429e50c5901cccc"},
                {"name", "Tool_FishingRod"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", {
                    {
                        {"stat_id", "0x5429e8c037770000"},
                        {"rarity_min_max", {25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0}}
                    },
                    {
                        {"stat_id", "0x5429e438212501c0"},
                        {"rarity_min_max", {12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0, 12.0}}
                    }
                }},
                {"equip_slots", {33, 35}},
                {"item_type_tags", {"Item.Gear.Tool"}}
            },
            {
                {"item_id", "0x5429e57c5bf7000c"},
                {"name", "Gear_Weapon_Shield_OH_Starter"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", nlohmann::json::array()},
                {"equip_slots", {16}},
                {"item_type_tags", {"Item.Gear.Weapon.Shield"}}
            },
            {
                {"item_id", "0x5429e57c5bf7000d"},
                {"name", "Gear_Weapon_Shield_Buckler"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", nlohmann::json::array()},
                {"equip_slots", {16}},
                {"item_type_tags", {"Item.Gear.Weapon.Shield.Buckler"}}
            },
            {
                {"item_id", "0x5429e57c5a600000"},
                {"name", "Gear_Weapon_Dagger_OH"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", nlohmann::json::array()},
                {"equip_slots", {16}},
                {"item_type_tags", {"Item.Gear.Weapon.Dagger"}}
            },
            {
                {"item_id", "0x5429e5e1ea100004"},
                {"name", "Gear_Weapon_Sword_1H"},
                {"default_quality", 1},
                {"rarity_min", 0},
                {"rarity_max", 5},
                {"stats", nlohmann::json::array()},
                {"equip_slots", {15}},
                {"item_type_tags", {"Item.Gear.Weapon.Sword"}}
            }
        }}
    };

    const auto definition_catalog = items::ItemDefinitionCatalog::from_json(definitions_document);
    InventoryRepository inventory_repo;
    const items::EquipmentService service(equipment_catalog, definition_catalog, inventory_repo);
    const net::world_state::CharacterEquipmentSync service_sync(state, &service);

    items::InventorySnapshot service_inv;
    service_inv.owner_id = "bard";
    service_inv.class_name = "Bard";
    service_inv.backpack_capacity = 70;
    const items::ItemCreationState creation{1, 100.0f, 1000};
    service_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"chest", {0x5429e50c59040156ULL, 0}, creation};
    service_inv.equipment[items::EquipSlot::Legs] = items::ItemInstance{"legs", {0x5429e50c5907017cULL, 0}, creation};
    service_inv.equipment[items::EquipSlot::FishingRod] = items::ItemInstance{"rod", {0x5429e50c5901ccccULL, 0}, creation};
    service_inv.equipment[items::EquipSlot::Primary] = items::ItemInstance{"sword", {0x5429e5e1ea100004ULL, 0}, creation};
    service_inv.equipment[items::EquipSlot::Secondary] = items::ItemInstance{"shield", {0x5429e57c5bf7000cULL, 0}, creation};

    assert(service_sync.apply("bard", service_inv));
    const auto service_snap = *state.snapshot("conn");
    assert(service_snap.equipment_stats_declared);

    // Attribute totals: Bard level 1 base Strength is 24, +15 equipment modifier -> 39; Constitution base 30, +8 modifier -> 38.
    assert(service_snap.attributes.has_value());
    assert(service_snap.attributes->get(world::Attribute::Strength) == 39.0f);
    assert(service_snap.attributes->get(world::Attribute::Constitution) == 38.0f);
    assert(service_snap.attributes->get(world::Attribute::Dexterity) == 24.0f);

    // Equipment stats are the non-attribute stats in ascending stat id (the totals are a std::map): 0x631f5d125679 (50.0) sorts before
    // 0x5429e438212501c0 (12.0), then the rod's Artisan_Gathering_Fishing_Sport_Power 0x5429e8c037770000 (25.0). Power is one of the
    // four stats whose definition replicates base and equipment buckets (docs/stat-system.md "Flagged stats"); the sync kept it out
    // while that item format was not modeled, and the sheet takes its equipment bucket from this list now.
    assert(service_snap.equipment_stats.size() == 3);
    assert(service_snap.equipment_stats[0].stat_id == 0x631f5d125679ULL);
    assert(service_snap.equipment_stats[0].value == 50.0f);
    assert(service_snap.equipment_stats[1].stat_id == 0x5429e438212501c0ULL);
    assert(service_snap.equipment_stats[1].value == 12.0f);
    assert(service_snap.equipment_stats[2].stat_id == 0x5429e8c037770000ULL);
    assert(service_snap.equipment_stats[2].value == 25.0f);

    // Shield in Secondary slot raises shield_equipped on the character's sheet input.
    assert(state.sheet_input("bard").has_value());
    assert(state.sheet_input("bard")->shield_equipped == true);

    // Non-shield weapon in Secondary slot clears shield_equipped.
    service_inv.equipment[items::EquipSlot::Secondary] = items::ItemInstance{"dagger", {0x5429e57c5a600000ULL, 0}, creation};
    assert(service_sync.apply("bard", service_inv));
    assert(state.sheet_input("bard")->shield_equipped == false);

    // Child tag Item.Gear.Weapon.Shield.Buckler matches parent tag and sets shield_equipped.
    service_inv.equipment[items::EquipSlot::Secondary] = items::ItemInstance{"buckler", {0x5429e57c5bf7000dULL, 0}, creation};
    assert(service_sync.apply("bard", service_inv));
    assert(state.sheet_input("bard")->shield_equipped == true);

    // Shield in Primary slot with non-shield in Secondary leaves shield_equipped false (Secondary only checked).
    service_inv.equipment[items::EquipSlot::Primary] = items::ItemInstance{"shield_in_prim", {0x5429e57c5bf7000cULL, 0}, creation};
    service_inv.equipment[items::EquipSlot::Secondary] = items::ItemInstance{"dagger", {0x5429e57c5a600000ULL, 0}, creation};
    assert(service_sync.apply("bard", service_inv));
    assert(state.sheet_input("bard")->shield_equipped == false);

    // Empty Secondary slot leaves shield_equipped false.
    service_inv.equipment.erase(items::EquipSlot::Secondary);
    assert(service_sync.apply("bard", service_inv));
    assert(state.sheet_input("bard")->shield_equipped == false);

    // Item without creation state does not contribute worn stats.
    items::InventorySnapshot no_creation_inv = service_inv;
    no_creation_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"uncreated_chest", {0x5429e50c59040156ULL, 0}, std::nullopt};
    assert(service_sync.apply("bard", no_creation_inv));
    const auto no_creation_snap = *state.snapshot("conn");
    assert(no_creation_snap.attributes->get(world::Attribute::Strength) == 29.0f);
    assert(no_creation_snap.attributes->get(world::Attribute::Constitution) == 38.0f);
    assert(no_creation_snap.equipment_stats.size() == 2);
    assert(no_creation_snap.equipment_stats[0].stat_id == 0x5429e438212501c0ULL);
    assert(no_creation_snap.equipment_stats[0].value == 12.0f);
    assert(no_creation_snap.equipment_stats[1].stat_id == 0x5429e8c037770000ULL);
    assert(no_creation_snap.equipment_stats[1].value == 25.0f);

    // A broken item (durability 0 under a MaxDurability, items/durability.h is_broken) under the server's shipped switch
    // (config/durability.json broken_gear_gives_stats false, R14-4): its stats leave the sheet in a new revision, which
    // is what replicates the stats to the client, and come back the same way once it is repaired.
    {
        items::EquipmentService shipped(equipment_catalog, definition_catalog, inventory_repo);
        shipped.set_broken_items_give_stats(false);
        const net::world_state::CharacterEquipmentSync shipped_sync(state, &shipped);
        assert(shipped_sync.apply("bard", service_inv));
        const auto whole = *state.snapshot("conn");
        assert(whole.attributes->get(world::Attribute::Strength) == 39.0f);
        assert(whole.attributes->get(world::Attribute::Constitution) == 38.0f);
        auto broken_inv = service_inv;
        broken_inv.equipment[items::EquipSlot::Legs].creation->durability = 0.0f;
        assert(shipped_sync.apply("bard", broken_inv));
        const auto broken = *state.snapshot("conn");
        assert(broken.revision > whole.revision);
        assert(broken.attributes->get(world::Attribute::Strength) == 34.0f);       // the legs' +5 gone, the chest's +10 kept
        assert(broken.attributes->get(world::Attribute::Constitution) == 30.0f);   // the legs' +8 gone
        // The chest's record has no MaxDurability: at 0 it is not broken and still counts.
        broken_inv.equipment[items::EquipSlot::Chest].creation->durability = 0.0f;
        assert(shipped_sync.apply("bard", broken_inv));
        assert(state.snapshot("conn")->attributes->get(world::Attribute::Strength) == 34.0f);
        broken_inv.equipment[items::EquipSlot::Legs].creation->durability = 1.0f;
        assert(shipped_sync.apply("bard", broken_inv));
        const auto mended = *state.snapshot("conn");
        assert(mended.revision > broken.revision);
        assert(mended.attributes->get(world::Attribute::Strength) == 39.0f);
        assert(mended.attributes->get(world::Attribute::Constitution) == 38.0f);
    }

    // Driving a fresh Cleric session through a sequence of inventory mutations verifies state after each step.
    assert(state.login("conn_cleric", "cleric"));
    const auto c0 = *state.snapshot("conn_cleric");
    assert(!c0.appearance_declared && !c0.held_items_declared);

    items::InventorySnapshot cleric_inv;
    cleric_inv.owner_id = "cleric";
    cleric_inv.class_name = "Cleric";
    cleric_inv.backpack_capacity = 70;
    cleric_inv.equipment[items::EquipSlot::Chest] = items::ItemInstance{"cleric_chest", {0x5429e50c59040156ULL, 0}};

    // Step 1: initial equip sets appearance and held items.
    assert(sync.apply("cleric", cleric_inv));
    const auto c1 = *state.snapshot("conn_cleric");
    assert(c1.appearance.size() == 1 && c1.appearance[0].equip_slot == 2);
    assert(c1.held_items.size() == 15);   // no weapon; the tool slots, all 0
    for (const auto& held : c1.held_items) assert(held.record_guid == 0);
    assert(c1.revision > c0.revision);

    // Step 2: repeated apply with identical state is idempotent.
    assert(sync.apply("cleric", cleric_inv));
    const auto c2 = *state.snapshot("conn_cleric");
    assert(c2.revision == c1.revision);

    // Step 3: equip helmet into appearance.
    cleric_inv.equipment[items::EquipSlot::Helmet] = items::ItemInstance{"cleric_helm", {0x5429e50c59011111ULL, 0}};
    assert(sync.apply("cleric", cleric_inv));
    const auto c3 = *state.snapshot("conn_cleric");
    assert(c3.appearance.size() == 2);
    assert(c3.appearance[0].equip_slot == 1);
    assert(c3.appearance[1].equip_slot == 2);
    assert(c3.revision > c2.revision);

    // Step 4: toggle helmet off drops helmet from appearance.
    assert(state.set_helmet_visible("cleric", false));
    assert(sync.apply("cleric", cleric_inv));
    const auto c4 = *state.snapshot("conn_cleric");
    assert(c4.appearance.size() == 1 && c4.appearance[0].equip_slot == 2);
    assert(c4.revision > c3.revision);

    // Step 5: unequip all items empties appearance while remaining declared.
    cleric_inv.equipment.clear();
    assert(sync.apply("cleric", cleric_inv));
    const auto c5 = *state.snapshot("conn_cleric");
    assert(c5.appearance.empty() && c5.appearance_declared);
    assert(c5.revision > c4.revision);

    // The crate on the back reaches the snapshot (the scaffold's and the trader's hints need no database read), with
    // the node it names as its origin, and goes again when the slot empties; no revision bump (nothing replicates it).
    {
        assert(!state.snapshot("conn")->cargo_hold);
        auto laden = empty_inventory;
        items::ItemInstance crate{"crate-1", {0x5429e50c59040999ULL, 0}};
        crate.crate = items::CrateOrigin{"guid", 0x5429e82cbafb002bULL};
        laden.equipment[items::EquipSlot::CargoHold] = crate;
        assert(sync.apply("bard", laden));
        const auto with_crate = *state.snapshot("conn");
        assert(with_crate.cargo_hold && with_crate.cargo_hold->item_id == 0x5429e50c59040999ULL
               && with_crate.cargo_hold->origin_node == 0x5429e82cbafb002bULL);
        assert(with_crate.cargo_hold->quality == 0);
        // The same crate can change rarity without changing its item or origin.
        // Encumbered is Common-only, so the snapshot must retain its actual quality.
        auto uncommon = creation;
        uncommon.quality = 6;
        laden.equipment.at(items::EquipSlot::CargoHold).creation = uncommon;
        assert(sync.apply("bard", laden));
        assert(state.snapshot("conn")->cargo_hold->quality == 6);
        assert(sync.apply("bard", empty_inventory));
        assert(!state.snapshot("conn")->cargo_hold);
    }

    std::cout << "test_character_equipment_sync passed\n";
    return 0;
}
