// ResourceControls (src/net/gathering/resource_controls.h), the GM `!res`
// command, against a recording sink: what each word does to which node, and
// what it refuses. The sink stands in for the server's three node owners
// (foliage spots, GM actor nodes, rare placements); every number here is the
// test's own.
#include "net/gathering/resource_controls.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>
#include <map>
#include <limits>
#include <string>
#include <vector>

using namespace aoc::net;

namespace {

ResourceNodeId foliage_id(int32_t key) {
    ResourceNodeId id;
    id.kind = ResourceNodeKind::Foliage;
    id.component = {"InstancedFoliageActor_25600_-3_7", 1, "IntrepidGatherableFISMC", 4};
    id.key = key;
    return id;
}

ResourceNodeId other_id(ResourceNodeKind kind, uint64_t n) {
    ResourceNodeId id;
    id.kind = kind;
    id.id = n;
    return id;
}

struct FakeSink final : IResourceNodeSink {
    std::map<ResourceNodeId, ResourceNode> nodes;
    std::vector<std::string> calls;
    bool rerolled = false;
    uint64_t next_actor = 0x100;
    std::optional<double> ground = 500.0;
    size_t floor_reads = 0;

    void put(ResourceNodeId id, std::string type, double x, double y, bool harvested = false, bool suppressed = false,
             std::optional<double> respawn_in_seconds = std::nullopt) {
        ResourceNode n;
        n.id = id;
        n.type = std::move(type);
        n.x_cm = x; n.y_cm = y; n.z_cm = 0;
        n.harvested = harvested;
        n.suppressed = suppressed;
        n.respawn_in_seconds = respawn_in_seconds;
        nodes[id] = n;
    }
    std::vector<ResourceNode> nodes_in(double x, double y, double r, unsigned which) override {
        std::vector<ResourceNode> out;
        for (const auto& [id, n] : nodes) {
            if (r >= 0 && std::hypot(n.x_cm - x, n.y_cm - y) > r) continue;
            const bool foliage = id.kind == ResourceNodeKind::Foliage;
            if (foliage && !(which & kEveryFoliage) &&
                !((which & kHarvestedFoliage) && n.harvested && !n.suppressed))
                continue;
            if (id.kind == ResourceNodeKind::Actor && !(which & kActors)) continue;
            if (id.kind == ResourceNodeKind::Rare && !(which & kRares)) continue;
            out.push_back(n);
        }
        return out;
    }
    std::optional<ResourceNode> node(const ResourceNodeId& id) override {
        const auto it = nodes.find(id);
        if (it == nodes.end()) return std::nullopt;
        return it->second;
    }
    std::string respawn(const ResourceNodeId& id) override {
        calls.push_back("respawn " + format_node_id(id));
        nodes[id].harvested = false;
        return {};
    }
    std::string harvest(const ResourceNodeId& id) override {
        calls.push_back("harvest " + format_node_id(id));
        nodes[id].harvested = true;
        return {};
    }
    std::string despawn(const ResourceNodeId& id) override {
        calls.push_back("despawn " + format_node_id(id));
        if (id.kind == ResourceNodeKind::Foliage) nodes[id].suppressed = true;
        else nodes.erase(id);
        return {};
    }
    std::string unhide(const ResourceNodeId& id) override {
        calls.push_back("unhide " + format_node_id(id));
        nodes[id].suppressed = false;
        return {};
    }
    void reroll_rares() override { rerolled = true; }
    std::vector<Kind> kinds(const std::string& text) override {
        if (text == "nothing") return {};
        return {{0x5429e633b8c5004aULL, "Metal_Copper_Large"}, {0x5429e633b8c5004bULL, "Metal_Copper_Large_2"}};
    }
    std::optional<double> floor_z(double, double, std::optional<double> near_z) override {
        ++floor_reads;
        if (ground) return ground;
        return near_z;
    }
    std::optional<ResourceNodeId> spawn(uint64_t def_id, uint8_t rarity, double x, double y, double z,
                                        std::string&) override {
        const auto id = other_id(ResourceNodeKind::Actor, next_actor++);
        put(id, def_id == 0x5429e633b8c5004aULL ? "Metal_Copper_Large" : "?", x, y);
        nodes[id].rarity = rarity;
        nodes[id].z_cm = z;
        return id;
    }
};

struct Replies {
    std::vector<std::string> lines;
    ResourceControls::Reply sink() {
        return [this](std::string text) { lines.push_back(std::move(text)); };
    }
    const std::string& last() const { return lines.back(); }
    bool any_contains(const std::string& text) const {
        for (const auto& l : lines)
            if (l.find(text) != std::string::npos) return true;
        return false;
    }
};

std::vector<std::string> words(std::initializer_list<const char*> list) { return {list.begin(), list.end()}; }

}  // namespace

