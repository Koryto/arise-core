#pragma once
// The reward tables a loot box rolls, and the roll itself
// (design/reward-tables.json, design generator;
// docs/crafting.md, "Consumables and reward chests").
//
// A reward table (CacheDB t255) holds containers of rewards and a list of
// sub-tables. The rules are the client's own, read out of CL439850 by the
// 2026-09-30 research (design generator, the roller at
// protocol-ref and RollSingleReward at protocol-ref):
//
//   * a table rolls its containers first, then its sub-tables; nesting stops
//     at depth 20
//   * All grants every entry; None grants nothing
//   * PerElementWeightedRandom picks ONE entry: r uniform in 1..sum of the
//     weights, the first entry whose running sum reaches r (protocol-ref).
//     Fewer weights than entries rolls nothing; an index past the entries
//     (more weights than entries) grants nothing. NumberToSelect is not read.
//   * PureRandom picks ONE entry uniformly and ignores the weights
//     (floor(u * n), protocol-ref)
//   * SelectNRandom draws NumberToSelect times: r in [0, remaining), entry r
//     granted -- the draw is the entry's index, not a position in what is
//     left -- and the value r taken out of the index list
//   * RollEachByPercent grants entry i when a roll in [0, 1) is at most its
//     percentage, clamped to [0, 1]
//   * an item's Quantity is an expression (RandIntRange is inclusive); its
//     quality is its variation's Quality expression, or the item's
//     DefaultQuality without one. With bPrioritizeQuality false each of the
//     Quantity instances rolls its own quality; equal results are merged into
//     stacks afterwards.
//
// What a loot box then does with the roll is `loot_box_refusal`'s.
#include "items/item_definition_catalog.h"
#include "stats/stat_expression.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

namespace aoc::items {

enum class RewardSelection {
    None, All, PerElementWeightedRandom, PerElementWeightedExpressionRandom, CurveWeightedRandom,
    PureRandom, SelectNRandom, RollEachByPercent, Unknown
};

inline RewardSelection reward_selection_of(std::string_view name) {
    if (name.empty() || name == "None") return RewardSelection::None;
    if (name == "All") return RewardSelection::All;
    if (name == "PerElementWeightedRandom") return RewardSelection::PerElementWeightedRandom;
    if (name == "PerElementWeightedExpressionRandom") return RewardSelection::PerElementWeightedExpressionRandom;
    if (name == "CurveWeightedRandom") return RewardSelection::CurveWeightedRandom;
    if (name == "PureRandom") return RewardSelection::PureRandom;
    if (name == "SelectNRandom") return RewardSelection::SelectNRandom;
    if (name == "RollEachByPercent") return RewardSelection::RollEachByPercent;
    return RewardSelection::Unknown;
}

struct RewardItemEntry {
    uint64_t item_id = 0;
    std::string name;
    std::string quantity = "1";      // an expression
    bool prioritize_quality = false;
    uint64_t variation = 0;          // a t174 item variation, 0 for none
};
struct RewardCurrencyEntry {
    uint64_t currency = 0;           // a t82 CurrencyDef
    std::string name;
    std::string amount;              // an expression
};
struct RewardExperienceEntry {
    std::string type;                // Adventuring, Weapon, NodeActivity, GuildActivity, Profession
    std::string value;               // an expression
    uint64_t profession = 0;         // a Profession line's t49 profession (design generator reward_table: type, value, context, profession); 0 for none
    uint64_t context = 0;            // the experience-context guid (the same export's context); 0 when the entry names none
};
/// One entry of a container: what it grants when it is chosen.
struct RewardEntry {
    std::vector<RewardItemEntry> items;
    std::vector<RewardCurrencyEntry> currencies;
    std::vector<RewardExperienceEntry> experience;
};
struct RewardContainer {
    std::string grant_predicate;
    RewardSelection selection = RewardSelection::None;
    std::string selection_name;
    int32_t number_to_select = 0;
    std::vector<int64_t> weights;
    std::vector<std::string> expression_weights, percentages;
    std::vector<RewardEntry> rewards;
};
struct RewardTable {
    uint64_t id = 0;
    std::string name, callout, predicate;
    std::vector<RewardContainer> containers;
    RewardSelection subtable_selection = RewardSelection::None;
    std::string subtable_selection_name;
    int32_t subtables_to_select = 0;
    std::vector<int64_t> subtable_weights;
    std::vector<std::string> subtable_expression_weights, subtable_percentages;
    std::vector<uint64_t> subtables;
};
struct ItemVariation {
    std::string name;
    std::string quality;             // an expression
};

class RewardTableCatalog {
public:
    /// Open_Lootbox's AoCOpenLootBox notify, seconds into its montage: when
    /// the box is opened (research/loot-boxes.json "montage").
    static constexpr double kOpenLootBoxNotify = 1.5774;

