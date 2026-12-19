#pragma once
// What a summoned mount's open carries besides its class and where it
// stands: GameServer::summon_mount's own (game_server_inventory.inl), built
// here so a test builds the very open the server sends (test_mount_open,
// "the summon's own open").
//
// The class-level parts -- the archetype's component names, the rider's
// animation and seat, the Dash its AbilityComponent knows -- are the OPENED
// class's: the mount's own, or the class a worn cosmetic dresses it as
// (world/mount_catalog.h, `dress_mount`). Everything the item decides -- its
// instance, its stats, a mule's storage -- is the caller's, and stays the
// mount's.
//
// Named and sized as the playtest summon named them, which summoned every
// one of the 149 mounts in two pieces, with its animation, live (63804e1e):
// AlignmentComponent at +4 (when owner_alignments is given; #1980), always an
// InteractableComponent and the mount component by the class's family, at
// MountLayout's offsets, nine stats.
#include "net/npc/npc_emitter.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"
#include "world/mount_catalog.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct SummonedMount {
    // The class whose parts and rider the open names; never null.
    const world::MountClass* opened = nullptr;
    protocol::emit::FIntrepidNetworkGUID actor{};
    // The owner's FGuid: CreatureOwnerGuid (zeros when it could not be
    // parsed) and the key the ride input is the owner's alone by.
    std::optional<std::array<uint32_t, 4>> owner_guid;
    std::string owner_name;
    std::array<uint32_t, 4> creature_guid{};   // its own BaseCharacterInfo CharacterGuid
    std::array<uint32_t, 4> item_instance{};   // UMountComponent::ItemInstanceGuid
    std::vector<wire::StatArrayItem> stats;
    uint32_t stat_key = 0;
    // The Dash in the open's RecordsToLoad: the opened class's
    // (`MountClass::sprint_ability`), set with `opened` by
    // summoned_mount_payload.
    uint64_t sprint_ability = 0;
    float dissolve_step = 0;
    std::optional<uint8_t> mule_storage;       // a crate mule's MuleStorageState
    std::string socket;                        // the seat (`rider_socket`)
    // BaseCharacterInfo's Level, written only when given: the item class's level on a mount a cosmetic dresses as
    // another class (MountLinkCodec::creature_identity; world/mount_vitals.h).
    std::optional<int32_t> level;
    // The real mount's class_path when a cosmetic dresses it as another class, else empty: exported in the open
    // (`options.class_exports`) so its static NetGUID is mapped, then replicated in a follow-up reliable bunch via
    // `MountLinkCodec::original_mount_class` AFTER the open finishes (see docs/mounts.md "OriginalMountClass":
    // CallRepNotifies protocol-ref runs before PostNetInit/BeginPlay protocol-ref, leaving BaseCharacterMount NULL).
    std::string original_class;
    // Landscape floor under the mount at open (observer opens via RemotePlayers::ensure_mount_view):
    // empty leaves the open without h23/h28 or floor export (bit-identical for owner summons).
    world::ObjectChain floor;
    uint16_t floor_base_id = 1;
    // The owner's live alignments inherited on the mount's AlignmentComponent at MountLayout::kAlignment (+4)
    // beside its own Instigator [creature_guid, owner_guid] (docs/mounts.md:1475, #1980). Empty omits the
    // component (legacy synthetic harness opens).
    std::vector<protocol::emit::Alignment> owner_alignments;
};

/// The Instigator alignment (world::MonsterDefinition::kInstigatorAlignment): every summoned mount's own
/// alignment, naming [creature_guid, owner_guid] as in retail's mount opens (docs/mounts.md:1475).
inline constexpr uint64_t kMountInstigatorAlignment = 0x5429e51308810000ULL;

