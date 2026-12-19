#include "features/live_rates/data/design_overrides.h"

#include "features/live_rates/data/gather_band_overrides.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include <spdlog/spdlog.h>

#include "abilities/ability_catalog.h"
#include "abilities/damage_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "items/loot_tables.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"

namespace aoc::live_rates {

namespace {

namespace ab = aoc::abilities;

/// "0x5429e62bb34e07e4" as the number, nothing for anything else (the CHECK in migration 129 spells the same shape).
std::optional<uint64_t> record_id(std::string_view text) {
    if (text.size() < 3 || text.size() > 18 || text.substr(0, 2) != "0x") return std::nullopt;
    uint64_t id = 0;
    const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), id, 16);
    if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return id;
}

/// The shortest decimal that reads back as `value`, never with an exponent: the expression language reads a plain number.
std::string number_text(double value) {
    std::array<char, 400> buffer{};
    const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
    return error == std::errc{} ? std::string(buffer.data(), end) : std::to_string(value);
}

/// What a retail text is, for `scale`: a plain number ("30", "4.000000"), one expression (costs are formulas, `15*EvalFormula(...)`), or
/// a script of statements (`const x = ...; var cd = 10; if (x) { set cd = 0; } cd`; 17 ability fields and 22 effect durations).
/// A script, or text the parser refuses, cannot be wrapped: the parser fails inside parentheses (stats/stat_expression.h Parser::statement).
enum class Shape { Number, Expression, Script };

Shape shape_of(const std::string& text, double& number) {
    auto first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) return Shape::Script;
    const char* begin = text.data() + first;
    const char* end = text.data() + last + 1;
    const auto [stop, error] = std::from_chars(begin, end, number);
    if (error == std::errc{} && stop == end) return Shape::Number;
    try {
        const auto program = aoc::stats::Parser::parse(text);
        return program.statements.size() == 1 && program.statements[0].kind == aoc::stats::Statement::Kind::Expression ? Shape::Expression
                                                                                                                       : Shape::Script;
    } catch (const std::exception&) {
        return Shape::Script;
    }
}

/// What `scale` makes of a retail text that `shape_of` found scalable: the computed number, or the factor around the whole expression.
std::string scaled_text(const std::string& retail, Shape shape, double number, double factor) {
    return shape == Shape::Number ? number_text(number * factor) : "(" + retail + ")*" + number_text(factor);
}

/// Whether `text` parses as one expression: a wrapped text whose retail ended in a `//` comment does not (the comment takes the factor).
bool one_expression(const std::string& text) {
    double unused = 0;
    return shape_of(text, unused) == Shape::Expression;
}

/// Whether `field` is `pattern` with every `#` an index: a number of at most six digits and no leading zero, so one slot has one
/// spelling (the rows are keyed by the field's text). The indices go into `at`, in order.
bool pointer(std::string_view field, std::string_view pattern, std::array<size_t, 3>& at) {
    size_t taken = 0;
    while (!pattern.empty()) {
        if (pattern.front() != '#') {
            if (field.empty() || field.front() != pattern.front()) return false;
            field.remove_prefix(1);
            pattern.remove_prefix(1);
            continue;
        }
        size_t digits = 0;
        while (digits < field.size() && field[digits] >= '0' && field[digits] <= '9') ++digits;
        if (!digits || digits > 6 || (digits > 1 && field.front() == '0') || taken == at.size()) return false;
        std::from_chars(field.data(), field.data() + digits, at[taken++]);
        field.remove_prefix(digits);
        pattern.remove_prefix(1);
    }
    return field.empty();
}
bool pointer(std::string_view field, std::string_view pattern) {
    std::array<size_t, 3> at{};
    return pointer(field, pattern, at);
}

