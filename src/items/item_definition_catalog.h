#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <cctype>
#include <nlohmann/json.hpp>

namespace aoc::items {
struct ItemStatRange { float minimum,maximum; };
// EInventoryFilterType (client type layout): the game's only player-facing
// item grouping, FItemRecordBase.InventoryFilterType at +0x290 (structs.hpp:34152). The values are the enum's.
enum class InventoryFilter : uint8_t { All=0,Consumable,Quest,Material,Equipment,Armor,Weapon,Accessory,Misc };
inline constexpr std::array<std::string_view,9> kInventoryFilterNames{"All","Consumable","Quest","Material","Equipment","Armor","Weapon","Accessory","Misc"};
// The lower bound of the rarity tier `quality` falls in, in an item's 13-number quality curve (the same inclusive
// bands ItemDefinitionCatalog::rarity() reads: tiers 0-5 are [t[2i], t[2i+1]], tier 6 starts at t[12]). A quality
// in no band (below the first, or in a gap) is returned unchanged. Used by the owner's rune rule
// (config/items-tuning.json "stack_by_rarity", docs/inventory-domain.md "Runes stack per rarity tier").
inline uint32_t tier_floor_quality(const std::array<double,13>& thresholds,uint32_t quality) {
    for(size_t tier=0;tier<6;++tier)
        if(quality>=thresholds[tier*2] && quality<=thresholds[tier*2+1])
            return static_cast<uint32_t>(std::lround(thresholds[tier*2]));
    if(quality>=thresholds[12]) return static_cast<uint32_t>(std::lround(thresholds[12]));
    return quality;
}
// The grid a resource bag item opens: FResourceBagDefRecord.BagDimension of
// the record the item's ResourceBagDefId names (docs/resource-bag-wire.md).
// Whole-numbered, so the slot count is exact.
struct ResourceBagDefinition {
    double width=0,height=0;
    // bCustomDimension + BagMatrixOverride: one column per grid column, one
    // entry per row; -1 is a usable cell, -2 a blocked one. Profession bags
    // are shaped this way; the starter bag uses the plain rectangle.
    bool custom=false;
    std::vector<std::vector<int32_t>> matrix;
    uint32_t capacity() const { return static_cast<uint32_t>(width)*static_cast<uint32_t>(height); }
    bool blocked(uint32_t x,uint32_t y) const {
        return custom && x<matrix.size() && y<matrix[x].size() && matrix[x][y]==-2;
    }
    uint32_t usable_cells() const;
    void validate() const;
    bool operator==(const ResourceBagDefinition&) const = default;
};
// FItemRecordBase.InventoryDimension: the cells an item covers in a grid
// container such as a resource bag (docs/resource-bag-wire.md).
struct ItemFootprint {
    uint32_t width=1,height=1;
    uint32_t cells() const { return width*height; }
    bool operator==(const ItemFootprint&) const = default;
};
// FEquippedEffect (client type layout): an item's effect, applied only within its
// inclusive displayed-rarity range. Loaded from CacheDB through design/item-equipped-effects.json.
struct ItemEquippedEffect {
    uint64_t effect_id=0;
    uint8_t minimum_rarity=0,maximum_rarity=0;
    uint32_t stacks=0;
    bool operator==(const ItemEquippedEffect&) const = default;
};
struct ItemDefinition {
    // FItemRecordBase.DefaultQuality. The client stores it as a signed int and
    // a handful of reagent records carry -3, a sentinel whose meaning is not
    // known; those are read as quality 1, the lowest real one, rather than
    // wrapping into billions or dropping the record.
    uint32_t default_quality=0;
    uint8_t rarity_min=0,rarity_max=0;
    // The rarity bands of the item's quality curve. Absent for records that
    // name no curve — every one of those is a cosmetic without stats, so
    // there is nothing to interpolate and its rarity is its floor.
    std::optional<std::array<double,13>> quality_thresholds;
    uint32_t level=1; // FItemRecordBase.Level: the character level the item requires
    std::map<uint64_t,std::array<float,14>> stats;
    std::vector<ItemEquippedEffect> equipped_effects;
    std::vector<uint8_t> equip_slots; // from the client's ItemRecord.EquipSlots, when recorded
    std::optional<ResourceBagDefinition> resource_bag; // present for resource bag items
    ItemFootprint footprint{}; // FItemRecordBase.InventoryDimension, 1x1 when not recorded
    uint32_t max_stack_size=1; // FItemRecordBase.MaxStackSize, 1 when not recorded
    std::vector<std::string> item_type_tags; // FItemRecordBase.ItemTypeTags
    std::vector<std::string> recipe_filter_tags; // FItemRecordBase.RecipeFilterTags (design/crafting-station-recipes.json "item_filter_tags")
    std::string name;         // the record name (Gear_Armor_Light_Starter_Chest)
    std::string display_name; // FItemRecordBase.ItemName as the client shows it ("Adventurer's Garb"), when exported
    // FItemRecordBase.DisplayIcon +0x1A8 (client type layout): the package path of the
    // item's retail icon texture only, no asset name or sub path (design generator:153-164). Empty when the record names none.
    std::string display_icon;
    bool max_stack_size_affected_by_stats=false; // FItemRecordBase.bMaxStackSizeAffectedByStats
    // The client's FItemInstance::IsQuestItem (protocol-ref), as
    // design/quest-items.json lists it (design generator): the item
    // lives in the quest storage only -- unless it is carried on the back,
    // as the five FTUE quest crates are (EquipmentService::is_quest_item).
    // Set by DesignCatalogs::load; false without that file, which is the
    // backpack for everything as before.
    bool quest_item=false;
    // FItemRecordBase.Tradeable is false (client type layout), as
    // design/untradeable-items.json lists it (design generator): the trade settle refuses the item
    // (Reason::Untradeable, features/player_trade/net/trade_settlement.h). Set by DesignCatalogs::load; false without
    // that file, which refuses nothing for being untradeable.
    bool untradeable=false;
    // FItemRecordBase.Vendorable is false (client type layout), as
    // design/unvendorable-items.json lists it (design generator): no vendor buys the item
    // (GameServer::sell_to_vendor; retail's EVendorInteractionResult::UnsellableItem, structs.hpp:10684). Set by
    // DesignCatalogs::load; false without that file, which refuses no sale for it.
    bool unvendorable=false;
    // FItemRecordBase.InventoryFilterType, as design/item-inventory-filters.json lists it (design generator).
    // All without that file, and for a name the enum does not have.
    InventoryFilter inventory_filter=InventoryFilter::All;
    // FItemRecordBase.Description +0x50 (client type layout) as the item's tooltip shows it:
    // one line of plain text (design/item-inventory-filters.json "descriptions", design generator). Empty when the
    // record has none, the file is missing, or the text was a placeholder or an unresolved string-table key.
    std::string description;
    // The record's GameplayTags have "item.resource" (design/item-resource-tags.json "resources") and
    // "item.crate.small" ("small_crates"), set by ItemDefinitionCatalog::mark_resource_tags.
    bool gameplay_resource=false;
    bool small_crate=false;
    // Lives in resource bags only. The client's grant destination (docs/item-deconstruction.md:338-343):
    // a small crate goes elsewhere first (protocol-ref), then the bags take a record whose GameplayTags
    // have item.resource (protocol-ref), so Resource_PlayerCommodity_Stolen, untagged in ItemTypeTags, is
    // one (CROWBAR pkt1068 put it in a worn bag). The "item.resource" ItemTypeTags are a subset of those
    // on every record (design/item-resource-tags.json) and stand alone where that file is not loaded.
    // Case-blind: the Glints are tagged "item.resource.cert" in lower case.
    bool is_resource() const {
        if (small_crate) return false;
        if (gameplay_resource) return true;
        static constexpr std::string_view kPrefix = "item.resource";
        for (const auto& tag : item_type_tags) {
            if (tag.size() < kPrefix.size()) continue;
            bool match = true;
            for (size_t i = 0; i < kPrefix.size() && match; ++i)
                match = std::tolower(static_cast<unsigned char>(tag[i])) == kPrefix[i];
            if (match) return true;
        }
        return false;
    }
    // "Artisanship.Gathering.<Profession>": on a bag, the profession it is made
    // for; on a resource, the profession that gathers it. Every resource bag
    // accepts every resource (VerifyInventoryLocation protocol-ref cases 11..13 at
    // protocol-ref, UResourceStorageComponent +0x698 at protocol-ref); the bag's
    // grid matrix gates which footprints fit and its StorageMaxStackSizeModifiers
    // stat raises the stack limit only for matching gathering tags.
    std::optional<std::string> gathering_profession() const {
        for(const auto& tag:item_type_tags) if(tag.rfind("Artisanship.Gathering.",0)==0) return tag;
        return std::nullopt;
    }
    // For a resource without a gathering tag of its own: the gathering profession of the raw
    // resources its recipes make it from (ItemDefinitionCatalog::mark_recipe_professions), so Oak
    // Timber is Lumberjacking's. Ours, for the bag order only (bag_rank).
    std::optional<std::string> made_from_profession;
    // A resource bag takes every resource (retail's worn bags held other professions' gathers);
    // see item_definition_catalog.cpp for the cites.
    bool bag_accepts(const ItemDefinition& item) const;
    // Where this bag stands in the order a walk tries the bags that take `item` (ours, lower
    // first): 0 a profession bag of the item's own profession, 1 a bag without a profession (the
    // starter Sanctus bag, the Simple Rucksack), 2 any other. Only meaningful where bag_accepts.
    int bag_rank(const ItemDefinition& item) const;
};
// Immutable design rules. Owned item state and durability changes belong to
// inventory instances; querying a definition never changes or grants an item.
class ItemDefinitionCatalog {
public:
    static ItemDefinitionCatalog from_json(const nlohmann::json& document);
    // A design id: "0x" and hex digits, never zero. Throws std::invalid_argument otherwise.
    static uint64_t hex_id(const nlohmann::json& value);
    const std::map<uint64_t,ItemDefinition>& all() const { return items_; }
    const ItemDefinition& at(uint64_t id) const;
    // CL439850 protocol-ref: inclusive ranges, Common fallback for gaps,
    // Artifact at the final lower bound, then clamp to the item's rarity range.
    // Definitions whose display name matches `query`, case-insensitively: an
    // exact match alone when there is one, else every name containing the
    // query (word order as typed). For GM commands that name items as the
    // client shows them.
    std::vector<uint64_t> find_by_display_name(std::string_view query) const;
    // The definitions whose display name matches `query`, best first, for a
    // player who typed a fragment and needs to choose. The client sends chat
    // only when Enter is pressed, so there is no way to suggest while typing
    // (docs/chat-commands.md); what this makes possible instead is a short
    // ranked list to pick from.
    //
    // Rank by how the query sits in the name, because that is what a person
    // means by "closer": the whole name first, then a name that starts with
    // it, then a name whose *word* starts with it ("health pot" wanting
    // "Apprentice Health Potion"), then anything containing it. Shorter names
    // win inside a rank — a fragment is a larger part of them.
    std::vector<uint64_t> rank_by_display_name(std::string_view query,size_t limit=10) const;
    // The definition a dev command names. The client's GM commands pass the
    // record name ("Consumable_Potion_Health_T2"), the chat commands pass what
    // the client shows ("Apprentice Health Potion"), so both are accepted and
    // the record name is tried first — it is the unambiguous one.
    std::optional<uint64_t> find_by_any_name(std::string_view query) const;
    // How many definitions the query matches at all, which is what tells a
    // player whether the list they got is the whole answer.
    size_t count_by_display_name(std::string_view query) const;
    uint8_t rarity(uint64_t id,uint32_t quality) const;
    // Whether `id` is worn gear: a tag "Item.Gear" or under it (weapons, armour, accessories, tools). False for an item the catalog does not know. A creature's corpse and a
    // killed player's pile both show ULootComponent's CosmeticData.bHasEquipment when they hold one (mob_loot.inl, features/players/net/player_pile.cpp).
    bool is_gear(uint64_t id) const;
    // True when two qualities of a stackable `id` are one stack: rarity() agrees, so the item's own curve and its
    // rarity clamp decide, and an item with no curve is one tier. False for an unknown item or one that does not stack.
    bool stacks_at_qualities(uint64_t id,uint32_t left,uint32_t right) const;
    // The lower bound of rarity tier `tier` in the item's quality curve (rarity()'s bands: tiers 0-5 are
    // [bands[2i], bands[2i+1]], tier 6 starts at bands[12], so bands[2*tier] for all of them); nothing for an
    // unknown item, one without a curve, or a tier above 6.
    std::optional<uint32_t> quality_at_rarity(uint64_t id,uint8_t tier) const;
    std::optional<ItemStatRange> stat_range(uint64_t id,uint64_t stat_id,uint32_t quality) const;
    // The stat value of an item at `quality`: the rarity tier's range,
    // entered linearly by the quality's position inside the tier's threshold
    // span (the item's quality curve), so quality 1 of a Common [1, 5] span
    // gives the minimum and quality 5 the maximum; a whole-number range
    // gives a whole number, rounded to the nearest. Verified against the
    // client's tooltip on 2026-09-11 (docs/inventory-domain.md): a 59..61
    // Common range shows 60 at quality 3, a 63..65 Uncommon (6..15) range
    // shows 64 at quality 10 (63.89) and 63 at quality 8 (63.44). Items
    // whose ranges are flat (every starter item) give the same value at any
    // quality; fractional ranges stay exact. StatTypeDef.bDisplayAsPercentage
    // also keeps fractions between whole-number endpoints (mark_percentage_stats).
    std::optional<float> stat_value(uint64_t id,uint64_t stat_id,uint32_t quality) const;
    /// Floor stat value at Common rarity (tier 0, index 0 of `rarity_min_max`), bypassing `rarity_min`
    /// clamping so items whose minimum drop rarity is Uncommon or higher still yield their Common baseline.
    std::optional<float> common_stat_value(uint64_t id,uint64_t stat_id) const;
    // The percentage flags in design/stat-definitions.json (design generator).
    // Replaces the flag set and returns its size; invalid metadata leaves the old set intact.
    // Without metadata, stat_value keeps its existing endpoint-based rounding.
    size_t mark_percentage_stats(const nlohmann::json& document);
    // Replaces equipped-effect metadata from design/item-equipped-effects.json. Unknown items are skipped;
    // malformed metadata leaves every existing entry intact. Returns the known items with nonempty effects.
    size_t mark_equipped_effects(const nlohmann::json& document);
    // Whether this particular item lists the effect at its quality's displayed rarity. No metadata or unknown
    // item means no effect; the query does not apply it. The item's quality curve and rarity bounds decide.
    bool has_equipped_effect(uint64_t item_id,uint64_t effect_id,uint32_t quality) const;
    // The owner's rune override (config/items-tuning.json): new instances of these items are created at the floor of
    // their rarity tier (canonical_quality), so one tier is one quality. The merge comparison itself is the general
    // rarity-tier rule (CharacterInventory::same_stack), not special to these eight. Returns how many of `ids` this
    // catalog knows.
    size_t stack_by_rarity(const std::set<uint64_t>& ids) {
        size_t known=0;
        for(const auto id:ids) if(items_.contains(id)) { ++known;stack_by_rarity_.insert(id); }
        return known;
    }
    // Server-owned item stat overrides (config/items-tuning.json "item_stat_overrides"): adds or replaces the listed
    // stat curves on an existing retail item definition without hand-editing design/item-definitions.json. Returns
    // false when `item_id` is not in the catalog.
    bool set_item_stats(uint64_t item_id,const std::map<uint64_t,std::array<float,14>>& stats) {
        const auto it=items_.find(item_id);
        if(it==items_.end()) return false;
        for(const auto& [stat_id,ranges]:stats) it->second.stats[stat_id]=ranges;
        return true;
    }
    // The quality a new instance of `id` is created with: `quality` itself, except for an item that stacks by rarity,
    // where it is the floor of its tier (capped at the tier of the item's highest rarity, so a roll above the curve
    // joins the top tier's stack). Every path that decides a new instance's quality goes through here
    // (LootRoller::quality_of, ItemCreationRules).
    uint32_t canonical_quality(uint64_t id,uint32_t quality) const {
        if(!stack_by_rarity_.contains(id)) return quality;
        const auto it=items_.find(id);
        if(it==items_.end() || !it->second.quality_thresholds) return quality;
        const auto& item=it->second;
        const auto floor=tier_floor_quality(*item.quality_thresholds,quality);
        const auto top=quality_at_rarity(id,std::max(item.rarity_min,item.rarity_max));
        return top?std::min(floor,*top):floor;
    }
    // Adds the definitions of `other` that this catalog lacks (the full
    // export beside the starter file); a definition present in both keeps
    // this catalog's version, except that it takes the other's display icon
    // and equipped effects when it lacks them (the starter export records neither). A
    // definition it adds brings its quest_item and untradeable marks, and the
    // quest item count follows.
    void merge(ItemDefinitionCatalog other);
    // Marks the definitions design/quest-items.json lists as quest items
    // (ItemDefinition::quest_item): `{"items": [{"item_id": "0x..."}, ...]}`.
    // An id this catalog has no definition of is left out -- nothing can be
    // granted of it anyway. How many were marked.
    size_t mark_quest_items(const nlohmann::json& document);
    // Marks the definitions design/untradeable-items.json lists as not
    // tradeable (ItemDefinition::untradeable), in the shape of the quest items'
    // file: `{"items": [{"item_id": "0x..."}, ...]}`. An id this catalog has no
    // definition of is left out. How many were marked.
    size_t mark_untradeable_items(const nlohmann::json& document);
    // The same for design/unvendorable-items.json (ItemDefinition::unvendorable).
    size_t mark_unvendorable_items(const nlohmann::json& document);
    // Sets ItemDefinition::inventory_filter from design/item-inventory-filters.json:
    // `{"filters": {"0x...": "Weapon", ...}}`. An id this catalog has no definition of is skipped, an enum name
    // not known leaves All. How many definitions were set.
    size_t mark_inventory_filters(const nlohmann::json& document) {
        size_t set=0;
        for(const auto& [key,value]:document.at("filters").items()) {
            const auto it=items_.find(hex_id(nlohmann::json(key)));
            if(it==items_.end() || !value.is_string()) continue;
            const auto name=value.get<std::string>();
            const auto found=std::find(kInventoryFilterNames.begin(),kInventoryFilterNames.end(),name);
            if(found==kInventoryFilterNames.end()) continue;
            it->second.inventory_filter=static_cast<InventoryFilter>(found-kInventoryFilterNames.begin());
            ++set;
        }
        return set;
    }
    // Sets ItemDefinition::gameplay_resource and small_crate from design/item-resource-tags.json:
    // `{"resources": ["0x...", ...], "small_crates": ["0x...", ...]}`. An id this catalog has no definition
    // of is skipped. How many definitions were marked a resource.
    size_t mark_resource_tags(const nlohmann::json& document) {
        size_t set=0;
        for(const auto& id:document.at("small_crates"))
            if(const auto it=items_.find(hex_id(id)); it!=items_.end()) it->second.small_crate=true;
        for(const auto& id:document.at("resources"))
            if(const auto it=items_.find(hex_id(id)); it!=items_.end()) { it->second.gameplay_resource=true; ++set; }
        return set;
    }
    // Sets ItemDefinition::description from the same document's `{"descriptions": {"0x...": "text", ...}}`. An id this catalog has no
    // definition of is skipped. How many definitions were set.
    size_t mark_descriptions(const nlohmann::json& document) {
        size_t set=0;
        const auto found=document.find("descriptions");
        if(found==document.end()) return 0;
        for(const auto& [key,value]:found->items()) {
            const auto it=items_.find(hex_id(nlohmann::json(key)));
            if(it==items_.end() || !value.is_string()) continue;
            it->second.description=value.get<std::string>();
            ++set;
        }
        return set;
    }
    // How many definitions are quest items. None means the catalog was read
    // without design/quest-items.json: it cannot tell a quest item from any
    // other, and nothing may be sorted out of the quest storage on that word
    // (EquipmentService::prepare_durable_equipment).
    size_t quest_item_count() const { return quest_items_; }
    // Marks the RecipeFilterTags design/crafting-station-recipes.json lists on
    // items (`{"item_filter_tags": {"0x...": ["Tag", ...]}}`): what a tag cost
    // counts besides ItemTypeTags.
    size_t mark_filter_tags(const nlohmann::json& document) {
        const auto field=document.find("item_filter_tags");
        if(field==document.end() || !field->is_object()) return 0;
        size_t marked=0;
        for(const auto& [key,tags]:field->items()) {
            if(!tags.is_array()) continue;
            const auto it=items_.find(hex_id(nlohmann::json(key)));
            if(it==items_.end()) continue;
            for(const auto& tag:tags)
                if(tag.is_string() && !tag.get<std::string>().empty())
                    it->second.recipe_filter_tags.push_back(tag.get<std::string>());
            if(!it->second.recipe_filter_tags.empty()) ++marked;
        }
        return marked;
    }
    // Sets made_from_profession from design/crafting-recipes.json (`{"records": [{"outputs": [{"item"}],
    // "costs": [{"item"}]}]}`): a recipe whose item costs carry exactly one gathering profession gives
    // it to every resource output that has none of its own. An output two recipes give different
    // professions gets none. How many were marked.
    size_t mark_recipe_professions(const nlohmann::json& document);
private:
    static std::string lower(std::string text) {
        for(auto& c:text) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }
    static uint32_t integer(const nlohmann::json& value,uint32_t maximum);
    static double number(const nlohmann::json& value);
    // What the two lists of items share: sets `flag` on every definition `document` ({"items": [{"item_id": "0x..."}, ...]})
    // lists, skips an id this catalog has no definition of, and counts the ones that were not set before.
    size_t mark_listed(const nlohmann::json& document,bool ItemDefinition::*flag);
    std::map<uint64_t,ItemDefinition> items_;
    std::set<uint64_t> stack_by_rarity_;
    std::set<uint64_t> percentage_stats_;
    size_t quest_items_=0;  // definitions with quest_item set (mark_quest_items, merge)
};
}
