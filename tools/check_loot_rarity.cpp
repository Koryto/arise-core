// Test driver for check_loot_rarity.py; not linked into the server.
// Quality expectations come from exhaustive archived ItemVariation expressions.
#include "items/creature_loot.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

using Json = nlohmann::json;
using namespace aoc;
using Counts = std::array<double, 7>;

namespace {
Json read(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("missing " + path);
    return Json::parse(in);
}
uint64_t id(const std::string& value) { return std::stoull(value, nullptr, 16); }
items::CreatureLootSubject make_subject(int rank) {
    items::CreatureLootSubject value;
    value.level = 1;
    value.elite_rank = rank;
    return value;
}
items::CreatureLooter make_looter(int level) {
    items::CreatureLooter value;
    value.level = level;
    return value;
}

// Independent inclusive-curve mapping, from exported item records. No call to
// ItemDefinitionCatalog::rarity() in the reference selection/quality oracle.
unsigned rarity(const Json& definition, uint32_t quality) {
    const auto low = std::min(definition.at("rarity_min").get<unsigned>(), definition.at("rarity_max").get<unsigned>());
    const auto high = std::max(definition.at("rarity_min").get<unsigned>(), definition.at("rarity_max").get<unsigned>());
    unsigned tier = low;
    if (definition.contains("quality_thresholds") && !definition.at("quality_thresholds").is_null()) {
        const auto& curve = definition.at("quality_thresholds");
        tier = 0;
        for (unsigned i = 0; i < 6; ++i)
            if (quality >= curve.at(2*i).get<double>() && quality <= curve.at(2*i+1).get<double>()) { tier = i; break; }
        if (quality >= curve.at(12).get<double>()) tier = 6;
    }
    return std::clamp(tier, low, high);
}

struct QualityDraw {
    std::vector<uint32_t> qualities;
    std::discrete_distribution<size_t> distribution;
    explicit QualityDraw(const Json& pmf) {
        std::vector<double> probabilities;
        for (const auto& [quality, probability] : pmf.items()) {
            qualities.push_back(static_cast<uint32_t>(std::stoul(quality)));
            probabilities.push_back(probability.get<double>());
        }
        distribution = std::discrete_distribution<size_t>(probabilities.begin(), probabilities.end());
    }
    uint32_t draw(std::mt19937_64& dice) { return qualities.at(distribution(dice)); }
};

// Independent traversal/selection implementation for the audit only. The
// non-quality expression evaluator is shared deliberately (see script/report).
struct ReferenceRoller {
    const std::map<uint64_t, Json>& tables;
    const std::map<uint64_t, Json>& definitions;
    std::map<uint64_t, QualityDraw>& variations;
    items::MobLootContext& context;
    std::mt19937_64& dice;
    double eval(const std::string& expression) { return stats::evaluate(expression, context); }
    bool gate(const std::string& expression) {
        if (expression.empty()) return true;
        try { return eval(expression) != 0; } catch (const stats::ExpressionError&) { return false; }
    }
    std::vector<size_t> choose(std::string_view mode, size_t count, const std::vector<int64_t>& weights,
                               const std::vector<std::string>& expression_weights, const std::vector<std::string>& percentages,
                               int32_t number) {
        std::vector<size_t> chosen;
        if (!count) return chosen;
        if (mode == "All") {
            for (size_t i = 0; i < count; ++i) chosen.push_back(i);
        } else if (mode == "PureRandom") {
            chosen.push_back(std::uniform_int_distribution<size_t>(0, count - 1)(dice));
        } else if (mode == "PerElementWeightedRandom" || mode == "PerElementWeightedExpressionRandom") {
            std::vector<double> chances;
            try {
                if (mode == "PerElementWeightedRandom")
                    for (auto weight : weights) chances.push_back(static_cast<double>(std::max<int64_t>(0, weight)));
                else for (const auto& expression : expression_weights)
                    chances.push_back(static_cast<double>(std::max<long>(0, std::lround(eval(expression)))));
            } catch (const stats::ExpressionError&) { return {}; }
            if (chances.size() < count || std::accumulate(chances.begin(), chances.end(), 0.0) <= 0) return {};
            const auto index = std::discrete_distribution<size_t>(chances.begin(), chances.end())(dice);
            if (index < count) chosen.push_back(index); // extra weight is a null reward
        } else if (mode == "RollEachByPercent") {
            for (size_t i = 0; i < count && i < percentages.size(); ++i) {
                try {
                    const double chance = std::clamp(eval(percentages[i]), 0.0, 1.0);
                    if (std::bernoulli_distribution(chance)(dice)) chosen.push_back(i);
                } catch (const stats::ExpressionError&) {}
            }
        } else if (mode == "SelectNRandom") {
            std::vector<size_t> candidates(count);
            std::iota(candidates.begin(), candidates.end(), 0);
            std::shuffle(candidates.begin(), candidates.end(), dice);
            for (int32_t i = 0; i < number && static_cast<size_t>(i) < count; ++i) chosen.push_back(candidates[i]);
        } else if (mode != "None") throw std::runtime_error("Unsupported reference selection");
        return chosen;
    }
    void roll(uint64_t table_id, Counts& out, int depth = 0) {
        if (!table_id) return;
        const auto& table = tables.at(table_id);
        if (!gate(table.at("predicate"))) return;
        for (const auto& container : table.at("containers")) {
            if (!gate(container.at("grant_predicate"))) continue;
            for (auto selected : choose(container.at("selection").get<std::string>(), container.at("rewards").size(), container.at("weights"),
                                        container.at("expression_weights"), container.at("percentages"), container.at("number_to_select"))) {
                for (const auto& item : container.at("rewards").at(selected).at("items")) {
                    const uint64_t item_id = item.at("item_id").is_null() ? 0 : id(item.at("item_id"));
                    const uint64_t variation_id = item.contains("variation") ? id(item.at("variation")) : 0;
                    const auto expression = item.at("quantity").get<std::string>();
                    double quantity = 0;
                    try { quantity = eval(expression.empty() ? "1" : expression); }
                    catch (const stats::ExpressionError&) { continue; }
                    if (quantity < 1 || !item_id) continue;
                    const auto n = static_cast<uint32_t>(std::min(quantity, 1e6));
                    const auto definition = definitions.find(item_id);
                    // Unknown records are counted as Common and separately
                    // recorded by the production support check below.
                    const auto quality = [&]() {
                        if (const auto v = variations.find(variation_id); v != variations.end()) return v->second.draw(dice);
                        if (definition != definitions.end()) return static_cast<uint32_t>(std::max(1, definition->second.at("default_quality").get<int>()));
                        return 1u;
                    };
                    const auto count = [&](uint32_t q, uint32_t units) {
                        out[definition == definitions.end() ? 0 : rarity(definition->second, q)] += units;
                    };
                    if (item.at("prioritize_quality").get<bool>()) count(quality(), n);
                    else for (uint32_t i = 0; i < n; ++i) count(quality(), 1);
                }
            }
        }
        // Diagnostic guard only, not a retail recursion limit. The exported
        // tables must terminate before this or the audit fails closed.
        if (depth >= 32) throw std::runtime_error("Reference recursion guard reached");
        for (auto selected : choose(table.at("subtable_selection").get<std::string>(), table.at("subtables").size(), table.at("subtable_weights"),
                                    table.at("subtable_expression_weights"), table.at("subtable_percentages"), table.at("subtables_to_select"))) {
            const auto& subtable = table.at("subtables").at(selected);
            roll(subtable.is_null() ? 0 : id(subtable), out, depth + 1);
        }
    }
};

struct BoundaryContext : items::MobLootContext {
    int64_t low, high, forced;
    BoundaryContext(std::mt19937_64& dice, int rank, int64_t lo, int64_t hi, int64_t draw)
        : MobLootContext(dice, nullptr, make_subject(rank), make_looter(1)), low(lo), high(hi), forced(draw) {}
    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (function == "RandIntRange") {
            const auto a = static_cast<int64_t>(arguments.at(0).number);
            const auto b = static_cast<int64_t>(arguments.at(1).number);
            return static_cast<float>(a == low && b == high ? forced : a);
        }
        return MobLootContext::call(function, arguments);
    }
};

