#include "world/vendor_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

bool all_pass(const std::vector<VendorPredicate>& predicates, const VendorPlace& place) {
    return std::all_of(predicates.begin(), predicates.end(),
                       [&](const VendorPredicate& p) { return p.passes(place); });
}

/// ENodeType's four typed kinds (client type layout: Scientific 1, Divine 2, Martial 3, Economic 4); Default (0)
/// is no settlement's type.
bool typed_node_type(std::string_view name) {
    return name == "Scientific" || name == "Divine" || name == "Martial" || name == "Economic";
}

}  // namespace

std::string_view vendor_action_name(VendorAction action) {
    switch (action) {
    case VendorAction::OpenVendor: return "Open Vendor";
    case VendorAction::Dialogue: return "Dialogue";
    case VendorAction::SellCrate: return "Sell Crate";
    case VendorAction::Unknown: break;
    }
    return "an input it does not have";
}

void apply_buyer(VendorPlace& place, int64_t mayor_node, int64_t citizen_node, uint8_t reputation_rank) {
    place.mayor_of = static_cast<uint64_t>(mayor_node);
    place.citizen_of = static_cast<uint64_t>(citizen_node != 0 ? citizen_node : mayor_node);
    place.reputation_rank = reputation_rank;
}

const VendorInput* VendorIcd::input(uint16_t zone) const {
    for (const auto& input : inputs)
        if (input.zone == zone) return &input;
    return nullptr;
}

bool VendorPredicate::passes(const VendorPlace& place) const {
    if (never) return false;
    if (player_mayor) return place.mayor_of != 0 && place.mayor_of == place.node;
    if (own_city_node) return place.citizen_of != 0 && place.citizen_of == place.node;
    if (!node_type.empty()) return place.node_type == node_type;
    if (reputation_ranks) return (reputation_ranks >> place.reputation_rank) & 1;
    if (node_level) return place.node_level >= node_level->first && place.node_level <= node_level->second;
    if (not_citizen_of) return place.citizen_of != not_citizen_of;
    if (city_node) return place.node == city_node;
    if (!city_nodes.empty()) return std::find(city_nodes.begin(), city_nodes.end(), place.node) != city_nodes.end();
    if (expansion) return place.expansions.contains(expansion);
    return std::find(biomes.begin(), biomes.end(), place.biome) != biomes.end();
}

bool VendorListing::available_at(const VendorPlace& place) const { return all_pass(predicates, place); }

const VendorPredicate* VendorListing::failing_at(const VendorPlace& place) const {
    for (const auto& predicate : predicates)
        if (!predicate.passes(place)) return &predicate;
    return nullptr;
}

bool VendorInventory::available_at(const VendorPlace& place) const { return all_pass(predicates, place); }

size_t VendorDef::listing_count() const {
    size_t n = 0;
    for (const auto& inventory : inventories) n += inventory.listings.size();
    return n;
}

int64_t VendorPricing::round_half_even(double value) {
    const double floor = std::floor(value);
    const double fraction = value - floor;
    double out = floor;
    if (fraction > 0.5 || (fraction == 0.5 && std::fmod(floor, 2.0) != 0.0)) out = floor + 1;
    return static_cast<int64_t>(out);
}

VendorPricing::Unit VendorPricing::buy_unit(int64_t base, double modifier, double tax_percent) {
    if (base <= 0) return {};
    const double price = std::ceil(static_cast<double>(base) * modifier);
    const double tax = std::ceil(price * tax_percent);
    return {static_cast<uint64_t>(price), static_cast<uint64_t>(tax > 0 ? tax : 0.0)};
}

uint64_t VendorPricing::sell_unit(int64_t base, double modifier) {
    if (base <= 0) return 0;
    return static_cast<uint64_t>(std::ceil(static_cast<double>(base) * modifier));
}

uint64_t VendorCatalog::record_id(const nlohmann::json& value) {
    const auto text = value.get<std::string>();
    size_t used = 0;
    const uint64_t id = std::stoull(text, &used, 0);
    if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
    return id;
}

