// The bodies of item_instance_json.h; moved verbatim from world/boats/stabled_vehicles.h, where a ship's parts were the first to be kept this way.
#include "items/item_instance_json.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace aoc::items {

namespace {

std::string hex_text(uint64_t value) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out = "0x";
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        const auto digit = static_cast<unsigned>((value >> shift) & 0xF);
        if (digit || started || shift == 0) {
            out.push_back(kDigits[digit]);
            started = true;
        }
    }
    return out;
}

uint64_t hex_value(const nlohmann::json& value) {
    if (value.is_number_unsigned()) return value.get<uint64_t>();
    if (!value.is_string()) throw std::runtime_error("a stored id is a \"0x...\" string");
    return std::stoull(value.get<std::string>(), nullptr, 16);
}

// A crate's PersistedItemInstanceCustomData (a sport-fishing crate's FishLength 6 and FishWeight 7), which
// items::ItemInstance::custom_data carries: kept as [[type, text], ...]. Used directly, so that a renamed field is a
// compile error here and not a crate that silently loses its measures on the stable.
void put_custom_data(const ItemInstance& item, nlohmann::json& out) {
    if (item.custom_data.empty()) return;
    auto list = nlohmann::json::array();
    for (const auto& [type, text] : item.custom_data) list.push_back(nlohmann::json::array({static_cast<int>(type), text}));
    out["custom_data"] = std::move(list);
}

void take_custom_data(ItemInstance& item, const nlohmann::json& in) {
    const auto it = in.find("custom_data");
    if (it == in.end() || !it->is_array()) return;
    for (const auto& pair : *it)
        item.custom_data.push_back({static_cast<uint8_t>(pair.at(0).get<int>()), pair.at(1).get<std::string>()});
}

}  // namespace

nlohmann::json item_json(const ItemInstance& item) {
    nlohmann::json out{{"instance_id", item.id},
                       {"item_id", hex_text(item.variant.item_id)},
                       {"variation_id", hex_text(item.variant.variation_id)},
                       {"quantity", item.quantity},
                       {"enchantment", item.enchantment}};
    if (item.creation) {
        out["quality"] = item.creation->quality;
        out["durability"] = item.creation->durability;
        out["creation_time"] = std::to_string(item.creation->creation_time);
    }
    if (item.crate) {
        if (!item.crate->crate_guid.empty()) out["crate_guid"] = item.crate->crate_guid;
        if (item.crate->node_purchased_from) out["node_purchased_from"] = hex_text(item.crate->node_purchased_from);
    }
    put_custom_data(item, out);
    return out;
}

ItemInstance item_from_json(const nlohmann::json& in) {
    ItemInstance item;
    item.id = in.at("instance_id").get<std::string>();
    item.variant.item_id = hex_value(in.at("item_id"));
    if (in.contains("variation_id")) item.variant.variation_id = hex_value(in.at("variation_id"));
    item.quantity = in.value("quantity", 1u);
    const auto level = in.value("enchantment", int64_t{0});
    if (level < 0 || level > INT32_MAX) throw std::runtime_error("a stored item has an invalid enchantment");
    item.enchantment = static_cast<uint32_t>(level);
    if (in.contains("quality")) {
        ItemCreationState creation;
        creation.quality = in.at("quality").get<uint32_t>();
        creation.durability = in.value("durability", 0.0f);
        const auto& time = in.at("creation_time");
        creation.creation_time = time.is_string() ? std::stoull(time.get<std::string>()) : time.get<uint64_t>();
        item.creation = creation;
    }
    const auto crate = in.find("crate_guid");
    const auto node = in.find("node_purchased_from");
    if (crate != in.end() || node != in.end())
        item.crate = CrateOrigin{crate != in.end() ? crate->get<std::string>() : std::string{},
                                 node != in.end() ? hex_value(*node) : 0};
    take_custom_data(item, in);
    if (item.id.empty() || !item.variant.item_id || !item.quantity) throw std::runtime_error("a stored item is incomplete");
    return item;
}

}  // namespace aoc::items