// What a creature drops (design/creature-loot.json, items/loot_tables.h): a reward table's chances, weights and quantities, and an item
// variation's quality. Ids, item ids, selection modes and predicates are what a table is, not how much of it drops, and are not offered.
// SelectNRandom, currencies and a container's expression weights are not in the creature data, so their counts are not offered either.
constexpr std::string_view kLootFields[] = {
    "/containers/#/percentages/#", "/containers/#/weights/#", "/containers/#/rewards/#/items/#/quantity",
    "/subtable_percentages/#", "/subtable_weights/#", "/subtable_expression_weights/#", "/quality",
};

bool valid(const DesignOverride& row) {
    if (!std::isfinite(row.value)) return false;
    // A band's numbers are counts and a share: set only, there is nothing to scale (the retail text is the config's number, not a text).
    if (row.catalog == "gather_band" && row.op != "set") return false;
    // A magnitude is signed (`-150` is a blow, `0.2` a buff) and the table's set is 0 or more: only scale keeps its sign.
    if (row.catalog == "magnitude" && row.op != "scale") return false;
    if (row.op == "set") return row.value >= 0;
    if (row.op == "scale") return row.value > 0 && row.value <= 100;
    return false;
}

}  // namespace

/// The catalogs of one apply. `loot` and `stats` are the copies a creature's roll reads, null when there are none.
struct DesignOverrides::Targets {
    ab::AbilityCatalog& abilities;
    ab::DamageCatalog& damage;
    ab::EffectRecordCatalog& effects;
    aoc::items::RewardTableCatalog* loot;
    aoc::stats::StatDesignData* stats;
};

namespace {

/// Where a row writes: a text (an expression the engine evaluates on use), or a number (a weight, a curve key). Empty for a record or
/// field this server does not hold.
struct Slot {
    std::string* text = nullptr;
    int64_t* whole = nullptr;
    float* real = nullptr;
    bool empty() const { return !text && !whole && !real; }
    double number() const { return whole ? static_cast<double>(*whole) : static_cast<double>(*real); }
    /// A weight is a whole number: rounded, and kept far below where the roller's thousandths (`LootRoller::weighted`) overflow.
    void put(double value) const {
        if (whole) *whole = std::llround(std::clamp(value, 0.0, 1.0e9));
        else *real = static_cast<float>(value);
    }
};

template <class List> auto* at_index(List& list, size_t index) { return index < list.size() ? &list[index] : nullptr; }

Slot loot_slot(const DesignOverride& row, uint64_t id, aoc::items::RewardTableCatalog& loot) {
    std::array<size_t, 3> at{};
    if (row.field == "/quality") {
        auto* variation = loot.mutable_variation(id);
        return variation ? Slot{.text = &variation->quality} : Slot{};
    }
    auto* table = loot.mutable_find(id);
    if (!table) return {};
    if (pointer(row.field, "/subtable_percentages/#", at)) return {.text = at_index(table->subtable_percentages, at[0])};
    if (pointer(row.field, "/subtable_expression_weights/#", at)) return {.text = at_index(table->subtable_expression_weights, at[0])};
    if (pointer(row.field, "/subtable_weights/#", at)) return {.whole = at_index(table->subtable_weights, at[0])};
    const bool percentage = pointer(row.field, "/containers/#/percentages/#", at);
    const bool weight = !percentage && pointer(row.field, "/containers/#/weights/#", at);
    const bool quantity = !percentage && !weight && pointer(row.field, "/containers/#/rewards/#/items/#/quantity", at);
    auto* container = at_index(table->containers, at[0]);
    if (!container) return {};
    if (percentage) return {.text = at_index(container->percentages, at[1])};
    if (weight) return {.whole = at_index(container->weights, at[1])};
    auto* reward = quantity ? at_index(container->rewards, at[1]) : nullptr;
    auto* item = reward ? at_index(reward->items, at[2]) : nullptr;
    return item ? Slot{.text = &item->quantity} : Slot{};
}

/// Where a row of any catalog but `damage` writes.
Slot slot_of(const DesignOverride& row, ab::AbilityCatalog& abilities, ab::EffectRecordCatalog& effects, aoc::items::RewardTableCatalog* loot,
             aoc::stats::StatDesignData* stats) {
    const auto id = record_id(row.record);
    if (!id) return {};
    std::array<size_t, 3> at{};
    if (row.catalog == "ability") {
        auto* definition = abilities.mutable_find(*id);
        if (!definition) return {};
        if (row.field == "/cooldown") return {.text = &definition->cooldown};
        if (row.field == "/cooldown_charges") return {.text = &definition->cooldown_charges};
        if (!pointer(row.field, "/costs/#/stats/#/value", at)) return {};
        auto* cost = at_index(definition->costs, at[0]);
        auto* stat = cost ? at_index(cost->stats, at[1]) : nullptr;
        return stat ? Slot{.text = &stat->value} : Slot{};
    }
    if (row.catalog == "effect" && row.field == "/duration") {
        auto* record = effects.mutable_effect_by_id(*id);
        return record ? Slot{.text = &record->duration} : Slot{};
    }
    if (row.catalog == "magnitude") {
        auto* magnitude = effects.mutable_magnitude_by_id(*id);
        if (!magnitude) return {};
        if (row.field == "/value") return {.text = &magnitude->value};
        return pointer(row.field, "/terms/#", at) ? Slot{.text = at_index(magnitude->terms, at[0])} : Slot{};
    }
    if (row.catalog == "loot" && loot) return loot_slot(row, *id, *loot);
    if (row.catalog == "curve" && stats && pointer(row.field, "/keys/#/value", at)) {
        auto* curve = stats->mutable_curve(*id);
        auto* key = curve ? at_index(curve->keys, at[0]) : nullptr;
        return key ? Slot{.real = &key->value} : Slot{};
    }
    if (row.catalog == "equation" && stats && row.field == "/equation") {
        auto* equation = stats->mutable_equation(*id);
        return equation ? Slot{.text = &equation->equation} : Slot{};
    }
    return {};
}

/// A magnitude's Base term: the number DamageMod reads (`EffectMagnitude::kBaseTerm`, damage_mod_coefficient.h), the second place a
/// damage record's coefficient lives beside the DamageCatalog's.
std::string* base_term_of(uint64_t id, ab::EffectRecordCatalog& effects) {
    auto* magnitude = effects.mutable_magnitude_by_id(id);
    if (!magnitude) return nullptr;
    for (size_t at = 0; at < magnitude->terms.size() && at < magnitude->term_ids.size(); ++at)
        if (magnitude->term_ids[at] == ab::EffectMagnitude::kBaseTerm) return &magnitude->terms[at];
    return nullptr;
}

}  // namespace