VendorCatalog VendorCatalog::from_json(const nlohmann::json& document) {
    VendorCatalog catalog;
    const auto& rules = document.at("rules");
    catalog.money_tier_ = record_id(rules.at("money_tier"));
    catalog.copper_ = record_id(rules.at("copper"));
    const auto& buy = rules.at("buy_modifier");
    catalog.buy_modifier_ = buy.at("multiplier").get<double>();
    for (const auto& tier : buy.at("tiers")) catalog.buy_modifier_tiers_.insert(record_id(tier));
    catalog.sell_modifier_ = rules.at("sell_modifier").at("multiplier").get<double>();
    if (!(catalog.buy_modifier_ > 0) || !(catalog.sell_modifier_ > 0))
        throw std::runtime_error("a price modifier is positive");
    for (const auto& rarity : rules.at("rarities")) {
        const int quality = rarity.at("quality").get<int>();
        if (quality < 1) throw std::runtime_error("a rarity's quality floor is at least 1");
        catalog.rarity_quality_[record_id(rarity.at("record"))] = static_cast<uint32_t>(quality);
    }
    // The currency a tier is charged in, beyond Money's copper: the
    // harbours' Node_Currency_Tier -> Node_Currency_Def (docs/harbours.md
    // 6.1), and what a refusal calls it. Bound first: items() of the
    // temporary value() returns would read a destroyed object.
    const auto currencies = rules.value("currencies", nlohmann::json::object());
    for (const auto& [tier, currency] : currencies.items())
        catalog.tier_currency_[record_id(nlohmann::json(tier))] = record_id(currency);
    const auto currency_names = rules.value("currency_names", nlohmann::json::object());
    for (const auto& [tier, name] : currency_names.items())
        catalog.tier_currency_name_[record_id(nlohmann::json(tier))] = name.get<std::string>();
    std::set<std::string> keys;
    std::set<uint64_t> nodes;
    const auto read_place = [&](const nlohmann::json& row) {
        VendorPlace place;
        place.key = row.at("key").get<std::string>();
        if (place.key.empty() || !keys.insert(place.key).second) throw std::runtime_error("place keys are unique");
        place.display_name = row.at("display_name").get<std::string>();
        place.node = record_id(row.at("node"));
        if (!nodes.insert(place.node).second) throw std::runtime_error("a node is one place: " + place.key);
        place.node_name = row.value("node_name", std::string{});
        place.biome = row.at("biome").get<std::string>();
        place.node_type = row.value("node_type", std::string{});
        if (!place.node_type.empty() && place.node_type != "Default" && !typed_node_type(place.node_type))
            throw std::runtime_error(place.key + ": not a node type: " + place.node_type);
        return place;
    };
    for (const auto& row : document.at("places")) catalog.places_.push_back(read_place(row));
    // The nodes a plot vendor can stand in (every node with a biome in design/zois.json): `place_of_node`.
    for (const auto& row : document.value("node_places", nlohmann::json::array()))
        catalog.node_places_.push_back(read_place(row));
    for (const auto& row : document.at("icds")) {
        VendorIcd icd;
        icd.id = record_id(row.at("id"));
        icd.name = row.value("name", std::string{});
        icd.interact_radius_cm = row.at("interact_radius_cm").get<double>();
        icd.interact_tolerance_cm = row.at("interact_tolerance_cm").get<double>();
        if (!(icd.interact_radius_cm > 0) || !(icd.interact_tolerance_cm >= 0))
            throw std::runtime_error(icd.name + ": its reach is positive");
        std::set<uint16_t> zones;
        for (const auto& entry : row.at("inputs")) {
            VendorInput input;
            const int zone = entry.at("zone").get<int>();
            if (zone < 0 || zone > 3 || !zones.insert(static_cast<uint16_t>(zone)).second)
                throw std::runtime_error(icd.name + ": four inputs at most, each index once");
            input.zone = static_cast<uint16_t>(zone);
            input.pid = record_id(entry.at("pid"));
            input.name = entry.value("name", std::string{});
            if (entry.contains("vendor_def")) input.vendor_def = record_id(entry.at("vendor_def"));
            const auto does = entry.value("does", std::string{});
            input.action = does == "open_vendor" ? VendorAction::OpenVendor
                         : does == "dialogue" ? VendorAction::Dialogue
                         : does == "sell_crate" ? VendorAction::SellCrate
                         : VendorAction::Unknown;
            input.sale = entry.value("sale", std::string{});
            input.icon_channel_animation = entry.value("icon_slot", std::string{}) == "channel_animation";
            if (const auto fail = entry.find("fail_message"); fail != entry.end() && fail->is_object()) {
                input.fail_source = fail->value("source", std::string{});
                input.fail_namespace = fail->value("namespace", std::string{});
                input.fail_key = fail->value("key", std::string{});
            }
            if (const auto icon = entry.value("icon", std::string{}); !icon.empty()) {
                const auto dot = icon.rfind('.');
                if (dot == std::string::npos || !dot || dot + 1 == icon.size())
                    throw std::runtime_error("an input's icon is /Game/<package>.<asset>: " + icon);
                input.icon_package = icon.substr(0, dot);
                input.icon_asset = icon.substr(dot + 1);
            }
            icd.inputs.push_back(std::move(input));
        }
        if (icd.inputs.empty()) throw std::runtime_error(icd.name + ": an ICD with no input");
        if (!catalog.icds_.emplace(icd.id, std::move(icd)).second) throw std::runtime_error("an ICD is listed once");
    }
    for (const auto& row : document.at("vendor_defs")) {
        VendorDef vd;
        vd.id = record_id(row.at("id"));
        vd.name = row.at("name").get<std::string>();
        vd.display_name = row.value("display_name", vd.name);
        vd.tax_tag = row.value("tax_tag", std::string{});
        vd.trade = row.contains("served_by");
        if (row.contains("buy_modifier")) {
            vd.buy_modifier = row.at("buy_modifier").at("multiplier").get<double>();
            if (!(*vd.buy_modifier > 0)) throw std::runtime_error(vd.name + ": a price modifier is positive");
        }
        vd.taxed = row.value("taxed", true);
        if (row.contains("sell_whitelist")) {
            vd.filtered = true;
            for (const auto& item : row.at("sell_whitelist")) vd.sell_whitelist.insert(record_id(item));
        }
        for (const auto& entry : row.at("inventories")) {
            VendorInventory inventory;
            inventory.index = entry.at("index").get<int32_t>();
            if (inventory.index != static_cast<int32_t>(vd.inventories.size()))
                throw std::runtime_error(vd.name + ": its inventories are listed in their own order");
            inventory.id = record_id(entry.at("id"));
            inventory.name = entry.value("name", std::string{});
            inventory.predicates = predicates(entry.at("predicates"));
            inventory.hidden_if_unavailable = entry.value("hidden_if_unavailable", false);
            for (const auto& line : entry.at("listings")) {
                VendorListing listing;
                listing.index = line.at("index").get<int32_t>();
                if (listing.index != static_cast<int32_t>(inventory.listings.size()))
                    throw std::runtime_error(inventory.name + ": its listings are listed in their own order");
                listing.item = record_id(line.at("item"));
                listing.item_name = line.value("item_name", std::string{});
                if (line.contains("variation")) listing.variation = record_id(line.at("variation"));
                listing.variation_name = line.value("variation_name", std::string{});
                if (line.contains("offer")) listing.offer = record_id(line.at("offer"));
                listing.offer_name = line.value("offer_name", std::string{});
                if (line.contains("currency_tier")) listing.currency_tier = record_id(line.at("currency_tier"));
                listing.value = line.at("value").get<double>();
                listing.base = line.at("base").get<int64_t>();
                if (listing.base != VendorPricing::round_half_even(listing.value))
                    throw std::runtime_error(listing.item_name + ": its B is not its value rounded half to even");
                // Only a listing in a tier of its own (the mayor's mounts: Node_Currency_Tier at 0) may cost nothing.
                if (listing.base < 0 || (listing.base == 0 && (!listing.currency_tier ||
                                                               listing.currency_tier == catalog.money_tier_)))
                    throw std::runtime_error(listing.item_name + ": a listing is priced");
                const int quality = line.value("grant_quality", 1);
                if (quality < 1) throw std::runtime_error(listing.item_name + ": a quality is at least 1");
                listing.grant_quality = static_cast<uint32_t>(quality);
                if (listing.variation && catalog.rarity_quality_.contains(*listing.variation) &&
                    catalog.rarity_quality_.at(*listing.variation) != listing.grant_quality)
                    throw std::runtime_error(listing.item_name + ": granted at its variation's quality floor");
                listing.predicates = predicates(line.at("predicates"));
                listing.hidden_if_unavailable = line.value("hidden_if_unavailable", false);
                for (const auto& cost : line.value("item_costs", nlohmann::json::array())) {
                    VendorListing::ItemCost taken;
                    taken.item = record_id(cost.at("item"));
                    const auto quantity = cost.at("quantity").get<int64_t>();
                    if (quantity < 1) throw std::runtime_error(listing.item_name + ": an item cost takes at least one");
                    if (quantity > VendorListing::ItemCost::kMaxQuantity)
                        throw std::runtime_error(listing.item_name + ": an item cost takes at most " +
                                                 std::to_string(VendorListing::ItemCost::kMaxQuantity));
                    taken.quantity = static_cast<uint32_t>(quantity);
                    listing.item_costs.push_back(taken);
                }
                inventory.listings.push_back(std::move(listing));
            }
            vd.inventories.push_back(std::move(inventory));
        }
        if (catalog.vendor_def_index_.contains(vd.id)) throw std::runtime_error("a VendorDef is listed once");
        catalog.vendor_def_index_[vd.id] = catalog.vendor_defs_.size();
        catalog.vendor_defs_.push_back(std::move(vd));
    }
    for (const auto& [id, icd] : catalog.icds_)
        for (const auto& input : icd.inputs) {
            if (!input.vendor_def) continue;
            const auto* vd = catalog.vendor_def(input.vendor_def);
            if (input.action != VendorAction::OpenVendor || !vd || vd->trade)
                throw std::runtime_error(icd.name + ": an input opens a VendorDef the file does not stock");
        }
    std::set<std::string> ids;
    for (const auto& row : document.at("vendors")) {
        VendorNpc npc;
        npc.population_id = row.at("population_id").get<std::string>();
        if (npc.population_id.rfind("population:", 0) != 0 || !ids.insert(npc.population_id).second)
            throw std::runtime_error("a vendor stands as one population row of its own: " + npc.population_id);
        npc.place = row.at("place").get<std::string>();
        if (!catalog.place(npc.place)) throw std::runtime_error(npc.population_id + ": no place " + npc.place);
        npc.kind = row.value("kind", std::string{});
        npc.name = row.at("name").get<std::string>();
        npc.icd = record_id(row.at("icd"));
        if (!catalog.icd(npc.icd)) throw std::runtime_error(npc.population_id + ": an ICD the file does not list");
        npc.vendor_def = record_id(row.at("vendor_def"));
        const auto* vd = catalog.vendor_def(npc.vendor_def);
        if (!vd || vd->trade) throw std::runtime_error(npc.population_id + ": a VendorDef the file does not stock");
        if (row.contains("dialogue_root")) npc.dialogue_root = record_id(row.at("dialogue_root"));
        for (const auto& input : catalog.icd(npc.icd)->inputs)
            if (input.action == VendorAction::Dialogue && !npc.dialogue_root)
                throw std::runtime_error(npc.population_id + ": its dialogue input opens no dialogue");
        npc.spawn = record_id(row.at("spawn"));
        npc.spawn_name = row.value("spawn_name", std::string{});
        npc.asset = record_id(row.at("asset"));
        npc.exact_location = row.value("exact_location", false);
        const auto& at = row.at("position_cm");
        for (size_t i = 0; i < 3; ++i) {
            npc.position_cm[i] = at.at(i).get<double>();
            if (!std::isfinite(npc.position_cm[i]) || std::abs(npc.position_cm[i]) > 10000000.0)
                throw std::runtime_error(npc.population_id + ": a vendor stands inside the world");
        }
        npc.yaw_deg = row.value("yaw_deg", 0.0);
        catalog.vendor_index_[npc.population_id] = catalog.vendors_.size();
        catalog.vendors_.push_back(std::move(npc));
    }
    if (document.contains("sell_values")) {
        for (const auto& [key, values] : document.at("sell_values").items()) {
            if (!values.is_array() || values.size() != 6)
                throw std::runtime_error("a sell value at each of the six rarities: " + key);
            std::array<int64_t, 6> row{};
            for (size_t i = 0; i < 6; ++i) {
                row[i] = values[i].get<int64_t>();
                if (row[i] < 0) throw std::runtime_error("a sell value is not negative: " + key);
            }
            catalog.sell_values_[record_id(nlohmann::json(key))] = row;
        }
    }
    for (const auto& item : document.value("sell_full_price", nlohmann::json::array()))
        catalog.sell_full_price_.insert(record_id(item));
    return catalog;
}

