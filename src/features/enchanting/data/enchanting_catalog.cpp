#include "features/enchanting/data/enchanting_catalog.h"

#include "items/item_rarity.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::enchanting {

namespace {
using Json = nlohmann::json;

uint64_t id(const std::string& value) {
    if (value.size() < 3 || value.size() > 18 || value.compare(0, 2, "0x") != 0 ||
        value.find_first_not_of("0123456789abcdefABCDEF", 2) != std::string::npos)
        throw std::runtime_error("enchanting: invalid id " + value);
    return std::stoull(value, nullptr, 16);
}

uint64_t id(const Json& text) { return id(text.get<std::string>()); }

template <class T>
T integer(const Json& value, const char* field) {
    if (!value.is_number_integer()) throw std::runtime_error(std::string("enchanting: invalid ") + field);
    if (value.is_number_unsigned()) {
        const uint64_t number = value.get<uint64_t>();
        if (number > static_cast<uint64_t>(std::numeric_limits<T>::max()))
            throw std::runtime_error(std::string("enchanting: out of range ") + field);
        return static_cast<T>(number);
    }
    const int64_t number = value.get<int64_t>();
    if (number < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
        number > static_cast<int64_t>(std::numeric_limits<T>::max()))
        throw std::runtime_error(std::string("enchanting: out of range ") + field);
    return static_cast<T>(number);
}

float finite_float(const Json& value, const char* field) {
    if (!value.is_number()) throw std::runtime_error(std::string("enchanting: invalid ") + field);
    const double number = value.get<double>();
    if (!std::isfinite(number) || std::abs(number) > std::numeric_limits<float>::max())
        throw std::runtime_error(std::string("enchanting: out of range ") + field);
    return static_cast<float>(number);
}

/// The failure outcomes a level weighs and a scroll prevents, by the SDK's EEnchantmentResult names
/// (client type layout), which is how make_enchanting.py writes them.
EnchantmentResult failure_outcome(const std::string& name) {
    if (name == "FAILURE") return EnchantmentResult::Failure;
    if (name == "FAILURE_BREAK") return EnchantmentResult::FailureBreak;
    if (name == "FAILURE_LEVEL_LOSS") return EnchantmentResult::FailureLevelLoss;
    if (name == "FAILURE_LEVEL_LOSS_ALL") return EnchantmentResult::FailureLevelLossAll;
    throw std::runtime_error("enchanting: unknown failure outcome " + name);
}

template <class Map>
void insert_unique(Map& map, uint64_t key, typename Map::mapped_type value, const char* what) {
    if (!map.emplace(key, std::move(value)).second) throw std::runtime_error(std::string("enchanting: ") + what + " listed twice");
}

/// EItemRarity 0..5 (client type layout): the order a charm def's bonuses are written and read in.
static_assert(aoc::items::kRarityNames.size() == kCharmRarities, "one rarity name for each bonus of a charm def");

void read_rarities(const Json& doc) {
    const auto& rarities = doc.at("charm_rarities");
    if (rarities.size() != kCharmRarities) throw std::runtime_error("enchanting: the charm rarities are not Common to Legendary");
    for (std::size_t i = 0; i < kCharmRarities; ++i)
        if (rarities.at(i).get<std::string>() != aoc::items::kRarityNames[i]) throw std::runtime_error("enchanting: the charm rarities are not Common to Legendary");
}

void read_grades(const Json& doc, std::vector<EnchantmentGrade>& out) {
    for (const auto& e : doc.at("grades")) {
        EnchantmentGrade g;
        g.grade = integer<uint8_t>(e.at("grade"), "grade");
        g.name = e.at("name").get<std::string>();
        g.cost_multiplier = finite_float(e.at("cost_multiplier"), "cost_multiplier");
        if (static_cast<std::size_t>(g.grade) != out.size()) throw std::runtime_error("enchanting: the grades are not 0, 1, 2, ... in order");
        out.push_back(std::move(g));
    }
}

void read_levels(const Json& doc, std::vector<EnchantmentLevel>& out) {
    for (const auto& e : doc.at("levels")) {
        EnchantmentLevel level;
        level.target = integer<uint32_t>(e.at("target"), "target");
        if (level.target != out.size() + 1) throw std::runtime_error("enchanting: the levels are not targets 1, 2, 3, ... in order");
        level.success_chance = finite_float(e.at("success_chance"), "success_chance");
        for (const auto& f : e.at("failure"))
            level.failure.push_back({failure_outcome(f.at(0).get<std::string>()), finite_float(f.at(1), "failure weight")});
        level.primary_stat_increase = finite_float(e.at("primary_stat_increase"), "primary_stat_increase");
        out.push_back(std::move(level));
    }
}

void read_item_defs(const Json& doc, std::map<uint64_t, EnchantmentItemDef>& out) {
    for (const auto& e : doc.at("item_defs")) {
        EnchantmentItemDef d;
        d.id = id(e.at("id"));
        d.name = e.at("name").get<std::string>();
        d.base_cost = integer<int64_t>(e.at("base_cost"), "base_cost");
        insert_unique(out, d.id, d, "item def");
    }
}

void read_scroll_defs(const Json& doc, std::map<uint64_t, EnchantmentScrollDef>& out) {
    for (const auto& e : doc.at("scroll_defs")) {
        EnchantmentScrollDef d;
        d.id = id(e.at("id"));
        d.name = e.at("name").get<std::string>();
        d.cost_reduction = finite_float(e.at("cost_reduction"), "cost_reduction");
        d.level_increase = integer<int32_t>(e.at("level_increase"), "level_increase");
        d.success_chance_bonus = finite_float(e.at("success_chance_bonus"), "success_chance_bonus");
        for (const auto& p : e.at("prevents")) d.prevents.push_back(failure_outcome(p.get<std::string>()));
        insert_unique(out, d.id, d, "scroll def");
    }
}

void read_charm_defs(const Json& doc, std::map<uint64_t, EnchantmentCharmDef>& out) {
    for (const auto& e : doc.at("charm_defs")) {
        EnchantmentCharmDef d;
        d.id = id(e.at("id"));
        d.name = e.at("name").get<std::string>();
        const auto& bonus = e.at("success_chance_bonus");
        if (bonus.size() != kCharmRarities) throw std::runtime_error("enchanting: a charm def does not list one bonus per rarity");
        for (std::size_t i = 0; i < kCharmRarities; ++i)
            d.success_chance_bonus[i] = finite_float(bonus.at(i), "success_chance_bonus");
        insert_unique(out, d.id, d, "charm def");
    }
}

/// The items, each checked against the tables it names: a def or a grade the file does not list is a broken file.
void read_items(const Json& doc, const std::vector<EnchantmentGrade>& grades, const std::map<uint64_t, EnchantmentItemDef>& item_defs,
                const std::map<uint64_t, EnchantmentScrollDef>& scroll_defs, const std::map<uint64_t, EnchantmentCharmDef>& charm_defs,
                std::map<uint64_t, EnchantingItem>& out) {
    for (const auto& entry : doc.at("items").items()) {
        const auto& e = entry.value();
        EnchantingItem item;
        item.name = e.at("name").get<std::string>();
        item.grade = integer<uint8_t>(e.at("grade"), "grade");
        if (static_cast<std::size_t>(item.grade) >= grades.size())
            throw std::runtime_error("enchanting: " + item.name + " has a grade the file gives no multiplier");
        item.item_def = e.contains("def") ? id(e.at("def")) : 0;
        item.scroll_def = e.contains("scroll") ? id(e.at("scroll")) : 0;
        item.charm_def = e.contains("charm") ? id(e.at("charm")) : 0;
        if (item.item_def == 0 && item.scroll_def == 0 && item.charm_def == 0) throw std::runtime_error("enchanting: " + item.name + " names no def");
        if (item.item_def != 0 && item_defs.count(item.item_def) == 0)
            throw std::runtime_error("enchanting: " + item.name + " names an item def that is not listed");
        if (item.scroll_def != 0 && scroll_defs.count(item.scroll_def) == 0)
            throw std::runtime_error("enchanting: " + item.name + " names a scroll def that is not listed");
        if (item.charm_def != 0 && charm_defs.count(item.charm_def) == 0)
            throw std::runtime_error("enchanting: " + item.name + " names a charm def that is not listed");
        item.equippable = e.at("equippable").get<bool>();
        item.blacklisted = e.at("blacklisted").get<bool>();
        item.no_stat_bonus = e.at("no_stat_bonus").get<bool>();
        insert_unique(out, id(entry.key()), std::move(item), "item");
    }
}
}  // namespace

