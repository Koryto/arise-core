// Character Select shows what the character wears, with the saved Show/Hide Helmet and Cape choice
// (docs/character-select-equipment.md).
//
// FIXTURE KIND: SDK-built, not captured. No capture of GetCharactersReply with gear exists in the archive; the layout is
// the one the client itself carries -- the embedded descriptors of aoc_character.Inventory, aoc_items.ItemList and
// aoc_items.ItemData in game client (field numbers and types re-read from the binary on 2026-11-02) --
// and the retail character record's other fields (docs/helmet-and-cape-visibility.md; xclient_service.h's field map).
// The expected bytes below are written out field by field from that descriptor, and the check decodes with its own
// small reader, not the codec's.
//
// Covered, one character: gear (helmet, chest, cloak, main hand), a hidden helmet and a hidden cape; then the same gear
// shown; then a character with nothing worn; then a creation blob without the two flags. No database needed.
#include "services/xclient/xclient_service.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::items::EquipSlot;
using aoc::items::InventorySnapshot;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::items::ItemVariant;
using aoc::protocol::emit::CharacterListEquipmentCodec;
using aoc::protocol::emit::CharacterListLook;

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("FAILED: " + what);
}

// ---- a protobuf reader of the test's own ----
struct Pb {
    uint32_t field = 0, wire = 0;
    uint64_t varint = 0;
    std::string bytes;  // length-delimited payload, or the 4 / 8 raw bytes of a fixed field
};

std::vector<Pb> parse(const std::string& in) {
    std::vector<Pb> out;
    size_t at = 0;
    const auto varint = [&] {
        uint64_t v = 0;
        for (int shift = 0;; shift += 7) {
            check(at < in.size() && shift < 64, "truncated varint");
            const auto b = static_cast<uint8_t>(in[at++]);
            v |= uint64_t(b & 0x7f) << shift;
            if (!(b & 0x80)) return v;
        }
    };
    while (at < in.size()) {
        Pb p;
        const auto tag = varint();
        p.field = static_cast<uint32_t>(tag >> 3);
        p.wire = static_cast<uint32_t>(tag & 7);
        if (p.wire == 0) p.varint = varint();
        else if (p.wire == 2) { const auto n = varint(); check(n <= in.size() - at, "truncated field"); p.bytes = in.substr(at, n); at += n; }
        else if (p.wire == 5) { check(in.size() - at >= 4, "truncated fixed32"); p.bytes = in.substr(at, 4); at += 4; }
        else if (p.wire == 1) { check(in.size() - at >= 8, "truncated fixed64"); p.bytes = in.substr(at, 8); at += 8; }
        else check(false, "unexpected wire type");
        out.push_back(p);
    }
    return out;
}

const Pb* find(const std::vector<Pb>& fields, uint32_t number) {
    for (const auto& f : fields) if (f.field == number) return &f;
    return nullptr;
}
std::vector<const Pb*> find_all(const std::vector<Pb>& fields, uint32_t number) {
    std::vector<const Pb*> out;
    for (const auto& f : fields) if (f.field == number) out.push_back(&f);
    return out;
}

// ---- the fixture ----
constexpr char kCharacterId[] = "0123456789abcdef0123456789abcdef";
constexpr uint64_t kCreated = 639049143450000000ULL;  // 2026-01-25 05:05:45 UTC in .NET ticks

ItemInstance worn(const std::string& id, uint64_t record, uint32_t quality, uint32_t enchant, float durability) {
    ItemInstance item{id, ItemVariant{record, 0}};
    item.quantity = 1;
    item.enchantment = enchant;
    ItemCreationState creation;
    creation.quality = quality;
    creation.durability = durability;
    creation.creation_time = kCreated;
    item.creation = creation;
    return item;
}

