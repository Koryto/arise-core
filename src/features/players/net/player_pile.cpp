// The bodies of player_pile.h; the header's file comment has the finding.
#include "features/players/net/player_pile.h"

#include "items/item_creation_rules.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/item_instance_codec.h"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace aoc::net {

namespace emit = aoc::protocol::emit;

namespace {

/// Whether the pile holds a worn-gear item: ULootComponent's bHasEquipment. The tag rule is the creature corpse's
/// (ItemDefinitionCatalog::is_gear); an item the catalog does not know counts as none.
bool holds_gear(const aoc::world::LootPile& pile, const aoc::items::ItemDefinitionCatalog& definitions) {
    return std::any_of(pile.items().begin(), pile.items().end(),
                       [&](const auto& slot) { return definitions.is_gear(slot.second.variant.item_id); });
}

}  // namespace

emit::PlayerLootPileType PlayerPile::type_for(bool owner_respawned) {
    // Both at the death open (captured_playerlootpile_fresh_open_pkt308.meta.txt) and, in the captures, while the owner is not back (docs/gathering-wire.md:694);
    // Loot at the reopen of pkt 72, the owner's own pile after the owner respawned (captured_playerlootpile_reopen_pkt72.meta.txt, docs/gathering-wire.md:695).
    return owner_respawned ? emit::PlayerLootPileType::Loot : emit::PlayerLootPileType::Both;
}

emit::PlayerLootPileFields PlayerPile::fields(const aoc::world::LootPile& pile, emit::PlayerLootPileFields placed,
                                              const aoc::items::ItemDefinitionCatalog& definitions, bool owner_respawned) {
    auto out = std::move(placed);
    if (const auto owner = emit::CharacterGuidCodec::parse(pile.owner_character_id())) {
        out.player_guid = *owner;
        out.state_map_guids.push_back(*owner);  // pkt 308 lists the dead player's own character (docs/player-death-ashes.md)
    }
    out.player_name = pile.owner_name();
    out.type = type_for(owner_respawned);
    out.owner_corrupted = pile.owner_corrupted();  // pkt 308 and pkt 72 carry h32 for a corrupted owner (docs/gathering-wire.md:671), the pkt 329 corpse of another does not
    out.has_equipment = holds_gear(pile, definitions);
    return out;
}

std::vector<emit::ExportEntry> PlayerPile::exports(bool with_loot_sub_objects, bool& cdo_sent, bool& classes_sent) {
    std::vector<emit::ExportEntry> out;
    if (!cdo_sent) {
        out.push_back(emit::PlayerLootPileCodec::cdo_export());
        cdo_sent = true;
    }
    if (with_loot_sub_objects && !classes_sent) {
        for (auto& entry : emit::LootPileCodec::class_exports()) out.push_back(std::move(entry));
        classes_sent = true;
    }
    if (out.empty()) out.push_back(emit::PlayerLootPileCodec::cdo_export());
    return out;
}

PlayerPile::Opening PlayerPile::open(const emit::PlayerLootPileFields& pile, bool has_items, bool& cdo_sent, bool& classes_sent) {
    Opening out;
    // The connection is known to have the exports only once they are written: a codec that throws leaves the flags as they were.
    bool cdo = cdo_sent, classes = classes_sent;
    const auto section = exports(has_items, cdo, classes);
    if (has_items) emit::PlayerLootPileCodec::open(pile, section, out.payload, &out.exports_end_bit);
    else emit::PlayerLootPileCodec::corpse_open(pile, section, out.payload, &out.exports_end_bit);
    cdo_sent = cdo;
    classes_sent = classes;
    return out;
}

PlayerPile::Opening PlayerPile::reopen(const emit::PlayerLootPileFields& pile, bool has_items, const emit::FIntrepidNetworkGUID& looter_pawn) {
    Opening out;
    if (has_items) {
        // The reopen of pkt 72 (captured_playerlootpile_reopen_pkt72.meta.txt) with the type `fields` gave the pile (`type_for`), not always Loot: ashes whose owner
        // is still dead keep Both, the type the client draws the ember glow for, when a look into them reopens the view (#1643).
        emit::PlayerLootPileInteraction interaction;
        interaction.input_effect_status = kInteractedStatus;
        interaction.interacting_pawn = looter_pawn;
        emit::PlayerLootPileCodec::reopen(pile, interaction, out.payload);
        return out;
    }
    // Nothing is left to loot: the corpse-only shape again, with its CDO, which is all a reopen of it can be.
    std::vector<emit::ExportEntry> section;
    section.push_back(emit::PlayerLootPileCodec::cdo_export());
    emit::PlayerLootPileCodec::corpse_open(pile, section, out.payload, &out.exports_end_bit);
    return out;
}

