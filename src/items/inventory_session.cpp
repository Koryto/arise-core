// Holds the bodies moved out of inventory_session.h.
// The header's own file comment explains the thing.
#include "items/inventory_session.h"

namespace aoc::items {

bool InventorySession::grant_starting_equipment(const std::function<std::string()>& new_id,
                                                const std::function<std::optional<ItemCreationState>(ItemVariant)>& create) {
        auto next=inventory_;
        if (!next.grant_starting_equipment(catalog_,new_id,create)) return false;
        commit(std::move(next));return true;
}

bool InventorySession::initialize_item(const std::string& id, ItemCreationState creation) {
        auto next=inventory_;
        if(!next.initialize_item(id,creation)) return false;
        commit(std::move(next));return true;
}

InventorySession::Replacement InventorySession::replace_equipped(EquipSlot slot,ItemInstance item) {
        auto next=inventory_;
        const auto staged=next.snapshot();
        Replacement result;
        uint32_t search_from=0;
        if(const auto current=staged.equipment.find(slot);current!=staged.equipment.end()) {
            result.previous=current->second;
            result.previous_backpack_slot=staged.first_free_backpack_slot(search_from);
            search_from=*result.previous_backpack_slot+1;
            next.unequip_item(slot,*result.previous_backpack_slot,current->second.id);
        }
        const auto target=staged.first_free_backpack_slot(search_from);
        const auto id=item.id;
        next.grant_item(catalog_,target,std::move(item));
        next.equip_item(catalog_,target,slot,id);
        commit(std::move(next));
        return result;
}

void InventorySession::equip_taking_off(uint32_t backpack_slot,EquipSlot slot,const std::string& expected_id,
                                        const std::vector<TakeOff>& off) {
        auto next=inventory_;
        // The one bound for the incoming item's cell can only move once that cell is free.
        const TakeOff* into_cell=nullptr;
        for(const auto& worn:off) {
            if(worn.to==backpack_slot) { into_cell=&worn; continue; }
            next.unequip_item(worn.slot,worn.to,worn.id);
        }
        if(into_cell && into_cell->slot==slot) {
            next.swap_equipped(catalog_,backpack_slot,slot,expected_id);
        } else {
            next.equip_item(catalog_,backpack_slot,slot,expected_id);
            if(into_cell) next.unequip_item(into_cell->slot,into_cell->to,into_cell->id);
        }
        commit(std::move(next));
}

}  // namespace aoc::items
