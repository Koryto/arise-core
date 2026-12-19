#include "features/nodes/data/node_vassalship.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#include <tuple>

#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

int64_t guid_of(const nlohmann::json& value) {
    if (!value.is_string()) throw std::runtime_error("a node guid is a hex string, not " + value.dump());
    return static_cast<int64_t>(std::stoull(value.get<std::string>(), nullptr, 16));
}

}  // namespace

NodeAdjacency NodeAdjacency::from_json(const nlohmann::json& document) {
    NodeAdjacency out;
    const auto nodes = document.find("nodes");
    if (nodes == document.end() || !nodes->is_array()) throw std::runtime_error("node-adjacency: no \"nodes\" array");
    for (const auto& row : *nodes) {
        const auto node = guid_of(row.at("guid"));
        auto& borders = out.borders_[node];
        for (const auto& border : row.value("borders", nlohmann::json::array())) {
            const auto cells = border.at("cells").get<int64_t>();
            if (cells <= 0) throw std::runtime_error("node-adjacency: a border is at least one cell edge long");
            borders.push_back({guid_of(border.at("guid")), static_cast<uint32_t>(cells)});
        }
        std::sort(borders.begin(), borders.end(), [](const Border& a, const Border& b) {
            return std::tie(b.cells, a.node) < std::tie(a.cells, b.node);
        });
    }
    return out;
}

NodeAdjacency NodeAdjacency::load(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("cannot open " + path.string());
    nlohmann::json document;
    stream >> document;
    return from_json(document);
}

const std::vector<NodeAdjacency::Border>& NodeAdjacency::borders(int64_t node) const {
    static const std::vector<Border> kNone;
    const auto it = borders_.find(node);
    return it == borders_.end() ? kNone : it->second;
}

uint32_t NodeAdjacency::border(int64_t a, int64_t b) const {
    for (const auto& border : borders(a))
        if (border.node == b) return border.cells;
    return 0;
}

int64_t VassalLinks::parent(int64_t node) const { return link(node).parent; }

uint8_t VassalLinks::acquired_level(int64_t node) const { return link(node).acquired_level; }

VassalLink VassalLinks::link(int64_t node) const {
    const auto it = links_.find(node);
    return it == links_.end() ? VassalLink{} : it->second;
}

std::vector<int64_t> VassalLinks::vassals(int64_t node) const {
    std::vector<int64_t> out;
    for (const auto& [guid, link] : links_)
        if (link.parent == node && node != 0) out.push_back(guid);
    return out;
}

std::vector<int64_t> VassalLinks::region(int64_t node) const {
    std::vector<int64_t> out{node};
    for (size_t at = 0; at < out.size(); ++at)
        for (const auto vassal : vassals(out[at]))
            if (std::find(out.begin(), out.end(), vassal) == out.end()) out.push_back(vassal);
    return out;
}

int64_t VassalLinks::sovereign(int64_t node) const {
    std::set<int64_t> seen{node};
    while (const auto up = parent(node)) {
        if (!seen.insert(up).second) break;  // never stored: set_parent refuses a cycle
        node = up;
    }
    return node;
}

void VassalLinks::set_parent(int64_t node, int64_t parent) {
    if (parent != 0) {
        const auto below = region(node);
        if (std::find(below.begin(), below.end(), parent) != below.end())
            throw std::invalid_argument("a node cannot stand under itself or a node under it");
    }
    links_[node].parent = parent;
}

void VassalLinks::set_acquired_level(int64_t node, uint8_t level) { links_[node].acquired_level = level; }

uint8_t Vassalship::level_cap(const VassalLinks& links, int64_t node, const LevelOf& level_of) {
    const auto parent = links.parent(node);
    if (!parent) return 6;
    const auto above = level_of(parent);
    return above == 0 ? 0 : static_cast<uint8_t>(above - 1);
}

VassalPlan Vassalship::plan(const VassalshipRules& rules, const NodeAdjacency& adjacency, const VassalLinks& links,
                            int64_t node, uint8_t level, const LevelOf& level_of, const EligibleNode& eligible) {
    VassalPlan out;
    auto region = links.region(node);
    out.region_size = static_cast<uint32_t>(region.size());
    out.required = rules.region_size_at_level[std::min<size_t>(level, rules.region_size_at_level.size() - 1)];
    if (!rules.enabled || level < rules.minimum_level_to_acquire || !eligible(node)) return out;

    // The node's chain upwards: a free node there is its own sovereign, never a vassal to take.
    std::set<int64_t> above;
    for (auto up = links.parent(node); up && above.insert(up).second; up = links.parent(up)) {}
    auto direct = links.vassals(node).size();
    std::set<int64_t> held(region.begin(), region.end());

    while (direct < rules.max_vassals && !(rules.fill_region && out.region_size >= out.required)) {
        // Best first: a border with the node itself, then the longer border (with the node, or with the region), then the guid.
        std::tuple<bool, uint32_t, int64_t> best{false, 0, 0};
        bool found = false;
        const auto consider = [&](int64_t candidate, uint32_t cells, bool own) {
            if (held.count(candidate) || above.count(candidate) || links.parent(candidate) != 0) return;
            if (!eligible(candidate) || level_of(candidate) >= level) return;
            const std::tuple<bool, uint32_t, int64_t> key{own, cells, -candidate};
            if (!found || key > best) best = key, found = true;
        };
        for (const auto& border : adjacency.borders(node)) consider(border.node, border.cells, true);
        if (rules.fill_region)
            for (const auto member : region)
                if (member != node)
                    for (const auto& border : adjacency.borders(member)) consider(border.node, border.cells, false);
        if (!found) break;
        const auto taken = -std::get<2>(best);
        out.taken.push_back(taken);
        for (const auto joined : links.region(taken))
            if (held.insert(joined).second) region.push_back(joined);
        out.region_size = static_cast<uint32_t>(region.size());
        ++direct;
    }
    return out;
}

std::vector<int64_t> Vassalship::outgrown(const VassalshipRules& rules, const VassalLinks& links, int64_t node,
                                          uint8_t level, const LevelOf& level_of) {
    std::vector<int64_t> out;
    for (const auto vassal : links.vassals(node))
        if (level < rules.minimum_level_to_acquire || level_of(vassal) >= level) out.push_back(vassal);
    return out;
}

}  // namespace aoc::world