    static RewardTable parse_table(uint64_t table_id, const nlohmann::json& row) {
        RewardTable table;
        table.id = table_id;
        table.name = text(row, "name");
        table.callout = text(row, "callout");
        table.predicate = text(row, "predicate");
        for (const auto& c : row.value("containers", nlohmann::json::array())) {
            RewardContainer container;
            container.grant_predicate = text(c, "grant_predicate");
            container.selection_name = text(c, "selection");
            container.selection = reward_selection_of(container.selection_name);
            container.number_to_select = c.value("number_to_select", 0);
            for (const auto& w : c.value("weights", nlohmann::json::array())) container.weights.push_back(w.get<int64_t>());
            container.expression_weights = strings(c, "expression_weights");
            container.percentages = strings(c, "percentages");
            for (const auto& r : c.at("rewards")) container.rewards.push_back(entry(r));
            table.containers.push_back(std::move(container));
        }
        table.subtable_selection_name = text(row, "subtable_selection");
        table.subtable_selection = reward_selection_of(table.subtable_selection_name);
        table.subtables_to_select = row.value("subtables_to_select", 0);
        for (const auto& w : row.value("subtable_weights", nlohmann::json::array()))
            table.subtable_weights.push_back(w.get<int64_t>());
        table.subtable_expression_weights = strings(row, "subtable_expression_weights");
        table.subtable_percentages = strings(row, "subtable_percentages");
        // A null sub-table is kept, as id 0, and rolls nothing: 72
        // creature tables use one as the weighted "nothing" outcome
        // (Wolf_Misc is [null, Wolf_Misc_Animal, Droppings_M] at
        // 50/25/25), and dropping it would move every weight after it
        // onto the wrong table (design/creature-loot.json).
        for (const auto& s : row.value("subtables", nlohmann::json::array()))
            table.subtables.push_back(s.is_null() ? 0 : id(s));
        if (is_aela_goblin_trash_table(table.id) && !table.containers.empty())
            ensure_got_goblin_goods_entries(table.containers[0]);
        return table;
    }

    static RewardTableCatalog from_json(const nlohmann::json& document) {
        RewardTableCatalog catalog;
        for (const auto& [key, row] : document.at("tables").items()) {
            const uint64_t table_id = id(key);
            catalog.tables_[table_id] = parse_table(table_id, row);
        }
        // Bound, not temporaries: `items()` over a temporary hands back
        // references into something already destroyed.
        const auto variations = document.value("variations", nlohmann::json::object());
        for (const auto& [key, row] : variations.items())
            catalog.variations_[id(key)] = {text(row, "name"), text(row, "quality")};
        const auto currencies = document.value("currencies", nlohmann::json::object());
        for (const auto& [key, name] : currencies.items())
            catalog.currencies_[id(key)] = name.is_string() ? name.get<std::string>() : std::string{};
        return catalog;
    }