VendorCatalog VendorCatalog::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return {};
    return from_json(nlohmann::json::parse(input));
}

std::vector<VendorPredicate> VendorCatalog::predicates(const nlohmann::json& rows) {
    std::vector<VendorPredicate> out;
    for (const auto& row : rows) {
        VendorPredicate predicate;
        if (row.contains("never")) predicate.never = row.at("never").get<bool>();
        else if (row.contains("player_mayor")) predicate.player_mayor = row.at("player_mayor").get<bool>();
        else if (row.contains("own_city_node")) predicate.own_city_node = row.at("own_city_node").get<bool>();
        else if (row.contains("node_type")) {
            predicate.node_type = row.at("node_type").get<std::string>();
            if (!typed_node_type(predicate.node_type))
                throw std::runtime_error("a node type is Scientific, Divine, Martial or Economic: " + predicate.node_type);
        } else if (row.contains("reputation_ranks")) {
            // ENodeReputationRank is 0..4 (client type layout).
            for (const auto rank : row.at("reputation_ranks").get<std::vector<int>>()) {
                if (rank < 0 || rank > 4) throw std::runtime_error("a reputation rank is within 0..4");
                predicate.reputation_ranks |= static_cast<uint8_t>(1u << rank);
            }
        } else if (row.contains("node_level_min")) {
            // ENodeLevel is 0..6 (client type layout).
            const auto low = row.at("node_level_min").get<int>(), high = row.at("node_level_max").get<int>();
            if (low < 0 || high > 6 || low > high) throw std::runtime_error("a node level range is within 0..6");
            predicate.node_level = std::pair<uint8_t, uint8_t>{static_cast<uint8_t>(low), static_cast<uint8_t>(high)};
        } else if (row.contains("city_node")) predicate.city_node = record_id(row.at("city_node"));
        else if (row.contains("city_nodes")) {
            for (const auto& node : row.at("city_nodes")) predicate.city_nodes.push_back(record_id(node));
            if (predicate.city_nodes.empty()) throw std::runtime_error("a city_nodes predicate names a node");
        } else if (row.contains("not_citizen_of")) predicate.not_citizen_of = record_id(row.at("not_citizen_of"));
        else if (row.contains("expansion")) predicate.expansion = record_id(row.at("expansion"));
        else if (row.contains("biomes")) predicate.biomes = row.at("biomes").get<std::vector<std::string>>();
        else predicate.biomes = {row.at("biome").get<std::string>()};
        if (!predicate.never && !predicate.player_mayor && !predicate.own_city_node && predicate.node_type.empty() &&
            !predicate.reputation_ranks && !predicate.node_level && !predicate.city_node && !predicate.expansion &&
            predicate.city_nodes.empty() && !predicate.not_citizen_of && predicate.biomes.empty())
            throw std::runtime_error("a predicate asks for a biome, a city node, an expansion, a node level, a reputation rank, "
                                     "a node type, the buyer's citizenship or the mayor");
        predicate.hidden_if_unavailable = row.value("hidden_if_unavailable", false);
        out.push_back(std::move(predicate));
    }
    if (out.size() > 255) throw std::runtime_error("a predicate's index is a byte");
    return out;
}