/// A summoned mount's AlignmentComponent block (its open's, and the whole container again whenever the owner's
/// alignments change via GameServer::refresh_mount_alignment): InheritedAlignments (h3) carries the owner's live
/// list, and Alignments (h4) carries Instigator [creature_guid, owner_guid].
inline protocol::emit::BunchWriter summoned_mount_alignment_block(
    const protocol::emit::FIntrepidNetworkGUID& actor,
    const std::array<uint32_t, 4>& creature_guid,
    const std::array<uint32_t, 4>& owner_guid,
    const std::vector<protocol::emit::Alignment>& owner_alignments) {
    namespace emit = protocol::emit;
    const auto alignments = emit::AlignmentCodec::owned_creature(
        owner_alignments, kMountInstigatorAlignment, creature_guid, owner_guid);
    return emit::write_subobject_rep_layout_block(
        MountLayout::at(actor, MountLayout::kAlignment),
        emit::AlignmentCodec::inherited_and_own_properties(alignments.inherited, alignments.own));
}

// The seat: the class's own socket. Most mount Blueprints say "MountSocket",
// but not all -- the Wyrmling, DrakeOfTheCanopy and VeteranAuriteDrake set
// "MountSocket_01" -- so the class's `rider_attachment_socket` is taken, and
// "MountSocket" only when it has none.
inline std::string rider_socket_of(const world::MountClass& opened) {
    return opened.rider_attachment_socket.empty() ? std::string("MountSocket") : opened.rider_attachment_socket;
}