    bool empty() const { return tables_.empty(); }
    size_t size() const { return tables_.size(); }
    const std::map<uint64_t, RewardTable>& all() const { return tables_; }
    const RewardTable* find(uint64_t table) const {
        const auto it = tables_.find(table);
        return it == tables_.end() ? nullptr : &it->second;
    }
    const ItemVariation* variation(uint64_t id) const {
        const auto it = variations_.find(id);
        return it == variations_.end() ? nullptr : &it->second;
    }
    /// For the operator's design overrides (features/live_rates/data/design_overrides.h), which patch a chance, weight, quantity or
    /// quality text in place on the creature-loot copy a kill rolls (DesignLibrary::apply_design_overrides). Nothing derived is kept
    /// from these numbers: an expression is parsed by its text when it is rolled (stats::Parser::cached).
    RewardTable* mutable_find(uint64_t table) {
        const auto it = tables_.find(table);
        return it == tables_.end() ? nullptr : &it->second;
    }
    ItemVariation* mutable_variation(uint64_t id) {
        const auto it = variations_.find(id);
        return it == variations_.end() ? nullptr : &it->second;
    }
    /// Gives every reward of `item` in `table` that names no variation `variation` (a tuning's deliberate deviation,
    /// config/items-tuning.json `linked_creature_loot_tables` `item_variations`). Returns how many rewards of `item`
    /// carry `variation` afterwards (so setting it twice answers the same); 0 for a table or variation the catalog does
    /// not hold.
    size_t set_item_variation(uint64_t table, uint64_t item, uint64_t variation) {
        const auto it = tables_.find(table);
        if (it == tables_.end() || !variations_.count(variation)) return 0;
        size_t set = 0;
        for (auto& container : it->second.containers)
            for (auto& reward : container.rewards)
                for (auto& entry : reward.items)
                    if (entry.item_id == item && (!entry.variation || entry.variation == variation)) {
                        entry.variation = variation;
                        ++set;
                    }
        return set;
    }
    /// Inserts a server-owned custom reward table (config/items-tuning.json `custom_creature_loot_tables`).
    /// Never overwrites an existing table ID; returns false if `table_id` is 0 or already present.
    bool add_table(uint64_t table_id, const nlohmann::json& row) {
        if (!table_id || tables_.count(table_id)) return false;
        tables_[table_id] = parse_table(table_id, row);
        return true;
    }
    /// Replaces `from_id` with `to_id` in `table_id`'s subtables list (config/items-tuning.json
    /// `replaced_creature_loot_subtables`). Both `table_id` and `to_id` must exist in the catalog.
    /// Returns true if at least one entry was replaced (or `to_id` is already present with `from_id` absent,
    /// so repeated application is idempotent).
    bool replace_subtable(uint64_t table_id, uint64_t from_id, uint64_t to_id) {
        const auto parent = tables_.find(table_id);
        if (parent == tables_.end() || !from_id || !to_id || !tables_.count(to_id)) return false;
        size_t replaced = 0;
        bool already_target = false;
        for (auto& sub : parent->second.subtables) {
            if (sub == from_id) {
                sub = to_id;
                ++replaced;
            } else if (sub == to_id) {
                already_target = true;
            }
        }
        return replaced > 0 || already_target;
    }
    /// Appends an omitted retail item to `table_id`'s container `container_index` (config/items-tuning.json
    /// `appended_creature_loot_items`). Idempotent: returns true without duplicating if `item_id` is already present.
    /// For `PerElementWeightedRandom` containers, reuses an orphaned trailing weight slot when retail already has
    /// `weights.size() >= rewards.size()` after insertion, otherwise appends `weight`.
    bool append_item(uint64_t table_id, size_t container_index, uint64_t item_id, const std::string& name,
                     const std::string& quantity = "1", int64_t weight = 1, uint64_t variation = 0) {
        const auto it = tables_.find(table_id);
        if (it == tables_.end() || !item_id || container_index >= it->second.containers.size()) return false;
        if (variation && !variations_.count(variation)) return false;
        auto& container = it->second.containers[container_index];
        for (const auto& reward : container.rewards)
            for (const auto& entry : reward.items)
                if (entry.item_id == item_id) return true;
        RewardEntry added;
        added.items.push_back({item_id, name, quantity.empty() ? std::string{"1"} : quantity, false, variation});
        container.rewards.push_back(std::move(added));
        if (container.selection == RewardSelection::PerElementWeightedRandom &&
            container.weights.size() < container.rewards.size())
            container.weights.push_back(std::max<int64_t>(1, weight));
        return true;
    }
    /// Removes stray empty reward entries (`items`, `currencies`, and `experience` all empty) from
    /// `PerElementWeightedRandom` containers on `table_id` whose `weights.size() < rewards.size()`
    /// (config/items-tuning.json `pruned_empty_reward_tables`). Idempotent: returns true when `table_id` exists
    /// and every `PerElementWeightedRandom` container now has enough weights for its rewards.
    bool prune_empty_rewards(uint64_t table_id) {
        const auto it = tables_.find(table_id);
        if (it == tables_.end()) return false;
        bool ok = true;
        for (auto& container : it->second.containers) {
            if (container.selection != RewardSelection::PerElementWeightedRandom) continue;
            if (container.weights.size() < container.rewards.size()) {
                container.rewards.erase(
                    std::remove_if(container.rewards.begin(), container.rewards.end(), [](const RewardEntry& r) {
                        const bool has_item = std::any_of(r.items.begin(), r.items.end(),
                                                          [](const RewardItemEntry& i) { return i.item_id != 0; });
                        return !has_item && r.currencies.empty() && r.experience.empty();
                    }),
                    container.rewards.end());
            }
            if (container.weights.size() < container.rewards.size()) ok = false;
        }
        return ok;
    }
    std::string currency_name(uint64_t id) const {
        const auto it = currencies_.find(id);
        return it == currencies_.end() || it->second.empty() ? fmt::format("{:#x}", id) : it->second;
    }

private:
    static bool is_aela_goblin_trash_table(uint64_t table) {
        return table == 0x5429e7362bc44232ULL || table == 0x5429e7362bc84233ULL ||
               table == 0x5429e7377f912f9aULL || table == 0x5429e7377f8d2f99ULL ||
               table == 0x5429e6ed7b150010ULL || table == 0x5429e91f3fd2103eULL;
    }
    static void ensure_got_goblin_goods_entries(RewardContainer& container) {
        static constexpr std::pair<uint64_t, const char*> kGoods[] = {
            {0x5429e6ed7d720011ULL, "RVR_Aela_GoblinTrash_1to5_GoblinGillsnatcher"},
            {0x5429e6ed84dd0016ULL, "RVR_Aela_GoblinTrash_1to5_GoblinLeatherStrap"},
            {0x5429e6ed832b0015ULL, "RVR_Aela_GoblinTrash_1to5_GoblinBrokenBow"},
            {0x5429e6ed7ed10012ULL, "RVR_Aela_GoblinTrash_1to5_GoblinTingsparkler"},
        };
        for (size_t i = 0; i < container.rewards.size(); ++i) {
            auto& reward = container.rewards[i];
            const bool empty = reward.items.empty() || !reward.items[0].item_id;
            if (empty && i < container.weights.size()) container.weights[i] = 0;
            for (auto& item : reward.items)
                if (item.item_id && item.quantity.empty()) item.quantity = "1";
        }
        for (const auto& [item_id, name] : kGoods) {
            bool found = false;
            for (size_t i = 0; i < container.rewards.size(); ++i) {
                for (const auto& item : container.rewards[i].items) {
                    if (item.item_id == item_id) {
                        if (i < container.weights.size() && container.weights[i] < 25) container.weights[i] = 25;
                        found = true;
                    }
                }
            }
            if (!found) {
                RewardEntry added;
                added.items.push_back({item_id, name, "1", false, 0});
                container.rewards.push_back(std::move(added));
                container.weights.push_back(25);
            }
        }
    }
    static RewardEntry entry(const nlohmann::json& r) {
        RewardEntry out;
        for (const auto& i : r.value("items", nlohmann::json::array())) {
            RewardItemEntry item;
            item.item_id = i.at("item_id").is_null() ? 0 : id(i.at("item_id"));
            item.name = text(i, "name");
            item.quantity = text(i, "quantity");
            item.prioritize_quality = i.value("prioritize_quality", false);
            if (i.contains("variation") && !i.at("variation").is_null()) item.variation = id(i.at("variation"));
            out.items.push_back(std::move(item));
        }
        for (const auto& c : r.value("currency", nlohmann::json::array()))
            out.currencies.push_back({id(c.at("currency")), text(c, "name"), text(c, "amount")});
        for (const auto& x : r.value("experience", nlohmann::json::array()))
            out.experience.push_back({text(x, "type"), text(x, "value"),
                                      x.contains("profession") && !x.at("profession").is_null() ? id(x.at("profession")) : 0,
                                      x.contains("context") && !x.at("context").is_null() ? id(x.at("context")) : 0});
        return out;
    }
    static std::vector<std::string> strings(const nlohmann::json& row, const char* key) {
        std::vector<std::string> out;
        for (const auto& value : row.value(key, nlohmann::json::array()))
            out.push_back(value.is_string() ? value.get<std::string>() : value.dump());
        return out;
    }
    static std::string text(const nlohmann::json& row, const char* key) {
        if (!row.contains(key) || row.at(key).is_null()) return {};
        return row.at(key).get<std::string>();
    }
    static uint64_t id(const nlohmann::json& value) { return id(value.get<std::string>()); }
    static uint64_t id(const std::string& text) {
        uint64_t out = 0;
        if (text.size() < 3 || text.compare(0, 2, "0x") != 0) throw std::invalid_argument("Invalid design ID " + text);
        const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), out, 16);
        if (error != std::errc{} || end != text.data() + text.size() || !out)
            throw std::invalid_argument("Invalid design ID " + text);
        return out;
    }
    std::map<uint64_t, RewardTable> tables_;
    std::map<uint64_t, ItemVariation> variations_;
    std::map<uint64_t, std::string> currencies_;
};