const VendorPlace* VendorCatalog::place(std::string_view key) const {
    for (const auto& place : places_)
        if (place.key == key) return &place;
    return nullptr;
}

const VendorPlace* VendorCatalog::place_of_node(uint64_t node) const {
    for (const auto& place : places_)
        if (place.node == node) return &place;
    for (const auto& place : node_places_)
        if (place.node == node) return &place;
    return nullptr;
}

const VendorIcd* VendorCatalog::icd(uint64_t id) const {
    const auto it = icds_.find(id);
    return it == icds_.end() ? nullptr : &it->second;
}

const VendorDef* VendorCatalog::vendor_def(uint64_t id) const {
    const auto it = vendor_def_index_.find(id);
    return it == vendor_def_index_.end() ? nullptr : &vendor_defs_[it->second];
}

const VendorNpc* VendorCatalog::vendor_for(std::string_view population_id) const {
    const auto it = vendor_index_.find(std::string(population_id));
    return it == vendor_index_.end() ? nullptr : &vendors_[it->second];
}

uint64_t VendorCatalog::associated_node(std::string_view population_id) const {
    const auto* npc = vendor_for(population_id);
    const auto* at = npc ? place(npc->place) : nullptr;
    return at ? at->node : 0;
}

uint64_t VendorCatalog::currency_of(uint64_t tier) const {
    if (!tier || tier == money_tier_) return copper_;
    const auto it = tier_currency_.find(tier);
    return it == tier_currency_.end() ? 0 : it->second;
}

