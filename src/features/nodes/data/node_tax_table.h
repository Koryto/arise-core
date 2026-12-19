#pragma once
// A node's tax table as design data (docs/node-taxes.md): the 78 tags in retail's order, each tag's parent
// (its dotted prefix), the TaxDefaultValue defaults, and which station class taxes under which tag -- all read
// from design/node-tax-tags.json (design generator). A node's own table is these defaults
// overlaid with the rows its mayor has edited (NodeTaxOverride, NodeTaxStore); this class holds no node's state.
#include "features/nodes/data/node_tax_override.h"
#include "features/nodes/wire/node_tax_codec.h"
#include "protocol/emit/runtime_tax_details.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

class NodeTaxTable {
public:
    /// A node's edited rows, by tag.
    using Overrides = std::map<std::string, NodeTaxOverride>;

    /// TaxDefaultValue (design/node-tax-tags.json "defaults"; docs/node-taxes.md "Defaults").
    struct Defaults {
        int64_t record = 0;
        int32_t flat_rate = 0;
        float tax_percent = 0;
        float owning_percent = 0;
        float min_tax_percent = 0;
        float max_tax_percent = 0;
    };

    /// Throws when the file cannot be read or is not the shape the builder writes.
    static NodeTaxTable load(const std::filesystem::path& path);

    const Defaults& defaults() const { return defaults_; }
    /// The tags in retail's 259 order; the first is the root.
    const std::vector<std::string>& tags() const { return tags_; }
    const std::string& root() const { return tags_.front(); }
    bool known(const std::string& tag) const { return parents_.contains(tag); }

    /// `tax` held to the slider's range, Min..Max of the defaults; nullopt for NaN or infinity.
    std::optional<float> clamp(float tax) const;

    /// The tag a station class taxes under: `class_path`'s asset name ("CraftingStation_Armorsmithing_T1" of
    /// ".../CraftingStation_Armorsmithing_T1.CraftingStation_Armorsmithing_T1_C") against the station defs'
    /// names; nullopt for a class without a tag (the def's tax_tag None, or no def).
    std::optional<std::string> station_tag(const std::string& class_path) const;

    /// The node's whole table, every tag in retail order: defaults, the overrides laid over them. Every row is
    /// unlocked (probe: retail unlocks by the node's buildings, docs/node-taxes.md "Proven vs inferred"); the
    /// root always carries bUseOverride, as in every captured 259.
    std::vector<aoc::protocol::emit::NodeTaxEntry> rows(const Overrides& overrides) const;

    /// The entry in force for `tag`: the nearest of the tag itself and its ancestors whose row has bUseOverride.
    /// The root is always one, so a tag nobody has overridden pays the root's rate. An unknown tag reads as the root.
    aoc::protocol::emit::RuntimeTaxDetails effective(const Overrides& overrides, const std::string& tag) const;

private:
    aoc::protocol::emit::NodeTaxEntry row(const Overrides& overrides, const std::string& tag) const;

    Defaults defaults_;
    std::vector<std::string> tags_;
    std::map<std::string, std::string> parents_;  // tag -> parent; the root's is empty
    std::map<std::string, std::string> station_tags_;  // station def name -> tag
};

}  // namespace aoc::world
