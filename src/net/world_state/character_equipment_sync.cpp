// Holds the bodies moved out of character_equipment_sync.h.
// The header's own file comment explains the thing.
#include "net/world_state/character_equipment_sync.h"

#include <algorithm>

namespace aoc::net::world_state {

bool CharacterEquipmentSync::apply(const std::string& character_id, const items::InventorySnapshot& inventory) const {
        // The player's own helmet and cape choice decides what the appearance
        // list carries; an unknown character keeps the default, both visible.
        items::AppearanceVisibility visible;
        bool game_master = false;
        if (const auto character = state_.find(character_id)) {
            visible = {character->helmet_visible, character->cape_visible};
            game_master = character->identity.game_master;
        }
        const auto appearance = items::equipment_appearance(inventory, visible);
        const auto held = items::held_item_appearance(inventory);
        if (!state_.set_appearance(character_id, appearance)) return false;
        state_.set_held_items(character_id, held);
        // What it carries, each record once: the casts of those items are
        // what it is told to load (docs/crafting.md, "Consumables and reward
        // chests").
        std::vector<uint64_t> carried;
        const auto carry = [&](const items::ItemInstance& item) {
            if (std::find(carried.begin(), carried.end(), item.variant.item_id) == carried.end())
                carried.push_back(item.variant.item_id);
        };
        inventory.for_each_carried(carry);
        state_.set_carried_items(character_id, std::move(carried));
        // The crate on the back, for the scaffold's and the trader's hints (perf audit finding 4 and 13).
        std::optional<world::CargoHoldItem> cargo;
        if (const auto back = inventory.equipment.find(items::EquipSlot::CargoHold); back != inventory.equipment.end())
            cargo = world::CargoHoldItem{back->second.variant.item_id,
                                         back->second.crate ? back->second.crate->node_purchased_from : 0,
                                         back->second.creation ? back->second.creation->quality : 0};
        state_.set_cargo_hold(character_id, cargo);
        if (service_) {
            const auto split_worn_stats = [](const std::vector<items::StatValue>& raw,
                                             std::array<float, 6>& attribute_totals,
                                             std::vector<world::EquipmentStat>& stats) {
                std::map<uint64_t, float> totals;
                for (const auto& stat : raw) totals[stat.stat_id] += static_cast<float>(stat.value);
                for (const auto& [id, value] : totals) {
                    if (const auto attribute = world::attribute_of_stat(id)) {
                        attribute_totals[static_cast<int>(*attribute)] += value;
                        continue;
                    }
                    stats.push_back({id, value});
                }
            };
            // Attribute stats become equipment modifiers of the six attributes
            // (the attribute entries of the stat array are derived from those);
            // MaxHealth/MaxMana/MaxStamina are replicated as equipment stats
            // like any other, so the sheet's `equipment` bucket sees them
            // (`Character::sheet_input`, `Character::refresh_sheet` takes the
            // pool maxima from the sheet once design data is loaded --
            // world/character.h). Without design data the sheet never runs,
            // so the codec is what keeps these from doubling the fixed vital
            // items on the wire (`CharacterReplicationCodec::stat_items`).
            // The four stats that replicate base and equipment buckets are in
            // the list too: the sheet fills their buckets from it, and without
            // design data the codec writes no item for them (docs/stat-system.md
            // "Flagged stats").
            std::vector<world::EquipmentStat> stats;
            std::array<float, 6> attribute_totals{};
            split_worn_stats(service_->worn_stats(inventory), attribute_totals, stats);
            // Both in one mutation, one `refresh_sheet` (`Character::set_equipment`):
            // applied as six `set_modifier` calls and then `set_equipment_stats`,
            // a swap that lowered an attribute while raising a stat like
            // MaxHealth directly passed through an intermediate maximum and
            // clamped `current` to it, never giving it back.
            state_.set_equipment(character_id, "equipment", attribute_totals, std::move(stats));
            if (game_master) {
                std::vector<world::EquipmentStat> common_stats;
                std::array<float, 6> common_attributes{};
                split_worn_stats(service_->worn_stats_at_common(inventory), common_attributes, common_stats);
                state_.set_common_equipment(character_id, "equipment", common_attributes, std::move(common_stats));
            }
            // A shield in the off hand is not a stat but a question the
            // block stats ask of the gear (`Character::set_shield_equipped`).
            // A broken one answers no, as its stats do (worn_item_counts;
            // docs/durability.md "Broken", INFERRED), and yes once repaired.
            state_.set_shield_equipped(character_id,
                service_->worn_item_has_tag(inventory, items::EquipSlot::Secondary, "Item.Gear.Weapon.Shield") &&
                service_->worn_item_counts(inventory, items::EquipSlot::Secondary));
            service_->remember_set_bonus_effects(character_id, inventory);
        }
        return true;
}

}  // namespace aoc::net::world_state
