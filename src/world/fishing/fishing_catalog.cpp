// FishingCatalog's reader (fishing_catalog.h, docs/fishing.md "Design data").
#include "world/fishing/fishing_catalog.h"

#include <cctype>
#include <fstream>
#include <stdexcept>

namespace aoc::world::fishing {

namespace {

// "0x..." -> the id; the generator writes every id this way (16 hex digits for a record id, fewer for a
// leveling type or a certification).
uint64_t id_of(const nlohmann::json& value, const char* what) {
    if (!value.is_string()) throw std::runtime_error(std::string("design/fishing.json: ") + what + " is not an id");
    const auto text = value.get<std::string>();
    if (text.size() < 3 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
        throw std::runtime_error(std::string("design/fishing.json: ") + what + " \"" + text + "\" is not 0x...");
    try {
        return std::stoull(text.substr(2), nullptr, 16);
    } catch (const std::exception&) {
        throw std::runtime_error(std::string("design/fishing.json: ") + what + " \"" + text + "\" is not hex");
    }
}
uint64_t optional_id(const nlohmann::json& entry, const char* key) {
    if (!entry.contains(key) || entry.at(key).is_null()) return 0;
    return id_of(entry.at(key), key);
}
std::string optional_text(const nlohmann::json& entry, const char* key) {
    if (!entry.contains(key) || !entry.at(key).is_string()) return {};
    return entry.at(key).get<std::string>();
}

}  // namespace

FishingCatalog FishingCatalog::load(const std::filesystem::path& file) {
    std::ifstream input(file);
    if (!input) throw std::runtime_error(file.string() + " is missing");
    nlohmann::json document;
    try {
        input >> document;
    } catch (const std::exception& ex) {
        throw std::runtime_error(file.string() + " is not JSON: " + ex.what());
    }
    return parse(document);
}

FishingCatalog FishingCatalog::parse(const nlohmann::json& document) {
    if (!document.is_object() || document.value("schema", std::string{}) != "fishing/1")
        throw std::runtime_error("design/fishing.json: schema is not \"fishing/1\"");
    FishingCatalog c;
    c.source_ = optional_text(document, "source");

    const auto& ability = document.at("ability");
    c.ability_id_ = id_of(ability.at("ability_id"), "ability.ability_id");
    c.buff_effect_id_ = id_of(ability.at("buff_effect_id"), "ability.buff_effect_id");
    c.buff_name_ = optional_text(ability, "buff_name");
    c.montage_ = optional_text(ability, "montage");
    c.reel_seconds_ = ability.value("reel_seconds", 0.0);
    for (const auto& [name, at] : ability.at("sections").items()) {
        if (!at.is_number()) throw std::runtime_error("design/fishing.json: section " + name + " is not a number");
        c.sections_[name] = at.get<double>();
    }
    if (ability.contains("conditions") && ability.at("conditions").is_object())
        for (const auto& [key, entry] : ability.at("conditions").items()) {
            FishingCondition condition;
            condition.record = optional_text(entry, "record");
            condition.name = optional_text(entry, "name");
            condition.expression = optional_text(entry, "expression");
            condition.anim_branch = optional_text(entry, "anim_branch");
            condition.anim_branch_name = optional_text(entry, "anim_branch_name");
            condition.section = optional_text(entry, "section");
            c.conditions_[key] = std::move(condition);
        }
    if (ability.contains("montage_variants") && ability.at("montage_variants").is_array())
        for (const auto& v : ability.at("montage_variants"))
            c.variants_.emplace_back(optional_text(v, "requirement"), optional_text(v, "section"));

    for (const auto& entry : document.at("interactions")) {
        FishingInteraction i;
        i.id = id_of(entry.at("interaction_id"), "interaction_id");
        i.name = optional_text(entry, "name");
        i.region = optional_text(entry, "region");
        i.water = optional_text(entry, "water");
        i.reward_table_id = optional_id(entry, "reward_table_id");
        i.base_duration = entry.value("base_gathering_duration", 0.0);
        i.duration_formula = optional_text(entry, "gathering_duration_formula");
        i.durability_loss_formula = optional_text(entry, "durability_loss_formula");
        i.certification_id = optional_id(entry, "certification_id");
        i.tool_slot = entry.value("tool_slot", 0);
        c.interactions_[i.id] = std::move(i);
    }

    for (const auto& [code, entry] : document.at("regions").items()) {
        FishingRegion r;
        r.code = code;
        r.name = optional_text(entry, "name");
        r.lakes = optional_id(entry, "lakes");
        r.rivers = optional_id(entry, "rivers");
        r.interaction = optional_id(entry, "interaction");
        // null where a region has one water only; nlohmann's value() would throw on the null.
        r.lakes_rivers_same_table = entry.contains("lakes_rivers_same_table")
            && entry.at("lakes_rivers_same_table").is_boolean() && entry.at("lakes_rivers_same_table").get<bool>();
        if (entry.contains("tiers") && entry.at("tiers").is_array())
            for (const auto& t : entry.at("tiers")) {
                FishingTier tier;
                tier.table = optional_text(t, "table");
                tier.table_id = optional_id(t, "table_id");
                if (t.contains("certification_at_least") && t.at("certification_at_least").is_number_integer())
                    tier.certification_at_least = t.at("certification_at_least").get<int>();
                if (t.contains("rod_tier") && t.at("rod_tier").is_number_integer())
                    tier.rod_tier = t.at("rod_tier").get<int>();
                for (const auto& e : t.value("entries", nlohmann::json::array())) {
                    FishingCatch entry_out;
                    entry_out.weight = e.value("weight", 0.0);
                    entry_out.nothing = e.contains("nothing") && e.at("nothing").is_boolean() && e.at("nothing").get<bool>();
                    entry_out.table = optional_text(e, "table");
                    entry_out.table_id = optional_id(e, "table_id");
                    for (const auto& item : e.value("items", nlohmann::json::array()))
                        entry_out.items.emplace_back(id_of(item.at("item_id"), "item_id"), optional_text(item, "name"));
                    tier.entries.push_back(std::move(entry_out));
                }
                r.tiers.push_back(std::move(tier));
            }
        c.regions_[code] = std::move(r);
    }

    for (const auto& [key, entry] : document.at("zoi_regions").items()) {
        FishingZoi z;
        z.id = id_of(nlohmann::json(key), "zoi id");
        z.name = optional_text(entry, "name");
        z.region = optional_text(entry, "region");
        z.why = optional_text(entry, "why");
        c.zois_[z.id] = std::move(z);
    }

    for (const auto& entry : document.at("rods")) {
        FishingRod rod;
        rod.item_id = id_of(entry.at("item_id"), "rod item_id");
        rod.name = optional_text(entry, "name");
        rod.display_name = optional_text(entry, "display_name");
        rod.level = entry.value("level", 0);
        rod.certification_tier = entry.value("certification_tier", 0);
        rod.tier_from_cachedb = optional_text(entry, "tier_source") == "cachedb";
        if (entry.contains("sport_power") && entry.at("sport_power").is_number())
            rod.sport_power = entry.at("sport_power").get<double>();
        if (entry.contains("max_durability") && entry.at("max_durability").is_array())
            for (const auto& d : entry.at("max_durability"))
                if (d.is_number()) rod.max_durability.push_back(d.get<double>());
        c.rod_index_[rod.item_id] = c.rods_.size();
        c.rods_.push_back(std::move(rod));
    }

    if (c.interactions_.empty()) throw std::runtime_error("design/fishing.json names no interaction");
    for (const auto* needed : {"LoopEnd", "CastFail", "AbilityEnd"})
        if (!c.sections_.count(needed))
            throw std::runtime_error(std::string("design/fishing.json: no montage section ") + needed);
    return c;
}

const FishingInteraction* FishingCatalog::interaction(uint64_t id) const {
    const auto it = interactions_.find(id);
    return it == interactions_.end() ? nullptr : &it->second;
}

const FishingInteraction* FishingCatalog::interaction_for(std::string_view region_code, std::string_view water) const {
    const auto* r = region(region_code);
    if (!r) return nullptr;
    const auto first = water == "Rivers" ? r->rivers : r->lakes;
    const auto other = water == "Rivers" ? r->lakes : r->rivers;
    if (const auto* found = interaction(first)) return found;
    if (const auto* found = interaction(other)) return found;
    return interaction(r->interaction);
}

const FishingRegion* FishingCatalog::region(std::string_view code) const {
    const auto it = regions_.find(std::string(code));
    return it == regions_.end() ? nullptr : &it->second;
}

std::string FishingCatalog::region_name(std::string_view code) const {
    if (code == "OCEAN") return "the open sea";
    const auto* r = region(code);
    return r && !r->name.empty() ? r->name : std::string(code);
}

const FishingZoi* FishingCatalog::zoi(uint64_t zoi_id) const {
    const auto it = zois_.find(zoi_id);
    return it == zois_.end() ? nullptr : &it->second;
}

const FishingRod* FishingCatalog::rod(uint64_t item_id) const {
    const auto it = rod_index_.find(item_id);
    return it == rod_index_.end() ? nullptr : &rods_[it->second];
}

int FishingCatalog::tier_from_name(std::string_view rod_name) {
    const auto at = rod_name.find("_Pole_T");
    if (at == std::string_view::npos || at + 7 >= rod_name.size()) return 0;
    const char digit = rod_name[at + 7];
    if (!std::isdigit(static_cast<unsigned char>(digit))) return 0;
    const int tier = digit - '0' - 1;
    return tier < 0 ? 0 : tier;
}

float FishingCatalog::section(std::string_view name) const {
    const auto it = sections_.find(std::string(name));
    if (it == sections_.end()) throw std::runtime_error("design/fishing.json: no montage section " + std::string(name));
    return static_cast<float>(it->second);
}

}  // namespace aoc::world::fishing
