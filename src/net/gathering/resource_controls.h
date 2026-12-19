#pragma once
// GM controls over the world's resource nodes, for setting up a gathering
// test (Keith 2026-10-07: "can we make triggers to spawn resources"): spawn a
// node at a spot, respawn, despawn or harvest one by id, do the same to every
// node in a circle, and put everything back. `!res` (docs/chat-commands.md)
// and the admin console's map both drive it; it is a dev command, refused on
// a server without dev tools.
//
// A "node" is any of the three things a player can harvest, each with an id
// that names it on its own (`format_node_id`):
//   - `f:<foliage>#<n>/<uuid>#<n>:<key>`  a placed foliage instance (a tree,
//     a stone, a plant: the 945 path, world/gathering/foliage_cells.h);
//   - `a<hex>`  a GatherableActor a GM placed (`!gatherable`, `!res spawn`,
//     net/gathering/gatherable_actors.h);
//   - `r<n>`  a rare spawner's placement (net/gathering/gatherable_spawns.h).
// Every rule about what "respawn" or "harvested" does to one of them lives in
// the system that owns it (FoliageComponentState::refill, GatherableActors::
// mark_gathered, GatherableSpawnService::request_respawn, ...); this file
// parses the command, picks the nodes, remembers which foliage spots a GM
// hid, and reports. The host's own lookups go through IResourceNodeSink.
#include "net/console/command_answer.h"
#include "world/gathering/gatherable_spawn_index.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::net {

enum class ResourceNodeKind { Foliage, Actor, Rare };

struct ResourceNodeId {
    ResourceNodeKind kind = ResourceNodeKind::Actor;
    uint64_t id = 0;                               // Actor: actor id; Rare: placement id
    aoc::world::GatherableComponentRef component;  // Foliage only
    int32_t key = 0;                               // Foliage only: OriginalInstanceIndex
    auto operator<=>(const ResourceNodeId&) const = default;
    bool operator==(const ResourceNodeId&) const = default;
};

std::string format_node_id(const ResourceNodeId& id);
std::optional<ResourceNodeId> parse_node_id(std::string_view text);

// One node as the host reports it.
struct ResourceNode {
    ResourceNodeId id;
    std::string type;      // the GatherableActorDef's or the foliage species' record name
    uint8_t rarity = 0;    // the tier (0 Common..6 Legendary); 0 for a foliage spot
    double x_cm = 0, y_cm = 0, z_cm = 0;
    bool harvested = false;
    // A foliage spot only: hidden (States 11) -- under a rare, or by a GM's
    // despawn. ResourceControls tells the two apart.
    bool suppressed = false;
    // Seconds from now until this node is full again (Foliage, Actor), or
    // nothing when it has no running timer: full already, hidden by a GM
    // (only `respawn`/`unhide` ends that), or a species/def with no
    // empty_duration (harvested stays harvested until a GM respawns it).
    // A Rare's own re-roll is a whole spawner row, not a per-node timer
    // (world/gatherable_spawner.h), so this is always nothing for one.
    std::optional<double> respawn_in_seconds;
};

// What ResourceControls asks of the server. Every action answers "" when it
// was done, else why not, in words a GM reads.
class IResourceNodeSink {
public:
    virtual ~IResourceNodeSink() = default;

    /// What `nodes_in` lists, or-ed together.
    enum Which : unsigned {
        kHarvestedFoliage = 1,  // foliage spots harvested (Empty), not the hidden ones
        kEveryFoliage = 2,      // every foliage spot, full, harvested or hidden (568k world-wide: a circle only)
        kActors = 4,            // GM-placed GatherableActors (not a rare's own actor)
        kRares = 8,             // rare spawner placements
    };
    /// Every node of `which` within radius_cm of (x_cm, y_cm), 2D; a
    /// negative radius is the whole world.
    virtual std::vector<ResourceNode> nodes_in(double x_cm, double y_cm, double radius_cm, unsigned which) = 0;
    virtual std::optional<ResourceNode> node(const ResourceNodeId& id) = 0;