struct RolledItem {
    uint64_t item_id = 0;
    uint32_t quantity = 0;
    uint32_t quality = 1;
    uint64_t variation = 0;          // opt-in identity; trailing for existing aggregate initializers
    bool operator==(const RolledItem&) const = default;
};
struct RolledCurrency {
    uint64_t currency = 0;
    std::string name;
    int64_t amount = 0;
};
struct RolledExperience {
    std::string type, value;
    uint64_t profession = 0;         // a Profession line's t49 profession, 0 for none
    uint64_t context = 0;            // the experience-context guid, copied from the table entry
};
/// What one roll of a table came to: the items merged into stacks, and the
/// currency and experience beside them. `notes` says what the roll could
/// not do -- an expression it could not evaluate, a selection it does not
/// know -- so the caller can put it in the log.
struct LootRoll {
    std::vector<RolledItem> items;
    std::vector<RolledCurrency> currencies;
    std::vector<RolledExperience> experience;
    std::vector<std::string> notes;
    bool empty() const { return items.empty() && currencies.empty() && experience.empty(); }
};

/// The expressions a reward table carries -- a quantity, a variation's
/// quality, a weight -- need dice and a little arithmetic, and nothing else:
/// `RandIntRange(5,10)`, and `const Rand = RandIntRange(1,100); ...
/// SelectInt(IsCommon, 1, SelectInt(IsUncommon, 6, 1))`. Anything else is
/// refused, and the roll notes it.
class LootExpressionContext : public aoc::stats::ExpressionContext {
public:
    explicit LootExpressionContext(std::mt19937_64& random) : random_(random) {}
    /// The operator's drop-chance factor (world.live_rates loot_chance, features/live_rates), 1 = retail. The roller
    /// multiplies a RollEachByPercent chance by it and divides a weighted roll's "nothing" (a null sub-table) by it. Only
    /// a creature's loot sets it (mob_loot.inl); loot boxes, deconstruction and quest rewards keep 1.
    double chance_factor = 1.0;
    float call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) override {
        if (const auto value = dice_and_math(function, arguments)) return *value;
        throw aoc::stats::ExpressionError("a reward table cannot ask " + std::string(function));
    }
    /// The dice and the arithmetic every reward table may use, or nothing
    /// for a function that is neither -- which a context that knows more
    /// (a creature's, items/creature_loot.h) then answers itself.
    std::optional<float> dice_and_math(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) {
        const auto number = [&](size_t i) {
            if (i >= arguments.size() || arguments[i].record || arguments[i].text)
                throw aoc::stats::ExpressionError(std::string(function) + " wants a number");
            return arguments[i].number;
        };
        if (function == "RandIntRange") {
            const auto low = static_cast<int64_t>(std::lround(number(0)));
            const auto high = static_cast<int64_t>(std::lround(number(1)));
            if (high < low) return static_cast<float>(low);
            return static_cast<float>(std::uniform_int_distribution<int64_t>(low, high)(random_));
        }
        if (function == "RandDouble") return static_cast<float>(unit());
        if (function == "RandDoubleRange") return number(0) + (number(1) - number(0)) * static_cast<float>(unit());
        if (function == "RandBool") return unit() < 0.5 ? 1.0f : 0.0f;
        if (function == "SelectInt" || function == "SelectFloat" || function == "selectInt" || function == "selectFloat")
            return number(0) != 0 ? number(1) : number(2);
        if (function == "Max" || function == "max") return std::max(number(0), number(1));
        if (function == "Min" || function == "min") return std::min(number(0), number(1));
        if (function == "Clamp") return std::min(std::max(number(0), number(1)), number(2));
        if (function == "Float" || function == "float") return number(0);
        if (function == "Int" || function == "int") return std::trunc(number(0));
        if (function == "Round") return std::floor(number(0) + 0.5f);
        if (function == "Floor") return std::floor(number(0));
        if (function == "Ceil") return std::ceil(number(0));
        if (function == "Abs" || function == "abs") return std::fabs(number(0));
        return std::nullopt;
    }
    double unit() { return std::uniform_real_distribution<double>(0.0, 1.0)(random_); }
    int64_t below(int64_t n) { return n <= 1 ? 0 : std::uniform_int_distribution<int64_t>(0, n - 1)(random_); }
    int64_t between(int64_t low, int64_t high) { return std::uniform_int_distribution<int64_t>(low, high)(random_); }