std::string VendorCatalog::currency_name(uint64_t tier) const {
    if (!tier || tier == money_tier_) return "copper";
    const auto it = tier_currency_name_.find(tier);
    return it == tier_currency_name_.end() ? std::string("currency") : it->second;
}

void VendorCatalog::merge(VendorCatalog&& other) {
    const bool fresh = vendors_.empty() && places_.empty();
    if (!fresh && (other.money_tier_ != money_tier_ || other.copper_ != copper_ ||
                   other.buy_modifier_ != buy_modifier_ || other.sell_modifier_ != sell_modifier_))
        throw std::runtime_error("a merged vendor catalog's rules are not this catalog's");
    if (fresh) {
        money_tier_ = other.money_tier_;
        copper_ = other.copper_;
        buy_modifier_ = other.buy_modifier_;
        sell_modifier_ = other.sell_modifier_;
    }
    for (const auto& p : other.places_)
        if (place(p.key)) throw std::runtime_error("place " + p.key + " listed twice");
    for (const auto& vd : other.vendor_defs_)
        if (vendor_def_index_.contains(vd.id)) throw std::runtime_error("VendorDef " + vd.name + " listed twice");
    for (const auto& npc : other.vendors_)
        if (vendor_index_.contains(npc.population_id)) throw std::runtime_error(npc.population_id + " listed twice");
    for (auto& p : other.places_) places_.push_back(std::move(p));
    for (auto& [id, icd] : other.icds_) icds_.emplace(id, std::move(icd));
    for (auto& vd : other.vendor_defs_) {
        vendor_def_index_[vd.id] = vendor_defs_.size();
        vendor_defs_.push_back(std::move(vd));
    }
    for (auto& npc : other.vendors_) {
        vendor_index_[npc.population_id] = vendors_.size();
        vendors_.push_back(std::move(npc));
    }
    for (const auto& [item, values] : other.sell_values_) sell_values_.emplace(item, values);
    sell_full_price_.insert(other.sell_full_price_.begin(), other.sell_full_price_.end());
    for (const auto& [record, quality] : other.rarity_quality_) rarity_quality_.emplace(record, quality);
    buy_modifier_tiers_.insert(other.buy_modifier_tiers_.begin(), other.buy_modifier_tiers_.end());
    for (const auto& [tier, currency] : other.tier_currency_) tier_currency_.emplace(tier, currency);
    for (const auto& [tier, name] : other.tier_currency_name_) tier_currency_name_.emplace(tier, name);
}

