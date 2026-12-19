// The attached character's component (net/npc/attached_character_service.h): Tumok's totem tree, which stands on its owner's
// back, the link between the two, and the rules that follow from it. The service runs on a driver that models what
// GameServer gives it -- the population actors, the blueprint catalog, the gates, the combat board, the connections' views --
// and calls back into the service the way GameServer does: standing a tree stands through `stand_placed_creature`, which
// calls `stand` on the new actor, and retiring one goes through `retire_population_corpse`, which calls `detach` on the tree.
// test_attached_character pins GameServer's own call sites by reading the source; this test drives the rules.
//
// Every scene is named and says what it proves; a failure prints `[FAIL] <scene>: <reason>`, so a mutant of the service is
// told by the scene it breaks.
#include "net/npc/attached_character_service.h"
#include "protocol/emit/combat_info_codec.h"

#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using aoc::net::AttachedCharacterService;
using aoc::net::IAttachedCharacterSink;
using aoc::net::PopulationDelivery;
using aoc::net::StoodAttachedCharacter;
using aoc::world::MobBehaviour;
using aoc::world::MonsterDefinition;
using aoc::world::NpcPlacement;
using aoc::world::NpcRole;
using Views = std::map<uint64_t, PopulationDelivery>;

void check(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

constexpr uint64_t kOwner = 0x100;
constexpr uint64_t kOtherOwner = 0x101;
constexpr uint64_t kFirstMinted = 0x200;
constexpr const char* kTreeClass = "CyclopsShaman_TotemTree_C";
constexpr const char* kSocket = "hand_weapon_rSocket";
const std::string kKey = "127.0.0.1:7000";

std::shared_ptr<MonsterDefinition> definition(const std::string& archetype, const std::string& tree_class = {},
                                              const std::string& socket = {}) {
    auto def = std::make_shared<MonsterDefinition>();
    def->archetype = archetype;
    def->attached_character_class = tree_class;
    def->attached_character_socket = socket;
    return def;
}

PopulationDelivery view(bool opened) {
    PopulationDelivery delivery;
    delivery.opened = opened;
    return delivery;
}

/// What the service saw of its own links when the sink was asked to retire a tree.
struct Retired {
    uint64_t tree = 0;
    std::string why;
    bool tree_linked = false;       // service.linked(tree) at the call
    uint64_t owners_tree = 0;       // service.tree_of(`watched_owner`) at the call
};

struct Sent {
    std::string key;
    uint64_t tree = 0, owner = 0;
    std::string socket;
};

struct Moved {
    uint64_t tree = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
};

struct Targetability {
    uint64_t tree = 0;
    bool invulnerable = false;
    bool not_targetable = false;
};

struct DetachedBroadcast {
    uint64_t tree = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
};

struct ReattachedBroadcast {
    uint64_t tree = 0, owner = 0;
    std::string socket;
};

struct SentPlanted {
    std::string key;
    uint64_t tree = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
};

uint64_t read_lsb_bits(const uint8_t* data, size_t& bit_pos, int count) {
    uint64_t value = 0;
    for (int i = 0; i < count; ++i) {
        const size_t at = bit_pos++;
        if ((data[at >> 3] >> (at & 7)) & 1u) value |= (uint64_t(1) << i);
    }
    return value;
}

uint64_t read_small_sip(const uint8_t* data, size_t& bit_pos) {
    // Values < 128 in UE5 SerializeIntPacked travel in 8 bits: [0 continuation][7-bit value].
    const uint64_t byte = read_lsb_bits(data, bit_pos, 8);
    check((byte & 1u) == 0, "expected single-byte SIP");
    return byte >> 1;
}

/// GameServer's side of the sink, as a model: `population_actors_`, the blueprint catalog, `population_gate_closed_`, the
/// combat board and the one connection's sends. Its `stand` and `retire` call the service back, as GameServer's do.
struct World final : IAttachedCharacterSink {
    AttachedCharacterService service{*this};
    std::map<uint64_t, NpcPlacement> actors;                                         // population_actors_
    std::map<std::string, std::shared_ptr<const MonsterDefinition>> blueprints;      // the catalog
    bool design = true;                                                              // stat_design_
    std::set<uint64_t> closed;                                                       // population_gate_closed_
    std::map<uint64_t, bool> gated;                                                  // the combat board: actor -> gated
    std::set<uint64_t> dead;                                                         // combatants that are not alive
    std::map<uint64_t, std::set<std::string>> hated;                                 // actor -> connections on its hate map
    std::vector<NpcPlacement> stood;                                                 // what stand was asked to stand
    std::vector<Retired> retired;
    std::vector<uint64_t> let_go;                                                    // let_go_everywhere
    std::vector<Sent> sends;
    std::vector<Moved> moves;
    std::vector<Targetability> targetabilities;
    std::vector<DetachedBroadcast> detached_broadcasts;
    std::vector<ReattachedBroadcast> reattached_broadcasts;
    std::vector<SentPlanted> planted_sends;
    bool send_ok = true;
    bool send_planted_ok = true;
    bool stand_throws = false;
    bool owner_world_boss_tuned = false;
    double ground_z_offset = 0.0;
    uint64_t watched_owner = kOwner;
    uint64_t next_actor = kFirstMinted;

    World() {
        // The tree's own blueprint names an attached character of its own, which a real one does not: a tree whose copy kept
        // it would stand that one too, so it is what shows the copy clearing it.
        blueprints[kTreeClass] = definition(kTreeClass, "Leaf_C", "root_socket");
        blueprints["Leaf_C"] = definition("Leaf_C");
    }

    /// A population actor with a combatant on the board, standing where a shaman stands.
    void add_owner(uint64_t actor = kOwner, const std::string& id = "Shaman_1", const std::string& tree_class = kTreeClass,
                   const std::string& socket = kSocket) {
        NpcPlacement placement;
        placement.id = id;
        placement.archetype = "CyclopsShaman";
        placement.monster_definition = definition("CyclopsShaman", tree_class, socket);
        placement.x_cm = 1200.5;
        placement.y_cm = -340.25;
        placement.z_cm = 77.0;
        placement.yaw_deg = 135.0;
        placement.region = "Redwoods";
        placement.level = 14;
        placement.elite_rank = 2;
        placement.world_boss_tuned = owner_world_boss_tuned;
        placement.behaviour = MobBehaviour::Hostile;
        placement.role = NpcRole::Ambient;
        actors.emplace(actor, std::move(placement));
        gated.emplace(actor, false);
    }

    /// An owner stood, and the tree it stands.
    uint64_t owner_with_tree(uint64_t actor = kOwner) {
        add_owner(actor);
        const auto tree = service.stand(actor);
        check(tree != 0, "the fixture's owner stands a tree");
        return tree;
    }

    // ---- IAttachedCharacterSink ----
    const NpcPlacement* placement(uint64_t actor) const override {
        if (!design) return nullptr;
        const auto it = actors.find(actor);
        return it == actors.end() ? nullptr : &it->second;
    }
    std::shared_ptr<const MonsterDefinition> blueprint(const std::string& class_name) override {
        const auto it = blueprints.find(class_name);
        return it == blueprints.end() ? nullptr : it->second;
    }
    StoodAttachedCharacter stand(NpcPlacement placement) override {
        if (stand_throws) throw std::runtime_error("mint refused");
        const auto actor = next_actor++;
        stood.push_back(placement);
        StoodAttachedCharacter made{actor, placement.archetype};
        actors.emplace(actor, std::move(placement));
        gated.emplace(actor, false);
        service.stand(actor);   // stand_placed_creature stands the new creature's own attached character
        return made;
    }
    void retire(uint64_t tree, const char* why) override {
        retired.push_back({tree, why, service.linked(tree), service.tree_of(watched_owner)});
        actors.erase(tree);
        gated.erase(tree);
        closed.erase(tree);
        service.detach(tree, why);   // retire_population_corpse takes the actor off the attached character's link again
    }
    bool gate_closed(uint64_t actor) const override { return closed.count(actor) > 0; }
    void close_gate(uint64_t actor) override { closed.insert(actor); }
    void open_gate(uint64_t actor) override { closed.erase(actor); }
    void set_gated(uint64_t actor, bool value) override {
        if (const auto it = gated.find(actor); it != gated.end()) it->second = value;
    }
    void let_go_everywhere(uint64_t actor) override { let_go.push_back(actor); }
    bool alive(uint64_t actor) const override { return gated.count(actor) > 0 && dead.count(actor) == 0; }
    bool hates_viewer(uint64_t actor, const std::string& client_key) const override {
        const auto it = hated.find(actor);
        return it != hated.end() && it->second.count(client_key) > 0;
    }
    std::string attachment_socket(uint64_t owner) const override {
        const auto it = actors.find(owner);
        if (it == actors.end() || !it->second.monster_definition) return {};
        return it->second.monster_definition->attached_character_socket;
    }
    bool send_attachment(const std::string& client_key, uint64_t tree, uint64_t owner, const std::string& socket) override {
        sends.push_back({client_key, tree, owner, socket});
        return send_ok;
    }
    std::array<double, 3> move_attached(uint64_t tree, double x, double y, double z, double yaw) override {
        const double gz = z + ground_z_offset;
        moves.push_back({tree, x, y, gz, yaw});
        return {x, y, gz};
    }
    void set_targetability(uint64_t tree, bool invulnerable, bool not_targetable) override {
        targetabilities.push_back({tree, invulnerable, not_targetable});
    }
    void broadcast_detached(uint64_t tree, double x, double y, double z, double yaw) override {
        detached_broadcasts.push_back({tree, x, y, z, yaw});
    }
    void broadcast_reattached(uint64_t tree, uint64_t owner, const std::string& socket) override {
        reattached_broadcasts.push_back({tree, owner, socket});
    }
    bool send_planted(const std::string& client_key, uint64_t tree, double x, double y, double z, double yaw) override {
        planted_sends.push_back({client_key, tree, x, y, z, yaw});
        return send_planted_ok;
    }
};

}  // namespace

