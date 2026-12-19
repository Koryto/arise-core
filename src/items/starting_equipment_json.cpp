// Holds the bodies moved out of starting_equipment_json.h.
// The header's own file comment explains the thing.
#include "items/starting_equipment_json.h"

#include <charconv>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::items {

StartingEquipmentCatalog load_starting_equipment(const nlohmann::json& document) {
    static const std::map<int,std::string> classes{{1,"Ranger"},{2,"Bard"},{3,"Cleric"},
        {4,"Fighter"},{5,"Rogue"},{6,"Summoner"},{7,"Tank"},{8,"Mage"}};
    auto number=[](const nlohmann::json& value) {
        const auto text=value.get<std::string>(); uint64_t result=0;
        if (text.size()<3 || text.size()>18 || text.substr(0,2)!="0x") throw std::invalid_argument("Invalid design ID");
        const auto parsed=std::from_chars(text.data()+2,text.data()+text.size(),result,16);
        if (parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size()) throw std::invalid_argument("Invalid design ID");
        return result;
    };
    if (number(document.at("type_id"))!=0x755eadf869def228ULL) throw std::invalid_argument("Wrong design type");
    const auto& records=document.at("records");
    if (!records.is_array() || records.size()!=8) throw std::invalid_argument("Expected eight starting classes");
    std::map<std::string,std::vector<StartingItem>> result;
    std::set<uint64_t> record_ids;
    for (const auto& record : records) {
        const auto& class_value=record.at("class");
        if (!class_value.is_number_integer() || class_value<1 || class_value>8) throw std::invalid_argument("Invalid starting class");
        const auto& name=classes.at(class_value.get<int>());
        const auto record_id=number(record.at("record_id"));
        if (!record_id || !record_ids.insert(record_id).second || result.contains(name)) throw std::invalid_argument("Duplicate or invalid record");
        if (!record.at("stored").is_array() || !record.at("stored").empty()) throw std::invalid_argument("Stored starting items not yet supported");
        const auto& equipped=record.at("equipped");
        if (!equipped.is_array() || equipped.empty()) throw std::invalid_argument("Missing starting items");
        std::vector<StartingItem> entries;
        for (const auto& item : equipped) {
            const auto& slot=item.at("slot");
            if (!slot.is_number_integer() || slot<0 || slot>255) throw std::invalid_argument("Invalid equipment slot");
            ItemVariant variant{number(item.at("item_id")),number(item.at("variation_id"))};
            if (variant.variation_id) throw std::invalid_argument("Starting variations not yet verified");
            entries.push_back({static_cast<EquipSlot>(slot.get<uint8_t>()),variant});
        }
        result.emplace(name,std::move(entries));
    }
    return StartingEquipmentCatalog(std::move(result));
}

}  // namespace aoc::items