std::optional<uint32_t> VendorCatalog::rarity_quality(uint64_t record) const {
    const auto it = rarity_quality_.find(record);
    if (it == rarity_quality_.end()) return std::nullopt;
    return it->second;
}

std::vector<VendorUnavailableList> VendorCatalog::unavailable(const VendorDef& vd, const VendorPlace& place) {
    std::vector<VendorUnavailableList> out;
    for (const auto& inventory : vd.inventories) {
        std::vector<uint8_t> failing;
        for (size_t n = 0; n < inventory.predicates.size(); ++n)
            if (!inventory.predicates[n].passes(place)) failing.push_back(static_cast<uint8_t>(n));
        std::vector<VendorUnavailable> entries;
        for (const auto& listing : inventory.listings) {
            std::vector<uint8_t> fails;
            bool hidden = listing.hidden_if_unavailable;
            for (size_t n = 0; n < listing.predicates.size(); ++n)
                if (!listing.predicates[n].passes(place)) {
                    fails.push_back(static_cast<uint8_t>(n));
                    hidden = hidden || listing.predicates[n].hidden_if_unavailable;
                }
            if (fails.empty()) continue;
            entries.push_back({listing.index, hidden ? std::vector<uint8_t>{} : fails, hidden});
        }
        if (failing.empty() && entries.empty()) continue;
        bool hidden = !failing.empty() && inventory.hidden_if_unavailable;
        for (const auto n : failing) hidden = hidden || inventory.predicates[n].hidden_if_unavailable;
        VendorUnavailableList list;
        list.inventory = {inventory.index, hidden || failing.empty() ? std::vector<uint8_t>{} : failing,
                          !failing.empty() && hidden};
        if (failing.empty()) list.listings = std::move(entries);
        out.push_back(std::move(list));
    }
    return out;
}

