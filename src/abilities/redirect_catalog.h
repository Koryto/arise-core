#pragma once
// The damage redirect records from retail design data (design/redirect-records.json,
// design generator).
//
// Protect (Tank_Protect) and Aegis (Tank_Aegis) redirect a fraction of incoming
// damage from a protected ally to the tank instigator.
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// One row of `design/redirect-records.json`'s `redirects`.
struct RedirectRecord {
    uint64_t id = 0;
    uint64_t guid = 0;
    std::string name;
    std::string target;
    float ratio = 0.0f;
    std::string ratio_expression;
    std::string trigger;
};

class RedirectCatalog {
public:
    static RedirectCatalog load(const std::filesystem::path& path) {
        RedirectCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;

        for (const auto& item : document.value("redirects", nlohmann::json::array())) {
            RedirectRecord record;
            record.id = parse_id(item.value("redirect_id", ""));
            record.guid = item.value("guid", 0ULL);
            record.name = item.value("name", "");
            record.target = item.value("target", "");
            record.ratio = item.value("ratio", 0.0f);
            record.ratio_expression = item.value("ratio_expression", "");
            record.trigger = item.value("trigger", "");
            if (record.id) {
                catalog.redirects_by_id_[record.id] = record;
                if (!record.name.empty()) {
                    catalog.redirects_by_name_[record.name] = record;
                }
            }
        }

        for (const auto& item : document.value("effects", nlohmann::json::array())) {
            const auto effect_id = parse_id(item.value("effect_id", ""));
            const auto effect_name = item.value("name", "");
            for (const auto& r_id_str : item.value("redirect_ids", nlohmann::json::array())) {
                const auto r_id = parse_id(r_id_str.get<std::string>());
                if (r_id) {
                    if (effect_id) catalog.effect_to_redirect_id_[effect_id] = r_id;
                    if (!effect_name.empty()) catalog.effect_name_to_redirect_id_[effect_name] = r_id;
                    break;
                }
            }
        }
        return catalog;
    }

    const RedirectRecord* find_by_id(uint64_t id) const {
        auto it = redirects_by_id_.find(id);
        return it != redirects_by_id_.end() ? &it->second : nullptr;
    }

    const RedirectRecord* find_by_name(std::string_view name) const {
        auto it = redirects_by_name_.find(std::string(name));
        return it != redirects_by_name_.end() ? &it->second : nullptr;
    }

    const RedirectRecord* find_for_effect(uint64_t effect_id) const {
        auto it = effect_to_redirect_id_.find(effect_id);
        return it != effect_to_redirect_id_.end() ? find_by_id(it->second) : nullptr;
    }

    const RedirectRecord* find_for_effect_name(std::string_view name) const {
        auto it = effect_name_to_redirect_id_.find(std::string(name));
        return it != effect_name_to_redirect_id_.end() ? find_by_id(it->second) : nullptr;
    }

    bool empty() const { return redirects_by_id_.empty(); }
    size_t size() const { return redirects_by_id_.size(); }
    size_t redirects_count() const { return redirects_by_id_.size(); }
    size_t effects_count() const { return effect_to_redirect_id_.size(); }

private:
    static uint64_t parse_id(std::string_view text) {
        if (text.empty()) return 0;
        uint64_t val = 0;
        if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
        auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val, 16);
        return ec == std::errc{} ? val : 0;
    }

    std::map<uint64_t, RedirectRecord> redirects_by_id_;
    std::map<std::string, RedirectRecord> redirects_by_name_;
    std::map<uint64_t, uint64_t> effect_to_redirect_id_;
    std::map<std::string, uint64_t> effect_name_to_redirect_id_;
};

} // namespace aoc::abilities