EnchantingCatalog EnchantingCatalog::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

std::optional<EnchantingCatalog> EnchantingCatalog::load_if_present(const std::string& path) {
    if (!std::filesystem::exists(path)) return std::nullopt;
    return load(path);
}

EnchantingCatalog EnchantingCatalog::from_json(const std::string& text) {
    try {
        const auto doc = Json::parse(text);
        if (doc.at("schema").get<std::string>() != "enchanting/1") throw std::runtime_error("enchanting: unknown schema");
        read_rarities(doc);
        EnchantingCatalog catalog;
        read_grades(doc, catalog.grades_);
        read_levels(doc, catalog.levels_);
        read_item_defs(doc, catalog.item_defs_);
        read_scroll_defs(doc, catalog.scroll_defs_);
        read_charm_defs(doc, catalog.charm_defs_);
        read_items(doc, catalog.grades_, catalog.item_defs_, catalog.scroll_defs_, catalog.charm_defs_, catalog.items_);
        const auto& stats = doc.at("stats");
        catalog.max_durability_stat_ = id(stats.at("max_durability").at("id"));
        if (catalog.max_durability_stat_ == 0) throw std::runtime_error("enchanting: no maximum durability stat");
        for (const auto& s : stats.at("percent")) catalog.percent_stats_.insert(id(s.at("id")));
        return catalog;
    } catch (const std::exception& error) {
        const std::string message = error.what();
        if (message.compare(0, 12, "enchanting: ") == 0) throw;
        throw std::runtime_error("enchanting: " + message);
    }
}

const EnchantmentLevel* EnchantingCatalog::level(uint32_t target) const {
    if (target == 0 || target > levels_.size()) return nullptr;
    return &levels_[target - 1];
}

const EnchantingItem* EnchantingCatalog::item(uint64_t item_id) const {
    const auto it = items_.find(item_id);
    return it == items_.end() ? nullptr : &it->second;
}

const EnchantmentItemDef* EnchantingCatalog::item_def(uint64_t def_id) const {
    const auto it = item_defs_.find(def_id);
    return it == item_defs_.end() ? nullptr : &it->second;
}

const EnchantmentScrollDef* EnchantingCatalog::scroll_def(uint64_t def_id) const {
    const auto it = scroll_defs_.find(def_id);
    return it == scroll_defs_.end() ? nullptr : &it->second;
}

const EnchantmentCharmDef* EnchantingCatalog::charm_def(uint64_t def_id) const {
    const auto it = charm_defs_.find(def_id);
    return it == charm_defs_.end() ? nullptr : &it->second;
}

std::optional<float> EnchantingCatalog::grade_multiplier(uint8_t grade) const {
    if (static_cast<std::size_t>(grade) >= grades_.size()) return std::nullopt;
    return grades_[grade].cost_multiplier;
}

}  // namespace aoc::enchanting
