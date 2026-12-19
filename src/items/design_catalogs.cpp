// Holds the bodies moved out of design_catalogs.h.
// The header's own comment above the struct explains the thing.
#include "items/design_catalogs.h"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::items {

DesignCatalogs DesignCatalogs::from_json(const nlohmann::json& equipment_document,
                                         const nlohmann::json& definitions_document) {
    DesignCatalogs catalogs{load_starting_equipment(equipment_document),
                            ItemDefinitionCatalog::from_json(definitions_document),
                            SetBonusCatalog{}};
    for (const auto& [id, definition] : catalogs.definitions.all()) {
        for (const auto slot : definition.equip_slots)
            catalogs.equipment.allow({id, 0}, static_cast<EquipSlot>(slot));
        catalogs.equipment.allow_item({id, 0}); // every recorded definition may be owned
    }
    return catalogs;
}

DesignCatalogs DesignCatalogs::load(const std::filesystem::path& directory) {
    std::ifstream equipment_file(directory / "starting-equipment.json");
    std::ifstream definitions_file(directory / "starting-item-definitions.json");
    if (!equipment_file || !definitions_file)
        throw std::invalid_argument("Design catalogs missing in " + directory.string());
    auto definitions = nlohmann::json::parse(definitions_file);
    std::ifstream all_file(directory / "item-definitions.json");
    auto catalogs = all_file ? from_json(nlohmann::json::parse(equipment_file), definitions, nlohmann::json::parse(all_file))
                             : from_json(nlohmann::json::parse(equipment_file), definitions);
    // Percentage item stats keep their interpolated fractions, even when their rarity endpoints are integers
    // (FItemInstance::GetStatValue, docs/enchanting.md section 7). Read the shared stat export after merging items.
    if (std::ifstream stats_file(directory / "stat-definitions.json"); stats_file)
        catalogs.definitions.mark_percentage_stats(nlohmann::json::parse(stats_file));
    else
        spdlog::warn("[Items] NO STAT DEFINITIONS: {} has no stat-definitions.json; item stats use non-percentage rounding",
                     directory.string());
    if (std::ifstream effects_file(directory / "item-equipped-effects.json"); effects_file)
        catalogs.definitions.mark_equipped_effects(nlohmann::json::parse(effects_file));
    else
        spdlog::warn("[Items] NO EQUIPPED EFFECTS: {} has no item-equipped-effects.json; items supply no equipped effects",
                     directory.string());
    // Which items are quest items (design generator): they go into the
    // quest storage. Missing, none is: new ones land in the backpack as they
    // always have, and the login's sort leaves the quest storage as it is
    // (EquipmentService::prepare_durable_equipment).
    if (std::ifstream quest_file(directory / "quest-items.json"); quest_file)
        catalogs.definitions.mark_quest_items(nlohmann::json::parse(quest_file));
    // Which items the record says are not tradeable (design generator): the trade settle refuses them
    // (Reason::Untradeable, features/player_trade/net/trade_settlement.h). Missing, none is, and nothing is refused for
    // being untradeable -- the line below says so, as NO QUEST ITEMS does for the quest items' file.
    size_t untradeable = 0;
    if (std::ifstream untradeable_file(directory / "untradeable-items.json"); untradeable_file)
        untradeable = catalogs.definitions.mark_untradeable_items(nlohmann::json::parse(untradeable_file));
    if (untradeable == 0)
        spdlog::error("[Items] NO UNTRADEABLE ITEMS: {} has no untradeable-items.json (or it names no item defined here). "
                      "The trade refuses nothing for being untradeable; copy design/untradeable-items.json there and restart",
                      directory.string());
    else
        spdlog::info("[Items] {} item definitions are untradeable (untradeable-items.json)", untradeable);
    // Which items the record says no vendor buys (design generator): GameServer::sell_to_vendor refuses them, as the
    // stock client already does. Missing, no sale is refused for it.
    size_t unvendorable = 0;
    if (std::ifstream unvendorable_file(directory / "unvendorable-items.json"); unvendorable_file)
        unvendorable = catalogs.definitions.mark_unvendorable_items(nlohmann::json::parse(unvendorable_file));
    if (unvendorable == 0)
        spdlog::error("[Items] NO UNVENDORABLE ITEMS: {} has no unvendorable-items.json (or it names no item defined here). "
                      "Vendors buy every item with a sell value; copy design/unvendorable-items.json there and restart",
                      directory.string());
    else
        spdlog::info("[Items] {} item definitions are unvendorable (unvendorable-items.json)", unvendorable);
    // Which records the client sends to the worn bags (design generator, ItemDefinition::is_resource).
    // Before the recipe professions below, which ask is_resource. Missing, the item.resource ItemTypeTags alone decide,
    // and an item such as the Stolen commodity goes to the backpack.
    if (std::ifstream resource_file(directory / "item-resource-tags.json"); resource_file)
        catalogs.definitions.mark_resource_tags(nlohmann::json::parse(resource_file));
    else
        spdlog::warn("[Items] NO RESOURCE TAGS: {} has no item-resource-tags.json; only Item.Resource type tags make a resource",
                     directory.string());
    if (std::ifstream recipes_file(directory / "crafting-station-recipes.json"); recipes_file)
        catalogs.definitions.mark_filter_tags(nlohmann::json::parse(recipes_file));
    // Which gathering profession a processed resource is made from, for the bag order (ItemDefinition::bag_rank):
    // Oak Timber goes to a worn Lumberjacking bag first (#157). Missing, a processed resource goes to a bag
    // without a profession first.
    if (std::ifstream raw_recipes_file(directory / "crafting-recipes.json"); raw_recipes_file)
        catalogs.definitions.mark_recipe_professions(nlohmann::json::parse(raw_recipes_file));
    // The game's inventory filter of each item (design generator), which the GM item
    // directory groups by. Missing, every item is All.
    // The same file carries each item's retail description (the GM window's tooltip); the starter records got theirs after the merge above.
    size_t filtered = 0;
    if (std::ifstream filter_file(directory / "item-inventory-filters.json"); filter_file) {
        const auto document = nlohmann::json::parse(filter_file);
        filtered = catalogs.definitions.mark_inventory_filters(document);
        catalogs.definitions.mark_descriptions(document);
    }
    if (filtered == 0)
        spdlog::warn("[Items] NO INVENTORY FILTERS: {} has no item-inventory-filters.json (or it names no item defined here); "
                     "the GM item directory shows every item under Other", directory.string());
    catalogs.set_bonuses = SetBonusCatalog::load(directory);
    return catalogs;
}

DesignCatalogs DesignCatalogs::from_json(const nlohmann::json& equipment_document, const nlohmann::json& definitions_document,
                                         const nlohmann::json& all_definitions_document) {
    auto catalogs = from_json(equipment_document, definitions_document);
    auto all = ItemDefinitionCatalog::from_json(all_definitions_document);
    for (const auto& [id, definition] : all.all()) {
        // Slots the inventory does not model yet (mounts, ship parts, ...)
        // leave the item ownable but not equippable.
        for (const auto slot : definition.equip_slots)
            if (supported_slot(static_cast<EquipSlot>(slot))) catalogs.equipment.allow({id, 0}, static_cast<EquipSlot>(slot));
        catalogs.equipment.allow_item({id, 0});
    }
    catalogs.definitions.merge(std::move(all));
    return catalogs;
}

}  // namespace aoc::items