private:
    std::mt19937_64& random_;
};

class LootRoller {
public:
    static constexpr int kMaxDepth = 20;
    /// Optional predicate that skips rolling a table (and its sub-tables) when it returns true.
    using TableSkip = std::function<bool(const RewardTable&)>;

    /// `definitions`, when given, supplies an item's DefaultQuality for a
    /// reward with no variation; without it such a reward is quality 1.
    /// The legacy roll: a reward's variation is not kept and the strict diagnostics below are off.
    LootRoller(const RewardTableCatalog& tables, const ItemDefinitionCatalog* definitions, std::mt19937_64& random)
        : tables_(tables), definitions_(definitions), owned_dice_(std::in_place, random), dice_(*owned_dice_) {}
    /// With a context that answers more than dice and arithmetic: a
    /// creature's tables ask about the creature that died and the player it
    /// dropped for (items/creature_loot.h). It must outlive the roller.
    /// `preserve_variations` keeps each reward's variation and opts into strict diagnostics for missing quality
    /// data, invalid numeric results and overflow (the treasure rewards, items/treasure_loot.h). False keeps the
    /// legacy roll unchanged. `skip_table`, when set, skips any table (root or sub-table) for which it returns true
    /// without rolling its containers or sub-tables.
    LootRoller(const RewardTableCatalog& tables, const ItemDefinitionCatalog* definitions, LootExpressionContext& context,
               bool preserve_variations = false, TableSkip skip_table = {})
        : tables_(tables), definitions_(definitions), dice_(context), preserve_variations_(preserve_variations),
          skip_table_(std::move(skip_table)) {}
    // `dice_` may name `owned_dice_`: a copy would roll with the original's.
    LootRoller(const LootRoller&) = delete;
    LootRoller& operator=(const LootRoller&) = delete;

