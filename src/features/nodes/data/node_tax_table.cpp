#include "features/nodes/data/node_tax_table.h"
#include "protocol/emit/crafting_codec.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace aoc::world {

namespace emit = aoc::protocol::emit;

NodeTaxTable NodeTaxTable::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto document = nlohmann::json::parse(file);
    NodeTaxTable table;
    const auto& defaults = document.at("defaults");
    table.defaults_.record = static_cast<int64_t>(std::stoull(document.at("tax_detail_record_id").get<std::string>(), nullptr, 16));
    table.defaults_.flat_rate = defaults.at("flat_rate_amount").get<int32_t>();
    table.defaults_.tax_percent = defaults.at("tax_percent").get<float>();
    table.defaults_.owning_percent = defaults.at("owning_node_tax_percent").get<float>();
    // The slider's lowest position is the word the client sends there: the largest float not above the configured rate, so 0.1 is 0x3dcccccc (0.09999999404) and not float(0.1) = 0x3dcccccd, which is above it
    // (captured 918 f1714, src/protocol/tools/captured_tax_override_918_nodetax_f1714.json; docs/node-taxes.md:52-54, :254-257). The clamp then keeps that position, the word every captured 192 carries (docs/node-taxes.md:135).
    table.defaults_.min_tax_percent = emit::CraftingCodec::wire_tax_percent(defaults.at("min_tax_percent").get<double>());
    table.defaults_.max_tax_percent = defaults.at("max_tax_percent").get<float>();
    for (const auto& record : document.at("tags")) {
        const auto tag = record.at("tag").get<std::string>();
        table.tags_.push_back(tag);
        table.parents_[tag] = record.at("parent").is_null() ? std::string{} : record.at("parent").get<std::string>();
    }
    if (table.tags_.empty() || !table.parents_.at(table.tags_.front()).empty())
        throw std::runtime_error("node tax tags: the first tag must be the root");
    for (const auto& [tag, parent] : table.parents_)
        if (!parent.empty() && !table.parents_.contains(parent))
            throw std::runtime_error("node tax tags: " + tag + " has no row for its parent");
    for (const auto& station : document.at("stations"))
        table.station_tags_[station.at("name").get<std::string>()] = station.at("tax_tag").get<std::string>();
    return table;
}

std::optional<float> NodeTaxTable::clamp(float tax) const {
    if (!std::isfinite(tax)) return std::nullopt;
    return std::min(std::max(tax, defaults_.min_tax_percent), defaults_.max_tax_percent);
}

std::optional<std::string> NodeTaxTable::station_tag(const std::string& class_path) const {
    const auto slash = class_path.rfind('/');
    const auto start = slash == std::string::npos ? 0 : slash + 1;
    auto asset = class_path.substr(start, class_path.find('.', start) - start);
    // The one station whose class is not named like its def: CraftingStation_Scribing_T1 (design/crafting-stations.json)
    // against the defs' CraftingStation_Scribe_T1..T5 (design/node-tax-tags.json "stations"). Without this the
    // Scribing stations paid the root rate instead of ScribeServiceTax.
    if (const auto scribing = asset.find("_Scribing_"); scribing != std::string::npos) asset.replace(scribing, 10, "_Scribe_");
    const auto it = station_tags_.find(asset);
    return it == station_tags_.end() ? std::nullopt : std::optional(it->second);
}

emit::NodeTaxEntry NodeTaxTable::row(const Overrides& overrides, const std::string& tag) const {
    emit::NodeTaxEntry entry;
    entry.tag = tag;
    entry.record_id = defaults_.record;
    entry.flat = defaults_.flat_rate;
    entry.tax_percent = defaults_.tax_percent;
    entry.owning_percent = defaults_.owning_percent;
    entry.unlocked = true;
    if (const auto it = overrides.find(tag); it != overrides.end()) {
        entry.tax_percent = it->second.tax_percent;
        entry.use_override = it->second.use_override;
    }
    if (tag == root()) entry.use_override = true;  // docs/node-taxes.md "Other 259s": NodeTax carries override 1 in every captured 259
    return entry;
}

std::vector<emit::NodeTaxEntry> NodeTaxTable::rows(const Overrides& overrides) const {
    std::vector<emit::NodeTaxEntry> out;
    out.reserve(tags_.size());
    for (const auto& tag : tags_) out.push_back(row(overrides, tag));
    return out;
}

emit::RuntimeTaxDetails NodeTaxTable::effective(const Overrides& overrides, const std::string& tag) const {
    auto at = known(tag) ? tag : root();
    for (;;) {
        const auto entry = row(overrides, at);
        if (entry.use_override || parents_.at(at).empty())
            return {entry.record_id, entry.flat, entry.tax_percent, entry.owning_percent, entry.unlocked, entry.use_override};
        at = parents_.at(at);
    }
}

}  // namespace aoc::world
