// load_starting_equipment: exactly eight class records -> exactly eight named
// starters, with hex design IDs decoded bit-for-bit, EEquipSlot numbers kept in
// document order, and every malformed shape, length and limit rejected.
#include "items/starting_equipment_json.h"
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::items::ItemVariant;
using aoc::items::load_starting_equipment;
using aoc::items::EquipSlot;

namespace {

// The starting-equipment type ID the module requires, per
// docs/starting-equipment.md line 31 ("StartingEquipment type ID:
// 0x755eadf869def228"), matched by starting_equipment_json.h line 18.
constexpr const char* kTypeId = "0x755eadf869def228";

// The eight class numbers -> names, per starting_equipment_json.h lines 9-10.
const char* const kClassNames[8] = {"Ranger","Bard","Cleric","Fighter","Rogue","Summoner","Tank","Mage"};

std::string hex(uint64_t value) {
    std::ostringstream out;
    out << std::hex << value;
    return std::string("0x") + out.str();
}

// One equipped entry: an integer slot and two "0x"-prefixed hex design IDs.
nlohmann::json make_entry(int slot, uint64_t item_id, const std::string& variation_id = "0x0") {
    nlohmann::json entry;
    entry["slot"] = slot;
    entry["item_id"] = hex(item_id);
    entry["variation_id"] = variation_id;
    return entry;
}

// One record with the given class number, record ID and equipped entries, in
// exactly the order given (the loader must preserve that order).
nlohmann::json make_record(int class_number, const std::string& record_id,
                           const std::vector<std::pair<int,uint64_t>>& items) {
    nlohmann::json record;
    record["record_id"] = record_id;
    record["class"] = class_number;
    record["stored"] = nlohmann::json::array();
    record["equipped"] = nlohmann::json::array();
    for (const auto& [slot, item_id] : items)
        record["equipped"].push_back(make_entry(slot, item_id));
    return record;
}

// Eight records, one per class 1..8, each with a distinct non-zero record ID
// and the two entries {Helmet(1), Chest(2)}.
nlohmann::json base_document() {
    nlohmann::json document;
    document["type_id"] = kTypeId;
    document["records"] = nlohmann::json::array();
    for (int class_number = 1; class_number <= 8; ++class_number) {
        const auto uid = static_cast<uint64_t>(class_number);
        document["records"].push_back(make_record(
            class_number, hex(0x630f78a65678ULL + uid), {{1, 0x1000 + uid}, {2, 0x2000 + uid}}));
    }
    return document;
}

template <class F>
void rejects(F&& f) {
    bool rejected = false;
    try {
        f();
    } catch (const std::exception&) {
        rejected = true;
    }
    assert(rejected);
}

} // namespace