    LootRoll roll(uint64_t table) {
        LootRoll out;
        roll_table(table, 0, out);
        // Identical results merged into stacks, in the order they came.
        std::vector<RolledItem> merged;
        for (const auto& item : out.items) {
            const auto same = std::find_if(merged.begin(), merged.end(), [&](const RolledItem& held) {
                return held.item_id == item.item_id && held.quality == item.quality &&
                       (!preserve_variations_ || held.variation == item.variation);
            });
            if (same != merged.end()) {
                if (preserve_variations_ && item.quantity > std::numeric_limits<uint32_t>::max() - same->quantity) {
                    out.notes.push_back("item quantity overflow while merging rewards");
                    merged.push_back(item); // retain the payout, but the caller must reject the notes
                } else same->quantity += item.quantity;
            } else merged.push_back(item);
        }
        out.items = std::move(merged);
        std::vector<RolledCurrency> currencies;
        for (const auto& currency : out.currencies) {
            const auto same = std::find_if(currencies.begin(), currencies.end(),
                                           [&](const RolledCurrency& held) { return held.currency == currency.currency; });
            if (same != currencies.end()) {
                if (preserve_variations_ && currency.amount > std::numeric_limits<int64_t>::max() - same->amount) {
                    out.notes.push_back("currency amount overflow while merging rewards");
                    currencies.push_back(currency);
                } else same->amount += currency.amount;
            } else currencies.push_back(currency);
        }
        out.currencies = std::move(currencies);
        return out;
    }

private:
    void roll_table(uint64_t id, int depth, LootRoll& out) {
        if (!id) return;  // a null sub-table: the weighted "nothing"
        const auto* table = tables_.find(id);
        if (!table) {
            out.notes.push_back(fmt::format("reward table {:#x} is not in design/reward-tables.json", id));
            return;
        }
        if (skip_table_ && skip_table_(*table)) return;
        if (!table->predicate.empty() && !holds(table->predicate, table->name, out)) return;
        for (const auto& container : table->containers) {
            if (!container.grant_predicate.empty() && !holds(container.grant_predicate, table->name, out)) continue;
            for (const auto index : choose(container.selection, container.selection_name, table->name,
                                           container.rewards.size(), container.weights, container.expression_weights,
                                           container.percentages, container.number_to_select, out))
                grant(container.rewards[index], table->name, out);
        }
        if (table->subtables.empty()) return;
        if (depth >= kMaxDepth) {
            out.notes.push_back(fmt::format("{} is {} tables deep; its sub-tables are not rolled", table->name, depth));
            return;
        }
        for (const auto index : choose(table->subtable_selection, table->subtable_selection_name, table->name,
                                       table->subtables.size(), table->subtable_weights,
                                       table->subtable_expression_weights, table->subtable_percentages,
                                       table->subtables_to_select, out, &table->subtables))
            roll_table(table->subtables[index], depth + 1, out);
    }

