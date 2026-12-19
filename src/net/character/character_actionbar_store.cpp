// Holds the bodies moved out of character_actionbar_store.h.
// The header's own file comment explains the thing.
#include "net/character/character_actionbar_store.h"

#include <fstream>
#include <stdexcept>
#include <utility>

namespace aoc::net {

std::vector<CharacterActionbarStore::Slot> CharacterActionbarStore::load(const std::string& id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto all = read();
        const auto it = all.find(id);
        if (it == all.end() || !it->is_array()) return {};
        std::vector<Slot> slots;
        for (const auto& entry : *it) {
            Slot slot;
            slot.bank = entry.value("bank", 0);
            slot.slot = entry.value("slot", 0);
            slot.use_type = entry.value("use_type", 0);
            slot.instigator = entry.value("instigator", 0);
            slot.ability_id = number(entry, "ability");
            slot.skill_rank_id = number(entry, "skill_rank");
            slot.pet_command_id = number(entry, "pet_command");
            slot.item_record_id = number(entry, "item");
            slot.rarity = entry.value("rarity", 0);
            slot.quality = entry.value("quality", 0);
            slot.combo_button = entry.value("combo", 0);
            const auto guid = entry.value("item_guid", std::vector<uint32_t>{});
            for (size_t i = 0; i < slot.item_guid.size() && i < guid.size(); ++i) slot.item_guid[i] = guid[i];
            if (!slot.empty()) slots.push_back(slot);
        }
        return slots;
}

void CharacterActionbarStore::save(const std::string& id, const std::vector<Slot>& slots) {
        if (id.empty()) throw std::invalid_argument("An action bar needs a character id");
        std::lock_guard<std::mutex> lock(mutex_);
        auto all = read();
        nlohmann::json entries = nlohmann::json::array();
        for (const auto& slot : slots) {
            if (slot.empty()) continue;
            entries.push_back({{"bank", slot.bank}, {"slot", slot.slot},
                               {"use_type", slot.use_type}, {"instigator", slot.instigator},
                               {"ability", text(slot.ability_id)}, {"skill_rank", text(slot.skill_rank_id)},
                               {"pet_command", text(slot.pet_command_id)}, {"item", text(slot.item_record_id)},
                               {"item_guid", slot.item_guid}, {"rarity", slot.rarity},
                               {"quality", slot.quality}, {"combo", slot.combo_button}});
        }
        all[id] = std::move(entries);
        const auto temporary = path_.string() + ".tmp";
        std::ofstream output(temporary, std::ios::trunc);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output << all.dump(2) << '\n';
        output.close();
        std::filesystem::rename(temporary, path_);
}

std::string CharacterActionbarStore::text(uint64_t value) {
        static const char* digits = "0123456789abcdef";
        if (!value) return "0";
        std::string out;
        while (value) { out.insert(out.begin(), digits[value & 0xf]); value >>= 4; }
        return "0x" + out;
}

nlohmann::json CharacterActionbarStore::read() const {
        std::ifstream input(path_);
        if (!input) return nlohmann::json::object();
        nlohmann::json document;
        input >> document;
        if (!document.is_object()) throw std::runtime_error("The action bar store is not a JSON object");
        return document;
}

}  // namespace aoc::net