inline ClassSpawnOptions summoned_mount_options(const SummonedMount& mount) {
    namespace emit = protocol::emit;
    using emit::MountLinkCodec;
    const auto& opened = *mount.opened;
    const auto part = [&mount](uint64_t offset) { return MountLayout::at(mount.actor, offset); };
    const auto reference = [](const emit::FIntrepidNetworkGUID& guid) {
        return MountLinkCodec::Reference{guid.ObjectId, guid.ServerId, guid.Randomizer};
    };
    ClassSpawnOptions options;
    // The mount's own parts, as retail's open exports them, so the client
    // resolves them by name under the actor: its InteractInfo, its
    // BaseCharacterInfo and its stats (the three a creature with an owner
    // always carries), the ability component its Sprint is loaded on, the
    // interactable a rider gets on by, the mesh a rider is attached to, the
    // capsule, its CombatInfo and its mount component. The two names that are
    // the class's own come from the class data: the three ship records carry
    // neither, and a name the class lacks is a subobject the client cannot
    // find, so they get neither.
    options.components = {};
    if (!mount.owner_alignments.empty())
        options.components.push_back({"AlignmentComponent", part(MountLayout::kAlignment)});
    options.components.push_back({"InteractInfo", part(MountLayout::kInteractInfo)});
    options.components.push_back({"BaseCharacterInfo", part(MountLayout::kCharacterInfo)});
    options.components.push_back({"StatsComponent", part(MountLayout::kStats)});
    options.components.push_back({"AbilityComponent", part(MountLayout::kAbility)});
    if (!opened.interactable_component.empty())
        options.components.push_back({opened.interactable_component, part(MountLayout::kInteractable)});
    options.components.push_back({"CharacterMesh0", part(MountLayout::kMesh)});
    options.components.push_back({"CollisionCylinder", part(MountLayout::kCapsule)});
    options.components.push_back({"CombatInfo", part(MountLayout::kCombatInfo)});
    if (!opened.mount_component.empty())
        options.components.push_back({opened.mount_component, part(MountLayout::kMountComponent)});
    // The real mount's class under a cosmetic, exported so the client resolves handle 4 (retail's capture exports
    // `Mount_Grounded_Ram_0_C` in its open). INFERRED: after the components, like every class export here.
    if (!mount.original_class.empty()) options.class_exports.push_back(mount.original_class);
    // Landscape floor chain for observer opens (RemotePlayers::ensure_mount_view), exported after the level.
    if (!mount.floor.empty()) options.object_chains.push_back(mount.floor);
    // Everything retail's summon open carries about the creature itself, in
    // the handle order its exports come in (mount_summon_raptor 3.375).
    const auto append = [&options](const emit::BunchWriter& written) {
        options.blocks.write_bit_range(written.data(), 0, written.bit_pos());
    };
    const auto owner = mount.owner_guid.value_or(std::array<uint32_t, 4>{});
    // InheritedAlignments (owner's live PvP/party/guild/zone/event alignments) + own Instigator [mount, owner]
    // so clients resolve hostile/friendly targeting on mounts identically to retail (docs/mounts.md:1475, #1980).
    if (!mount.owner_alignments.empty())
        append(summoned_mount_alignment_block(mount.actor, mount.creature_guid, owner, mount.owner_alignments));
    // Whose it is (CreatureOwnerGuid on its InteractInfo).
    append(MountLinkCodec::creature_owner(reference(part(MountLayout::kInteractInfo)), owner));
    // Who it belongs to by name, and its own FGuid: retail writes no
    // CharacterName for a mount, so the nameplate reads the owner's.
    append(MountLinkCodec::creature_identity(reference(part(MountLayout::kCharacterInfo)), mount.creature_guid,
                                             mount.owner_name, static_cast<int32_t>(mount.actor.ServerId),
                                             mount.level));
    // Alive, and standing in the alignment context every summoned mount
    // answers to -- without one the client has no faction for it and its
    // nameplate has no colour.
    append(MountLinkCodec::creature_combat(reference(part(MountLayout::kCombatInfo)), false, false, false,
                                           MountLinkCodec::kMountAlignmentContext));
    append(emit::AbilityComponentCodec::records_to_load_block_at(part(MountLayout::kAbility), {mount.sprint_ability}));
    // Its stat sheet, on the field every onlooker reads (docs/client-restart-live.md).
    append(emit::CharacterReplicationCodec::stats_component_at(
        mount.stats, part(MountLayout::kStats).ObjectId, mount.actor.ServerId, mount.actor.Randomizer,
        mount.stat_key, -1, emit::CharacterReplicationCodec::kEveryoneStats));
    // The item instance it came out of, and the flag its appear effect hangs
    // off; a crate mule with a crate in a bag says so in the same block.
    // OriginalMountClass (handle 4) is intentionally NOT written in the open: the open's CallRepNotifies
    // (protocol-ref) runs before PostNetInit/BeginPlay (protocol-ref) populates BaseCharacterMount (+0x118 at
    // protocol-ref), so handle 4 in the open makes OnRep_OriginalMountClass (protocol-ref) abort and latch the
    // value. Callers send MountLinkCodec::original_mount_class reliably right after the open finishes.
    if (!opened.mount_component.empty())
        append(MountLinkCodec::mount_summoning(reference(part(MountLayout::kMountComponent)), mount.item_instance,
                                               mount.dissolve_step, mount.mule_storage));
    // What the Mount prompt offers and what the rider sits in: the ride
    // input, with the rider's animation Blueprint exported so the client
    // loads it (retail sends this in the open, before anyone gets on), keyed
    // by the owner. Mount_Interaction and the rider's own animation Blueprint
    // out of the rider tables (`rider_anim_class`) -- the class's
    // `rider_animation_class` is, for some mounts, the MOUNT's own AnimBP,
    // which is not what a rider plays.
    if (!opened.interactable_component.empty() && !opened.rider_anim_class.empty()) {
        options.class_exports.push_back(opened.rider_anim_class);
        MountLinkCodec::RiderInteractionPoint point;
        point.guid = MountLinkCodec::kMountInteractionDefinition;
        point.name = "Mount_Interaction";
        point.socket = mount.socket;
        point.animation_class_object_id = NpcEmitter::class_reference(opened.rider_anim_class).ObjectId;
        append(emit::write_subobject_rep_layout_block(part(MountLayout::kInteractable),
                                                      MountLinkCodec::rider_interaction(point, mount.owner_guid)));
    }
    return options;
}

// How many bits of an open's content one piece carries: retail's own mount open is three pieces of at most this
// (NpcEmitter::open_pieces; live: a piece past the lone-fragment limit is a datagram the client drops unread).
inline constexpr size_t kMountOpenPieceBits = 7000;

