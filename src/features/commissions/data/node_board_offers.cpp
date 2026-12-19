#include "features/commissions/data/node_board_offers.h"

#include "items/biome.h"
#include "util/random_hex.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>
#include <utility>
#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

constexpr int64_t kMaxCount = std::numeric_limits<uint32_t>::max();

// The whole number under `key` of `object`, `fallback` where it has none. A value that is no integer, or lies outside
// lowest..highest, is a document it cannot read.
int64_t whole_number(const nlohmann::json& object, const char* key, int64_t fallback, int64_t lowest, int64_t highest,
                     const std::string& where) {
    const auto found = object.find(key);
    if (found == object.end()) return fallback;
    const std::string what = where + ": " + key;
    if (!found->is_number_integer()) throw std::runtime_error(what + " is not a whole number");
    const auto number = found->get<int64_t>();
    if (number < lowest || number > highest)
        throw std::runtime_error(what + " is " + std::to_string(number) + ", not from " + std::to_string(lowest) +
                                 " to " + std::to_string(highest));
    return number;
}

// SplitMix64's next value (Vigna's splitmix64.c, prng.di.unimi.it): `state` moves on by the golden-ratio step and the new
// state goes through aoc::util::splitmix64, the finalizer test_random_hex pins against that reference.
uint64_t next_splitmix64(uint64_t& state) {
    return aoc::util::splitmix64(state += 0x9E3779B97F4A7C15ULL);
}

// The seed of a board's draw for one refresh window: the t61 record, the node and the window's start in whole seconds
// (an int64, as its two's complement in a uint64), each folded in as `seed = splitmix64(seed ^ word)` from a seed of 0.
// Plain integer arithmetic, so every compiler and every server process gets the same seed for the same window.
uint64_t window_seed(uint64_t definition, uint64_t node, double refresh) {
    const int64_t seconds = std::llround(std::floor(refresh));
    uint64_t seed = 0;
    for (const uint64_t word : {definition, node, static_cast<uint64_t>(seconds)}) {
        uint64_t state = seed ^ word;
        seed = next_splitmix64(state);
    }
    return seed;
}

}  // namespace

NodeBoardOffers NodeBoardOffers::from_json(const nlohmann::json& document) {
    NodeBoardOffers catalog;
    const auto& definitions = document.at("definitions");
    if (!definitions.is_object()) throw std::runtime_error("definitions is not an object");
    for (const auto& [key, record] : definitions.items()) {
        const uint64_t definition = trade_record_id(key);
        Definition entry;
        entry.name = record.at("name").get<std::string>();
        entry.per_board = static_cast<uint32_t>(
            whole_number(record, "per_board", kDefaultPerBoard, 1, kMaxCount, entry.name));
        entry.refresh_minutes = static_cast<uint32_t>(
            whole_number(record, "refresh_minutes", kDefaultRefreshMinutes, 0, kMaxCount, entry.name));
        const auto rule = record.at("rule").get<std::string>();
        if (rule == "by_biome") {
            entry.rule = Rule::ByBiome;
            const auto& biomes = record.at("by_biome");
            if (!biomes.is_object()) throw std::runtime_error(entry.name + ": by_biome is not an object");
            for (const auto& [biome_text, quests] : biomes.items()) {
                const auto biome = aoc::items::biome_value(biome_text);
                if (!biome) throw std::runtime_error(entry.name + ": " + biome_text + " is not an EBiomeType");
                if (!quests.is_array())
                    throw std::runtime_error(entry.name + ": " + biome_text + " is not a list of quests");
                std::vector<uint64_t> list;
                std::set<uint64_t> listed;
                for (const auto& quest : quests) {
                    const auto text = quest.get<std::string>();
                    const uint64_t id = trade_record_id(text);
                    if (!listed.insert(id).second)
                        throw std::runtime_error(entry.name + ": " + biome_text + " lists " + text + " twice");
                    list.push_back(id);
                }
                if (!entry.by_biome.emplace(*biome, std::move(list)).second)
                    throw std::runtime_error(entry.name + ": " + biome_text + " is listed twice");
            }
        } else if (rule == "by_node") {
            entry.rule = Rule::ByNode;
            const auto& nodes = record.at("by_node");
            if (!nodes.is_object()) throw std::runtime_error(entry.name + ": by_node is not an object");
            for (const auto& [node_text, quests] : nodes.items()) {
                const uint64_t node = trade_record_id(node_text);
                if (!quests.is_array())
                    throw std::runtime_error(entry.name + ": " + node_text + " is not a list of quests");
                std::vector<NodeEntry> entries;
                std::set<uint64_t> listed;
                for (const auto& quest : quests) {
                    const auto text = quest.at("quest").get<std::string>();
                    const auto where = entry.name + ": " + node_text + " lists " + text;
                    NodeEntry offer;
                    offer.quest = trade_record_id(text);
                    offer.min_level = static_cast<uint8_t>(whole_number(quest, "min_level", 0, 0, kMaxLevel, where));
                    offer.max_level =
                        static_cast<uint8_t>(whole_number(quest, "max_level", kMaxLevel, 0, kMaxLevel, where));
                    if (offer.min_level > offer.max_level)
                        throw std::runtime_error(where + ": min_level " + std::to_string(offer.min_level) +
                                                 " is above max_level " + std::to_string(offer.max_level));
                    if (!listed.insert(offer.quest).second) throw std::runtime_error(where + " twice");
                    entries.push_back(offer);
                }
                if (!entry.by_node.emplace(node, std::move(entries)).second)
                    throw std::runtime_error(entry.name + ": " + node_text + " is listed twice");
            }
        } else if (rule != "none") {
            throw std::runtime_error(entry.name + ": a rule is by_biome, by_node or none, not " + rule);
        }
        if (!catalog.definitions_.emplace(definition, std::move(entry)).second)
            throw std::runtime_error(key + " is listed twice");
    }
    return catalog;
}

