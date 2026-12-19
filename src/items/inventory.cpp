// Holds the bodies moved out of inventory.h.
// The header declares the inventory types and their operations.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "items/item_rarity.h"

namespace aoc::items {

bool is_cosmetic_slot(EquipSlot slot) {
    const auto index=static_cast<uint8_t>(slot);
    return index>=static_cast<uint8_t>(EquipSlot::GroundMountCosmetic) &&
           index<=static_cast<uint8_t>(EquipSlot::BoatCosmetic) && slot!=EquipSlot::FishingLure;
}

bool supported_slot(EquipSlot slot) {
    switch (slot) {
    case EquipSlot::Helmet: case EquipSlot::Chest: case EquipSlot::Wrists: case EquipSlot::Hands: case EquipSlot::Legs:
    case EquipSlot::Feet: case EquipSlot::Shoulders: case EquipSlot::Back: case EquipSlot::Belt:
    case EquipSlot::RingRight: case EquipSlot::RingLeft: case EquipSlot::Necklace: case EquipSlot::EarRight: case EquipSlot::EarLeft:
    case EquipSlot::Primary: case EquipSlot::Secondary:
    case EquipSlot::Ranged: case EquipSlot::RangedOffHand:
    case EquipSlot::Shirt: case EquipSlot::Undergarment: case EquipSlot::ToolBelt:
    case EquipSlot::ResourceBag:
    case EquipSlot::ResourceBag1: case EquipSlot::ResourceBag2:
    case EquipSlot::Pickaxe: case EquipSlot::Axe: case EquipSlot::Sickle:
    case EquipSlot::FishingRod: case EquipSlot::HuntingBow: case EquipSlot::Crowbar: case EquipSlot::CargoHold:
    case EquipSlot::GroundMountCosmetic: case EquipSlot::Costume: case EquipSlot::FlyingMountCosmetic:
    case EquipSlot::AquaticMountCosmetic: case EquipSlot::FishingLure:
    case EquipSlot::PrimaryCosmetic: case EquipSlot::SecondaryCosmetic: case EquipSlot::RangedCosmetic:
    case EquipSlot::RangedOffHandCosmetic: case EquipSlot::CloakCosmetic:
    case EquipSlot::CaravanCosmetic: case EquipSlot::BoatCosmetic: return true;
    default: return false;
    }
}

StartingEquipmentCatalog::StartingEquipmentCatalog(std::map<std::string,std::vector<StartingItem>> records)
        : records_(std::move(records)) {
        if (records_.empty()) throw std::invalid_argument("Empty starting equipment catalog");
        for (const auto& [name,items] : records_) {
            if (name.empty() || items.empty()) throw std::invalid_argument("Empty starting record");
            std::set<EquipSlot> slots;
            for (const auto& item : items)
                if (!supported_slot(item.slot) || !item.variant.item_id || !slots.insert(item.slot).second)
                    throw std::invalid_argument("Invalid or duplicate starting slot");
        }
    }

const std::vector<StartingItem>& StartingEquipmentCatalog::for_class(const std::string& name) const {
        const auto it=records_.find(name);
        if (it==records_.end()) throw std::invalid_argument("Unknown starting class");
        return it->second;
    }

bool StartingEquipmentCatalog::permits(const std::string& name, ItemVariant variant, EquipSlot slot) const {
        for (const auto& item : for_class(name))
            if (item.variant==variant && item.slot==slot) return true;
        return extra_.contains({variant,slot});
    }

bool StartingEquipmentCatalog::known(ItemVariant variant) const {
        for (const auto& [name,items] : records_) for (const auto& item : items) if (item.variant==variant) return true;
        for (const auto& [v,slot] : extra_) if (v==variant) return true;
        return owned_.contains(variant);
    }

const std::map<uint32_t,ItemInstance>& InventorySnapshot::resource_bag(EquipSlot bag) const {
        static const std::map<uint32_t,ItemInstance> none;
        const auto it=resource_bags.find(bag);
        return it==resource_bags.end() ? none : it->second;
    }

std::optional<uint32_t> InventorySnapshot::take_carried(const std::string& id, uint32_t quantity) {
    const auto take=[&](std::map<uint32_t,ItemInstance>& cells) -> std::optional<uint32_t> {
        for (auto cell=cells.begin();cell!=cells.end();++cell) {
            if (cell->second.id!=id) continue;
            const uint32_t held=cell->second.quantity;
            if (quantity>=held) cells.erase(cell);
            else cell->second.quantity-=quantity;
            return held;
        }
        return std::nullopt;
    };
    // The order of for_each_carried: the backpack, the quest storage, then each worn resource bag.
    if (const auto held=take(backpack)) return held;
    if (const auto held=take(quest)) return held;
    for (auto bag=resource_bags.begin();bag!=resource_bags.end();++bag) {
        const auto held=take(bag->second);
        if (!held) continue;
        if (bag->second.empty()) resource_bags.erase(bag);
        return held;
    }
    return std::nullopt;
}

CharacterInventory::CharacterInventory(std::string owner, std::string class_name, uint32_t capacity) {
        if (owner.empty() || class_name.empty() || !capacity)
            throw std::invalid_argument("Incomplete inventory identity or capacity");
        state_.owner_id=std::move(owner); state_.class_name=std::move(class_name);
        state_.backpack_capacity=capacity;
    }

uint32_t CharacterInventory::set_enchantment(const std::string& expected_id, uint32_t level) {
    if (level > INT32_MAX) throw std::invalid_argument("Enchantment exceeds the stored item level");
    auto next=state_;
    for (auto& [slot, item] : next.backpack) {
        if (item.id != expected_id) continue;
        const auto before=item.enchantment;
        item.enchantment=level;
        publish(std::move(next));
        return before;
    }
    throw std::invalid_argument("Unknown backpack item");
}

bool CharacterInventory::grant_starting_equipment(const StartingEquipmentCatalog& catalog,
                                 const std::function<std::string()>& new_id,
                                 const std::function<std::optional<ItemCreationState>(ItemVariant)>& create) {
        if (state_.starting_equipment_granted) return false;
        auto next=state_;
        for (const auto& entry : catalog.for_class(state_.class_name)) {
            if (next.equipment.contains(entry.slot)) throw std::invalid_argument("Starting slot occupied");
            ItemInstance item{new_id(),entry.variant,create?create(entry.variant):std::nullopt};
            validate_instance(next,item);
            next.equipment.emplace(entry.slot,std::move(item));
        }
        next.starting_equipment_granted=true;
        publish(std::move(next));
        return true;
    }

void CharacterInventory::grant_item(const StartingEquipmentCatalog& catalog, uint32_t backpack_slot,
                    ItemInstance item) {
        if (!item.creation) throw std::invalid_argument("Granted item needs creation state");
        if (!catalog.known(item.variant)) throw std::invalid_argument("Unknown item for this catalog");
        if (backpack_slot>=state_.backpack_capacity || state_.backpack.contains(backpack_slot))
            throw std::invalid_argument("Backpack destination unavailable");
        auto next=state_;
        validate_instance(next,item);
        next.backpack.emplace(backpack_slot,std::move(item));
        publish(std::move(next));
    }

void CharacterInventory::grant_quest_item(const StartingEquipmentCatalog& catalog, uint32_t quest_slot, ItemInstance item) {
        if (!item.creation) throw std::invalid_argument("Granted item needs creation state");
        if (!catalog.known(item.variant)) throw std::invalid_argument("Unknown item for this catalog");
        if (quest_slot>=kQuestStorageCapacity || state_.quest.contains(quest_slot))
            throw std::invalid_argument("Quest storage destination unavailable");
        auto next=state_;
        validate_instance(next,item);
        next.quest.emplace(quest_slot,std::move(item));
        publish(std::move(next));
    }

void CharacterInventory::move_item(Container from, uint32_t from_slot, Container to, uint32_t to_slot, const std::string& expected_id) {
        if (to.kind==ContainerKind::ResourceBag) throw std::invalid_argument("A move into a resource bag needs its grid");
        const auto item=find(from,from_slot);
        if (!item || item->id!=expected_id) throw std::invalid_argument("Moved item missing or changed");
        const uint32_t capacity=to.kind==ContainerKind::Quest ? kQuestStorageCapacity : state_.backpack_capacity;
        if (to_slot>=capacity || find(to,to_slot)) throw std::invalid_argument("Destination unavailable");
        auto next=state_; auto moved=*item;
        container(next,from).erase(from_slot); container(next,to).emplace(to_slot,std::move(moved));
        prune_empty_bags(next);
        publish(std::move(next));
    }

void CharacterInventory::grant_bag_item(const StartingEquipmentCatalog& catalog, EquipSlot bag, uint32_t bag_slot, uint32_t bag_capacity, ItemInstance item) {
        if (!item.creation) throw std::invalid_argument("Granted item needs creation state");
        if (!catalog.known(item.variant)) throw std::invalid_argument("Unknown item for this catalog");
        require_bag_slot(bag,bag_slot,bag_capacity);
        auto next=state_;
        validate_instance(next,item);
        next.resource_bags[bag].emplace(bag_slot,std::move(item));
        publish(std::move(next));
    }

void CharacterInventory::add_to_stack(Container where, uint32_t slot, uint32_t quantity, const std::string& expected_id, uint32_t max_stack) {
        const auto target=find(where,slot);
        if (!target || target->id!=expected_id) throw std::invalid_argument("Stack missing or changed");
        if (!quantity || !max_stack || target->quantity>=max_stack || quantity>max_stack-target->quantity) throw std::invalid_argument("Stack would exceed the stack limit");
        auto next=state_;
        container(next,where).at(slot).quantity+=quantity;
        publish(std::move(next));
    }

void CharacterInventory::take_from_stack(Container where, uint32_t slot, uint32_t quantity, const std::string& expected_id) {
        const auto target=find(where,slot);
        if (!target || target->id!=expected_id) throw std::invalid_argument("Stack missing or changed");
        if (!quantity || quantity>target->quantity) throw std::invalid_argument("Stack holds less than the taken quantity");
        auto next=state_;
        if (quantity==target->quantity) { container(next,where).erase(slot); prune_empty_bags(next); }
        else container(next,where).at(slot).quantity-=quantity;
        publish(std::move(next));
    }

void CharacterInventory::remove_item(const std::string& expected_id) {
        auto next=state_;
        std::vector<std::map<uint32_t,ItemInstance>*> containers{&next.backpack,&next.quest};
        for (auto& [bag,entries] : next.resource_bags) containers.push_back(&entries);
        for (auto* entries:containers)
            for (auto it=entries->begin();it!=entries->end();++it) if (it->second.id==expected_id) {
                entries->erase(it);
                prune_empty_bags(next);   // an emptied bag is not stored: snapshots compare by content
                publish(std::move(next));
                return;
            }
        for (auto it=next.equipment.begin();it!=next.equipment.end();++it) if (it->second.id==expected_id) {
            if (is_resource_bag_slot(it->first) && !next.resource_bag_empty(it->first)) throw std::invalid_argument("Resource bag is not empty");
            next.equipment.erase(it); publish(std::move(next)); return;
        }
        throw std::invalid_argument("Unknown owned item");
    }

void CharacterInventory::take_quantity(const std::string& expected_id, uint32_t quantity) {
    if (!quantity) throw std::invalid_argument("Nothing to take");
    auto next=state_;
    const auto held=next.take_carried(expected_id,quantity);
    if (!held) throw std::invalid_argument("Unknown owned item");
    if (quantity>*held) throw std::invalid_argument("The stack holds less than is taken");
    prune_empty_bags(next);
    publish(std::move(next));
}

bool CharacterInventory::initialize_item(const std::string& expected_id, ItemCreationState creation) {
        creation.validate();auto next=state_;
        auto apply=[&](auto& entries)->std::optional<bool> {
            for(auto& [slot,item]:entries) if(item.id==expected_id) {
                if(item.creation) {
                    if(*item.creation!=creation) throw std::invalid_argument("Item already initialized");
                    return false;
                }
                item.creation=creation;return true;
            }
            return std::nullopt;
        };
        auto changed=apply(next.backpack);
        if(!changed) changed=apply(next.equipment);
        if(!changed) changed=apply(next.quest);
        if(!changed) throw std::invalid_argument("Unknown owned item");
        if(*changed) publish(std::move(next));
        return *changed;
    }

void CharacterInventory::equip_item(const StartingEquipmentCatalog& catalog, uint32_t backpack_slot,
                    EquipSlot slot, const std::string& expected_id) {
        const auto it=state_.backpack.find(backpack_slot);
        if (it==state_.backpack.end() || it->second.id!=expected_id)
            throw std::invalid_argument("Backpack item missing or changed");
        if (state_.equipment.contains(slot)) throw std::invalid_argument("Equipment slot occupied");
        if (!catalog.permits(state_.class_name,it->second.variant,slot))
            throw std::invalid_argument("Unsupported equipment destination");
        auto next=state_;
        next.equipment.emplace(slot,it->second); next.backpack.erase(backpack_slot);
        publish(std::move(next));
    }

void CharacterInventory::move_backpack_item(uint32_t from_slot, uint32_t to_slot, const std::string& expected_id) {
        const auto it=state_.backpack.find(from_slot);
        if (it==state_.backpack.end() || it->second.id!=expected_id)
            throw std::invalid_argument("Backpack item missing or changed");
        if (to_slot>=state_.backpack_capacity || state_.backpack.contains(to_slot))
            throw std::invalid_argument("Backpack destination unavailable");
        auto next=state_; auto item=it->second;
        next.backpack.erase(from_slot); next.backpack.emplace(to_slot,std::move(item));
        publish(std::move(next));
    }

void CharacterInventory::swap_equipped(const StartingEquipmentCatalog& catalog, uint32_t backpack_slot,
                       EquipSlot slot, const std::string& expected_id) {
        const auto incoming=state_.backpack.find(backpack_slot);
        if (incoming==state_.backpack.end() || incoming->second.id!=expected_id)
            throw std::invalid_argument("Backpack item missing or changed");
        const auto worn=state_.equipment.find(slot);
        if (worn==state_.equipment.end()) throw std::invalid_argument("Equipment slot is empty; equip instead");
        if (!catalog.permits(state_.class_name,incoming->second.variant,slot))
            throw std::invalid_argument("Unsupported equipment destination");
        if (is_resource_bag_slot(slot) && !state_.resource_bag_empty(slot))
            throw std::invalid_argument("Resource bag is not empty");
        auto next=state_;
        auto in=incoming->second, out=worn->second;
        next.backpack.erase(backpack_slot); next.equipment.erase(slot);
        next.equipment.emplace(slot,std::move(in)); next.backpack.emplace(backpack_slot,std::move(out));
        publish(std::move(next));
    }

void CharacterInventory::unequip_item(EquipSlot slot, uint32_t backpack_slot, const std::string& expected_id) {
        const auto it=state_.equipment.find(slot);
        if (it==state_.equipment.end() || it->second.id!=expected_id)
            throw std::invalid_argument("Equipped item missing or changed");
        if (backpack_slot>=state_.backpack_capacity || state_.backpack.contains(backpack_slot))
            throw std::invalid_argument("Backpack destination unavailable");
        if (is_resource_bag_slot(slot) && !state_.resource_bag_empty(slot))
            throw std::invalid_argument("Resource bag is not empty");
        auto next=state_;
        next.backpack.emplace(backpack_slot,it->second); next.equipment.erase(slot);
        publish(std::move(next));
    }

void CharacterInventory::unequip_to_quest(EquipSlot slot, uint32_t quest_slot, const std::string& expected_id) {
        const auto it=state_.equipment.find(slot);
        if (it==state_.equipment.end() || it->second.id!=expected_id)
            throw std::invalid_argument("Equipped item missing or changed");
        if (is_resource_bag_slot(slot)) throw std::invalid_argument("A worn bag does not go in the quest storage");
        if (quest_slot>=kQuestStorageCapacity || state_.quest.contains(quest_slot))
            throw std::invalid_argument("Quest storage destination unavailable");
        auto next=state_;
        next.quest.emplace(quest_slot,it->second); next.equipment.erase(slot);
        publish(std::move(next));
    }

void CharacterInventory::move_to_resource_bag(EquipSlot bag, uint32_t backpack_slot, uint32_t bag_slot, uint32_t bag_capacity,
                              const std::string& expected_id) {
        const auto it=state_.backpack.find(backpack_slot);
        if (it==state_.backpack.end() || it->second.id!=expected_id)
            throw std::invalid_argument("Backpack item missing or changed");
        require_bag_slot(bag,bag_slot,bag_capacity);
        auto next=state_;
        next.resource_bags[bag].emplace(bag_slot,it->second); next.backpack.erase(backpack_slot);
        publish(std::move(next));
    }

void CharacterInventory::move_from_resource_bag(EquipSlot bag, uint32_t bag_slot, uint32_t backpack_slot, const std::string& expected_id) {
        const auto item=find(Container::resource_bag(bag),bag_slot);
        if (!item || item->id!=expected_id) throw std::invalid_argument("Resource bag item missing or changed");
        if (backpack_slot>=state_.backpack_capacity || state_.backpack.contains(backpack_slot))
            throw std::invalid_argument("Backpack destination unavailable");
        auto next=state_;
        next.backpack.emplace(backpack_slot,*item); erase_bag_slot(next,bag,bag_slot);
        publish(std::move(next));
    }

void CharacterInventory::move_resource_bag_item(EquipSlot from_bag, uint32_t from_slot, EquipSlot to_bag, uint32_t to_slot,
                                uint32_t to_capacity, const std::string& expected_id) {
        const auto item=find(Container::resource_bag(from_bag),from_slot);
        if (!item || item->id!=expected_id) throw std::invalid_argument("Resource bag item missing or changed");
        require_bag_slot(to_bag,to_slot,to_capacity);
        auto next=state_; auto moved=*item;
        erase_bag_slot(next,from_bag,from_slot); next.resource_bags[to_bag].emplace(to_slot,std::move(moved));
        publish(std::move(next));
    }

void CharacterInventory::swap_items(Container a, uint32_t a_slot, const std::string& a_id, Container b, uint32_t b_slot, const std::string& b_id) {
        const auto first=find(a,a_slot), second=find(b,b_slot);
        if (!first || first->id!=a_id || !second || second->id!=b_id) throw std::invalid_argument("Swapped items missing or changed");
        if (a==b && a_slot==b_slot) throw std::invalid_argument("Cannot swap a slot with itself");
        auto next=state_;
        ItemInstance x=*first, y=*second;
        container(next,a).erase(a_slot); container(next,b).erase(b_slot);
        container(next,a).emplace(a_slot,std::move(y)); container(next,b).emplace(b_slot,std::move(x));
        publish(std::move(next));
    }

bool CharacterInventory::same_stack(const ItemInstance& a, const ItemInstance& b, const ItemDefinitionCatalog* catalog) {
    if(a.variant!=b.variant || a.enchantment!=b.enchantment || a.custom_data!=b.custom_data) return false;
    const uint32_t qa=a.creation?a.creation->quality:0;
    const uint32_t qb=b.creation?b.creation->quality:0;
    if(qa==qb) return true;
    // A catalog that knows the item uses its own curve and rarity clamp (stacks_at_qualities). An item with no
    // curve, or an id this catalog does not carry, uses the standard floors in item_rarity.h.
    if(catalog && catalog->all().contains(a.variant.item_id)) return catalog->stacks_at_qualities(a.variant.item_id,qa,qb);
    return rarity_tier_of_quality(qa)==rarity_tier_of_quality(qb);
}

void CharacterInventory::merge_stacks(Container from, uint32_t from_slot, Container to, uint32_t to_slot,
                                      const std::string& expected_id, uint32_t max_stack, const ItemDefinitionCatalog* catalog) {
        const auto source=find(from,from_slot);
        if (!source || source->id!=expected_id) throw std::invalid_argument("Moved stack missing or changed");
        const auto target=find(to,to_slot);
        if (!target || (from==to && from_slot==to_slot)) throw std::invalid_argument("No stack to merge onto");
        if (!same_stack(*target,*source,catalog)) throw std::invalid_argument("Stacks of different items");
        if (!max_stack || target->quantity>=max_stack || source->quantity>max_stack-target->quantity) throw std::invalid_argument("Merged stack would exceed the stack limit");
        auto next=state_;
        container(next,to).at(to_slot).quantity+=source->quantity;
        container(next,from).erase(from_slot);
        prune_empty_bags(next);
        publish(std::move(next));
    }

void CharacterInventory::transfer_quantity(Container from, uint32_t from_slot, Container to, uint32_t to_slot,
                                           uint32_t quantity, const std::string& expected_id, uint32_t max_stack,
                                           const ItemDefinitionCatalog* catalog) {
        const auto source=find(from,from_slot);
        if (!source || source->id!=expected_id) throw std::invalid_argument("Moved stack missing or changed");
        const auto target=find(to,to_slot);
        if (!target || (from==to && from_slot==to_slot)) throw std::invalid_argument("No stack to merge onto");
        if (!same_stack(*target,*source,catalog)) throw std::invalid_argument("Stacks of different items");
        if (!quantity || quantity>=source->quantity) throw std::invalid_argument("Transfer quantity must leave both parts non-empty");
        if (!max_stack || target->quantity>=max_stack || quantity>max_stack-target->quantity) throw std::invalid_argument("Merged stack would exceed the stack limit");
        auto next=state_;
        container(next,to).at(to_slot).quantity+=quantity;
        container(next,from).at(from_slot).quantity-=quantity;
        publish(std::move(next));
    }

void CharacterInventory::split_stack(Container from, uint32_t from_slot, uint32_t quantity, const std::string& new_id,
                     Container to, uint32_t to_slot, uint32_t to_capacity, const std::string& expected_id) {
        const auto source=find(from,from_slot);
        if (!source || source->id!=expected_id) throw std::invalid_argument("Split stack missing or changed");
        if (!quantity || quantity>=source->quantity) throw std::invalid_argument("Split quantity must leave both parts non-empty");
        if (to.kind==ContainerKind::ResourceBag) require_bag_slot(to.bag,to_slot,to_capacity);
        else if (to.kind==ContainerKind::Quest) {
            if (to_slot>=kQuestStorageCapacity || state_.quest.contains(to_slot))
                throw std::invalid_argument("Quest storage destination unavailable");
        }
        else if (to_slot>=state_.backpack_capacity || state_.backpack.contains(to_slot))
            throw std::invalid_argument("Backpack destination unavailable");
        ItemInstance part=*source; part.id=new_id; part.quantity=quantity;
        auto next=state_;
        validate_instance(next,part);
        container(next,from).at(from_slot).quantity-=quantity;
        container(next,to).emplace(to_slot,std::move(part));
        publish(std::move(next));
    }

void CharacterInventory::restore(const StartingEquipmentCatalog& catalog, InventorySnapshot next) {
        if (next.owner_id!=state_.owner_id || next.class_name!=state_.class_name ||
            next.backpack_capacity!=state_.backpack_capacity)
            throw std::invalid_argument("Snapshot belongs to another character or ruleset");
        const auto& entries=catalog.for_class(next.class_name);
        if (!next.starting_equipment_granted && (!next.backpack.empty() || !next.equipment.empty() || !next.quest.empty()))
            throw std::invalid_argument("Items without a starting grant marker are unsupported");
        InventorySnapshot checked;
        for (const auto& [slot,item] : next.backpack) {
            if (slot>=next.backpack_capacity) throw std::invalid_argument("Backpack slot out of range");
            validate_instance(checked,item);
            if (!catalog.known(item.variant)) throw std::invalid_argument("Unsupported inventory item");
            checked.backpack.emplace(slot,item);
        }
        for (const auto& [slot,item] : next.equipment) {
            validate_instance(checked,item);
            if (!catalog.permits(next.class_name,item.variant,slot))
                throw std::invalid_argument("Unsupported equipped item");
            checked.equipment.emplace(slot,item);
        }
        for (const auto& [bag,entries] : next.resource_bags) {
            if (!is_resource_bag_slot(bag)) throw std::invalid_argument("Not a resource bag slot");
            if (!entries.empty() && !next.has_resource_bag(bag))
                throw std::invalid_argument("Resource bag contents without a worn bag");
            for (const auto& [slot,item] : entries) {
                validate_instance(checked,item);
                if (!catalog.known(item.variant)) throw std::invalid_argument("Unsupported resource bag item");
                checked.resource_bags[bag].emplace(slot,item);
            }
        }
        for (const auto& [slot,item] : next.quest) {
            if (slot>=kQuestStorageCapacity) throw std::invalid_argument("Quest storage slot out of range");
            validate_instance(checked,item);
            if (!catalog.known(item.variant)) throw std::invalid_argument("Unsupported quest item");
            checked.quest.emplace(slot,item);
        }
        prune_empty_bags(next);
        state_=std::move(next);
    }

const ItemInstance* CharacterInventory::find(Container where, uint32_t slot) const {
        const auto& entries=container(state_,where);
        const auto it=entries.find(slot);
        return it==entries.end() ? nullptr : &it->second;
    }

void CharacterInventory::validate_instance(const InventorySnapshot& state, const ItemInstance& item) {
        if(item.creation) item.creation->validate();
        if (!item.quantity || item.quantity>INT32_MAX) throw std::invalid_argument("Invalid stack quantity");
        if (item.id.size()!=32 || item.id==std::string(32,'0') || !item.variant.item_id)
            throw std::invalid_argument("Invalid item identity");
        for (char c : item.id) if (!((c>='0' && c<='9') || (c>='a' && c<='f')))
            throw std::invalid_argument("Item identity must be lowercase hexadecimal");
        if (item.crate && !item.crate->crate_guid.empty()) {
            const auto& guid=item.crate->crate_guid;
            if (guid.size()!=32 || guid==std::string(32,'0') ||
                !std::all_of(guid.begin(),guid.end(),[](char c){ return (c>='0' && c<='9') || (c>='a' && c<='f'); }))
                throw std::invalid_argument("A crate GUID must be 32 lowercase hexadecimal digits");
        }
        for (const auto& [slot,existing] : state.backpack) if (existing.id==item.id)
            throw std::invalid_argument("Duplicate item identity");
        for (const auto& [slot,existing] : state.quest) if (existing.id==item.id)
            throw std::invalid_argument("Duplicate item identity");
        for (const auto& [slot,existing] : state.equipment) if (existing.id==item.id)
            throw std::invalid_argument("Duplicate item identity");
        for (const auto& [bag,entries] : state.resource_bags)
            for (const auto& [slot,existing] : entries) if (existing.id==item.id)
                throw std::invalid_argument("Duplicate item identity");
    }

void CharacterInventory::require_bag_slot(EquipSlot bag, uint32_t bag_slot, uint32_t bag_capacity) const {
        if (!is_resource_bag_slot(bag) || !state_.has_resource_bag(bag)) throw std::invalid_argument("No resource bag worn in that slot");
        if (!bag_capacity || bag_slot>=bag_capacity || state_.resource_bag(bag).contains(bag_slot))
            throw std::invalid_argument("Resource bag destination unavailable");
    }

}  // namespace aoc::items