    virtual std::string respawn(const ResourceNodeId& id) = 0;  // full again now
    virtual std::string harvest(const ResourceNodeId& id) = 0;  // harvested, its own respawn clock running
    virtual std::string despawn(const ResourceNodeId& id) = 0;  // gone (a foliage spot: hidden)
    virtual std::string unhide(const ResourceNodeId& id) = 0;   // a foliage spot a GM hid stands again
    /// Every rare spawner row re-rolls now (`!rares reroll`).
    virtual void reroll_rares() = 0;

    struct Kind {
        uint64_t def_id = 0;
        std::string name;
    };
    /// Spawnable kinds for `text`: an exact name first when there is one,
    /// else every kind whose name holds it, shortest first.
    virtual std::vector<Kind> kinds(const std::string& text) = 0;
    /// The floor a node at (x, y) stands on: the ground's height, else
    /// `near_z` itself; nothing when neither is known.
    virtual std::optional<double> floor_z(double x_cm, double y_cm, std::optional<double> near_z) = 0;
    /// Places a GM node; its id, or nothing with `error` set.
    virtual std::optional<ResourceNodeId> spawn(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm,
                                                double z_cm, std::string& error) = 0;
};

class ResourceControls {
public:
    explicit ResourceControls(IResourceNodeSink& sink) : sink_(sink) {}

    using Reply = std::function<void(std::string)>;
    /// `!res <words...>`. `here` is the caller's position (a character's
    /// capsule middle), nothing when the server does not know it yet or no
    /// one is asking (the console's dev API, devtools/console/dev_api.h:
    /// every word that needs a spot then has to carry "at x y"). Each line
    /// goes to `reply` as it did, and the answer says whether it ran or why
    /// not (CommandAnswer::code), with the same lines.
    CommandAnswer command(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
                          const Reply& reply);

    /// Places one node on an exact floor already verified by the native map adapter. Keeps normal kind/tier
    /// resolution and spawning, but never substitutes terrain height for a reviewed cave or bridge floor.
    CommandAnswer spawn_at(const std::string& kind, int tier, const std::array<double, 3>& floor);

    /// The changed nodes for the console's map, written into the server's
    /// status file every second (devtools/console/server_status.h): every
    /// GM-placed node, and every foliage spot that is harvested or a GM hid.
    /// Rare placements are not here: the console reads them from the
    /// database the spawn worker writes.
    nlohmann::json status_json();
    /// Shared immutable snapshot of `status_json()`, avoiding per-second deep
    /// copies and destructions of up to 5,000 JSON nodes on the combat thread.
    std::shared_ptr<const nlohmann::json> status_json_shared();

    /// Spots a GM hid with `despawn`, so `respawn` and the map can tell them
    /// from the spots a rare stands on.
    bool hidden_by_gm(const ResourceNodeId& id) const { return hidden_.count(id) != 0; }

    // The widest circle `harvested` and `despawn` act on: full foliage spots
    // are listed one by one, and a world's worth is 568k of them.
    static constexpr double kMaxWideActionRadiusCm = 100000.0;
    static constexpr size_t kMaxSpawnCount = 50;

private:
    enum class Action { Respawn, Harvest, Despawn };
    std::string act(Action action, const ResourceNode& node);
    void run(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
             CommandAnswer& out);
    void area(Action action, const std::vector<std::string>& words, size_t at,
              const std::optional<std::array<double, 3>>& here, CommandAnswer& out);
    void spawn(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
               CommandAnswer& out, bool exact_floor = false);
    void list_around(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
                     bool respawning_only, CommandAnswer& out);
    void reset(CommandAnswer& out);
    std::string describe(const ResourceNode& node, const std::optional<std::array<double, 3>>& from) const;
    std::string state_of(const ResourceNode& node) const;
    // "back in 4 min" / "never respawns" for a harvested node, else nothing
    // (full, hidden, under a rare, or a Rare: no per-node timer for one of
    // those -- see ResourceNode::respawn_in_seconds).
    std::optional<std::string> respawn_text(const ResourceNode& node) const;
    // One node as the status file and the dev API list it.
    nlohmann::json node_json(const ResourceNode& node) const;

    IResourceNodeSink& sink_;
    std::set<ResourceNodeId> hidden_;  // foliage spots a GM despawned
    // `status_json_shared`'s last immutable snapshot and when it was built (kept 30 s, resource_controls.cpp).
    std::shared_ptr<const nlohmann::json> status_cache_;
    std::chrono::steady_clock::time_point status_built_{};
};

}  // namespace aoc::net