InventorySnapshot geared_inventory() {
    InventorySnapshot inv;
    inv.owner_id = kCharacterId;
    inv.class_name = "Fighter";
    inv.backpack_capacity = 70;
    inv.equipment.emplace(EquipSlot::Helmet, worn("aaaaaaaabbbbbbbbccccccccdddddddd", 1000001, 3, 2, 16.0f));
    inv.equipment.emplace(EquipSlot::Chest, worn("11111111222222223333333344444444", 1000002, 2, 0, 39.0f));
    inv.equipment.emplace(EquipSlot::Back, worn("55555555666666667777777788888888", 1000003, 4, 1, 25.5f));
    inv.equipment.emplace(EquipSlot::Primary, worn("99999999aaaaaaaabbbbbbbbcccccccc", 1000004, 1, 5, 100.0f));
    return inv;
}

// The creation blob as the client sends it: field 1 = JsonBlobMap { 2 = entry { 1 = key, 2 = json } }.
std::string wrapper_with(const std::string& json) {
    std::string entry;
    pb_encode_bytes(entry, 1, "CustomizationDataKey");
    pb_encode_bytes(entry, 2, json);
    std::string wrapper;
    pb_encode_bytes(wrapper, 2, entry);
    return wrapper;
}

StoredCharacter stored_with(const std::string& json) {
    StoredCharacter c;
    c.character_id = kCharacterId;
    c.character_name = "Lyneth";
    c.world_id = "world-1";
    c.created_at_ms = 1769317545000ULL;
    c.archetype_id = 17749;
    c.level = 7;
    pb_encode_bytes(c.create_info_raw, 1, wrapper_with(json));
    pb_encode_uint64(c.create_info_raw, 4, 2);  // race: Kaelar
    return c;
}