int main() {
    // The service logs through spdlog's default logger; the scenes that pin a line read it from here.
    std::ostringstream log_text;
    const auto take_log = [&log_text] {
        auto text = log_text.str();
        log_text.str(std::string());
        log_text.clear();
        return text;
    };
    const auto logger = std::make_shared<spdlog::logger>("test", std::make_shared<spdlog::sinks::ostream_sink_mt>(log_text));
    logger->set_formatter(std::make_unique<spdlog::pattern_formatter>("%l: %v", spdlog::pattern_time_type::local, "\n"));
    spdlog::set_default_logger(logger);

    unsigned failed = 0, scenes = 0;
    const auto scene = [&](const char* name, const std::function<void()>& body) {
        ++scenes;
        take_log();
        try {
            body();
            std::cout << "[ok] " << name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
        } catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << name << ": threw something that is no std::exception\n";
        }
    };

    // ---- stand ----
    scene("stand links the owner and its tree", [] {
        World world;
        world.add_owner();
        const auto tree = world.service.stand(kOwner);
        check(tree == kFirstMinted, "stand answers the actor the sink minted for the tree");
        check(world.stood.size() == 1, "one creature is stood");
        check(world.service.tree_of(kOwner) == tree, "the owner's tree is the one stood");
        check(world.service.linked(kOwner) && world.service.linked(tree), "both ends of the link are linked");
        check(world.service.tree_of(tree) == 0, "the tree has no tree of its own");
        check(world.service.tree_of(kOtherOwner) == 0 && !world.service.linked(kOtherOwner), "an actor with no tree has no link");
    });
    scene("stand puts the tree where the owner stands, stationary", [] {
        World world;
        world.add_owner();
        world.service.stand(kOwner);
        check(world.stood.size() == 1, "one creature is stood");
        const auto& tree = world.stood.front();
        check(tree.id == "Shaman_1:attached", "the tree's placement id is the owner's with :attached, was " + tree.id);
        check(tree.archetype == kTreeClass, "the tree's archetype is its blueprint's, was " + tree.archetype);
        check(tree.x_cm == 1200.5 && tree.y_cm == -340.25 && tree.z_cm == 77.0, "the tree stands at the owner's position");
        check(tree.yaw_deg == 135.0, "the tree faces the owner's way");
        check(tree.region == "Redwoods", "the tree has the owner's region");
        check(tree.level == 14 && tree.elite_rank == 2, "the tree has the owner's level and elite rank");
        check(tree.behaviour == MobBehaviour::Stationary, "the tree is stationary");
        check(tree.role == NpcRole::Ambient, "the tree is ambient");
    });
    scene("stand clears the tree's own attached character", [] {
        World world;
        world.add_owner();
        const auto tree = world.service.stand(kOwner);
        // The sink's stand called `stand` on the tree itself, as stand_placed_creature does; the copy's class is cleared, so
        // it stood nothing for the tree. A copy that kept it would have stood a Leaf_C for the tree.
        check(world.stood.size() == 1, "a tree stands no tree: " + std::to_string(world.stood.size()) + " creatures stood");
        check(world.service.tree_of(tree) == 0, "the tree has no attached character");
        const auto& copy = *world.stood.front().monster_definition;
        check(copy.attached_character_class.empty(), "the tree's copy has no attached character class");
        check(copy.attached_character_socket.empty(), "the tree's copy has no attached character socket");
        const auto& catalog = *world.blueprints.at(kTreeClass);
        check(catalog.attached_character_class == "Leaf_C" && catalog.attached_character_socket == "root_socket",
              "the catalog's own definition is left as it was");
    });
    scene("the tree is not targetable", [] {
        World world;
        world.add_owner();
        world.service.stand(kOwner);
        const auto& def = world.stood.front().monster_definition;
        check(def && def->not_targetable.has_value() && *def->not_targetable, "the tree's copy is not targetable");
        const auto& catalog = *world.blueprints.at(kTreeClass);
        check(!catalog.not_targetable.has_value(), "the catalog's own definition is still targetable");
    });
    scene("the tree is untouchable", [] {
        World world;
        world.add_owner();
        world.service.stand(kOwner);
        const auto& def = world.stood.front().monster_definition;
        check(def && def->untouchable, "the tree's copy is untouchable");
        check(!world.blueprints.at(kTreeClass)->untouchable, "the catalog's own definition is still touchable");
    });
    scene("the tree hides its nameplate while carried", [] {
        World world;
        world.add_owner();
        world.service.stand(kOwner);
        const auto& def = world.stood.front().monster_definition;
        check(def && def->hides_nameplate, "the tree's copy hides its nameplate while carried");
        check(!world.blueprints.at(kTreeClass)->hides_nameplate,
              "the catalog's own definition still shows its nameplate");
    });
    scene("a second stand answers the tree it has", [] {
        World world;
        world.add_owner();
        const auto first = world.service.stand(kOwner);
        const auto second = world.service.stand(kOwner);
        check(second == first, "the second stand answers the first's tree");
        check(world.stood.size() == 1, "one tree stands for two asks: " + std::to_string(world.stood.size()));
    });
    scene("a tree is never stood for a tree", [] {
        World world;
        const auto tree = world.owner_with_tree();
        check(world.service.stand(tree) == 0, "asking a tree for its tree answers 0");
        check(world.stood.size() == 1, "nothing more is stood");
    });
    scene("stand follows the owner's closed gate", [] {
        World world;
        world.add_owner();
        world.closed.insert(kOwner);
        const auto tree = world.service.stand(kOwner);
        check(world.closed.count(tree) == 1, "the tree's gate is closed with the owner's");
        check(world.gated.at(tree), "the tree's combatant is gated");
    });
    scene("stand leaves the tree of an open owner ungated", [] {
        World world;
        const auto tree = world.owner_with_tree();
        check(world.closed.count(tree) == 0, "the tree's gate is open with the owner's");
        check(!world.gated.at(tree), "the tree's combatant is not gated");
    });
    scene("an owner with no tree to stand stands none", [] {
        World world;
        check(world.service.stand(kOwner) == 0, "an actor with no entry stands nothing");
        world.add_owner(kOwner, "Shaman_1", "");
        check(world.service.stand(kOwner) == 0, "a blueprint with no attached character class stands nothing");
        world.add_owner(kOtherOwner);
        world.design = false;
        check(world.service.stand(kOtherOwner) == 0, "a server with no stat design stands nothing");
        check(world.stood.empty() && !world.service.linked(kOwner) && !world.service.linked(kOtherOwner),
              "nothing is stood or linked");
    });
    scene("a missing blueprint stands nothing", [&] {
        World world;
        world.add_owner();
        world.blueprints.erase(kTreeClass);
        check(world.service.stand(kOwner) == 0, "a class the catalog does not have answers 0");
        check(world.stood.empty(), "nothing is stood for a class the catalog does not have");
        check(!world.service.linked(kOwner) && world.service.tree_of(kOwner) == 0, "nothing is linked");
        check(take_log() == "error: [Population] Shaman_1 asks for an attached character CyclopsShaman_TotemTree_C the catalog "
                            "does not have\n",
              "the log line");
    });
    scene("a stand that throws links nothing and is tried again", [&] {
        World world;
        world.add_owner();
        world.stand_throws = true;
        check(world.service.stand(kOwner) == 0, "a stand that throws answers 0");
        check(!world.service.linked(kOwner) && world.service.tree_of(kOwner) == 0, "nothing is linked");
        check(take_log() == "error: [Population] Shaman_1 could not stand its attached character CyclopsShaman_TotemTree_C: "
                            "mint refused\n",
              "the log line");
        world.stand_throws = false;
        const auto tree = world.service.stand(kOwner);
        check(tree == kFirstMinted && world.service.tree_of(kOwner) == tree, "the next ask stands the tree");
    });
    scene("stand says where the tree stands", [&] {
        World world;
        world.add_owner();
        world.service.stand(kOwner);
        check(take_log() == "info: [Population] Shaman_1 actor=0x100 stands its attached character CyclopsShaman_TotemTree_C "
                            "actor=0x200 on hand_weapon_rSocket\n",
              "the log line");
    });

    // ---- detach and deaths ----
    scene("detach of an owner unlinks both ways before it retires the tree", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.detach(kOwner, "its owner left");
        check(world.retired.size() == 1, "the tree is retired once, not again by the retire's own detach: " +
                                             std::to_string(world.retired.size()));
        check(world.retired.front().tree == tree && world.retired.front().why == "its owner left",
              "the tree is retired for the reason it was given");
        check(!world.retired.front().tree_linked, "the tree is already unlinked when the sink retires it");
        check(world.retired.front().owners_tree == 0, "the owner is already unlinked when the sink retires the tree");
        check(!world.service.linked(kOwner) && !world.service.linked(tree), "neither end is linked afterwards");
    });
    scene("detach of a tree only unlinks it", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.detach(tree, "the tree is being retired");
        check(world.retired.empty(), "the tree is not retired again");
        check(!world.service.linked(tree) && !world.service.linked(kOwner) && world.service.tree_of(kOwner) == 0,
              "both ends of the link are gone");
    });
    scene("detach of an actor with no link does nothing", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.detach(kOtherOwner, "nothing");
        check(world.retired.empty(), "nothing is retired");
        check(world.service.tree_of(kOwner) == tree, "the other link is kept");
    });
    scene("an owner's death retires its tree, owners first", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.deaths({tree, kOwner});
        check(world.retired.size() == 1, "the tree is retired once: " + std::to_string(world.retired.size()));
        check(world.retired.front().tree == tree && world.retired.front().why == "its owner died",
              "the tree is retired with its owner, whatever the order of the deaths");
        check(!world.service.linked(kOwner) && !world.service.linked(tree), "neither end is linked afterwards");
    });
    scene("a tree that died alone is only unlinked", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.deaths({tree});
        check(world.retired.empty(), "a dead tree is not retired by the link: its own death is its corpse");
        check(!world.service.linked(kOwner) && !world.service.linked(tree), "neither end is linked afterwards");
    });
    scene("deaths of unlinked actors do nothing", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.deaths({kOtherOwner, 0x999});
        world.service.deaths({});
        check(world.retired.empty() && world.service.tree_of(kOwner) == tree, "nothing is retired or unlinked");
    });

    // ---- offer ----
    scene("offer sends the attachment once both views are open", [] {
        World world;
        const auto tree = world.owner_with_tree();
        Views views;
        views[kOwner] = view(true);
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.size() == 1, "the attachment is sent once: " + std::to_string(world.sends.size()));
        check(world.sends.front().key == kKey && world.sends.front().tree == tree && world.sends.front().owner == kOwner &&
                  world.sends.front().socket == kSocket,
              "the send names the connection, the tree, the owner and the blueprint's socket");
        check(sent.count(tree) == 1 && sent.size() == 1, "the tree is marked sent");
        world.service.offer(kKey, tree, views, sent);
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.size() == 1, "a tree marked sent is not sent again, from either end");
    });
    scene("offer through the tree sends the attachment", [] {
        World world;
        const auto tree = world.owner_with_tree();
        Views views;
        views[kOwner] = view(true);
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, tree, views, sent);
        check(world.sends.size() == 1 && world.sends.front().tree == tree && world.sends.front().owner == kOwner,
              "the offer from the tree's end sends the same attachment");
    });
    scene("offer waits for the tree's view to open", [] {
        World world;
        const auto tree = world.owner_with_tree();
        std::set<uint64_t> sent;
        Views views;
        views[kOwner] = view(true);
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.empty(), "a tree with no view here is not sent");
        views[tree] = view(false);
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.empty() && sent.empty(), "a tree whose open is not finished is not sent, nor marked");
        views[tree] = view(true);
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.size() == 1 && sent.count(tree) == 1, "it is sent once its open has finished");
    });
    scene("offer waits for the owner's view to open", [] {
        World world;
        const auto tree = world.owner_with_tree();
        std::set<uint64_t> sent;
        Views views;
        views[tree] = view(true);
        world.service.offer(kKey, tree, views, sent);
        check(world.sends.empty(), "an owner with no view here is not sent");
        views[kOwner] = view(false);
        world.service.offer(kKey, tree, views, sent);
        check(world.sends.empty() && sent.empty(), "an owner whose open is not finished is not sent, nor marked");
        views[kOwner] = view(true);
        world.service.offer(kKey, tree, views, sent);
        check(world.sends.size() == 1 && sent.count(tree) == 1, "it is sent once its open has finished");
    });
    scene("a failed send is not marked and is tried again", [] {
        World world;
        const auto tree = world.owner_with_tree();
        Views views;
        views[kOwner] = view(true);
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.send_ok = false;
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.size() == 1, "the send is tried");
        check(sent.empty(), "a send that did not go out marks nothing");
        world.send_ok = true;
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.size() == 2, "the next pass tries it again: " + std::to_string(world.sends.size()) + " sends");
        check(sent.count(tree) == 1, "and marks it once it went out");
    });
    scene("offer sends nothing for an owner whose blueprint names no socket", [] {
        World world;
        world.add_owner(kOwner, "Shaman_1", kTreeClass, "");
        const auto tree = world.service.stand(kOwner);
        check(tree != 0, "the tree stands without a socket");
        Views views;
        views[kOwner] = view(true);
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, kOwner, views, sent);
        check(world.sends.empty() && sent.empty(), "no socket, no attachment");
    });
    scene("offer sends nothing for an actor with no link", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.add_owner(kOtherOwner, "Shaman_2");
        Views views;
        views[kOtherOwner] = view(true);
        views[kOwner] = view(true);
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, kOtherOwner, views, sent);
        world.service.offer(kKey, 0x999, views, sent);
        check(world.sends.empty() && sent.empty(), "an actor with no link sends nothing");
    });

    // ---- owner_watched ----
    scene("owner_watched is false for an actor that carries no tree", [] {
        World world;
        world.owner_with_tree();
        world.hated[kOwner].insert(kKey);
        Views views;
        views[kOwner] = view(true);
        check(!world.service.owner_watched(kOwner, views, kKey), "an owner is not a tree: not watched through itself");
        check(!world.service.owner_watched(0x999, views, kKey), "an unknown actor is not watched");
    });
    scene("owner_watched follows the owner's open view", [] {
        World world;
        const auto tree = world.owner_with_tree();
        Views views;
        check(!world.service.owner_watched(tree, views, kKey), "an owner with no view here is not watched");
        views[kOwner] = view(false);
        check(!world.service.owner_watched(tree, views, kKey), "an owner whose open is not finished is not watched");
        views[kOwner] = view(true);
        check(world.service.owner_watched(tree, views, kKey), "an owner open here is watched");
    });
    scene("owner_watched keeps a pulled owner's tree open on hate", [] {
        World world;
        const auto tree = world.owner_with_tree();
        Views views;
        world.hated[kOwner].insert(kKey);
        check(world.service.owner_watched(tree, views, kKey), "an owner that hates this connection is watched, open or not");
        check(!world.service.owner_watched(tree, views, "10.0.0.2:7000"), "another connection is not");
    });

    // ---- held_back ----
    scene("held_back while the owner's gate is closed", [] {
        World world;
        const auto tree = world.owner_with_tree();
        check(!world.service.held_back(tree), "a tree of a live owner in an open gate is not held back");
        world.closed.insert(kOwner);
        check(world.service.held_back(tree), "a tree is held back while its owner's gate is closed");
        world.closed.erase(kOwner);
        check(!world.service.held_back(tree), "and let in again when it opens");
    });
    scene("held_back while the owner is dead", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.dead.insert(kOwner);
        check(world.service.held_back(tree), "a tree is held back while its owner is a corpse");
        world.dead.erase(kOwner);
        world.gated.erase(kOwner);
        check(world.service.held_back(tree), "a tree is held back while its owner has no combatant");
    });
    scene("held_back is false for an actor that carries no tree", [] {
        World world;
        world.owner_with_tree();
        world.closed.insert(kOwner);
        world.dead.insert(kOwner);
        check(!world.service.held_back(kOwner), "an owner is not held back by its own gate here");
        check(!world.service.held_back(0x999), "an unknown actor is not held back");
    });

    // ---- follow_gate ----
    scene("follow_gate lets go of the tree once", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.follow_gate(kOwner, false);
        check(world.let_go == std::vector<uint64_t>{tree}, "every connection lets go of the tree");
        check(world.closed.count(tree) == 1 && world.gated.at(tree), "the tree's gate is closed and its combatant gated");
        world.service.follow_gate(kOwner, false);
        check(world.let_go.size() == 1, "a tree already held is not let go of again: " + std::to_string(world.let_go.size()));
        check(world.closed.count(tree) == 1 && world.gated.at(tree), "it stays held");
    });
    scene("follow_gate leaves a tree the stand already closed", [] {
        World world;
        world.add_owner();
        world.closed.insert(kOwner);
        const auto tree = world.service.stand(kOwner);
        world.service.follow_gate(kOwner, false);
        check(world.let_go.empty(), "a tree stood under a closed gate has no views to let go of");
        check(world.closed.count(tree) == 1 && world.gated.at(tree), "it stays held");
    });
    scene("follow_gate opens the tree with its owner", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.follow_gate(kOwner, false);
        world.service.follow_gate(kOwner, true);
        check(world.closed.count(tree) == 0, "the tree's gate is open again");
        check(!world.gated.at(tree), "the tree's combatant is not gated");
        check(world.let_go.size() == 1, "opening lets go of nothing");
    });
    scene("follow_gate does nothing for an actor with no tree", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.add_owner(kOtherOwner, "Shaman_2");
        world.service.follow_gate(kOtherOwner, false);
        world.service.follow_gate(tree, false);
        check(world.let_go.empty() && world.closed.empty(), "no gate is closed, nobody lets go");
        check(!world.gated.at(tree) && !world.gated.at(kOtherOwner), "no combatant is gated by it");
    });

    // ---- forget_sent ----
    scene("forget_sent forgets the tree with its owner", [] {
        World world;
        const auto tree = world.owner_with_tree();
        std::set<uint64_t> sent{kOwner, tree, 0x999};
        world.service.forget_sent(kOwner, sent);
        check(sent == std::set<uint64_t>{0x999}, "the owner's mark and its tree's are gone, the others' kept");
    });
    scene("forget_sent of a tree forgets the tree only", [] {
        World world;
        const auto tree = world.owner_with_tree();
        std::set<uint64_t> sent{kOwner, tree, 0x999};
        world.service.forget_sent(tree, sent);
        check(sent == std::set<uint64_t>{kOwner, 0x999}, "only the tree's mark is gone");
        world.service.forget_sent(0x999, sent);
        check(sent == std::set<uint64_t>{kOwner}, "an actor with no link forgets only itself");
    });

    // ---- world_boss_tuned propagation, plant/pickup, reverse lookup, health fraction ----
    scene("stand propagates world_boss_tuned and starts carried tree invulnerable", [] {
        World world;
        world.owner_world_boss_tuned = true;
        const auto tree = world.owner_with_tree();
        check(world.stood.size() == 1 && world.stood.front().world_boss_tuned,
              "world_boss_tuned propagates from Tumok to his totem tree");
        check(world.targetabilities.size() == 1 && world.targetabilities.front().tree == tree &&
                  world.targetabilities.front().invulnerable && world.targetabilities.front().not_targetable,
              "carried tree starts invulnerable and not targetable");
        check(world.service.attached_of(kOwner) == std::optional<uint64_t>{tree}, "attached_of returns tree");
        check(world.service.owner_of_attached(tree) == std::optional<uint64_t>{kOwner}, "owner_of_attached returns owner");
        check(!world.service.attached_of(kOtherOwner).has_value() && !world.service.owner_of_attached(kOwner).has_value(),
              "unlinked queries return std::nullopt");
    });
    scene("plant detaches tree, moves it, makes it targetable, and returns tree actor", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.targetabilities.clear();
        const uint64_t planted = world.service.plant(kOwner, -706900.0, 236630.0, 17255.0, 90.0);
        check(planted == tree, "plant returns the tree actor GUID");
        check(world.service.is_planted(kOwner) && world.service.is_planted(tree),
              "both owner and tree report planted state");
        check(world.service.is_planted_tree(tree) && !world.service.is_planted_tree(kOwner),
              "is_planted_tree is true only for the planted tree, not its owner");
        check(world.moves.size() == 1 && world.moves.front().tree == tree && world.moves.front().x == -706900.0 &&
                  world.moves.front().yaw == 90.0,
              "tree is moved to the planted ground transform");
        check(world.detached_broadcasts.size() == 1 && world.detached_broadcasts.front().tree == tree &&
                  world.detached_broadcasts.front().z == 17255.0,
              "npc_detached broadcast goes out for the planted tree");
        check(world.targetabilities.size() == 1 && !world.targetabilities.front().invulnerable &&
                  !world.targetabilities.front().not_targetable,
              "planted tree becomes attackable and targetable");
        // Late-joining viewer while planted receives send_planted, never seated_on.
        Views views;
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, tree, views, sent);
        check(world.sends.empty(), "planted tree is never re-attached by offer");
        check(world.planted_sends.size() == 1 && world.planted_sends.front().tree == tree && sent.count(tree) == 1,
              "late-joining viewer gets the planted ground transform and targetability");
    });
    scene("plant broadcasts and caches the grounded Z returned by move_attached", [] {
        World world;
        world.ground_z_offset = 100.0;  // TotemTree standing height (600 cm) - Tumok standing height (500 cm)
        const auto tree = world.owner_with_tree();
        const uint64_t planted = world.service.plant(kOwner, -706900.0, 236630.0, 17255.0, 90.0);
        check(planted == tree, "plant returns tree actor");
        check(world.moves.size() == 1 && world.moves.front().z == 17355.0,
              "move_attached records grounded Z");
        check(world.detached_broadcasts.size() == 1 && world.detached_broadcasts.front().z == 17355.0,
              "broadcast_detached receives grounded Z");
        Views views;
        views[tree] = view(true);
        std::set<uint64_t> sent;
        world.service.offer(kKey, tree, views, sent);
        check(world.planted_sends.size() == 1 && world.planted_sends.front().z == 17355.0,
              "late-joining send_planted receives grounded Z");
    });
    scene("pickup re-attaches planted tree and restores invulnerability", [] {
        World world;
        const auto tree = world.owner_with_tree();
        check(!world.service.pickup(kOwner), "pickup of a carried tree is a no-op");
        check(world.service.plant(kOwner, 100.0, 200.0, 300.0, 45.0) == tree, "tree planted");
        world.targetabilities.clear();
        check(world.service.pickup(kOwner), "pickup returns true for a living planted tree");
        check(!world.service.is_planted(kOwner) && !world.service.is_planted(tree), "planted state cleared");
        check(world.targetabilities.size() == 1 && world.targetabilities.front().invulnerable &&
                  world.targetabilities.front().not_targetable,
              "picked-up tree restores invulnerable and not_targetable");
        check(world.reattached_broadcasts.size() == 1 && world.reattached_broadcasts.front().tree == tree &&
                  world.reattached_broadcasts.front().owner == kOwner &&
                  world.reattached_broadcasts.front().socket == kSocket,
              "picked-up tree broadcasts re-attachment onto the owner socket");
        check(!world.service.pickup(kOwner), "second pickup is idempotent");
    });
    scene("health_fraction_of_attached and planted tree death", [] {
        World world;
        const auto tree = world.owner_with_tree();
        world.service.plant(kOwner, 10.0, 20.0, 30.0, 0.0);
        // Captured BEFORE deaths() retires the tree (Tumok 15x Tree Bark loot predicate):
        const double alive_frac = world.service.health_fraction_of_attached(
            kOwner, [&](uint64_t actor) { return actor == tree ? 0.65 : 0.0; });
        check(alive_frac == 0.65, "health_fraction_of_attached reads live tree fraction");
        // Owner lookup succeeds before deaths() unlinks the planted tree so Wave 2 triggers EnragedRoar.
        check(world.service.owner_of_attached(tree) == std::optional<uint64_t>{kOwner},
              "owner_of_attached resolves Tumok from planted tree");
        world.dead.insert(tree);
        world.service.deaths({tree});
        check(!world.service.is_planted(kOwner) && !world.service.is_planted(tree),
              "planted tree death clears planted state");
        check(!world.service.owner_of_attached(tree).has_value() && !world.service.attached_of(kOwner).has_value(),
              "planted tree death unlinks both sides");
        const double dead_frac = world.service.health_fraction_of_attached(
            kOwner, [&](uint64_t) { return 1.0; });
        check(dead_frac == 0.0, "dead/unlinked tree reports 0.0 health fraction");
        check(world.service.plant(kOwner, 0.0, 0.0, 0.0, 0.0) == 0, "cannot plant after tree died");
    });
    scene("CombatInfoCodec::creature_targetability unconditionally writes h5, h12, h18", [] {
        using aoc::protocol::emit::CombatInfoCodec;
        check(CombatInfoCodec::kInvulnerable == 12 && CombatInfoCodec::kNotTargetable == 18,
              "handle constants match UCharacterCombatInfo");
        for (const bool invuln : {false, true}) {
            for (const bool untarget : {false, true}) {
                const auto props = CombatInfoCodec::targetability_properties(false, invuln, untarget);
                check(props.bit_pos() == 36, "targetability_properties is always 36 bits even when clearing 0/0");
                size_t at = 0;
                check(read_lsb_bits(props.data(), at, 1) == 0, "no checksum");
                check(read_small_sip(props.data(), at) == 5 && read_lsb_bits(props.data(), at, 1) == 0, "bIsDead=0");
                check(read_small_sip(props.data(), at) == 12 &&
                          bool(read_lsb_bits(props.data(), at, 1)) == invuln,
                      "bInvulnerable matches");
                check(read_small_sip(props.data(), at) == 18 &&
                          bool(read_lsb_bits(props.data(), at, 1)) == untarget,
                      "bNotTargetable matches");
                check(read_small_sip(props.data(), at) == 0 && at == props.bit_pos(), "exact terminator");
                const auto block = CombatInfoCodec::creature_targetability(0x5000ULL, 60u, 0x1234u, false, invuln, untarget);
                check(block.bit_pos() > props.bit_pos(), "subobject block wraps the property stream");
            }
        }
    });

    std::cout << scenes << " scenes, " << failed << " failed\n";
    return failed ? 1 : 0;
}