Json synthetic(const Json& variations, const std::string& variation, uint64_t item_id) {
    return {{"variations", variations}, {"tables", {{"0x1", {
        {"name", "quality variation probe"}, {"subtable_selection", "None"},
        {"containers", Json::array({{{"selection", "All"}, {"rewards", Json::array({{
            {"items", Json::array({{{"item_id", fmt::format("{:#x}", item_id)}, {"name", "quality probe"},
                                     {"quantity", "1"}, {"variation", variation}}})}
        }})}}})}
    }}}}};
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 7) throw std::runtime_error("repo oracle output rolls samples seed required");
    const std::string root = argv[1];
    const auto oracle = read(argv[2]);
    const uint64_t rolls = std::stoull(argv[4]), samples = std::stoull(argv[5]), seed = std::stoull(argv[6]);
    auto raw_definitions = read(root + "/design/starting-item-definitions.json");
    auto definitions = items::ItemDefinitionCatalog::from_json(raw_definitions);
    auto full_definitions = read(root + "/design/item-definitions.json");
    definitions.merge(items::ItemDefinitionCatalog::from_json(full_definitions));
    std::map<uint64_t, Json> raw_items;
    for (const auto& item : raw_definitions.at("items")) raw_items.emplace(id(item.at("item_id")), item);
    for (const auto& item : full_definitions.at("items")) raw_items.emplace(id(item.at("item_id")), item);
    const auto design = stats::StatDesignData::load({root + "/design/stat-definitions.json", root + "/design/stat-initializers.json",
        root + "/design/stat-equations.json", root + "/design/stat-curves.json", root + "/design/stat-formulas.json"});
    Json result = {{"tables", Json::array()}, {"variations", Json::array()}, {"boundary_failures", Json::array()},
                   {"structural_failures", Json::array()}, {"rarity_failures", Json::array()}, {"boundary_checks", 0}, {"rarity_checks", 0}};
    uint64_t rarity_checks = 0;
    uint64_t probe_item = 0;
    for (const auto& [item_id, item] : raw_items) {
        if (item.at("rarity_min") == 0 && item.at("rarity_max") == 6 && item.contains("quality_thresholds") && !probe_item) probe_item = item_id;
        for (uint32_t quality = 0; quality <= 120; ++quality) {
            ++rarity_checks;
            if (definitions.rarity(item_id, quality) != rarity(item, quality))
                result["rarity_failures"].push_back(fmt::format("{:#x} quality {} mapping mismatch", item_id, quality));
        }
    }
    if (!probe_item) throw std::runtime_error("Need unrestricted Common..Artifact probe item");
    result["rarity_checks"] = rarity_checks;
    const auto mob = read(root + "/design/creature-loot.json");
    for (const auto& [variation, row] : oracle.items()) {
        const auto table = items::RewardTableCatalog::from_json(synthetic(mob.at("variations"), variation, probe_item));
        for (int rank : {0, 4}) {
            std::mt19937_64 dice(seed ^ id(variation) ^ static_cast<uint64_t>(rank));
            items::MobLootContext context(dice, nullptr, make_subject(rank), make_looter(1));
            items::LootRoller roller(table, &definitions, context);
            std::map<uint32_t, uint64_t> qualities;
            Counts tiers{};
            for (uint64_t i = 0; i < samples; ++i) {
                const auto roll = roller.roll(1);
                if (!roll.notes.empty() || roll.items.size() != 1) throw std::runtime_error("Variation probe failed");
                const auto q = roll.items[0].quality;
                ++qualities[q];
                ++tiers[definitions.rarity(probe_item, q)];
            }
            Json counts = Json::object();
            for (auto [q, n] : qualities) counts[std::to_string(q)] = n;
            result["variations"].push_back({{"id", variation}, {"name", row.at("name")}, {"rank", rank}, {"quality_counts", counts}, {"tiers", tiers}});
            const auto& expected = row.at("ranks").at(std::to_string(rank));
            for (const auto& boundary : expected.at("boundaries")) {
                const auto& span = expected.at("span");
                BoundaryContext forced(dice, rank, span.at(0), span.at(1), boundary.at("draw"));
                items::LootRoller forced_roller(table, &definitions, forced);
                const auto roll = forced_roller.roll(1);
                result["boundary_checks"] = result.at("boundary_checks").get<uint64_t>() + 1;
                if (!roll.notes.empty() || roll.items.size() != 1 || roll.items[0].quality != boundary.at("quality").get<uint32_t>())
                    result["boundary_failures"].push_back(fmt::format("{} rank {} draw {}", variation, rank, boundary.at("draw").get<int>()));
            }
            std::cerr << "variation " << row.at("name") << " rank " << rank << " done\n";
        }
    }
    for (const std::string source : {"reward-tables.json", "creature-loot.json"}) {
        const auto raw = read(root + "/design/" + source);
        std::map<uint64_t, Json> raw_tables;
        for (const auto& [key, table] : raw.at("tables").items()) raw_tables.emplace(id(key), table);
        const auto catalog = items::RewardTableCatalog::from_json(raw);
        if (catalog.size() != raw.at("tables").size()) throw std::runtime_error("Table count changed in loader");
        size_t progress = 0;
        for (const auto& [table_id, table] : catalog.all()) {
            const auto& raw_table = raw.at("tables").at(fmt::format("{:#x}", table_id));
            if (table.subtables.size() != raw_table.at("subtables").size() || table.containers.size() != raw_table.at("containers").size())
                result["structural_failures"].push_back(table.name + " loader truncated table");
            for (size_t c = 0; c < table.containers.size(); ++c) {
                const auto& entry = raw_table.at("containers").at(c);
                if (table.containers[c].rewards.size() != entry.at("rewards").size() || table.containers[c].weights != entry.at("weights").get<std::vector<int64_t>>())
                    result["structural_failures"].push_back(table.name + " loader truncated rewards/weights");
            }
            const int level = std::array<int, 7>{1, 5, 10, 15, 20, 25, 29}[table_id % 7];
            const int rank = (table_id % 2) ? 4 : 0;
            items::CreatureLootSubject subject;
            subject.level = level; subject.elite_rank = rank; subject.max_health = 100;
            subject.biome = items::biome_value("Riverlands");
            std::mt19937_64 actual_dice(seed ^ table_id), reference_dice(seed ^ table_id ^ 0x9e3779b97f4a7c15ULL);
            items::MobLootContext actual_context(actual_dice, &design, subject, make_looter(level));
            items::MobLootContext reference_context(reference_dice, &design, subject, make_looter(level));
            items::LootRoller production(catalog, &definitions, actual_context);
            std::map<uint64_t, QualityDraw> draws;
            for (const auto& [variation, variation_row] : raw.at("variations").items()) {
                (void)variation_row;
                draws.emplace(id(variation), QualityDraw(oracle.at(variation).at("ranks").at(std::to_string(rank)).at("pmf")));
            }
            ReferenceRoller reference{raw_tables, raw_items, draws, reference_context, reference_dice};
            Counts actual{}, expected{}, actual_squares{}, expected_squares{};
            std::set<std::string> notes;
            for (uint64_t i = 0; i < rolls; ++i) {
                Counts a{}, r{};
                const auto roll = production.roll(table_id);
                for (const auto& message : roll.notes) notes.insert(message);
                for (const auto& item : roll.items) {
                    if (!raw_items.contains(item.item_id)) notes.insert(fmt::format("unknown item {:#x}", item.item_id));
                    const auto tier = raw_items.contains(item.item_id) ? definitions.rarity(item.item_id, item.quality) : 0;
                    a[tier] += item.quantity;
                }
                reference.roll(table_id, r);
                for (size_t t = 0; t < 7; ++t) {
                    actual[t] += a[t]; expected[t] += r[t];
                    actual_squares[t] += a[t]*a[t]; expected_squares[t] += r[t]*r[t];
                }
            }
            result["tables"].push_back({{"source", source}, {"id", fmt::format("{:#x}", table_id)}, {"name", table.name},
                {"level", level}, {"rank", rank}, {"rolls", rolls}, {"actual", actual}, {"reference", expected},
                {"actual_squares", actual_squares}, {"reference_squares", expected_squares}, {"notes", notes}});
            if (++progress % 100 == 0) std::cerr << source << " " << progress << "/" << catalog.size() << " tables\n";
        }
    }
    std::ofstream output(argv[3]);
    if (!output) throw std::runtime_error("Cannot write results");
    output << result.dump(2) << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
