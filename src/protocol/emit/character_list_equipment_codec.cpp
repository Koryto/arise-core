#include "protocol/emit/character_list_equipment_codec.h"

#include "protocol/emit/callout_codec.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/protobuf_wire.h"

#include <chrono>
#include <cstdio>
#include <regex>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {
namespace {

using Wire = ProtobufWire;
using Field = ProtobufWire::Field;

constexpr char kCustomizationKey[] = "CustomizationDataKey";
constexpr int32_t kItemDataVersion = 1;                      // retail sends item_data_version 1 on every slot
constexpr char kNoCrate[] = "00000000000000000000000000000000";

// The 32-digit instance ids are upper-case in the client's FGuid text; an id that is not one goes as it is.
std::string guid_text(const std::string& id) {
    if (const auto words = CharacterGuidCodec::parse(id)) return GuidHex::format_upper(*words);
    return id;
}

std::string json_with_visibility(std::string json, items::AppearanceVisibility visibility) {
    const auto first = json.find_first_not_of(" \t\r\n");
    const auto last = json.find_last_not_of(" \t\r\n");
    if (first == std::string::npos || json[first] != '{' || json[last] != '}') return json;
    const auto set = [&](const char* key, bool value) {
        const std::regex existing(std::string("\"") + key + "\"\\s*:\\s*(true|false)");
        const std::string wanted = std::string("\"") + key + "\":" + (value ? "true" : "false");
        if (std::regex_search(json, existing)) {
            json = std::regex_replace(json, existing, wanted, std::regex_constants::format_first_only);
            return;
        }
        const auto close = json.find_last_not_of(" \t\r\n");
        const auto before = json.find_last_not_of(" \t\r\n", close - 1);
        json.insert(close, std::string(before != std::string::npos && json[before] != '{' ? "," : "") + wanted);
    };
    set("bIsHelmetVisible", visibility.helmet);
    set("bIsCapeVisible", visibility.cape);
    return json;
}

}  // namespace

std::string CharacterListEquipmentCodec::creation_time_text(uint64_t creation_ticks) {
    if (creation_ticks < CalloutCodec::kUnixEpochTicks) return {};
    const auto seconds = std::chrono::seconds{static_cast<int64_t>((creation_ticks - CalloutCodec::kUnixEpochTicks) / 10000000ULL)};
    const std::chrono::sys_seconds stamp{seconds};
    const auto day = std::chrono::floor<std::chrono::days>(stamp);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss<std::chrono::seconds> time{stamp - day};
    char text[32];
    std::snprintf(text, sizeof text, "%04d.%02u.%02u-%02d.%02d.%02d", static_cast<int>(date.year()),
                  static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                  static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()),
                  static_cast<int>(time.seconds().count()));
    return text;
}

std::string CharacterListEquipmentCodec::item_data(items::EquipSlot slot, const items::ItemInstance& item) {
    std::string out;
    Wire::put_uint(out, 1, static_cast<uint8_t>(slot));                 // slot_index
    Wire::put_uint(out, 2, item.variant.item_id);                       // item_record
    if (item.crate && item.crate->node_purchased_from)
        Wire::put_uint(out, 3, item.crate->node_purchased_from);        // node_id_purchased_from
    Wire::put_uint(out, 4, item.quantity);                              // quantity
    if (item.creation && item.creation->quality) Wire::put_uint(out, 5, item.creation->quality);
    if (item.enchantment) Wire::put_uint(out, 6, item.enchantment);     // enchantment_level
    if (item.creation && item.creation->durability != 0.0f) Wire::put_float(out, 9, item.creation->durability);
    Wire::put_bytes(out, 10, guid_text(item.id));                       // item_guid
    if (item.creation) {
        const auto created = creation_time_text(item.creation->creation_time);
        if (!created.empty()) Wire::put_bytes(out, 11, created);        // creation_time
    }
    Wire::put_bytes(out, 13, item.crate && !item.crate->crate_guid.empty() ? guid_text(item.crate->crate_guid)
                                                                            : std::string(kNoCrate));  // crate_guid
    Wire::put_uint(out, 18, kItemDataVersion);                          // item_data_version
    return out;
}

std::string CharacterListEquipmentCodec::item_list(const items::InventorySnapshot& inventory) {
    std::string out;
    const items::ItemInstance* head_costume = nullptr;
    uint64_t head_proxy_id = 0;
    if (const auto it = inventory.equipment.find(items::EquipSlot::Costume); it != inventory.equipment.end()) {
        head_proxy_id = items::head_only_costume_appearance_id(it->second.variant.item_id);
        if (head_proxy_id != 0) head_costume = &it->second;
    }
    if (head_costume) {
        items::ItemInstance proxy = *head_costume;
        proxy.variant.item_id = head_proxy_id;
        proxy.enchantment = 0;
        Wire::put_bytes(out, 1, item_data(items::EquipSlot::Helmet, proxy));
    }
    for (const auto& [slot, item] : inventory.equipment) {
        if (!item.variant.item_id) continue;
        if (head_costume && (slot == items::EquipSlot::Costume || slot == items::EquipSlot::Helmet)) continue;
        Wire::put_bytes(out, 1, item_data(slot, item));                 // ItemList.items
    }
    return out;
}

std::string CharacterListEquipmentCodec::inventory_field(const std::string& character_id,
                                                         const CharacterListLook& look) {
    std::string out;
    Wire::put_bytes(out, 1, character_id);                              // character_id
    if (look.inventory) {
        const auto list = item_list(*look.inventory);
        if (!list.empty()) Wire::put_bytes(out, 2, list);               // equipment
    }
    return out;
}

std::string CharacterListEquipmentCodec::with_visibility(const std::string& wrapper,
                                                         items::AppearanceVisibility visibility) {
    std::vector<Field> fields;
    if (!Wire::read_fields(wrapper, fields)) return wrapper;  // a malformed byte: the message is left alone
    std::string out;
    bool patched = false;
    for (const auto& field : fields) {
        if (field.number != 2 || field.wire != 2 || patched) { out.append(field.raw); continue; }
        std::vector<Field> entry;
        const Field* key = nullptr;
        const Field* value = nullptr;
        if (Wire::read_fields(field.payload, entry))
            for (const auto& part : entry) {
                if (part.wire != 2) continue;
                if (part.number == 1) key = &part;
                else if (part.number == 2) value = &part;
            }
        if (!key || !value || key->payload != kCustomizationKey) { out.append(field.raw); continue; }
        std::string rebuilt;
        for (const auto& part : entry) {
            if (part.number == 2 && part.wire == 2) Wire::put_bytes(rebuilt, 2, json_with_visibility(std::string(part.payload), visibility));
            else rebuilt.append(part.raw);
        }
        Wire::put_bytes(out, 2, rebuilt);
        patched = true;
    }
    return patched ? out : wrapper;
}

}  // namespace aoc::protocol::emit
