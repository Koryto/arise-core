#pragma once
// An attached character (a shaman's totem tree: CyclopsShaman stands CyclopsShaman_TotemTree_C on its back) and the link
// between it and its owner. The tree is a population actor of its own; this service owns only the link -- owner actor to
// tree actor, and the reverse so that a close of either finds the other -- and the rules that follow from it: standing
// the tree, retiring it with its owner, offering its AttachmentReplication once both are open to a connection, following
// the owner's population gate, and letting go of its sent mark with the owner's.
//
// What the rules cannot do themselves -- the population actors, the blueprint catalog, standing and retiring a creature,
// the gates, the combat board, the connections' views and the bunches -- is the sink's (IAttachedCharacterSink). In
// GameServer the sink stands a tree through `stand_placed_creature`, which calls `stand` again on the new actor, and
// retires it through `retire_population_corpse`, which calls `detach` again on the tree: no iterator into the link maps
// is held across a sink call, and the link is made and unmade in the order the original code made it.
//
// The rules moved here from net/game_server/monster_population.cpp (stand_attached_character, detach_attached_character,
// offer_carried_attachment, carried_owner_still_watched, and the attachment parts of the open pass, the gates, the
// deaths loop and the view close).
#include "net/npc/population_delivery.h"
#include "world/monster_definition.h"
#include "world/npc.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

/// What the sink's `stand` returns: the actor it minted for the tree, and the tree's archetype as the placement carried it.
struct StoodAttachedCharacter {
    uint64_t tree = 0;
    std::string archetype;
};

class IAttachedCharacterSink {
public:
    virtual ~IAttachedCharacterSink() = default;
    /// The owner's population entry's placement; nullptr without an entry, or without the stat design the stand needs.
    virtual const aoc::world::NpcPlacement* placement(uint64_t actor) const = 0;
    /// The blueprint catalog's definition for a class name; nullptr when the catalog does not have it.
    virtual std::shared_ptr<const aoc::world::MonsterDefinition> blueprint(const std::string& class_name) = 0;
    /// Stand the placement as a population actor of its own. Throws what minting a population actor throws. It may
    /// call `stand` on the new actor before it returns (the way a placed creature stands its own attached character).
    virtual StoodAttachedCharacter stand(aoc::world::NpcPlacement placement) = 0;
    /// Take the tree off the world, as a corpse is. It may call `detach` on the tree before it returns.
    virtual void retire(uint64_t tree, const char* why) = 0;
    /// Whether a gate holds the actor out of the world (apply_population_gates).
    virtual bool gate_closed(uint64_t actor) const = 0;
    virtual void close_gate(uint64_t actor) = 0;
    virtual void open_gate(uint64_t actor) = 0;
    /// The actor's combatant on the board: `gated` is set; nothing happens for an actor with none.
    virtual void set_gated(uint64_t actor, bool gated) = 0;
    /// Every connection lets go of the actor's view (`let_go_of_population_view`).
    virtual void let_go_everywhere(uint64_t actor) = 0;
    /// Whether the actor has a combatant on the board that is alive; false for one with none.
    virtual bool alive(uint64_t actor) const = 0;
    /// Whether the actor has this connection's player, pet or mount on its hate map.
    virtual bool hates_viewer(uint64_t actor, const std::string& client_key) const = 0;
    /// The owner's blueprint's AttachedCharacterSocket; empty for an owner with no entry or no socket.
    virtual std::string attachment_socket(uint64_t owner) const = 0;
    /// Export the owner's CharacterMesh0 and send the tree's AttachmentReplication on the tree's channel to this
    /// connection; false when either did not go out (and when the tree has no channel there).
    virtual bool send_attachment(const std::string& client_key, uint64_t tree, uint64_t owner,
                                 const std::string& socket) = 0;
    /// Ground and move the attached character's server state (population placement, combatant, spatial grid) to
    /// `(x, y, z, yaw)`, returning the grounded world position `{gx, gy, gz}` without broadcasting movement while
    /// still attached.
    virtual std::array<double, 3> move_attached(uint64_t tree, double x, double y, double z, double yaw) {
        (void)tree; (void)yaw;
        return {x, y, z};
    }
    /// Update the attached character's combatant targetability (`invulnerable`, `not_targetable`, and clearing/restoring
    /// carried `untouchable`) and broadcast `CombatInfoCodec::creature_targetability` to every watching connection.
    virtual void set_targetability(uint64_t tree, bool invulnerable, bool not_targetable) {
        (void)tree; (void)invulnerable; (void)not_targetable;
    }
    /// Broadcast `MountLinkCodec::npc_detached(x, y, z, yaw)` to every connection watching `tree` and clear their
    /// carried-attachment sent mark so late-join offers and future pickups stay consistent.
    virtual void broadcast_detached(uint64_t tree, double x, double y, double z, double yaw) {
        (void)tree; (void)x; (void)y; (void)z; (void)yaw;
    }
    /// Broadcast `mount_mesh_export` + `MountLinkCodec::seated_on` on `socket` to every connection watching both
    /// `owner` and `tree` (used when Tumok picks up a planted totem tree or resets on leash).
    virtual void broadcast_reattached(uint64_t tree, uint64_t owner, const std::string& socket) {
        (void)tree; (void)owner; (void)socket;
    }
    /// Send the planted ground state (`npc_detached` + `creature_targetability(..., false, false)`) to a single
    /// connection whose view of an already-planted `tree` just opened; returns true when sent.
    virtual bool send_planted(const std::string& client_key, uint64_t tree, double x, double y, double z, double yaw) {
        (void)client_key; (void)tree; (void)x; (void)y; (void)z; (void)yaw;
        return true;
    }
};