std::string json_of(const std::string& character_proto) {
    const auto top = parse(character_proto);
    const auto* f100 = find(top, 100);
    check(f100, "field 100 present");
    const auto in100 = parse(f100->bytes);
    const auto* wrapper = find(in100, 1);
    check(wrapper, "field 100.1 present");
    const auto in_wrapper = parse(wrapper->bytes);
    const auto* entry = find(in_wrapper, 2);
    check(entry, "100.1.2 entry present");
    const auto fields = parse(entry->bytes);
    check(find(fields, 1) && find(fields, 1)->bytes == "CustomizationDataKey", "the entry is the CustomizationDataKey");
    check(find(fields, 2), "the entry carries the JSON");
    return find(fields, 2)->bytes;
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// aoc_items.ItemData by slot_index, from field 101.2.1.
std::map<int, std::vector<Pb>> items_of(const std::string& character_proto) {
    std::map<int, std::vector<Pb>> out;
    const auto top = parse(character_proto);
    const auto* f101 = find(top, 101);
    check(f101, "field 101 present");
    const auto inventory = parse(f101->bytes);
    check(find(inventory, 1) && find(inventory, 1)->bytes == kCharacterId, "101.1 is the character id");
    const auto* equipment = find(inventory, 2);
    if (!equipment) return out;
    const auto list = parse(equipment->bytes);
    for (const auto* item : find_all(list, 1)) {
        auto fields = parse(item->bytes);
        const auto* slot = find(fields, 1);
        check(slot, "every ItemData names its slot");
        out[static_cast<int>(slot->varint)] = std::move(fields);
    }
    return out;
}

float float_of(const Pb& p) {
    check(p.wire == 5 && p.bytes.size() == 4, "durability is a fixed32");
    uint32_t bits = 0;
    for (int i = 0; i < 4; ++i) bits |= uint32_t(static_cast<uint8_t>(p.bytes[i])) << (8 * i);
    float v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

void check_item(const std::map<int, std::vector<Pb>>& items, int slot, uint64_t record, uint64_t quality, uint64_t enchant,
                float durability, const std::string& guid) {
    const auto it = items.find(slot);
    check(it != items.end(), "slot " + std::to_string(slot) + " is listed");
    const auto& f = it->second;
    check(find(f, 2) && find(f, 2)->varint == record, "slot " + std::to_string(slot) + " item_record (2)");
    check(find(f, 4) && find(f, 4)->varint == 1, "slot " + std::to_string(slot) + " quantity (4)");
    check(quality ? (find(f, 5) && find(f, 5)->varint == quality) : !find(f, 5), "slot " + std::to_string(slot) + " quality (5)");
    check(enchant ? (find(f, 6) && find(f, 6)->varint == enchant) : !find(f, 6), "slot " + std::to_string(slot) + " enchantment_level (6)");
    check(find(f, 9) && float_of(*find(f, 9)) == durability, "slot " + std::to_string(slot) + " durability (9, float)");
    check(find(f, 10) && find(f, 10)->bytes == guid, "slot " + std::to_string(slot) + " item_guid (10), upper-case");
    check(find(f, 11) && find(f, 11)->bytes == "2026.01.25-05.05.45", "slot " + std::to_string(slot) + " creation_time (11)");
    check(find(f, 13) && find(f, 13)->bytes == std::string(32, '0'), "slot " + std::to_string(slot) + " crate_guid (13), none");
    check(find(f, 18) && find(f, 18)->varint == 1, "slot " + std::to_string(slot) + " item_data_version (18)");
    for (const auto& field : f)  // nothing the descriptor does not name, and nothing this server does not hold
        check(field.field == 1 || field.field == 2 || field.field == 4 || field.field == 5 || field.field == 6 ||
              field.field == 9 || field.field == 10 || field.field == 11 || field.field == 13 || field.field == 18,
              "slot " + std::to_string(slot) + " carries only held fields, saw " + std::to_string(field.field));
}

constexpr char kJson[] = R"({"presetGuid":12,"headHair":3,"bIsHelmetVisible":true,"bIsCapeVisible":true,"bForceHideHeldItems":false})";

void gear_with_hidden_helmet_and_cape() {
    const auto stored = stored_with(kJson);
    CharacterListLook look;
    look.inventory = geared_inventory();
    look.visibility = {false, false};
    const auto proto = build_character_proto(stored, 7, look);

    const auto items = items_of(proto);
    check(items.size() == 4, "all four worn pieces are listed, hidden or not (retail: hiding changes only the customization)");
    check_item(items, 1, 1000001, 3, 2, 16.0f, "AAAAAAAABBBBBBBBCCCCCCCCDDDDDDDD");   // the hidden helmet
    check_item(items, 2, 1000002, 2, 0, 39.0f, "11111111222222223333333344444444");
    check_item(items, 8, 1000003, 4, 1, 25.5f, "55555555666666667777777788888888");   // the hidden cape
    check_item(items, 15, 1000004, 1, 5, 100.0f, "99999999AAAAAAAABBBBBBBBCCCCCCCC");

    const auto json = json_of(proto);
    check(has(json, "\"bIsHelmetVisible\":false"), "the helmet flag in 100.1 is the saved choice (hidden)");
    check(has(json, "\"bIsCapeVisible\":false"), "the cape flag in 100.1 is the saved choice (hidden)");
    check(has(json, "\"presetGuid\":12") && has(json, "\"headHair\":3") && has(json, "\"bForceHideHeldItems\":false"),
          "the rest of the creation blob is untouched");
    check(!has(json, "\"bIsHelmetVisible\":true") && !has(json, "\"bIsCapeVisible\":true"), "no stale 'visible' left");

    // The level, identity and the other 100.x fields are where they were.
    const auto top = parse(proto);
    check(find(top, 5) && find(top, 5)->bytes == kCharacterId, "field 5 is the character id");
    check(find(top, 6) && find(top, 6)->bytes == "Lyneth", "field 6 is the name");
    const auto f100 = parse(find(top, 100)->bytes);  // `top` is a named vector: the pointer stays valid
    check(find(f100, 2) && find(f100, 2)->varint == 7, "100.2 is the level");
    check(find(f100, 5) && find(f100, 5)->varint == 17749, "100.5 is the archetype");
    check(find(f100, 6) && find(f100, 6)->varint == 2, "100.6 is the race");
}

void same_gear_shown() {
    CharacterListLook look;
    look.inventory = geared_inventory();  // visibility left at its default: both shown
    const auto proto = build_character_proto(stored_with(R"({"bIsHelmetVisible":false,"bIsCapeVisible":false})"), 7, look);
    const auto json = json_of(proto);
    check(has(json, "\"bIsHelmetVisible\":true") && has(json, "\"bIsCapeVisible\":true"),
          "the saved 'shown' wins over the creation blob's 'hidden'");
    check(items_of(proto).size() == 4, "the same four pieces");
}

void one_hidden_one_shown() {
    CharacterListLook look;
    look.inventory = geared_inventory();
    look.visibility = {false, true};
    const auto json = json_of(build_character_proto(stored_with(kJson), 7, look));
    check(has(json, "\"bIsHelmetVisible\":false") && has(json, "\"bIsCapeVisible\":true"), "the two flags are independent");
}

void flags_added_when_the_blob_has_none() {
    CharacterListLook look;
    look.visibility = {false, false};
    const auto json = json_of(build_character_proto(stored_with(R"({"presetGuid":12})"), 1, look));
    check(has(json, "\"presetGuid\":12") && has(json, "\"bIsHelmetVisible\":false") && has(json, "\"bIsCapeVisible\":false"),
          "missing flags are added, the blob stays a JSON object");
    check(json.front() == '{' && json.back() == '}', "still an object");
}

void nothing_worn_keeps_the_bare_wrapper() {
    const auto proto = build_character_proto(stored_with(kJson), 1);
    const auto top = parse(proto);
    const auto* f101 = find(top, 101);
    check(f101, "field 101 present");
    const auto inventory = parse(f101->bytes);
    check(inventory.size() == 1 && inventory[0].field == 1 && inventory[0].bytes == kCharacterId,
          "101 is the character id alone, as before for a new character");
    InventorySnapshot empty;
    empty.owner_id = kCharacterId;
    CharacterListLook look;
    look.inventory = empty;
    const auto with_empty = parse(build_character_proto(stored_with(kJson), 1, look));
    check(parse(find(with_empty, 101)->bytes).size() == 1,
          "a stored inventory with nothing worn sends no list either");
}

void unreadable_blob_is_left_alone() {
    // A wrapper that is not a protobuf must come back byte for byte.
    const std::string junk = "\x0a\xff\xff\xff\xff\x0f";
    check(CharacterListEquipmentCodec::with_visibility(junk, {false, false}) == junk, "junk is returned unchanged");
    // A wrapper whose entry is some other key is not the customization.
    std::string entry;
    pb_encode_bytes(entry, 1, "SomethingElse");
    pb_encode_bytes(entry, 2, R"({"bIsHelmetVisible":true})");
    std::string other;
    pb_encode_bytes(other, 2, entry);
    check(CharacterListEquipmentCodec::with_visibility(other, {false, false}) == other, "another key is returned unchanged");
}

void creation_time_text() {
    check(CharacterListEquipmentCodec::creation_time_text(kCreated) == "2026.01.25-05.05.45", "ticks to the client's text");
    check(CharacterListEquipmentCodec::creation_time_text(621355968000000000ULL) == "1970.01.01-00.00.00", "the unix epoch");
    check(CharacterListEquipmentCodec::creation_time_text(0).empty(), "before 1970 there is no text");
}

}  // namespace

int main() {
    try {
        gear_with_hidden_helmet_and_cape();
        same_gear_shown();
        one_hidden_one_shown();
        flags_added_when_the_blob_has_none();
        nothing_worn_keeps_the_bare_wrapper();
        unreadable_blob_is_left_alone();
        creation_time_text();
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
    std::cout << "test_character_select_equipment: ok\n";
    return 0;
}