    std::vector<size_t> choose(RewardSelection selection, const std::string& name, const std::string& table, size_t n,
                               const std::vector<int64_t>& weights, const std::vector<std::string>& expression_weights,
                               const std::vector<std::string>& percentages, int32_t number, LootRoll& out,
                               const std::vector<uint64_t>* outcomes = nullptr) {
        std::vector<size_t> picked;
        if (!n) return picked;
        switch (selection) {
        case RewardSelection::None: return picked;
        case RewardSelection::All:
            for (size_t i = 0; i < n; ++i) picked.push_back(i);
            return picked;
        case RewardSelection::PureRandom:
            picked.push_back(static_cast<size_t>(dice_.below(static_cast<int64_t>(n))));
            return picked;
        case RewardSelection::PerElementWeightedRandom:
            return weighted(weights, n, table, out, outcomes);
        case RewardSelection::PerElementWeightedExpressionRandom: {
            std::vector<int64_t> evaluated;
            for (const auto& expression : expression_weights) {
                const auto value = evaluate(expression, table + " weight", out);
                if (!value) return picked;
                if (preserve_variations_) {
                    if (std::round(*value) >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
                        out.notes.push_back(table + " expression weight overflow");
                        return picked;
                    }
                    evaluated.push_back(*value <= 0 ? 0 : static_cast<int64_t>(std::round(*value)));
                } else evaluated.push_back(std::max<int64_t>(0, static_cast<int64_t>(std::lround(*value))));
            }
            return weighted(evaluated, n, table, out, outcomes);
        }
        case RewardSelection::SelectNRandom: {
            std::vector<size_t> left;
            for (size_t i = 0; i < n; ++i) left.push_back(i);
            for (int32_t k = 0; k < number && !left.empty(); ++k) {
                const auto r = static_cast<size_t>(dice_.below(static_cast<int64_t>(left.size())));
                if (r < n) picked.push_back(r);
                left.erase(std::remove(left.begin(), left.end(), r), left.end());
            }
            return picked;
        }
        case RewardSelection::RollEachByPercent:
            for (size_t i = 0; i < n && i < percentages.size(); ++i) {
                const auto value = evaluate(percentages[i], table + " percentage", out);
                if (!value) continue;
                if (dice_.unit() <= std::clamp(*value * dice_.chance_factor, 0.0, 1.0)) picked.push_back(i);
            }
            return picked;
        case RewardSelection::CurveWeightedRandom:
        case RewardSelection::Unknown:
            out.notes.push_back(fmt::format("{} selects by {}, which this server does not roll", table, name));
            return picked;
        }
        return picked;
    }

    /// `outcomes` (a table's sub-table ids, 0 for the null "nothing") lets the drop-chance factor shrink the nothing's
    /// weight: at chance_factor f it weighs w / f, in thousandths so a small weight keeps its share.
    std::vector<size_t> weighted(const std::vector<int64_t>& weights, size_t n, const std::string& table, LootRoll& out,
                                 const std::vector<uint64_t>* outcomes = nullptr) {
        if (weights.size() < n) {
            out.notes.push_back(fmt::format("{} has {} weights for {} entries; nothing is rolled", table,
                                            weights.size(), n));
            return {};
        }
        const double factor = dice_.chance_factor;
        const bool scaled = outcomes && factor > 0.0 && factor != 1.0;
        const auto weight_of = [&](size_t i) -> int64_t {
            const int64_t w = std::max<int64_t>(0, weights[i]);
            if (!scaled) return w;
            const bool nothing = i < outcomes->size() && (*outcomes)[i] == 0;
            if (preserve_variations_) {
                const double value = nothing ? std::round(static_cast<double>(w) * 1000.0 / factor)
                                             : static_cast<double>(w) * 1000.0;
                if (!std::isfinite(value) || value >= static_cast<double>(std::numeric_limits<int64_t>::max()))
                    throw std::overflow_error("scaled reward weight overflow");
                return static_cast<int64_t>(value);
            }
            return nothing ? static_cast<int64_t>(std::llround(static_cast<double>(w) * 1000.0 / factor)) : w * 1000;
        };
        int64_t sum = 0;
        try {
            for (size_t i = 0; i < weights.size(); ++i) {
                const auto weight = weight_of(i);
                if (preserve_variations_ && weight > std::numeric_limits<int64_t>::max() - sum)
                    throw std::overflow_error("reward weight sum overflow");
                sum += weight;
            }
        } catch (const std::overflow_error& error) {
            out.notes.push_back(table + " " + error.what());
            return {};
        }
        if (sum <= 0) return {};
        const auto r = dice_.between(1, sum);
        int64_t running = 0;
        for (size_t i = 0; i < weights.size(); ++i) {
            running += weight_of(i);
            if (running >= r) return i < n ? std::vector<size_t>{i} : std::vector<size_t>{};
        }
        return {};
    }