int main() {
    const std::optional<std::array<double, 3>> here = std::array<double, 3>{1000.0, 2000.0, 574.7};

    // -- ids: each kind's id reads back as itself; nonsense is refused.
    {
        for (const auto& id : {foliage_id(19), other_id(ResourceNodeKind::Actor, 0xabc123),
                               other_id(ResourceNodeKind::Rare, 4711)}) {
            const auto text = format_node_id(id);
            const auto back = parse_node_id(text);
            assert(back && *back == id);
        }
        assert(format_node_id(foliage_id(19)) == "f:InstancedFoliageActor_25600_-3_7#1/IntrepidGatherableFISMC#4:19");
        assert(format_node_id(other_id(ResourceNodeKind::Actor, 0xabc123)) == "aabc123");
        assert(format_node_id(other_id(ResourceNodeKind::Rare, 4711)) == "r4711");
        assert(!parse_node_id("x12"));
        assert(!parse_node_id("f:nohash/also:1"));
        assert(!parse_node_id("rabc"));
        std::cout << "  [ok] node ids round-trip, nonsense is refused\n";
    }

    // -- spawn: count nodes on a spiral inside the spread, each on the floor
    // the sink gives, at the tier asked, around `at`.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        Replies r;
        controls.command(words({"spawn", "copper", "tier", "3", "at", "5000", "6000", "count", "8", "spread", "10"}),
                         here, r.sink());
        size_t spawned = 0;
        for (const auto& [id, n] : sink.nodes) {
            if (id.kind != ResourceNodeKind::Actor) continue;
            ++spawned;
            assert(n.rarity == 3);
            assert(n.z_cm == 500.0);
            assert(std::hypot(n.x_cm - 5000.0, n.y_cm - 6000.0) <= 1000.0 + 1e-6);
        }
        assert(spawned == 8);
        // No two on one spot.
        std::vector<std::pair<double, double>> spots;
        for (const auto& [id, n] : sink.nodes) spots.push_back({n.x_cm, n.y_cm});
        for (size_t i = 0; i < spots.size(); ++i)
            for (size_t j = i + 1; j < spots.size(); ++j)
                assert(std::hypot(spots[i].first - spots[j].first, spots[i].second - spots[j].second) > 50.0);
        assert(r.any_contains("Spawned Metal_Copper_Large x8 tier 3"));
        assert(r.any_contains("2 kinds matched, first taken"));

        // No `at`: 3 m beside the caller, one node.
        Replies one;
        controls.command(words({"spawn", "copper", "2"}), here, one.sink());
        assert(one.any_contains("x1 tier 2 around (1300, 2000)"));

        // Refusals: a tier past 6, a count past the cap, an unknown kind, no
        // floor and no z.
        Replies bad;
        controls.command(words({"spawn", "copper", "tier", "7"}), here, bad.sink());
        assert(bad.any_contains("0 (Common) to 6"));
        controls.command(words({"spawn", "copper", "count", "51"}), here, bad.sink());
        assert(bad.any_contains("count is 1 to 50"));
        controls.command(words({"spawn", "nothing"}), here, bad.sink());
        assert(bad.any_contains("No spawnable kind"));
        sink.ground.reset();
        controls.command(words({"spawn", "copper", "at", "1", "2"}), here, bad.sink());
        assert(bad.any_contains("no ground known"));
        std::cout << "  [ok] spawn: a spiral of count nodes at the tier, on the floor, and its refusals\n";
    }

    // -- a map's exact native floor keeps a bridge or cave height even when terrain reports another floor.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        const auto placed = controls.spawn_at("copper", 3, {10, 20, 90});
        assert(placed.ok && sink.nodes.size() == 1 && sink.floor_reads == 0);
        const auto& node = sink.nodes.begin()->second;
        assert(node.x_cm == 10 && node.y_cm == 20 && node.z_cm == 90 && node.rarity == 3);
        assert(!controls.spawn_at("copper", 7, {10, 20, 90}).ok);
        assert(!controls.spawn_at("nothing", 3, {10, 20, 90}).ok);
        assert(!controls.spawn_at("copper", 3, {10, 20, std::numeric_limits<double>::quiet_NaN()}).ok);
        assert(!controls.spawn_at("copper", 3, {10000001, 20, 90}).ok);
        assert(sink.nodes.size() == 1 && sink.floor_reads == 0);
        // Existing command/manual placement still asks the world's normal terrain/fallback resolver.
        Replies legacy;
        assert(controls.command(words({"spawn", "copper", "at", "10", "20", "90"}), std::nullopt, legacy.sink()).ok);
        assert(sink.nodes.size() == 2 && sink.floor_reads == 1 && sink.nodes.rbegin()->second.z_cm == 500);
        std::cout << "  [ok] reviewed native floor placement stays exact; ordinary placement still resolves terrain\n";
    }

    // -- one node by id: respawn a harvested one, harvest a full one,
    // refuse what is already so, and `set` reads the same three.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(1), "Tree_Oak_Large", 1000, 2000, /*harvested=*/true);
        sink.put(other_id(ResourceNodeKind::Actor, 0x55), "Metal_Iron_Large", 1100, 2000);
        Replies r;
        controls.command(words({"respawn", format_node_id(foliage_id(1)).c_str()}), here, r.sink());
        assert(r.last().find("Respawned f:") == 0);
        assert(!sink.nodes[foliage_id(1)].harvested);
        controls.command(words({"respawn", format_node_id(foliage_id(1)).c_str()}), here, r.sink());
        assert(r.last().find("already full") != std::string::npos);
        controls.command(words({"set", "a55", "harvested"}), here, r.sink());
        assert(sink.nodes[other_id(ResourceNodeKind::Actor, 0x55)].harvested);
        controls.command(words({"harvested", "a55"}), here, r.sink());
        assert(r.last().find("already harvested") != std::string::npos);
        controls.command(words({"info", "a55"}), here, r.sink());
        // FakeSink models no respawn timer at all, so a harvested node here
        // always reads "never respawns" (ResourceControls::respawn_text).
        assert(r.last() == "a55 Metal_Iron_Large tier 0 (1100, 2000, 0) harvested, never respawns, 1 m");
        controls.command(words({"respawn", "a99"}), here, r.sink());
        assert(r.last() == "No node a99");
        std::cout << "  [ok] one node: respawn, harvested, set, info and their refusals\n";
    }

    // -- a foliage spot a GM hid comes back on respawn; a spot a rare stands
    // on is refused, never un-hidden.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(2), "Stone_Granite_Large", 1000, 2000);
        sink.put(foliage_id(3), "Stone_Granite_Large", 1000, 2100, false, /*suppressed=*/true);  // under a rare
        Replies r;
        controls.command(words({"despawn", format_node_id(foliage_id(2)).c_str()}), here, r.sink());
        assert(sink.nodes[foliage_id(2)].suppressed);
        assert(controls.hidden_by_gm(foliage_id(2)));
        controls.command(words({"info", format_node_id(foliage_id(2)).c_str()}), here, r.sink());
        assert(r.last().find(" hidden, ") != std::string::npos);
        controls.command(words({"respawn", format_node_id(foliage_id(3)).c_str()}), here, r.sink());
        assert(r.last().find("a rare stands on this spot") != std::string::npos);
        assert(sink.nodes[foliage_id(3)].suppressed);
        controls.command(words({"respawn", format_node_id(foliage_id(2)).c_str()}), here, r.sink());
        assert(!sink.nodes[foliage_id(2)].suppressed);
        assert(!controls.hidden_by_gm(foliage_id(2)));
        std::cout << "  [ok] a hidden spot comes back on respawn; a rare's spot is never un-hidden\n";
    }

    // -- area: respawn acts on the harvested nodes inside the circle and of
    // the type only; harvested and despawn are refused past their radius.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(10), "Tree_Oak_Large", 1000, 2000, true);
        sink.put(foliage_id(11), "Tree_Oak_Large", 1500, 2000, true);
        sink.put(foliage_id(12), "Stone_Granite_Large", 1200, 2000, true);
        sink.put(foliage_id(13), "Tree_Oak_Large", 9000, 2000, true);  // outside 30 m
        sink.put(foliage_id(14), "Tree_Oak_Large", 1100, 2000);          // full
        sink.put(other_id(ResourceNodeKind::Rare, 7), "Gem_Ruby_Large", 1300, 2000, true);
        Replies r;
        controls.command(words({"area", "respawn", "30", "type", "oak"}), here, r.sink());
        assert(r.last().find("Respawned 2 of 2 node(s) within 30 m of (1000, 2000) of type \"oak\"") == 0);
        assert(!sink.nodes[foliage_id(10)].harvested && !sink.nodes[foliage_id(11)].harvested);
        assert(sink.nodes[foliage_id(12)].harvested && sink.nodes[foliage_id(13)].harvested);
        assert(sink.nodes[other_id(ResourceNodeKind::Rare, 7)].harvested);

        controls.command(words({"area", "respawn", "30"}), here, r.sink());  // no type: the stone and the rare too
        assert(r.last().find("Respawned 2 of 2") == 0);
        assert(!sink.nodes[other_id(ResourceNodeKind::Rare, 7)].harvested);

        controls.command(words({"area", "harvested", "10", "at", "1000", "2000"}), here, r.sink());
        assert(sink.nodes[foliage_id(14)].harvested && sink.nodes[foliage_id(10)].harvested);
        controls.command(words({"area", "harvested", "world"}), here, r.sink());
        assert(r.last().find("at most 1000 m") != std::string::npos);
        controls.command(words({"area", "despawn", "2000"}), here, r.sink());
        assert(r.last().find("at most 1000 m") != std::string::npos);
        controls.command(words({"area", "respawn", "world", "type", "oak"}), here, r.sink());
        assert(r.last().find("in the world") != std::string::npos);
        assert(!sink.nodes[foliage_id(13)].harvested);
        std::cout << "  [ok] area: only the circle, only the type, only the nodes the action changes\n";
    }

    // -- reset: harvested spots and rares full again, hidden spots back, GM
    // nodes removed, rares re-rolled; then the status list is empty.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(20), "Plant_Flax", 0, 0, true);
        sink.put(foliage_id(21), "Plant_Flax", 10, 0);
        sink.put(other_id(ResourceNodeKind::Rare, 8), "Gem_Ruby_Large", 20, 0, true);
        sink.put(other_id(ResourceNodeKind::Actor, 0x77), "Metal_Copper_Large", 30, 0);
        Replies r;
        controls.command(words({"despawn", format_node_id(foliage_id(21)).c_str()}), here, r.sink());

        const auto shared_first = controls.status_json_shared();
        const auto shared_second = controls.status_json_shared();
        assert(shared_first && shared_first.get() == shared_second.get());
        const auto status = *shared_first;
        assert(status["total"] == 3);  // the harvested spot, the GM node, the hidden spot -- not the rare
        bool saw_hidden = false;
        for (const auto& n : status["nodes"]) {
            assert(n["kind"] != "rare");
            if (n["id"] == format_node_id(foliage_id(21))) saw_hidden = n["state"] == "hidden";
        }
        assert(saw_hidden);

        controls.command(words({"reset"}), here, r.sink());
        assert(r.last().find("Reset: 2 harvested node(s) full again, 1 hidden spot(s) back, 1 GM node(s) removed") == 0);
        assert(sink.rerolled);
        assert(!sink.nodes[foliage_id(20)].harvested && !sink.nodes[foliage_id(21)].suppressed);
        assert(!sink.nodes.count(other_id(ResourceNodeKind::Actor, 0x77)));
        const auto shared_after = controls.status_json_shared();
        assert(shared_after && shared_after.get() != shared_first.get());
        assert((*shared_after)["total"] == 0);
        assert(controls.status_json()["total"] == 0);
        std::cout << "  [ok] reset puts everything back; the status list follows\n";
    }

    // -- near: nearest first, the type filter, and words it does not know.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(30), "Tree_Oak_Large", 1500, 2000);
        sink.put(foliage_id(31), "Tree_Ash_Large", 1100, 2000);
        Replies r;
        controls.command(words({"near", "10", "type", "oak"}), here, r.sink());
        assert(r.lines.size() == 2 && r.lines[0].find("Tree_Oak_Large") != std::string::npos);
        assert(r.last() == "1 node(s) within 10 m");
        Replies all;
        controls.command(words({"near"}), here, all.sink());
        assert(all.lines[0].find("Tree_Ash_Large") != std::string::npos);  // 1 m away, before the oak at 5 m
        Replies unknown;
        controls.command(words({"wiggle"}), here, unknown.sink());
        assert(unknown.last().find("Unknown !res command") == 0);
        std::cout << "  [ok] near lists nearest first and filters by type\n";
    }

    // -- times: only harvested/hidden nodes, each with a countdown; full
    // nodes and rares (no per-node timer) are left out.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(40), "Tree_Oak_Large", 1000, 2000, /*harvested=*/true, false, 240.0);  // 4 min left
        sink.put(foliage_id(41), "Tree_Ash_Large", 1000, 2000, /*harvested=*/false);               // full: excluded
        sink.put(other_id(ResourceNodeKind::Actor, 0x60), "Metal_Iron_Large", 1000, 2000,
                 /*harvested=*/true, false, 0.0);  // due now
        sink.put(other_id(ResourceNodeKind::Rare, 0x61), "Stone_Limestone_Large", 1000, 2000,
                 /*harvested=*/true);  // a rare: no per-node timer, excluded
        sink.put(foliage_id(42), "Tree_Birch_Large", 1000, 2000, /*harvested=*/false);  // a rare stands here: suppressed, not GM-hidden
        sink.nodes[foliage_id(42)].suppressed = true;
        Replies r;
        controls.command(words({"times", "10"}), here, r.sink());
        assert(r.lines.size() == 3);
        assert(r.lines[0].find("Tree_Oak_Large") != std::string::npos && r.lines[0].find("back in 4 min") != std::string::npos);
        assert(r.lines[1].find("Metal_Iron_Large") != std::string::npos && r.lines[1].find("due now") != std::string::npos);
        assert(r.last() == "2 node(s) within 10 m");
        for (const auto& line : r.lines) assert(line.find("Tree_Birch_Large") == std::string::npos);
        std::cout << "  [ok] times lists only harvested/hidden nodes, with a countdown\n";
    }

    // -- times: a GM-hidden spot (despawned by a GM) is listed exactly once,
    // not twice; a spot merely suppressed by a rare standing on it is not listed.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(foliage_id(50), "Tree_Pine_Large", 1000, 2000, /*harvested=*/false);
        Replies despawn;
        controls.command(words({"despawn", format_node_id(foliage_id(50)).c_str()}), here, despawn.sink());
        sink.put(foliage_id(51), "Tree_Maple_Large", 1000, 2000, /*harvested=*/false);
        sink.nodes[foliage_id(51)].suppressed = true;  // a rare stands here, no GM involved
        Replies r;
        controls.command(words({"times", "10"}), here, r.sink());
        size_t pine_count = 0;
        for (const auto& line : r.lines) {
            if (line.find("Tree_Pine_Large") != std::string::npos) ++pine_count;
            assert(line.find("Tree_Maple_Large") == std::string::npos);
        }
        assert(pine_count == 1);
        std::cout << "  [ok] times lists a GM-hidden spot once and skips a rare-suppressed spot\n";
    }

    // -- the answer (CommandAnswer): what the console's dev API reads instead of the
    // lines (devtools/console/dev_api.h). The same lines go to the reply, and a
    // refusal says why in a code; with nobody asking there is no "here", so
    // whatever needs a spot is refused until it is given one.
    {
        FakeSink sink;
        ResourceControls controls(sink);
        sink.put(other_id(ResourceNodeKind::Actor, 0x55), "Metal_Iron_Large", 1100, 2000);
        Replies r;
        auto answer = controls.command(words({"spawn", "copper", "at", "5000", "6000", "count", "2"}), std::nullopt,
                                       r.sink());
        assert(answer.ok && answer.code.empty() && answer.lines == r.lines);
        assert(answer.data.at("ids").size() == 2 && answer.data.at("asked") == 2 &&
               answer.data.at("kind") == "Metal_Copper_Large");
        answer = controls.command(words({"spawn", "copper"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "bad_params" && answer.text().find("give \"at x y\"") != std::string::npos);
        answer = controls.command(words({"near"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "bad_params");
        answer = controls.command(words({"area", "despawn", "10"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "bad_params");
        answer = controls.command(words({"spawn", "nothing", "at", "1", "2"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "not_found");
        answer = controls.command(words({"respawn", "a99"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "not_found" && answer.text() == "No node a99");
        answer = controls.command(words({"respawn", "a55"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "refused" && answer.text() == "a55: already full");
        answer = controls.command(words({"info", "a55"}), std::nullopt, r.sink());
        assert(answer.ok && answer.data.at("node").at("id") == "a55" && answer.data.at("node").at("state") == "full");
        answer = controls.command(words({"despawn", "a55"}), std::nullopt, r.sink());
        assert(answer.ok && answer.text() == "Despawned a55 Metal_Iron_Large");
        answer = controls.command(words({"area", "respawn", "world"}), std::nullopt, r.sink());
        assert(answer.ok && answer.data.contains("done") && answer.data.contains("matched"));
        answer = controls.command(words({"reset"}), std::nullopt, r.sink());
        assert(answer.ok && answer.data.at("refused") == 0);
        answer = controls.command(words({"wiggle"}), std::nullopt, r.sink());
        assert(!answer.ok && answer.code == "bad_params");
        std::cout << "  [ok] the answer: ok or a code (bad_params, not_found, refused) with the same lines, ids and "
                     "counts in data; with no caller a spot must be given\n";
    }

    std::cout << "resource controls checks passed\n";
    return 0;
}