class AttachedCharacterService {
public:
    explicit AttachedCharacterService(IAttachedCharacterSink& sink) : sink_(sink) {}

    /// Stand the attached character a population actor's blueprint names (CyclopsShaman -> CyclopsShaman_TotemTree_C),
    /// at the owner's position, as its own population actor. Idempotent: the owner's tree if it already has one. The
    /// tree's copy clears AttachedCharacterSpawnData so a tree never stands another tree, and is not targetable
    /// (INFERRED: SetAttachedCharacter toggles CombatInfo.bNotTargetable) and untouchable (INFERRED: a weapon in the
    /// hand is not a second health bar; the blueprint itself says not invulnerable). Stationary because the tree's
    /// MaxRunSpeed is 0 and it must follow through the attachment, not a path of its own. 0: none stands.
    uint64_t stand(uint64_t owner);

    /// Close an attached character with its owner, or drop the link when the tree itself is the one being retired.
    /// The link is undone before the tree is retired, so a retire that detaches the tree again finds nothing.
    void detach(uint64_t actor, const char* why);

    /// An attached character closes with its owner. Owners first, so a tree that died in the same tick is retired with
    /// its owner rather than only unlinked.
    void deaths(const std::vector<uint64_t>& dead);

    /// Once both are open to this connection, export the owner's CharacterMesh0 and send the tree's
    /// AttachmentReplication. INFERRED: seated_on unchanged (offsets 0, scale 1); the socket is the blueprint's. No
    /// capture shows the attach. The tree is put into `sent` only when the send went out, so a failed one is tried
    /// again at the next pass.
    void offer(const std::string& client_key, uint64_t actor, const std::map<uint64_t, PopulationDelivery>& views,
               std::set<uint64_t>& sent);

    /// A carried actor is the owner's weapon, not a second creature standing at the spawn. A pull keeps the owner open
    /// on hate (hates_viewer) while the totem, Stationary at that spawn, would close once the player is past the
    /// spawn's close radius, and the client would destroy the tree still in the owner's hand. False for an actor that
    /// carries nothing's tree.
    bool owner_watched(uint64_t actor, const std::map<uint64_t, PopulationDelivery>& views,
                       const std::string& client_key) const;

    /// A tree is held out of the world while its owner's gate is closed or its owner is not alive.
    bool held_back(uint64_t actor) const;

    /// The owner's gate was judged: its tree follows it, closing (every connection lets go of it first) or opening.
    void follow_gate(uint64_t owner, bool open);

    /// One connection lets go of the actor: its sent mark goes, and its tree's with it.
    void forget_sent(uint64_t actor, std::set<uint64_t>& sent) const;

    /// Plant the owner's carried attached character (Tumok's Totem Tree) on the ground at `(x, y, z, yaw)`:
    /// marks it planted, moves it to the planted transform, broadcasts `MountLinkCodec::npc_detached`, and clears
    /// `invulnerable` / `not_targetable` so players can target and kill it. Returns the planted tree actor GUID so the
    /// caller can wake its combat AI (`ST_CyclopsShamanTotemTree`), or 0 when the owner has no living attached tree.
    uint64_t plant(uint64_t owner_actor, double x, double y, double z, double yaw);

    /// Pick up a previously planted attached character back onto the owner's socket (used on `CyclopsShaman_TreePickup`
    /// and on leash reset): clears planted state, restores `invulnerable=true` / `not_targetable=true`, and broadcasts
    /// re-attachment to watchers. Returns true when a living planted tree was picked back up.
    bool pickup(uint64_t owner_actor);

    /// Whether `actor` is a planted attached tree or an owner whose attached tree is currently planted on the ground.
    bool is_planted(uint64_t actor) const;
    /// Whether `actor` itself is a currently planted attached tree (false for its owner).
    bool is_planted_tree(uint64_t actor) const;

    /// The owner's tree, 0 for one with none (legacy scalar accessor kept for existing population call sites).
    uint64_t tree_of(uint64_t owner) const;
    /// Optional form of `tree_of` (for `EffectContext` `GetBlackboardGuid("TreeActor")`).
    std::optional<uint64_t> attached_of(uint64_t owner_actor) const;
    /// Reverse lookup: owner actor GUID of an attached child actor (so planted tree death triggers Tumok's EnragedRoar).
    std::optional<uint64_t> owner_of_attached(uint64_t child_actor) const;
    /// Health fraction of `owner_actor`'s attached character in `[0, 1]`, or `0.0` when none is linked (captured BEFORE
    /// `deaths()` retires the tree so Tumok's `GetHealthPercentage(GetAttachedCharacter()) > 0.0` loot gate works).
    double health_fraction_of_attached(uint64_t owner_actor, const std::function<double(uint64_t)>& read_frac) const;
    /// Whether the actor is an owner with a tree or a tree.
    bool linked(uint64_t actor) const;
    /// True when no attached characters are currently active in the world.
    bool empty() const noexcept { return attached_.empty() && carried_.empty(); }

private:
    struct PlantedPose {
        double x = 0.0, y = 0.0, z = 0.0, yaw = 0.0;
    };

    IAttachedCharacterSink& sink_;
    // Owner actor -> tree actor, and the reverse so a close of either finds the other.
    std::map<uint64_t, uint64_t> attached_;
    std::map<uint64_t, uint64_t> carried_;
    // Currently planted tree actor -> world ground transform.
    std::map<uint64_t, PlantedPose> planted_;
};

}  // namespace aoc::net