emit::PlainItemWireState PlayerPile::wire_item(const aoc::world::LootPileItem& item, uint64_t creation_time) {
    if (item.instance && item.instance->creation) {
        auto instance = *item.instance;
        instance.quantity = item.quantity;
        return emit::ItemInstanceCodec::from_owned(instance);
    }
    emit::PlainItemWireState wire;
    wire.instance.id = item.instance_id;
    // The plain item wire carries no variation (ItemInstanceCodec::encode_plain refuses one; no capture shows a varied item,
    // items/starting_equipment_json.cpp says the same). A treasure roll keeps its variation in the pile; the quality it
    // rolled is in `quality`, so the window shows the item by its id.
    wire.instance.variant = {item.variant.item_id, 0};
    wire.quantity = item.quantity;
    wire.quality = item.quality;
    wire.creation_time = creation_time;
    return wire;
}

emit::PlainStorageWireState PlayerPile::storage(const aoc::world::LootPile& pile, uint64_t creation_time) {
    emit::PlainStorageWireState out{};
    uint32_t max_slot = 0;
    for (const auto& [slot, item] : pile.items()) max_slot = std::max(max_slot, slot);
    out.capacity = static_cast<uint16_t>(max_slot + 1);
    for (const auto& [slot, item] : pile.items()) out.occupied_slots.emplace(slot, wire_item(item, creation_time));
    out.client_retrieve_only = true;  // [1965,1966): 1; no loot_permission: [1948,1965) is bCheckItemLootPermission 0, ItemLootPermission 0
    return out;
}

emit::FLootAllocationMethods PlayerPile::allocation() {
    emit::FLootAllocationMethods methods;
    methods.default_method = 0;
    // Common 0 (Default), Uncommon..Artifact 2 = NeedGreed (captured_playerlootpile_payload_224_pkt72.meta.txt [2111,2134))
    methods.rarity_method = {0, 2, 2, 2, 2, 2, 2};
    return methods;
}

aoc::items::ItemInstance PlayerPile::carried_item(const aoc::world::LootPileItem& taken, uint32_t slot_quantity,
                                                  const std::function<std::string()>& new_id) {
    if (!taken.instance) throw std::invalid_argument("PlayerPile: the pile kept no instance of that item");
    auto item = *taken.instance;
    item.quantity = taken.quantity;
    // LootPile::take copies the stack's id into the part it returns. The part is a new instance; the remainder keeps the pile's.
    if (taken.quantity < slot_quantity) item.id = new_id();
    return item;
}

aoc::items::EquipmentService::SlotGrant PlayerPile::place(const aoc::items::EquipmentService& service, const std::string& owner,
                                                          const std::string& class_name,
                                                          const aoc::items::InventorySnapshot& before,
                                                          const aoc::items::ItemInstance& item,
                                                          const std::function<std::string()>& new_id) {
    using Service = aoc::items::EquipmentService;
    // The planner finds the cell (it knows the bags and the footprints) on a copy; place_item then stores the item whole.
    auto trial = before;
    std::vector<Service::LootPlacement> placed;
    std::vector<aoc::items::InventorySession::Grant> grants;
    const auto left = service.plan_room(trial, item, new_id, placed, grants, Service::PlacementPolicy::NewStacks,
                                        /*single_stack=*/true);
    if (left || placed.empty() || placed.front().merged) throw Service::NoRoom("No empty cell takes the pile's item");
    const auto& where = placed.front().where;
    switch (where.kind) {
        case aoc::items::ContainerKind::Quest:
            return service.place_item(owner, class_name, before.backpack_capacity, item, Service::StorageKind::Quest, placed.front().slot);
        case aoc::items::ContainerKind::ResourceBag:
            return service.place_item(owner, class_name, before.backpack_capacity, item, Service::StorageKind::ResourceBag,
                                      placed.front().slot, where.bag);
        case aoc::items::ContainerKind::Backpack:
            break;
    }
    return service.place_item(owner, class_name, before.backpack_capacity, item, Service::StorageKind::Backpack, placed.front().slot);
}

bool PlayerPile::joins_stacks(const aoc::items::ItemDefinitionCatalog& definitions, const aoc::items::ItemInstance& item) {
    const auto found = definitions.all().find(item.variant.item_id);
    if (found == definitions.all().end()) return false;
    const auto& definition = found->second;
    return definition.max_stack_size > 1 && !definition.stats.contains(aoc::items::ItemCreationRules::kMaxDurability) && item.creation && !item.crate &&
           item.custom_data.empty() && item.enchantment == 0;
}