// A summoned mount's open as the packets that carry it: the payload (exports, SerializeNewActor, the parts' blocks) built
// by `summoned_mount_options` and cut into pieces for `channel`, the first at `first_seq`. `open.opened` and
// `open.socket` are set to `cls`'s; `open.sprint_ability` defaults to `cls.sprint_ability` only when the caller left it
// unset, preserving the real mount's Dash under a cosmetic (`FMountCosmeticHelper` copies `DefaultAbilities` from
// `OriginalMount`, #2069). `remote_role` is
// SimulatedProxy 1 for a mount that stands there (retail's summon open), AutonomousProxy 2 for one driven at once; the
// actor's Instigator is `instigator`, the pawn that summoned it (NpcEmitter::summoned_actor_state). Throws what
// NpcEmitter::build_class_payload and open_pieces throw (std::invalid_argument when the exports cannot be cut).
//
// GameServer::summon_mount sends it to the owner; RemotePlayers sends the same open to everyone watching the owner,
// with the owner's pawn as the Instigator on their connection.
struct SummonedMountPayload {
    size_t payload_bits = 0;
    size_t split = 0;                  // where the exports end in `payload`
    protocol::emit::BunchWriter payload;
};

// The payload alone, before it is cut: `summoned_mount_open` is this and `open_pieces`; test_mount_open reads the exports
// out of it for every mount without cutting.
inline SummonedMountPayload summoned_mount_payload(SummonedMount& open, const world::MountClass& cls,
                                                   double x_cm, double y_cm, double z_cm, double facing_deg,
                                                   uint8_t remote_role,
                                                   const protocol::emit::FIntrepidNetworkGUID& instigator) {
    open.opened = &cls;
    open.socket = rider_socket_of(cls);
    // Preserve the real mount's sprint ability when dressed as a cosmetic (#2069):
    // retail FMountCosmeticHelper copies DefaultAbilities from OriginalMount onto the cosmetic actor.
    if (!open.sprint_ability) open.sprint_ability = cls.sprint_ability;
    const auto options = summoned_mount_options(open);
    std::optional<NpcEmitter::MovementBase> floor_base;
    if (!open.floor.empty())
        floor_base = NpcEmitter::MovementBase{open.floor_base_id, NpcEmitter::chain_reference(open.floor)};
    const auto role = NpcEmitter::summoned_actor_state(remote_role, instigator, std::nullopt,
                                                       floor_base ? &*floor_base : nullptr);
    SummonedMountPayload out;
    out.payload_bits = NpcEmitter::build_class_payload(cls.class_path, open.actor, x_cm, y_cm, z_cm, facing_deg, out.payload,
                                                       &out.split, &role, &options);
    return out;
}

struct SummonedMountOpen {
    size_t payload_bits = 0;
    std::vector<protocol::emit::BunchWriter> pieces;
};

inline SummonedMountOpen summoned_mount_open(SummonedMount& open, const world::MountClass& cls,
                                             double x_cm, double y_cm, double z_cm, double facing_deg,
                                             uint8_t remote_role, const protocol::emit::FIntrepidNetworkGUID& instigator,
                                             uint32_t channel, uint32_t first_seq,
                                             size_t piece_bits = kMountOpenPieceBits) {
    const auto built = summoned_mount_payload(open, cls, x_cm, y_cm, z_cm, facing_deg, remote_role, instigator);
    SummonedMountOpen out;
    out.payload_bits = built.payload_bits;
    out.pieces = NpcEmitter::open_pieces(built.payload, built.split, channel, first_seq, piece_bits, piece_bits);
    return out;
}

// How far a dismissed mount moves in one step of its run-off, and how often: the heartbeat that runs
// GameServer::settle_mount_effects, 200 ms (retail's dismissed Raptor covered 58 cm between two of its own updates, 67 ms
// apart; ours takes fewer, longer steps). The one constant for the server that makes the steps and the viewers that are
// told how fast they were.
inline constexpr double kMountHeartbeatSeconds = 0.2;

}  // namespace aoc::net