bool gather_band_kind(std::string_view record) {
    if (record.empty() || record.size() > 64 || !std::isalpha(static_cast<unsigned char>(record.front()))) return false;
    return std::all_of(record.begin(), record.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

bool offered(std::string_view catalog, std::string_view field) {
    if (catalog == "gather_band") return field == "/min" || field == "/max" || field == "/spread";
    if (catalog == "ability") return field == "/cooldown" || field == "/cooldown_charges" || pointer(field, "/costs/#/stats/#/value");
    if (catalog == "damage") return field == "/base";
    if (catalog == "effect") return field == "/duration";
    if (catalog == "magnitude") return field == "/value" || pointer(field, "/terms/#");
    if (catalog == "loot")
        return std::any_of(std::begin(kLootFields), std::end(kLootFields), [&](std::string_view pattern) { return pointer(field, pattern); });
    if (catalog == "curve") return pointer(field, "/keys/#/value");
    if (catalog == "equation") return field == "/equation";
    return false;
}

bool DesignOverrides::write(const DesignOverride& row, const Applied* standing, Applied& out, std::string& why, const Targets& targets) {
    auto& damage = targets.damage;
    auto& effects = targets.effects;
    out.row = row;
    if (row.catalog == "damage") {
        const auto id = record_id(row.record);
        if (!id || row.field != "/base") {
            why = "not a field this server offers";
            return false;
        }
        // The coefficient and the Base term as retail has them: from the row already applied, else from the catalogs.
        const auto retail = standing ? std::optional<double>(standing->retail_number) : damage.base_of(*id);
        if (!retail) {
            why = "no such damage record with a number";
            return false;
        }
        auto* term = base_term_of(*id, effects);
        out.retail_number = *retail;
        out.retail_text = standing ? standing->retail_text : (term ? *term : std::string());
        const bool set = row.op == "set";
        // The Base term is the second copy of the coefficient: a scale needs it scalable, or the two would disagree.
        double term_number = 0;
        const auto shape = term && !set ? shape_of(out.retail_text, term_number) : Shape::Number;
        if (shape == Shape::Script) {
            why = "its Base term is a script: only set works";
            return false;
        }
        damage.set_base(*id, set ? row.value : *retail * row.value);
        if (term) *term = set ? number_text(row.value) : scaled_text(out.retail_text, shape, term_number, row.value);
        spdlog::info("[DesignOverrides] damage {} /base: {} -> {} ({} {})", row.record, number_text(*retail),
                     number_text(set ? row.value : *retail * row.value), row.op, number_text(row.value));
        return true;
    }
    // A damage record's magnitude is the damage catalog's: `damage /base` writes its Base term, so one number has one owner.
    if (const auto id = record_id(row.record); row.catalog == "magnitude" && id && damage.has_record(*id)) {
        why = "a damage record's magnitude: damage /base owns it";
        return false;
    }
    const auto slot = slot_of(row, targets.abilities, effects, targets.loot, targets.stats);
    if (slot.empty()) {
        why = (row.catalog == "loot" && !targets.loot) || ((row.catalog == "curve" || row.catalog == "equation") && !targets.stats)
                  ? "the creature loot or stat data is not loaded"
                  : "no such record or field";
        return false;
    }
    if (!slot.text) {
        // A number: scaled from the retail number, whichever row stood before.
        out.retail_number = standing ? standing->retail_number : slot.number();
        const double wanted = row.op == "set" ? row.value : out.retail_number * row.value;
        slot.put(wanted);
        spdlog::info("[DesignOverrides] {} {} {}: {} -> {} ({} {})", row.catalog, row.record, row.field, number_text(out.retail_number),
                     number_text(slot.number()), row.op, number_text(row.value));
        return true;
    }
    auto* text = slot.text;
    out.retail_text = standing ? standing->retail_text : *text;
    // A record without the field (an ability that has no cooldown) has nothing to set or scale. An empty loot text is one the roller
    // reads as its default (a quantity of 1), so a number may be set there; scaling it has nothing to scale.
    if (out.retail_text.empty() && (row.catalog != "loot" || row.op != "set")) {
        why = "the record has no value there";
        return false;
    }
    double number = 0;
    const auto shape = row.op == "set" ? Shape::Number : shape_of(out.retail_text, number);
    if (shape == Shape::Script) {
        why = row.catalog == "magnitude" ? "its text is a script, and a magnitude has no set" : "its text is a script: only set works";
        return false;
    }
    const auto written = row.op == "set" ? number_text(row.value) : scaled_text(out.retail_text, shape, number, row.value);
    if (shape == Shape::Expression && !one_expression(written)) {
        why = "its text ends in a comment: the factor cannot be put after it";
        return false;
    }
    spdlog::info("[DesignOverrides] {} {} {}: \"{}\" -> \"{}\" ({} {})", row.catalog, row.record, row.field, *text, written, row.op,
                 number_text(row.value));
    *text = written;
    return true;
}

void DesignOverrides::restore(const Applied& applied, const Targets& targets) {
    auto& damage = targets.damage;
    auto& effects = targets.effects;
    const auto& row = applied.row;
    if (row.catalog == "damage") {
        const auto id = record_id(row.record);
        if (!id) return;
        damage.set_base(*id, applied.retail_number);
        if (auto* term = base_term_of(*id, effects); term && !applied.retail_text.empty()) *term = applied.retail_text;
        spdlog::info("[DesignOverrides] damage {} /base: back to {}", row.record, number_text(applied.retail_number));
        return;
    }
    const auto slot = slot_of(row, targets.abilities, effects, targets.loot, targets.stats);
    if (slot.text) {
        *slot.text = applied.retail_text;
        spdlog::info("[DesignOverrides] {} {} {}: back to \"{}\"", row.catalog, row.record, row.field, applied.retail_text);
    } else if (!slot.empty()) {
        slot.put(applied.retail_number);
        spdlog::info("[DesignOverrides] {} {} {}: back to {}", row.catalog, row.record, row.field, number_text(applied.retail_number));
    }
}

DesignOverrides::Summary DesignOverrides::apply(const std::vector<DesignOverride>& everything, ab::AbilityCatalog& abilities,
                                                ab::DamageCatalog& damage, ab::EffectRecordCatalog& effects,
                                                aoc::items::RewardTableCatalog* loot, aoc::stats::StatDesignData* stats) {
    const Targets targets{abilities, damage, effects, loot, stats};
    Summary summary;
    // The `gather_band` rows go to the spawn service's snapshot (gather_band_overrides.h) and no further: a row the server refuses is
    // warned about once, as any other. Published whole every time; the snapshot moves its generation only when it changed.
    std::vector<DesignOverride> wanted;
    GatherBands bands;
    for (const auto& row : everything) {
        if (row.catalog != "gather_band") {
            wanted.push_back(row);
            continue;
        }
        if (offered(row.catalog, row.field) && valid(row) && gather_band_kind(row.record)) {
            auto& band = bands[row.record];
            (row.field == "/min" ? band.min : row.field == "/max" ? band.max : band.spread) = row.value;
            ++summary.bands;
            continue;
        }
        ++summary.skipped;
        if (std::find(skipped_.begin(), skipped_.end(), row) != skipped_.end()) continue;
        skipped_.push_back(row);
        spdlog::warn("[DesignOverrides] {} {} {} ({} {}) is skipped: not a field this server offers, a bad kind name or a bad number", row.catalog,
                     row.record, row.field, row.op, row.value);
    }
    publish_gather_bands(std::move(bands));
    const auto key_of = [](const DesignOverride& row) { return Key{row.catalog, record_id(row.record).value_or(0), row.field}; };
    // What is applied and no longer wanted goes back to the retail text first.
    for (auto it = active_.begin(); it != active_.end();) {
        const bool still = std::any_of(wanted.begin(), wanted.end(), [&](const DesignOverride& row) { return key_of(row) == it->first; });
        if (still) {
            ++it;
            continue;
        }
        restore(it->second, targets);
        ++summary.restored;
        it = active_.erase(it);
    }
    std::erase_if(skipped_, [&](const DesignOverride& row) { return std::find(everything.begin(), everything.end(), row) == everything.end(); });
    for (const auto& row : wanted) {
        const auto standing = active_.find(key_of(row));
        if (standing != active_.end() && standing->second.row == row) continue;
        Applied applied;
        std::string why = !offered(row.catalog, row.field) ? "not a field this server offers" : !valid(row) ? "a bad number or op" : "";
        const bool ok = why.empty() &&
                        write(row, standing == active_.end() ? nullptr : &standing->second, applied, why, targets);
        if (ok) {
            active_[key_of(row)] = std::move(applied);
            ++summary.applied;
            continue;
        }
        ++summary.skipped;
        // A row that was applied and now holds something the server refuses goes back to retail rather than keep the old number.
        if (standing != active_.end()) {
            restore(standing->second, targets);
            active_.erase(standing);
        }
        if (std::find(skipped_.begin(), skipped_.end(), row) != skipped_.end()) continue;
        skipped_.push_back(row);
        spdlog::warn("[DesignOverrides] {} {} {} ({} {}) is skipped: {}", row.catalog, row.record, row.field, row.op, row.value, why);
    }
    return summary;
}

}  // namespace aoc::live_rates