aoc::items::EquipmentService::SlotGrant PlayerPile::receive(const aoc::items::EquipmentService& service, const aoc::items::ItemDefinitionCatalog& definitions,
                                                            const std::string& owner, const std::string& class_name,
                                                            const aoc::items::InventorySnapshot& before, const aoc::items::ItemInstance& item,
                                                            const std::function<std::string()>& new_id) {
    if (!joins_stacks(definitions, item)) return place(service, owner, class_name, before, item, new_id);
    // The placement of a mob's loot: onto the equal stacks with room, then new cells at the stack limit. It stores nothing when the whole of the item does not fit.
    const auto looted = service.loot_items(owner, class_name, before.backpack_capacity, {item}, new_id);
    if (looted.placed.size() != 1 || looted.placed.front().empty()) throw aoc::items::EquipmentService::NoRoom("No room takes the pile's item whole");
    aoc::items::EquipmentService::SlotGrant out;
    out.item = item;
    out.before = looted.before;
    out.inventory = looted.inventory;
    return out;
}

bool PlayerPile::take_landed(const aoc::world::LootPile& pile, std::optional<bool> row_read, uint32_t slot, uint32_t slot_quantity, uint32_t requested,
                             bool would_empty) {
    if (!row_read) return false;
    if (!*row_read) return would_empty;
    const auto at = pile.items().find(slot);
    return at == pile.items().end() || at->second.quantity + requested == slot_quantity;
}

PlayerPile::LostTake PlayerPile::lost_take(bool commit_possible, GrantRead grant) {
    if (grant == GrantRead::Seen) return LostTake::Landed;
    if (!commit_possible || grant == GrantRead::NotSeen) return LostTake::NotLanded;
    return LostTake::Forfeit;
}

uint64_t PlayerPile::carried_of_variant(const aoc::items::InventorySnapshot& bags, const aoc::items::ItemVariant& variant) {
    uint64_t held = 0;
    bags.for_each_carried([&](const aoc::items::ItemInstance& item) {
        if (item.variant == variant) held += item.quantity;
    });
    return held;
}

bool PlayerPile::bags_show_grant(const aoc::items::InventorySnapshot& bags, const std::string& planned_id, const aoc::items::ItemVariant& variant,
                                 uint64_t held_before, uint32_t requested) {
    bool planned = false;
    bags.for_each_carried([&](const aoc::items::ItemInstance& item) {
        if (!planned_id.empty() && item.id == planned_id) planned = true;
    });
    return planned || carried_of_variant(bags, variant) >= held_before + requested;
}

PlayerPile::PileSaveOutcome PlayerPile::save_new_pile(const PileSave& steps) {
    PileSaveOutcome out;
    const auto what = [](const std::exception& ex) { return std::string(ex.what()); };
    bool known_nothing = false;
    try {
        steps.save();
        return out;
    } catch (const std::exception& ex) {
        out.failure = "save: " + what(ex);
        try { known_nothing = steps.nothing_committed(ex); } catch (...) { known_nothing = false; }
    } catch (...) {
        out.failure = "save: unknown failure";
    }
    out.saved = PileSaved::MemoryOnly;
    if (known_nothing) return out;
    // The save's outcome is not known: it may have committed the row. Memory must know whether a row is there, or takes leave it whole.
    try {
        if (steps.row_found()) {
            out.saved = PileSaved::Stored;
            out.failure += "; its row is there after all, kept as stored";
        } else {
            out.failure += "; no row was committed";
        }
        return out;
    } catch (const std::exception& ex) {
        out.failure += "; read back: " + what(ex);
    } catch (...) {
        out.failure += "; read back: unknown failure";
    }
    out.saved = PileSaved::MemoryOnlyRowLeft;
    return out;
}

std::vector<std::string> PlayerPile::remove_recipients(const std::vector<Window>& windows, const std::string& taker_key) {
    std::vector<std::string> out;
    for (const auto& window : windows)
        if (window.key != taker_key && window.opened && !window.dormant && window.interacting) out.push_back(window.key);
    return out;
}

std::vector<std::string> PlayerPile::emptied_recipients(const std::vector<Window>& windows) {
    std::vector<std::string> out;
    for (const auto& window : windows)
        if (window.opened && !window.dormant) out.push_back(window.key);
    return out;
}

std::vector<std::string> PlayerPile::dormant_recipients(const std::vector<Window>& windows) {
    std::vector<std::string> out;
    for (const auto& window : windows)
        if (window.dormant) out.push_back(window.key);
    return out;
}

}  // namespace aoc::net