VendorCatalog::Found VendorCatalog::find_listing(const VendorDef& vd, uint64_t item,
                                                  const std::vector<uint64_t>& variations,
                                                  const std::vector<uint64_t>& offers) {
    if (variations.size() > 1 || offers.size() > 1) return {};
    const std::optional<uint64_t> variation =
        variations.empty() ? std::nullopt : std::optional<uint64_t>(variations.front());
    const uint64_t offer = offers.empty() ? 0 : offers.front();
    for (const auto& inventory : vd.inventories)
        for (const auto& listing : inventory.listings)
            if (listing.item == item && listing.variation == variation && listing.offer == offer)
                return {&inventory, &listing};
    return {};
}

std::optional<int64_t> VendorCatalog::sell_base(uint64_t item, uint8_t rarity) const {
    const auto it = sell_values_.find(item);
    if (it == sell_values_.end() || rarity > 5 || it->second[rarity] <= 0) return std::nullopt;
    return it->second[rarity];
}

uint64_t VendorCatalog::sell_unit(uint64_t item, uint8_t rarity, bool force_full_price) const {
    const auto base = sell_base(item, rarity);
    if (!base) return 0;
    return VendorPricing::sell_unit(*base, (force_full_price || sold_at_full_price(item)) ? 1.0 : sell_modifier_);
}

}  // namespace aoc::world
