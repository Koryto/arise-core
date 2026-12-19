#pragma once
// Vassalship: which node stands under which, and what that holds back (protocol notes "Vassalship"). Rules and
// the links only -- the live links are NodeLevels' (features/nodes/net/node_levels.h), the stored ones NodeVassalStore's
// (features/nodes/storage/node_vassal_store.h), and NodeLevelService moves them (a level-up takes vassals, a won siege
// frees them).
//
// What is evidenced (protocol notes "Vassalship"):
//  - the live client's CacheDB t335 FVassalshipDefRecord MaxLevelVassalshipDef, the def record_constants.json names
//    (vassalship_defs[0]): MinimumLevelToAcquireVassals Village, MaxNumOfVassals 10, RequiredRegionSizeAtLevel
//    1,1,1,2,5,11,255, MaxNumOfMaxLevelNodes 5; the shipped config/nodes.json "vassalship" holds these numbers;
//  - the retail snapshot's 18 ParentNodeGuid links (src/tests/test_node_table_codec.cpp replay_nodes): every parent stands
//    above its vassal, every Village under a Town and every Encampment under a Village but one waits at 100 percent (so a
//    vassal stops one level below its parent: ELevelUpStatus::ViolatesSovereignLevel), every Village's region is 2 nodes and
//    four of the five Towns' 5 (RequiredRegionSizeAtLevel), and no Default node is in a link;
//  - design/node-adjacency.json, the client's own ZOI area map: 16 of the 18 links join ZOI neighbours, the other two join a
//    node to its parent's region (Vinebreach borders Arisalon, Kal Torhum borders Dhurgrum).
// What is inferred, and therefore a setting: the order vassals are taken in (the longest border first), that a level-up
// whose region falls short still happens (`region_required` false; retail refuses with AcquireVassalsFailed), that a
// Default node is never a vassal (`settlements_only`), and the ChildNodeDesiredLevelRules slots (a Town's region holds two
// Villages and two Encampments), which are not modelled: every vassal taken is the taker's own.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace aoc::world {

// config/nodes.json "vassalship" (NodeSettings::load).
struct VassalshipRules {
    // Off: nobody is ever a vassal, and nothing below holds a level back. Also off when the server has no adjacency.
    bool enabled = false;
    // MinimumLevelToAcquireVassals (ENodeLevel 3, Village): a node below it takes none and keeps none.
    uint8_t minimum_level_to_acquire = 3;
    // MaxNumOfVassals: a node's own (direct) vassals at most.
    uint32_t max_vassals = 10;
    // RequiredRegionSizeAtLevel, by ENodeLevel: how many nodes a region (the node and every node under it) holds at that level.
    std::array<uint32_t, 7> region_size_at_level{1, 1, 1, 2, 5, 11, 255};
    // "acquire": "region" (true) takes nodes bordering the region, the longest border first, until it holds
    // region_size_at_level[level]; "bordering" (false) takes every free node that borders the node itself.
    bool fill_region = true;
    // A level-up whose region cannot reach region_size_at_level is refused (retail's AcquireVassalsFailed). Off as shipped.
    bool region_required = false;
    // Only a settlement (one of the four typed kinds) is ever a vassal or takes one; the Default nodes never.
    bool settlements_only = true;
};

// design/node-adjacency.json (design generator): each node's ZOI neighbours on the client's area map, with the
// length of the shared border in 512 cm cell edges.
class NodeAdjacency {
public:
    struct Border {
        int64_t node = 0;
        uint32_t cells = 0;
    };
    /// Throws std::runtime_error on a document that is not the generator's shape.
    static NodeAdjacency from_json(const nlohmann::json& document);
    static NodeAdjacency load(const std::filesystem::path& path);

    /// The node's neighbours, the longest border first; empty for a node the file does not list.
    const std::vector<Border>& borders(int64_t node) const;
    /// The shared border of `a` and `b` in cell edges, 0 when they do not touch.
    uint32_t border(int64_t a, int64_t b) const;
    bool empty() const { return borders_.empty(); }
    size_t size() const { return borders_.size(); }

private:
    std::map<int64_t, std::vector<Border>> borders_;
};

// One node's row: its parent (0: free, a sovereign) and the level at which it last took vassals (0: never), so a restart
// does not take them again, nor a freed node back.
struct VassalLink {
    int64_t parent = 0;
    uint8_t acquired_level = 0;
    bool operator==(const VassalLink&) const = default;
};

class VassalLinks {
public:
    VassalLinks() = default;
    explicit VassalLinks(std::map<int64_t, VassalLink> links) : links_(std::move(links)) {}

    int64_t parent(int64_t node) const;
    uint8_t acquired_level(int64_t node) const;
    /// The node's own vassals, by guid.
    std::vector<int64_t> vassals(int64_t node) const;
    /// The node's region: the node first, then every node under it, nearest first.
    std::vector<int64_t> region(int64_t node) const;
    /// The top of the node's chain: itself when it is free.
    int64_t sovereign(int64_t node) const;
    /// The link as stored after a change: 0 frees the node. A parent that would make a cycle throws std::invalid_argument.
    void set_parent(int64_t node, int64_t parent);
    void set_acquired_level(int64_t node, uint8_t level);
    VassalLink link(int64_t node) const;
    const std::map<int64_t, VassalLink>& all() const { return links_; }

private:
    std::map<int64_t, VassalLink> links_;
};

using LevelOf = std::function<uint8_t(int64_t)>;
using EligibleNode = std::function<bool(int64_t)>;

// What a node takes on reaching a level.
struct VassalPlan {
    std::vector<int64_t> taken;  // in the order taken
    uint32_t region_size = 1;    // the region once they are taken
    uint32_t required = 1;       // region_size_at_level at the level
    bool enough() const { return region_size >= required; }
};

struct Vassalship {
    /// The highest level `node` may stand at: one below its parent's (ViolatesSovereignLevel); 6 for a free node.
    static uint8_t level_cap(const VassalLinks& links, int64_t node, const LevelOf& level_of);

    /// The nodes `node` takes on reaching `level` (nothing below rules.minimum_level_to_acquire, or with the rules off):
    /// free nodes, eligible, below `level`, neither in its region nor above it in its chain, that border the node --
    /// with fill_region, the region -- taken one at a time, each bringing its own region along, a direct border before
    /// one with the region and then the longer border first (ties by guid), until the node holds rules.max_vassals or,
    /// with fill_region, its region reaches rules.region_size_at_level[level]. `links` is not changed.
    static VassalPlan plan(const VassalshipRules& rules, const NodeAdjacency& adjacency, const VassalLinks& links,
                           int64_t node, uint8_t level, const LevelOf& level_of, const EligibleNode& eligible);

    /// The node's own vassals that `level` cannot keep: every one when `level` is below rules.minimum_level_to_acquire,
    /// otherwise each that stands at or above it.
    static std::vector<int64_t> outgrown(const VassalshipRules& rules, const VassalLinks& links, int64_t node,
                                         uint8_t level, const LevelOf& level_of);
};

}  // namespace aoc::world