int main() {
    // ---- the accepted document: eight records -> eight named classes ----
    const auto document = base_document();
    const auto catalog = load_starting_equipment(document);

    // Eight records with eight distinct classes in 1..8 is a permutation of
    // 1..8, so every class name must resolve and nothing else may.
    std::size_t total = 0;
    for (int index = 0; index < 8; ++index) {
        const auto& entries = catalog.for_class(kClassNames[index]);
        assert(entries.size() == 2u);
        total += entries.size();
        const auto uid = static_cast<uint64_t>(index + 1);
        assert(entries[0].slot == EquipSlot::Helmet);   // slot 1 kept as written
        assert(entries[0].variant.item_id == 0x1000 + uid);
        assert(entries[0].variant.variation_id == 0);
        assert(entries[1].slot == EquipSlot::Chest);    // slot 2 kept as written
        assert(entries[1].variant.item_id == 0x2000 + uid);
        assert(entries[1].variant.variation_id == 0);
        assert(static_cast<uint8_t>(entries[0].slot) == 1);
        assert(static_cast<uint8_t>(entries[1].slot) == 2);
    }
    // Sum of the parts: eight records x two equipped entries, and no more.
    assert(total == 16u);
    for (const auto* name : {"Paladin","ranger","RANGER","Bard2","", "Ranger "})
        rejects([&] { (void)catalog.for_class(name); });

    // ---- hex decoding, traced from std::from_chars(.., 16) ----
    {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = "0x5429e50c59040156";
        doc["records"][0]["equipped"][1]["item_id"] = "0x5429E50C5907017C";  // uppercase digits
        doc["records"][0]["equipped"][1]["variation_id"] = "0x00";            // zero in any spelling
        doc["records"][0]["record_id"] = "0x1";                              // shortest legal text, 3 chars
        doc["records"][1]["record_id"] = "0xffffffffffffffff";               // 2 + 16 = 18 chars
        doc["records"][2]["record_id"] = "0x0000000000000002";               // 18 chars, value 2
        const auto loaded = load_starting_equipment(doc);
        const auto& first = loaded.for_class("Ranger");
        assert(first[0].variant.item_id == 0x5429e50c59040156ULL);
        assert(first[1].variant.item_id == 0x5429e50c5907017cULL);  // same value, uppercase text
        assert(first[1].variant.variation_id == 0);
        // Bard is class 2 -> uid 2, so its Chest entry is 0x2000 + 2.
        assert(loaded.for_class("Bard")[1].variant.item_id == 0x2002);
        assert(loaded.for_class("Bard")[0].variant.item_id == 0x1002);
    }
    {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = "0x0000000000000001";  // 18 chars, value 1
        doc["records"][0]["equipped"][1]["item_id"] = "0x00000000000000ff";
        const auto loaded = load_starting_equipment(doc);
        const auto& first = loaded.for_class("Ranger");
        assert(first[0].variant.item_id == 1);
        assert(first[1].variant.item_id == 255);
        const ItemVariant one{1, 0};
        assert(first[0].variant == one);
    }
    // Text shape of the hex reader: the "0x" prefix, a 3..18 character window,
    // and nothing but hex digits after the prefix (from_chars must consume all).
    for (const char* bad_id : {"0x", "", "0", "0X1", "0X0", "0x1g", "0x123junk", "1x1", "0x 1",
                               "0xfffffffffffffffff", " 0x1", "0x+1", "0x-1", "0x  1", "0x1 "}) {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = bad_id;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    // A design ID must be a string, not a number, and the key must exist.
    for (const auto& wrong : {nlohmann::json(7), nlohmann::json(true), nlohmann::json(nullptr),
                              nlohmann::json::array()}) {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][0]["equipped"][0].erase("item_id");
        rejects([&] { (void)load_starting_equipment(doc); });
    }

    // ---- the design type ID, and the document shape around it ----
    {
        auto doc = base_document();
        doc.erase("type_id");
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["type_id"] = nlohmann::json(0x755eadf869def228ULL);  // not a hex string
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (const char* wrong_id : {"0x755eadf869def229", "0x755eadf869def227", "0x755eadf869def22",
                                 "0x755eadf869def2280", "0x755EADF869DEF2280", "0x0", "0x",
                                 "0x0000000000000755eadf869def228"}) {
        auto doc = base_document();
        doc["type_id"] = wrong_id;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // the same value spelled in uppercase is still the design type
        auto doc = base_document();
        doc["type_id"] = "0x755EADF869DEF228";
        (void)load_starting_equipment(doc);
    }
    {
        auto doc = base_document();
        doc.erase("records");
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (const auto& wrong : {nlohmann::json(8), nlohmann::json(0x30),
                              nlohmann::json::object({{"a",nlohmann::json::array()}})}) {
        auto doc = base_document();
        doc["records"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // seven records and nine records are both off by one from eight
        auto doc = base_document();
        doc["records"].erase(7);
        rejects([&] { (void)load_starting_equipment(doc); });
        doc = base_document();
        doc["records"].push_back(make_record(1, hex(0x9999), {{1, 1}}));
        rejects([&] { (void)load_starting_equipment(doc); });
    }

    // ---- class numbers: integer 1..8 only ----
    for (const auto& wrong : {nlohmann::json(0), nlohmann::json(9), nlohmann::json(-1),
                              nlohmann::json(2.5), nlohmann::json(true), nlohmann::json(nullptr),
                              nlohmann::json("8"), nlohmann::json::array()}) {
        auto doc = base_document();
        doc["records"][3]["class"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][3].erase("class");
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // class 8 is Mage: the last of the eight, and it must be that name
        auto doc = base_document();
        doc["records"][7]["class"] = 1;   // Ranger twice -> duplicate class record
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][7]["equipped"][0]["item_id"] = hex(0xabc);
        const auto loaded = load_starting_equipment(doc);
        assert(loaded.for_class("Mage")[0].variant.item_id == 0xabc);
        assert(loaded.for_class("Mage")[0].slot == EquipSlot::Helmet);
    }
    {   // classes 1 and 8 are the two ends of the accepted 1..8 window
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = "0x11";
        const auto loaded = load_starting_equipment(doc);
        assert(loaded.for_class("Ranger")[0].variant.item_id == 0x11);
    }

    // ---- record IDs: present, non-zero, unique ----
    {
        auto doc = base_document();
        doc["records"][0]["record_id"] = "0x0";   // zero is rejected
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][0]["record_id"] = doc["records"][1]["record_id"];
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][0]["record_id"] = "0x0000000000000001";
        doc["records"][1]["record_id"] = "0x00000000000001";  // equal values, different text
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][4].erase("record_id");
        rejects([&] { (void)load_starting_equipment(doc); });
    }

    // ---- stored items: an array, and empty ----
    {
        auto doc = base_document();
        doc["records"][2]["stored"].push_back(make_entry(1, 1));
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (const auto& wrong : {nlohmann::json(0), nlohmann::json(false), nlohmann::json(true),
                              nlohmann::json::object({{"a",nlohmann::json::array()}})}) {
        auto doc = base_document();
        doc["records"][2]["stored"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][2].erase("stored");
        rejects([&] { (void)load_starting_equipment(doc); });
    }

    // ---- equipped items: an array, and non-empty ----
    {
        auto doc = base_document();
        doc["records"][5]["equipped"] = nlohmann::json::array();
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (const auto& wrong : {nlohmann::json(0), nlohmann::json(nullptr), nlohmann::json(false),
                              nlohmann::json::object({{"a",nlohmann::json::array()}})}) {
        auto doc = base_document();
        doc["records"][5]["equipped"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][5].erase("equipped");
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {
        auto doc = base_document();
        doc["records"][5]["equipped"][1].erase("slot");
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // one equipped entry is enough; the catalog only needs a non-empty set
        auto doc = base_document();
        doc["records"][5]["equipped"] = nlohmann::json::array();
        doc["records"][5]["equipped"].push_back(make_entry(3, 0x5));
        const auto loaded = load_starting_equipment(doc);
        assert(loaded.for_class("Summoner").size() == 1u);
        assert(loaded.for_class("Summoner")[0].slot == EquipSlot::Wrists);
        assert(loaded.for_class("Summoner")[0].variant.item_id == 0x5);
    }

    // ---- slot numbers: an integer, and one the catalog supports ----
    for (int slot : {0, 22, 27, 28, 30, 31, 32, 34, 36, 37, 39, 69, 82, 128, 255}) {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["slot"] = slot;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (int slot : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
                     23, 24, 25, 26, 29, 33, 35, 38, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81}) {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["slot"] = slot;
        doc["records"][0]["equipped"][1]["slot"] = slot == 1 ? 2 : 1;
        const auto loaded = load_starting_equipment(doc);
        const auto& entries = loaded.for_class("Ranger");
        assert(entries[0].slot == static_cast<EquipSlot>(slot));
        assert(static_cast<uint8_t>(entries[0].slot) == slot);
    }
    for (const auto& wrong : {nlohmann::json(-1), nlohmann::json(256), nlohmann::json(1000),
                              nlohmann::json(2.5), nlohmann::json(true), nlohmann::json(nullptr),
                              nlohmann::json("15"), nlohmann::json::array()}) {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["slot"] = wrong;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // the same slot twice inside one class is a duplicate starting slot
        auto doc = base_document();
        doc["records"][1]["equipped"][1]["slot"] = 1;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // one entry per equipped item, and document order is preserved, not
        // sorted: slot 15 first, then slot 2, then slot 23.
        const std::vector<std::pair<int,uint64_t>> ordered{{15,0xa15},{2,0xc02},{23,0xb23}};
        auto doc = base_document();
        doc["records"][6]["equipped"] = nlohmann::json::array();
        for (const auto& [slot, item_id] : ordered)
            doc["records"][6]["equipped"].push_back(make_entry(slot, item_id));
        const auto loaded = load_starting_equipment(doc);
        const auto& tank = loaded.for_class("Tank");
        assert(tank.size() == 3u);
        assert(tank[0].slot == EquipSlot::Primary && tank[0].variant.item_id == 0xa15);
        assert(tank[1].slot == EquipSlot::Chest && tank[1].variant.item_id == 0xc02);
        assert(tank[2].slot == EquipSlot::ResourceBag && tank[2].variant.item_id == 0xb23);
    }

    // ---- item IDs and variation IDs inside equipped entries ----
    {
        auto doc = base_document();
        doc["records"][0]["equipped"][0]["item_id"] = "0x0";   // a zero item ID is not a variant
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    for (const char* bad_variation : {"0x1", "0x0000000000000001", "0xff", "0X0", "0x", "",
                                      "0x123junk", "0x00000000000000000"}) {
        auto doc = base_document();
        doc["records"][3]["equipped"][0]["variation_id"] = bad_variation;
        rejects([&] { (void)load_starting_equipment(doc); });
    }
    {   // zero is the only accepted variation spelling, in any legal width
        auto doc = base_document();
        doc["records"][3]["equipped"][0]["variation_id"] = "0x0000000000000000";
        const auto loaded = load_starting_equipment(doc);
        assert(loaded.for_class("Fighter")[0].variant.variation_id == 0);
    }
    {
        auto doc = base_document();
        doc["records"][3]["equipped"][0].erase("variation_id");
        rejects([&] { (void)load_starting_equipment(doc); });
    }

    // ---- catalog answers the questions the rest of the server asks ----
    {
        const auto& ranger = catalog.for_class("Ranger");
        assert(catalog.known(ranger[0].variant));
        assert(catalog.known(ranger[1].variant));
        const ItemVariant absent{0x999999, 0};
        assert(!catalog.known(absent));
        assert(catalog.permits("Ranger", ranger[0].variant, EquipSlot::Helmet));
        assert(!catalog.permits("Ranger", ranger[0].variant, EquipSlot::Chest));
        assert(!catalog.permits("Ranger", ranger[0].variant, EquipSlot::BoatCosmetic));
        assert(!catalog.permits("Bard", ranger[0].variant, EquipSlot::Helmet));
        for (int index = 0; index < 8; ++index)
            for (const auto& entry : catalog.for_class(kClassNames[index]))
                assert(catalog.permits(kClassNames[index], entry.variant, entry.slot));
        // No two classes may share one item ID, or the last record would win.
        assert(catalog.for_class("Ranger")[0].variant.item_id
               != catalog.for_class("Bard")[0].variant.item_id);
    }

    std::cout << "starting equipment json: 8 classes, " << total
              << " equipped entries, type " << kTypeId << "\n";
    return 0;
}