    void grant(const RewardEntry& entry, const std::string& table, LootRoll& out) {
        for (const auto& item : entry.items) {
            if (!item.item_id) continue;
            if (preserve_variations_ && item.quantity.empty()) {
                out.notes.push_back(table + " missing item quantity expression for " + item.name);
                continue;
            }
            const auto quantity = evaluate(item.quantity.empty() ? std::string("1") : item.quantity,
                                           table + " quantity of " + item.name, out);
            if (preserve_variations_ && quantity && *quantity < 0)
                out.notes.push_back(table + " invalid negative item quantity");
            if (!quantity || *quantity < 1) continue;
            if (preserve_variations_ && *quantity > 1.0e6) {
                out.notes.push_back(table + " item quantity exceeds the supported per-entry limit (1000000)");
                continue;
            }
            const auto count = static_cast<uint32_t>(std::min(*quantity, 1.0e6));
            const auto variation = preserve_variations_ ? item.variation : 0;
            if (item.prioritize_quality) {
                out.items.push_back({item.item_id, count, quality_of(item, table, out), variation});
                continue;
            }
            for (uint32_t k = 0; k < count; ++k)
                out.items.push_back({item.item_id, 1, quality_of(item, table, out), variation});
        }
        for (const auto& currency : entry.currencies) {
            const auto amount = evaluate(currency.amount, table + " amount of " + currency.name, out);
            if (preserve_variations_ && amount && *amount >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
                out.notes.push_back(table + " currency amount overflow");
                continue;
            }
            if (preserve_variations_ && amount && *amount < 0)
                out.notes.push_back(table + " invalid negative currency amount");
            if (amount && *amount > 0)
                out.currencies.push_back({currency.currency, currency.name.empty() ? tables_.currency_name(currency.currency)
                                                                                    : currency.name,
                                          static_cast<int64_t>(std::llround(*amount))});
        }
        for (const auto& experience : entry.experience)
            out.experience.push_back({experience.type, experience.value, experience.profession, experience.context});
    }

    /// The owner's rune rule (ItemDefinitionCatalog::canonical_quality): the rolled quality of an item that stacks
    /// by rarity is the floor of its tier; every other item keeps the quality it rolled.
    uint32_t quality_of(const RewardItemEntry& item, const std::string& table, LootRoll& out) {
        const auto rolled = rolled_quality(item, table, out);
        return definitions_ ? definitions_->canonical_quality(item.item_id, rolled) : rolled;
    }

    uint32_t rolled_quality(const RewardItemEntry& item, const std::string& table, LootRoll& out) {
        if (item.variation) {
            const auto* variation = tables_.variation(item.variation);
            if (variation && !variation->quality.empty()) {
                const auto value = evaluate(variation->quality, table + " quality of " + item.name, out);
                if (preserve_variations_) {
                    if (value && *value >= 1 && std::round(*value) <= std::numeric_limits<uint32_t>::max())
                        return static_cast<uint32_t>(std::round(*value));
                    out.notes.push_back(table + " invalid variation quality for " + item.name);
                } else if (value && *value >= 1) return static_cast<uint32_t>(std::lround(*value));
            } else if (preserve_variations_)
                out.notes.push_back(fmt::format("{} missing quality for variation {:#x}", table, item.variation));
        }
        if (definitions_) {
            try {
                return std::max<uint32_t>(1, definitions_->at(item.item_id).default_quality);
            } catch (const std::invalid_argument&) {
            }
        }
        if (preserve_variations_)
            out.notes.push_back(fmt::format("{} missing item definition {:#x} for default quality", table, item.item_id));
        return 1;
    }

    bool holds(const std::string& predicate, const std::string& table, LootRoll& out) {
        const auto value = evaluate(predicate, table + " predicate", out);
        return value && *value != 0;
    }

    std::optional<double> evaluate(const std::string& expression, const std::string& what, LootRoll& out) {
        try {
            const auto value = static_cast<double>(aoc::stats::evaluate(expression, dice_));
            if (preserve_variations_ && !std::isfinite(value))
                throw aoc::stats::ExpressionError("non-finite numeric result");
            return value;
        } catch (const std::exception& ex) {
            out.notes.push_back(fmt::format("{} ({}) cannot be evaluated: {}", what, expression, ex.what()));
            return std::nullopt;
        }
    }

    const RewardTableCatalog& tables_;
    const ItemDefinitionCatalog* definitions_;
    std::optional<LootExpressionContext> owned_dice_;
    LootExpressionContext& dice_;
    bool preserve_variations_ = false;
    TableSkip skip_table_;
};

/// TryOpenLootBox's own refusals once the table is rolled (protocol-ref):
/// more than one item stack ("Generated incorrect number of items from the
/// reward table"), an item it does not know, or a quantity above the item's
/// MaxStackSize ("Reward generated item quantity is higher that max stack
/// size"). Nothing when the box opens.
inline std::optional<std::string> loot_box_refusal(const LootRoll& roll, const ItemDefinitionCatalog& definitions) {
    if (roll.items.size() > 1)
        return fmt::format("the roll made {} item stacks and a box gives one", roll.items.size());
    for (const auto& item : roll.items) {
        const ItemDefinition* definition = nullptr;
        try { definition = &definitions.at(item.item_id); }
        catch (const std::invalid_argument&) {}
        if (!definition) return fmt::format("the roll made item {:#x}, which is not a known item", item.item_id);
        if (item.quantity > definition->max_stack_size)
            return fmt::format("the roll made {} of {}, more than its stack of {}", item.quantity, definition->name,
                               definition->max_stack_size);
    }
    return std::nullopt;
}

}  // namespace aoc::items