NodeBoardOffers NodeBoardOffers::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return NodeBoardOffers{};
    return from_json(nlohmann::json::parse(input));
}

std::string NodeBoardOffers::definition_name(uint64_t definition) const {
    const auto entry = definitions_.find(definition);
    if (entry == definitions_.end()) return {};
    return entry->second.name;
}

uint32_t NodeBoardOffers::per_board(uint64_t definition) const {
    const auto entry = definitions_.find(definition);
    if (entry == definitions_.end()) return kDefaultPerBoard;
    return entry->second.per_board;
}

uint32_t NodeBoardOffers::refresh_minutes(uint64_t definition) const {
    const auto entry = definitions_.find(definition);
    if (entry == definitions_.end()) return kDefaultRefreshMinutes;
    return entry->second.refresh_minutes;
}

std::vector<uint64_t> NodeBoardOffers::pool(uint64_t definition, uint64_t node, uint8_t level,
                                            std::optional<uint8_t> biome) const {
    const auto entry = definitions_.find(definition);
    if (entry == definitions_.end()) return {};
    const Definition& record = entry->second;
    if (record.rule == Rule::ByBiome) {
        if (!biome) return {};
        auto found = record.by_biome.find(*biome);
        // Sandsquall Highlands nodes (Aithanahr, Sunhaven; biome Highlands=21) have no separate retail
        // Biome.Highlands artisan commission tag and use the Desert artisan commission pool (#1988).
        if (found == record.by_biome.end()) {
            const auto highlands = aoc::items::biome_value("Highlands");
            const auto desert = aoc::items::biome_value("Desert");
            if (highlands && desert && *biome == *highlands) {
                found = record.by_biome.find(*desert);
            }
        }
        if (found == record.by_biome.end()) return {};
        return found->second;
    }
    std::vector<uint64_t> quests;
    if (record.rule == Rule::ByNode) {
        const auto found = record.by_node.find(node);
        if (found == record.by_node.end()) return quests;
        for (const auto& offer : found->second)
            if (offer.min_level <= level && level <= offer.max_level) quests.push_back(offer.quest);
    }
    return quests;
}

std::vector<NodeBoardOffers::Placement> NodeBoardOffers::placements(uint64_t quest) const {
    std::vector<Placement> found;
    for (const auto& [definition, record] : definitions_) {
        for (const auto& [biome, quests] : record.by_biome)
            if (std::find(quests.begin(), quests.end(), quest) != quests.end()) {
                found.push_back({definition, 0});
                break;
            }
        for (const auto& [node, entries] : record.by_node)
            for (const auto& offer : entries)
                if (offer.quest == quest) found.push_back({definition, node});
    }
    return found;
}

std::vector<uint64_t> NodeBoardOffers::draw_offers(const std::vector<uint64_t>& candidates, uint64_t seed,
                                                   size_t count) {
    if (count >= candidates.size()) return candidates;
    // A partial Fisher-Yates over the indices: step i swaps a place chosen from i to the last into i, so the first
    // `count` places hold a draw without repeats.
    std::vector<size_t> order(candidates.size());
    std::iota(order.begin(), order.end(), size_t{0});
    uint64_t state = seed;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t left = candidates.size() - i;
        const size_t chosen = i + static_cast<size_t>(next_splitmix64(state) % left);
        std::swap(order[i], order[chosen]);
    }
    // The drawn go back in the candidates' order.
    std::vector<char> drawn(candidates.size(), 0);
    for (size_t i = 0; i < count; ++i) drawn[order[i]] = 1;
    std::vector<uint64_t> quests;
    quests.reserve(count);
    for (size_t i = 0; i < candidates.size(); ++i)
        if (drawn[i]) quests.push_back(candidates[i]);
    return quests;
}

std::vector<uint64_t> NodeBoardOffers::list(uint64_t definition, uint64_t node, uint8_t level,
                                            std::optional<uint8_t> biome, double refresh) const {
    return draw_offers(pool(definition, node, level, biome), window_seed(definition, node, refresh),
                       per_board(definition));
}

}  // namespace aoc::world
