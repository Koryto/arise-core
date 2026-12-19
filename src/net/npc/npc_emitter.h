// ============================================================================
//  net/npc_emitter.h
//
//  Native NPC spawn: opens an actor channel for one NPC by replaying a captured
//  NpcSpawnTemplate under NetGUIDs, a position and a heading of our choosing.
//  spawn_monster uses an immutable runtime Blueprint definition and generated
//  component state; see docs/monster-blueprints.md for supported profiles.
//
//  What goes on the wire (docs/npc-actor-open-format.md has the evidence):
//
//    fragment 0  [open bunch header, bPartialInitial, bHasPackageMapExports]
//                [export section: class CDO + package, level chain,
//                 one entry per component (outer = the actor),
//                 the NPCAppearanceComponent class when the template has one]
//    fragment 1  [continuation header, bPartialFinal]
//                [SerializeNewActor: actor / archetype / level GUIDs,
//                 quantized location, compressed rotation, optional scale]
//                [actor block, then one block per component, then the
//                 dynamic appearance block -- payloads from the template with
//                 the two session-bound references rewritten]
//
//  The split between the fragments is the end of the export section, which is
//  where the retail server split every captured NPC open.  Each fragment goes
//  out in its own UDP packet, as captured (830-850 bytes each); packing both
//  into one would exceed what the client's packet handler accepts.  An export
//  section too long for one fragment is cut at its entries, each part in a
//  fragment of its own with bHasPackageMapExports, before the content
//  (open_fragments; docs/gathering-wire.md "Exports past one fragment").
//
//  Everything that decides bytes is a static function so the test can build
//  the payload with the captured GUIDs and position and assert it is identical
//  to the captured bunch -- the same standard the player pawn was held to.
// ============================================================================
#pragma once

#include "protocol/actors/npc_spawn_template.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/rep_root_motion_codec.h"
#include "protocol/net_guid_allocator.h"
#include "protocol/wire/stat_int32_delta.h"
#include "world/appearance.h"
#include "world/npc.h"
#include "world/object_chain.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct sockaddr_in;

namespace aoc { namespace net {

class IGameServerHost;

/// The NetGUIDs one spawned NPC occupies.
struct NpcNetGuids {
    protocol::emit::FIntrepidNetworkGUID              actor;
    std::vector<protocol::emit::FIntrepidNetworkGUID> components; // template order
    protocol::emit::FIntrepidNetworkGUID              appearance; // unused without one
    // `ABaseCharacter::FloatingText`, the component a damage number is drawn
    // over.  The protocol observations never exported it -- the capture had no
    // combat in it -- so it is exported only when it carries an id, which
    // keeps the captured-bunch reproduction test byte-identical.
    protocol::emit::FIntrepidNetworkGUID              floating_text;
    // `ACharacter::CapsuleComponent`, named "CollisionCylinder" by the engine.
    // A hit confirmation names the primitive that was hit rather than the
    // actor, which is why the client's own hit reports carry that name
    // (docs/abilities.md).
    protocol::emit::FIntrepidNetworkGUID              collision_cylinder;
    // UInteractableComponent, what a player's F reaches: reserved at actor+24
    // for every creature (`mint`), written into the open only for one that
    // has an interaction -- a placement's `interactable` (a trader, vendor or
    // starter NPC, docs/trading.md 4.1) or a huntable creature's carcass
    // (monster_population.inl, docs/gathering-wire.md "Hunting carcass").
    // Zero (unset) means no such sub-object opens. actor+24, not +22 -- +22
    // is already CollisionCylinder in this emitter's own layout
    // (`NpcEmitter::mint`: `g.collision_cylinder = {block.base + 22, ...}`),
    // so this server's own IC sits two past where retail's own vendor
    // capture (the Caravan Master) had it.
    protocol::emit::FIntrepidNetworkGUID              interactable;
    // `UAoCNodePlotComponent`, the stably named component a plot NPC carries (NpcPlacement::plot): reserved
    // at actor+26 (`NpcEmitter::kNodePlotOffset`), written only for a placement bound to a plot. Retail's
    // own sits at actor+28 (captured_plot_npc_f26718.meta.txt: actor 44564, AoCNodePlot 44592); this
    // server's layout has +26 free, +28 not named by any NPC part.
    protocol::emit::FIntrepidNetworkGUID              node_plot;
};

/// Stable facts about one successful ActorOpen.  The spawn service keeps this
/// receipt rather than reconstructing NetGUID/channel arithmetic elsewhere.
struct NpcSpawnReceipt {
    uint64_t actor_netguid = 0;
    uint32_t channel = 0;
    // Generated opens already sent this key; subsequent health updates advance it.
    uint32_t initial_stat_array_key = 0;
    std::string archetype;
    // The NPC's own `AoCStatsComponent`, when its template has one. Writing
    // health into it is what makes a nameplate's bar move, and computing its
    // GUID anywhere else would mean repeating the mint's stride by hand.
    protocol::emit::FIntrepidNetworkGUID stats;
    // Its `NPCCombatInfo`, where `bIsDead` lives: a health of zero leaves the
    // mob standing, that flag is what kills it.
    protocol::emit::FIntrepidNetworkGUID combat;
    // Its `FloatingText`, which `ClientDisplayFloatingTextWidget` draws the
    // damage number over (docs/abilities.md).
    protocol::emit::FIntrepidNetworkGUID floating_text;
    // Its `AoCAbilityComponent`. A creature's attack is announced in that
    // component's `ReplicatedActiveAbilities`, the same fast array a
    // player's confirmation travels in -- verified against a protocol observations
    // of a guard attacking a player (protocol/emit/active_ability_codec.h).
    protocol::emit::FIntrepidNetworkGUID ability;
    // Its capsule, which a hit confirmation names as the thing that was hit.
    protocol::emit::FIntrepidNetworkGUID collision_cylinder;
};

// Optional, generated subobjects for a class-path spawn. Their names come
// from class defaults; their blocks are built by codecs, never capture slices.
struct ClassSpawnOptions {
    struct Component {
        std::string name;
        protocol::emit::FIntrepidNetworkGUID guid;
        // An asset the client has to resolve before this component can name
        // it: the rider's own animation class, which retail exports right
        // before the mount's InteractableComponent
        // (NpcEmitter::build_mount_payload; pcaps/captures.zip
        // movement_mounts pkts 1724 and 2986). `asset_before_object_id` 0:
        // nothing extra.
        uint64_t asset_before_object_id = 0;
        std::string asset_before_class;    // e.g. "ABP_PC_MNT_Horse_C"
        std::string asset_before_package;  // its own package, the export's outer
    };
    double scale = 1.0;
    // A non-uniform actor scale, written in place of `scale` (the Rowboat's
    // 0.5 x 0.4 x 0.75, aoc action mount spawn BOAT reference trace pkt555;
    // docs/boats.md 5.3).
    std::optional<std::array<double, 3>> scale3;
    // A class the client already knows by this NetGUID: written as the
    // archetype and not exported again. The player's own pawn registers
    // `Default__PlayerPawn_C` as retail's 9327572450991073355/0/0, and a
    // retail open of another player exports no class at all
    // (net/npc/player_body.h). Zero: the class default is exported under
    // its path's own id, as before.
    protocol::emit::FIntrepidNetworkGUID archetype{};
    std::vector<Component> components;
    // Classes the blocks refer to, "<package>.<Class>", exported the way the
    // class default object is so the client can load and resolve them: a
    // mount's rider animation Blueprint, which its InteractableComponent
    // names. Exported after the components, under `class_reference` ids.
    std::vector<std::string> class_exports;
    // Static objects the actor's properties name by reference (the floor an actor stands on, PlayerBody's
    // `ReplicatedBasedMovement.MovementBase`), each as the chain retail's export list prints, innermost first. Exported
    // right after the level, every link under an id minted from the chain from there outwards
    // (`NpcEmitter::chain_reference` is the innermost's), flags 7 and the checksum each link carries.
    std::vector<aoc::world::ObjectChain> object_chains;
    // Assets the actor's own properties name by reference, each as
    // "<package>.<object>", exported after the level so the client can
    // resolve those 128-bit references within the same open: a
    // SkeletalMeshActor's ReplicatedMesh (net/emitters/
    // skeletal_mesh_actor_emitter.h). Their ids are
    // `NpcEmitter::asset_path_object_id`'s.
    std::vector<std::string> assets;
    protocol::emit::BunchWriter blocks;
    // A modular creature assembles its body from a design record instead of
    // carrying a mesh. Zero for one that carries its own; otherwise the
    // record's guid and the GUID minted for the component that holds it
    // (docs/re/npc-appearance.md).
    uint64_t appearance_record = 0;
    uint64_t definition_guid = 0;
    protocol::emit::FIntrepidNetworkGUID appearance{};
    // What it wears, from the record's outfit; empty leaves the body bare.
    std::vector<world::AppearanceEntry> gear;
    // Retail's shared appearance guid and customization, when captured for the record.
    std::optional<world::NpcLook> look;
    // A UInteractableComponent the open creates, of the native class: the
    // class is exported after the appearance component's, and the block
    // goes after the stably named components' and before the appearance
    // block -- where retail's Caravan Master had its own
    // (captured_npc_ic_vendor_lraven_pkt1145.meta.txt). Zero writes neither.
    // Its body is one of two, which `build_monster_payload` picks:
    //   - a placement's own interaction (a trader, vendor or starter NPC):
    //     `interactable_properties`, written by NpcInteractableCodec
    //     (protocol/emit/npc_interactable_codec.h);
    //   - a huntable creature's carcass, when `interactable_component_def`
    //     is set: the vendor capture's own payload with the ids below
    //     written over it (docs/gathering-wire.md "Hunting carcass").
    protocol::emit::FIntrepidNetworkGUID interactable{};
    protocol::emit::BunchWriter interactable_properties;
    // The hunting carcass's two ids, which go into the IC payload in place
    // of the vendor capture's own (npc_interactable_probe.h): h5 ComponentDefId.Guid and
    // h14 [0].PlayerInteractDefinition.Guid, from
    // `NpcPlacement::hunting_interactable_component_def`/`_player_def`
    // (design/hunting-interactions.json). NpcEmitter does not read the
    // design library itself -- these arrive already resolved.
    uint64_t interactable_component_def = 0;
    uint64_t interactable_player_def = 0;
    // The opening connection's own character GUID (word order A/B/C/D, the
    // same shape `LootPileOpenFields::owner_character_guid` already uses):
    // overwrites the two custom-delta FastMap FGuids the vendor capture
    // carries in place of its own persistent one (docs/gathering-wire.md
    // "Hunting carcass"). All-zero (the default, `CharacterGuidCodec::
    // parse`'s own definition of "no GUID") leaves those fields as the
    // vendor's.
    std::array<uint32_t, 4> interactable_viewer_guid{};
    // A plot NPC's stably named AoCNodePlot component: exported by name under the actor with its class
    // checksum, and its block written after the interactable's and before the appearance's, the order of
    // retail's captured_plot_npc_f26718 (IC dynamic [10125,11182), AoCNodePlot [11182,11554), NPCAppearance
    // dynamic [11554,...)). Zero writes neither.
    protocol::emit::FIntrepidNetworkGUID node_plot{};
    protocol::emit::BunchWriter node_plot_properties;
};

/// Where one bunch sits in a large open's partial chain
/// (docs/gathering-wire.md "N-fragment opens"): `Initial` (bOpen, p100 --
/// bPartialInitial set, bPartialFinal clear -- carries the export section
/// alone, or, when there is none, exactly `kFragmentContentBits` of content
/// instead, `client_routine.txt:376-390`), `Middle` (p000, exactly
/// `NpcEmitter::kFragmentContentBits` bits of content, zero or more of
/// these), `Final` (p001, whatever content remains). A two-fragment chain is
/// just `Initial` then `Final` with no `Middle` fragments -- the only shape
/// that existed before large opens did. `Whole` (bControl+bOpen, bPartial=0 --
/// no partial flags at all) is a non-partial open bunch: no export section
/// and content small enough (<= `kFragmentContentBits`) to need no
/// fragmenting either, the shape `captured_ifa_coconut_pkt1082.meta.txt:8-9`
/// evidences for a dormancy reopen (docs/gathering-wire.md "Depletion on the
/// wire").
enum class FragmentPart { Initial, Middle, Final, Whole };

/// Where a summoned mount's components sit, relative to its actor's NetGUID:
/// retail's layout, the same in all six mount opens of pcaps/captures.zip
/// (captures/movement_mounts, pkts 1025..3764); +2 and +16 are never named
/// there. Every offset is even, the way the allocator hands dynamic GUIDs
/// out (protocol/net_guid_allocator.h); the layout this replaces had
/// InteractInfo at +1 and the stats at +3, which resolved as exported
/// components but are the odd ids that allocator's note warns about.
///
/// A crate mule has four parts more, at +22 to +28 (docs/trading.md 4.5):
/// `SaddleBag1` +22, `SaddleBagInteract1` +24, `SaddleBag2` +26 and
/// `SaddleBagInteract2` +28 -- retail's own ids against its actor in
/// trading.zip tank_crates_mule_joeva_certificate pkt1253 (1896164 + 22 ..
/// + 28), and the two interactables are what that capture's and the fish
/// capture's 78s name (+24, +28). Only a class whose record has saddle bags
/// (world::MountClass::saddle_bags) exports them.
///
/// `kMesh` is not retail's own slot: retail's mesh GUID (pkt 1105's
/// 0x72f94f0315384538) is not in the actor's run at all, so any free even
/// offset is equally faithful. This server mints one at +16, which retail
/// never names, for `CharacterMesh0`, the mount's
/// `MergeableSkeletalMeshComponent`, exported on the pawn channel right
/// before the seat (NpcEmitter::mount_mesh_export;
/// MountLinkCodec::kAttachComponent). It was +22 until the saddle bags
/// needed that id.
///
/// `kCapsule` is not retail's slot either: the summon open this server sends
/// (GameServer::summon_mount, game_server_inventory.inl) exports the mount's
/// `CollisionCylinder` as well, which the controller is attached to while
/// its player rides (MountLinkCodec::controller_drives). It takes +30, the
/// first even id past retail's run (it was +24, now SaddleBagInteract1's).
/// The same summon names every other part by the offsets above, so
/// `rider_block` writes RiderPtr where the summon exported InteractInfo.
struct MountLayout {
    static constexpr uint64_t kAlignment = 4, kInteractInfo = 6, kCharacterInfo = 8, kCombatInfo = 10,
                              kAbility = 12, kStats = 14, kMesh = 16, kMountComponent = 18, kInteractable = 20,
                              kSaddleBag1 = 22, kSaddleBagInteract1 = 24, kSaddleBag2 = 26,
                              kSaddleBagInteract2 = 28, kCapsule = 30;
    /// How far one mount's GUIDs reach from its actor: the whole of its
    /// `kMountGuidStride` slot (net/npc/mount_channels.h).
    static constexpr uint64_t kSpan = 32;
    static protocol::emit::FIntrepidNetworkGUID at(const protocol::emit::FIntrepidNetworkGUID& actor,
                                                   uint64_t offset) {
        return {actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
    }
};

/// What a summoned mount's open carries besides its class and where it
/// stands: retail's open, block for block, as far as this server can fill it
/// (docs/mounts.md, "The open, as retail sends it").
struct MountOpen {
    using Guid = std::array<uint32_t, 4>;  // an FGuid's four words, A..D
    /// The Blueprint's own names for its UMountComponent and its
    /// InteractableComponent (design/mount-classes.json). Empty: not exported,
    /// because a name the class lacks is a subobject the client cannot find.
    std::string mount_component;
    std::string interactable_component;
    /// BaseCharacterInfo: the mount's own CharacterGuid (3..6), its name (8),
    /// its owner's name (9) and the server's id (12).
    Guid character_guid{};
    std::string name;
    std::string owner_name;
    uint32_t server_id = 0;
    /// InteractInfo::CreatureOwnerGuid (22..25): the owner's CharacterGuid,
    /// what GetCreatureOwner finds the owner by. Unset: not sent -- and, the
    /// same field, `MountLinkCodec::rider_interaction`'s own key for
    /// `CurrentInputStates` (handle 15) and the two fast maps: unset drops
    /// those too, not only CreatureOwnerGuid (protocol/emit/mount_link_codec.h).
    std::optional<Guid> owner_guid;
    /// AlignmentComponent::InheritedAlignments (3): the owner's alignments.
    std::vector<uint64_t> inherited_alignments;
    /// UMountComponent::ItemInstanceGuid (5..8): the summoning item instance.
    std::optional<Guid> item_instance;
    /// The rider's own seat: `InteractionPoints[0]` of the class's
    /// InteractableComponent (world::MountClass::has_rider_interaction,
    /// design generator). Unset: InteractableComponent is bound
    /// and empty, as before this was known -- the shape every mount's open
    /// had while the rider stood on the saddle (docs/mounts.md, "The riding
    /// pose after this").
    struct RiderInteraction {
        uint64_t guid = 0;               // PlayerInteractDefinition.Guid
        std::string name;                // PlayerInteractDefinition.Name; empty: None, not sent
        std::string socket;              // AttachmentSocketName
        std::string animation_class;     // AttachmentAnimation's "<package>.<class>"
        bool held_items_hidden = false;  // bShouldHeldItemsBeHidden
        bool realign_camera = true;      // bDoesAttachmentRealignCamera
    };
    std::optional<RiderInteraction> rider_interaction;
    /// The StatsComponent's items: what the movement code scales speed by.
    std::vector<aoc::wire::StatArrayItem> stats;
    /// RemoteRole in the open: AutonomousProxy for a mount the client will
    /// drive, SimulatedProxy for one only put down (`!mountseat off`).
    bool autonomous = true;
};

class NpcEmitter {
public:
    NpcEmitter(IGameServerHost& host, std::string client_key);

    /// Mint GUIDs for `placement`, build the open bunch on `channel` and send
    /// it as a two-fragment reliable chain.  Returns false if the archetype has
    /// no template or a send failed. `ch_sequence` is the first fragment's
    /// ChSequence: the captured first sequence for a channel this connection
    /// has not used yet, or the pool's `next_open_sequence` to continue a
    /// reused one's count (see NpcSpawnService::spawn).
    bool spawn(const sockaddr_in& addr, const world::NpcPlacement& placement,
               uint32_t channel, NpcSpawnReceipt* receipt = nullptr,
               uint32_t ch_sequence = kFirstChannelSequence);

    /// A test bot's body as another player (net/npc/player_body.h): a
    /// PlayerPawn open on `channel` for `placement.player_look`.
    bool spawn_player_body(const sockaddr_in& addr, const world::NpcPlacement& placement,
                           uint32_t channel, NpcSpawnReceipt* receipt = nullptr,
                           uint32_t ch_sequence = kFirstChannelSequence);

    // Runtime Blueprint profile: class defaults + generated initial state.
    bool spawn_monster(const sockaddr_in& addr, const world::NpcPlacement& placement,
                       uint32_t channel, NpcSpawnReceipt* receipt = nullptr,
                       uint32_t ch_sequence = kFirstChannelSequence);
    /// BaseCharacterInfo's stream (UNpcInfo) in a generated creature's open:
    /// its CharacterGuid `identity`, its name, ServerId and Level, the
    /// DynamicLevelAmount of a node-scaled row, the
    /// nameplate its class hides when its row names it
    /// (`world::shows_hidden_nameplate`) and the node it belongs to.
    static protocol::emit::BunchWriter npc_info_properties(const world::NpcPlacement& placement,
                                                           const std::array<uint32_t, 4>& identity,
                                                           uint32_t server_id);
    /// `viewer_character_guid`: the opening connection's own CharacterGuid,
    /// which an interactable creature's FastMaps name (NpcInteractableCodec)
    /// and which is overwritten into the hunting-carcass IC's two FastMap
    /// FGuids, so such an open is built per connection. Null: no maps, the
    /// shape the startup validation builds (it has no connection).
    /// `held_alignments`: the alignments the creature holds now when a dialogue has changed them
    /// (world::CreatureAlignments::held, `Instigator` included or not); the open writes those in the place of its
    /// class's. Null: the class's, the shape every creature spawns in.
    static size_t build_monster_payload(const world::NpcPlacement& placement,
                                       const NpcNetGuids& guids,
                                       protocol::emit::BunchWriter& out,
                                       size_t* exports_end_bit,
                                       std::optional<int32_t> current_health = std::nullopt,
                                       const std::array<uint32_t, 4>* viewer_character_guid = nullptr,
                                       const std::vector<uint64_t>* held_alignments = nullptr);
    /// `ch_sequence` is the first fragment's ChSequence; each next one follows
    /// it (open_fragments: two, or more for a large open -- a trader in a
    /// retail IC variant, whose icons and maps take its content past one
    /// fragment).
    /// It has to continue the connection's count for this channel, not restart:
    /// the client compares every reliable bunch against its own InReliable[ch]
    /// and drops anything at or below it, silently -- reopening a channel with
    /// the captured 954 after a close is discarded before SerializeNewActor
    /// ever runs. Defaults to the captured value, which is right for a channel
    /// this connection has not used yet.
    static std::vector<protocol::emit::BunchWriter> build_monster_open(
        const world::NpcPlacement& placement, const NpcNetGuids& guids,
        uint32_t channel, std::optional<int32_t> current_health = std::nullopt,
        uint32_t ch_sequence = kFirstChannelSequence,
        const std::array<uint32_t, 4>* viewer_character_guid = nullptr,
        const std::vector<uint64_t>* held_alignments = nullptr);

    /// Where `mint` puts a creature's InteractableComponent (NpcNetGuids::
    /// interactable).
    static constexpr uint64_t kInteractableOffset = 24;
    /// Where `mint` puts a plot NPC's AoCNodePlot component (NpcNetGuids::node_plot).
    static constexpr uint64_t kNodePlotOffset = 26;

    /// The client's own fixed content-fragment size (952 bytes), read off
    /// the replay's own splits: IFA ch239 is 1473 + 7616 + 7616 + 1538 bits
    /// (pkts 501-504), ch165 is 1473 + 7616 + 2802 (pkts 386-388) -- every
    /// non-final content fragment this wire has ever shown is exactly this
    /// many bits, never a block boundary
    /// (protocol notes, close code 59: a non-final
    /// partial fragment must be byte-aligned, and 7616 is 952 x 8).
    static constexpr size_t kFragmentContentBits = 7616;

    /// The most data one fragment can carry and still reach the client.
    /// Alone in a packet -- this server's 162-bit prefix and PacketInfo, the
    /// AoC sentinel and the termination bit, which leave a bunch
    /// aoc::net::kMaxAppendBits (8060) -- under the widest header an open's
    /// fragment takes here, 67 bits (an Initial with exports on a three-byte
    /// channel index, up to 32767, with a 13-bit BunchDataBits), it makes a
    /// datagram of exactly the client's 1028-byte MaxPacket; one bit more
    /// and the client drops it unread. An export section up to this long
    /// goes out whole in the Initial, as every open's always has; a longer
    /// one is cut at its entries into parts of at most this (open_fragments,
    /// open_pieces). Retail cuts its own a little earlier -- its largest
    /// export bunch in 593 captures is 7561 bits, ExportNetGUID's own
    /// budget -- but this server's sections between that and here (every
    /// trader's and vendor's, 7665 bits) have always gone out whole and
    /// been taken, so they keep their shape.
    static constexpr size_t kMaxLoneFragmentBits = 7993;

    /// The largest reassembled open the replay evidences: ch168, pkts
    /// 391-399, an actor open (`Default__AttuneableCharacterRespawnBP_C` +
    /// `InteractableComponent`), 9 fragments = 1793 (exports) + 7 x 7616
    /// (middles) + 2376 (final) = 57481 bits, repeating bit-identically at
    /// pkts 763-771 and 1179-1187. The client's real ceiling,
    /// `net.MaxConstructedPartialBunchSizeBytes`
    /// (`dword_14D27920C`, `client_routine.txt:402-406`), is unevidenced --
    /// known only to be at least 7186 bytes (57481 bits) from this same
    /// capture. `open_fragments` warns past this rather than refusing to
    /// send, because a real case is still inside it but close (a
    /// 36-map-less-component foliage cell is about 22639 bits,
    /// docs/gathering-wire.md) and a case past it is better sent with a
    /// warning than silently dropped.
    static constexpr size_t kLargestEvidencedOpenBits = 57481;

    /// Split a built payload into the N-fragment partial chain retail itself
    /// sends for a large open (docs/gathering-wire.md "AIntrepidStateIFA
    /// open", "N-fragment opens"): `payload[0,split)` alone as the
    /// partial-initial fragment (`bHasPackageMapExports=1`, `p100`), then
    /// `payload[split,end)` cut into `kFragmentContentBits`-bit middle
    /// fragments (`p000`) with whatever remains -- always at least one
    /// fragment's worth -- as the partial-final fragment (`p001`). Content of
    /// `kFragmentContentBits` bits or fewer produces exactly the two
    /// fragments (Initial, Final) this always produced before N-fragment
    /// opens existed. All fragments start at `ch_sequence` and continue by
    /// one each. Any open bunch this wire sends as an export section
    /// followed by a content payload can reuse this --
    /// `FoliageStateIfaCodec::open_payload` (a world foliage cell's
    /// AIntrepidStateIFA) is the second caller besides the monster
    /// population.
    ///
    /// `split == 0` means there is no export section to send at all -- a
    /// dormancy reopen, which the client already has the class for
    /// (docs/gathering-wire.md "Depletion on the wire", "No exports").
    /// Content of `kFragmentContentBits` bits or fewer then goes out as a
    /// single non-partial `Whole` open bunch (`bPartial=0`, the shape
    /// `captured_ifa_coconut_pkt1082.meta.txt:8-9` evidences, 5139 bits);
    /// larger content goes out as an `Initial` fragment carrying exactly
    /// `kFragmentContentBits` of content with `bHasPackageMapExports=0`
    /// (`client_routine.txt:376-390` covers this byte-aligned partial-initial
    /// shape), then `Middle` fragments, then a `Final`. spawn, spawn_class,
    /// build_monster_open, build_mount_open and EmberspringEmitter::build_open
    /// all frame their opens here too.
    ///
    /// An export section longer than `kMaxLoneFragmentBits` is cut at its
    /// entries into several self-contained sections of at most that
    /// (PackageMapExporter::split_export_section), the first in the
    /// `Initial` fragment and each further one alone in a `Middle` fragment
    /// with `bHasPackageMapExports` set, before the content's fragments --
    /// retail's own shape for an actor whose exports outgrow a bunch
    /// (docs/gathering-wire.md "Exports past one fragment"). Before this the
    /// whole section went in the `Initial`, and one past
    /// `kMaxLoneFragmentBits` made a datagram past the client's 1028-byte
    /// MaxPacket: the client dropped it unread, never acknowledged it, and
    /// the resend sent it again forever (two Aven's End certification
    /// trainers, live 2026-10-01). So every fragment this returns goes out
    /// alone in a datagram the client takes. Throws std::invalid_argument
    /// when `split` is not inside the payload, or when one export entry
    /// alone does not fit a fragment.
    static std::vector<protocol::emit::BunchWriter> open_fragments(
        const protocol::emit::BunchWriter& payload, size_t split,
        uint32_t channel, uint32_t ch_sequence);

    // ── Pure builders (no I/O), exercised directly by test_npc_emitter ──

    /// Lay the NPC's GUIDs out in a NetGuidAllocator block the way the retail
    /// server laid them out: actor at +0, components at +6, +8, ... (stride 2,
    /// bit 0 clear = dynamic), appearance at +20.  The FloatingText component
    /// the capture never named goes at +4, inside the gap the retail layout
    /// left in front of the components.  ServerId 60 and one shared
    /// randomizer, as every captured GUID of one actor had.  The
    /// CollisionCylinder takes +22 and an InteractableComponent, reserved
    /// for every creature and written only for one that has it, +24.
    static NpcNetGuids mint(const protocol::PlayerNetGuidBlock& block,
                            size_t component_count, bool has_appearance);

    /// Write the complete bunch payload (exports + SerializeNewActor + content
    /// blocks) for `tpl`.  Returns the payload bit count; `exports_end_bit`
    /// receives the split point for the partial chain.
    static size_t build_payload(const protocol::actors::NpcSpawnTemplate& tpl,
                                const NpcNetGuids& guids,
                                double x_cm, double y_cm, double z_cm, double yaw_deg,
                                protocol::emit::BunchWriter& out,
                                size_t* exports_end_bit);

    /// Bunch that tells the client to let a channel go: the open fragment's
    /// header with two flag bits exchanged and no payload. `reason` is an
    /// EChannelCloseReason (0 Destroyed, 1 Dormancy, 2 LevelUnloaded,
    /// 3 Relevancy, 4 TearOff), written `SerializeInt(value, 15)`: a
    /// variable 1-4 bits (see the .cpp). `paused` is `bIsReplicationPaused`.
    ///
    /// The defaults are retail's own close for an actor put away: Destroyed,
    /// not paused -- bit for bit retail's corpse close
    /// (mobloot_corpse_destroy_breakhold_pkt2192, test_mob_loot_codec), and
    /// what the 2026-09-23 structure audit read off retail's S>C closes:
    /// retail never writes 7, which is not a reason at all, and never sets
    /// paused. `kCloseReasonDefault` (7, paused set) is what this server's
    /// connection-level closes sent before that, read off the *client's*
    /// own closes; GameServer::send_channel_close still names it.
    /// `kCloseReasonDormancy` (1) is the other reason evidenced: a foliage
    /// cell's post-harvest reopen closes with it (docs/gathering-wire.md
    /// "Depletion on the wire"; the *name* "Dormancy" for value 1 is inferred
    /// from `fob.txt:6441-6461`'s `LexToString` case-label order, not read
    /// off a protocol-analyzed of the enum itself -- the *value* 1 is what pkt 1090's
    /// captured bits actually pin), with `paused` 0 (bits `1 0 1 1000 0 1
    /// ...` -- bControl, bOpen, bClose, reason, then this bit, then
    /// bReliable). A paused IFA channel plausibly blocked the client's own
    /// "F Interact" prompt.
    static void write_close_header(protocol::emit::BunchWriter& out, uint32_t channel,
                                   uint32_t ch_sequence, uint32_t reason = kCloseReasonDestroyed,
                                   bool paused = false);

    /// Bunch header of one fragment of the open chain. `part` selects the
    /// bOpen+bPartialInitial form, the bPartial middle-fragment form (neither
    /// Initial nor Final set), the bPartialFinal continuation, or a whole
    /// non-partial open; all carry the ChName, as the client's header reader
    /// expects on every reliable bunch. `has_exports` sets
    /// bHasPackageMapExports on an `Initial` or a `Middle` fragment -- one
    /// that carries an export section and nothing else (retail's ch 33
    /// open, S>C 9014 and 9015: open_fragments) -- and never on a `Final`
    /// or a `Whole` one.
    static void write_fragment_header(protocol::emit::BunchWriter& out,
                                      uint32_t channel, uint32_t ch_sequence,
                                      FragmentPart part, bool has_exports,
                                      uint32_t bunch_data_bits);
    /// The same for one piece of a chain the caller cuts itself
    /// (open_pieces): `initial` marks the first, `final` the last, and a
    /// piece that is neither is a middle one -- FragmentPart's Initial,
    /// Final and Middle, bit for bit. All three flags are written as given,
    /// never one derived from another: `has_exports` belongs on a piece
    /// that carries an export section and nothing else, since the client
    /// never appends such a piece's data to the actor's content.
    static void write_fragment_header(protocol::emit::BunchWriter& out,
                                      uint32_t channel, uint32_t ch_sequence,
                                      bool initial, bool has_exports,
                                      uint32_t bunch_data_bits, bool final);

    /// An open in as many pieces as its content needs, cut at `piece_bits`
    /// rather than open_fragments' `kFragmentContentBits`: the export
    /// section first -- cut at its entries into sections of at most
    /// `kMaxLoneFragmentBits`, each a piece of its own with
    /// bHasPackageMapExports, when it is longer (open_fragments does the
    /// same) -- then the content: in one piece when it is `whole_bits` or
    /// fewer, else in `piece_bits` pieces with the rest in the last. Every
    /// content piece but the last is a whole number of bytes, as UE requires
    /// of a non-final partial bunch that carries no exports
    /// (UChannel::ReceivedNextBunch: "Non-final partial bunches are expected
    /// to be byte-aligned"); 7000 bits is the piece a mount's open goes out
    /// in live (kMountOpenPieceBits, game_server_inventory.inl), and retail's
    /// own mount open is three pieces. The cargo actor frames here with the
    /// defaults (net/emitters/cargo_actor_emitter.cpp), the mount and pet
    /// summons with `piece_bits` = `whole_bits` = their own 7000;
    /// build_monster_open uses open_fragments.
    ///
    /// No piece carries more than `kMaxLoneFragmentBits` of data, so each
    /// goes out in a datagram the client takes: content was one piece below
    /// 8192 bits before, and a piece past `kMaxLoneFragmentBits`, with its
    /// header, is a datagram past its 1028-byte MaxPacket that it drops
    /// unread. Throws std::invalid_argument when there is no export section,
    /// an export entry alone does not fit a piece, the content passes
    /// `kMaxOpenContentBits`, `piece_bits` is not a whole number of bytes, or
    /// the sizes are not 0 < `piece_bits` <= `whole_bits` <=
    /// `kMaxLoneFragmentBits`.
    static std::vector<protocol::emit::BunchWriter> open_pieces(const protocol::emit::BunchWriter& payload,
                                                                size_t split, uint32_t channel,
                                                                uint32_t ch_sequence,
                                                                size_t piece_bits = kOpenPieceBits,
                                                                size_t whole_bits = kMaxLoneFragmentBits);
    static constexpr size_t kOpenPieceBits = 7000;
    static constexpr size_t kMaxOpenContentBits = 4 * kOpenPieceBits;

    /// A blueprint actor with nothing but its class: the export chain, the
    /// SerializeNewActor header and no content blocks at all. A mount was
    /// the first user; it has its own open now (build_mount_payload), which
    /// carries what retail's does (docs/mounts.md).
    ///
    /// `class_path` is the record's path, package and class separated by a
    /// dot: "/Game/GameBlueprints/Mounts/X.X_C".
    /// `state`, when it carries anything, is a rep-layout property stream
    /// written for the actor itself -- what it is, before the client has ever
    /// seen it. A lingering effect needs one: the class is the same for every
    /// field in the game and `LingeringEffectId` is what makes it lava
    /// (protocol/emit/lingering_effect_codec.h).
    bool spawn_class(const sockaddr_in& addr, const std::string& spawn_id, const std::string& class_path,
                     double x_cm, double y_cm, double z_cm, double yaw_deg,
                     uint32_t channel, NpcSpawnReceipt* receipt = nullptr,
                     const protocol::emit::BunchWriter* state = nullptr,
                     std::vector<protocol::emit::ExportEntry> extra_exports = {});

    /// The payload of such a spawn, so a test can assert its shape.
    /// `state` is the actor's own property stream, `options` the components
    /// exported after the level and the blocks written after the actor's.
    static size_t build_class_payload(const std::string& class_path,
                                      const protocol::emit::FIntrepidNetworkGUID& actor,
                                      double x_cm, double y_cm, double z_cm, double yaw_deg,
                                      protocol::emit::BunchWriter& out, size_t* exports_end_bit,
                                      const protocol::emit::BunchWriter* state = nullptr,
                                      const ClassSpawnOptions* options = nullptr,
                                      std::vector<protocol::emit::ExportEntry> extra_exports = {});

    /// The actor state a summoned creature's open carries -- a mount put
    /// down beside its owner, a Summoner's pet -- to pass as
    /// build_class_payload's `state`: what retail's summon open says about
    /// the actor (mount_summon_raptor 3.375).
    ///
    /// The role belongs in the open: the client decides at creation whether
    /// an actor is its own to drive, and a RemoteRole that arrives afterwards
    /// leaves it a simulated proxy that never moves (docs/mounts.md).
    /// `remote_role` is AutonomousProxy (2) for one that is driven at once,
    /// SimulatedProxy (1) for a mount that only stands there until someone
    /// gets on (retail's summon open) and for a pet nobody drives. Beside it,
    /// its authority Role, and the pawn that summoned it -- which is what ties
    /// a creature to its summoner for targeting and ownership. The rider
    /// pointer is not written here: its RepNotify is what seats the rider,
    /// and a value in the open bunch is initial state rather than a change.
    ///
    ///     { bit 0 (no checksum), SIP 8 RemoteRole (3 bits),
    ///       SIP 16 Role = 4 ROLE_Authority (3 bits), SIP 18 Instigator,
    ///       SIP 0 }
    ///
    /// Retail's open carries ReplicatedMovementMode too, one raw byte, and
    /// this does not (see the definition).
    ///
    /// With `owner`, `AActor::Owner` (handle 15) goes in front of Role: a
    /// pet's bar slots are evaluated with the pet as instigator, and their
    /// `GetOwner()` requirements read this property (see the definition).
    ///
    /// With `base`, `ReplicatedBasedMovement.BaseID` (handle 23, uint16) and
    /// `.MovementBase` (handle 28, 128-bit static reference) follow Instigator
    /// in ascending handle order, matching PlayerBody::actor_state (inherited
    /// ACharacter handles; INFERRED for observer mount opens).
    struct MovementBase;
    static protocol::emit::BunchWriter summoned_actor_state(
        uint8_t remote_role, const protocol::emit::FIntrepidNetworkGUID& instigator,
        const std::optional<protocol::emit::FIntrepidNetworkGUID>& owner = std::nullopt,
        const MovementBase* base = nullptr);

    /// A summoned mount's open, the way retail sends one (docs/mounts.md,
    /// "The open, as retail sends it"): the class, then retail's components
    /// in retail's order -- AlignmentComponent, InteractInfo,
    /// BaseCharacterInfo, CombatInfo, AbilityComponent, StatsComponent, the
    /// mount component, InteractableComponent -- at MountLayout's offsets,
    /// each bound by a block carrying what retail puts in it and this server
    /// can supply. The actor's own block: ReplicatedMovement and RemoteRole.
    static size_t build_mount_payload(const std::string& class_path,
                                      const protocol::emit::FIntrepidNetworkGUID& actor,
                                      double x_cm, double y_cm, double z_cm, double yaw_deg,
                                      const MountOpen& mount,
                                      protocol::emit::BunchWriter& out, size_t* exports_end_bit);
    /// The same as its two fragments, split at the end of the exports like
    /// every open here; the first carries `ch_sequence`, the second the next.
    static std::vector<protocol::emit::BunchWriter> build_mount_open(
        const std::string& class_path, const protocol::emit::FIntrepidNetworkGUID& actor,
        double x_cm, double y_cm, double z_cm, double yaw_deg, const MountOpen& mount,
        uint32_t channel, uint32_t ch_sequence);

    /// The content block that tells a spawned mount who is on it: RiderPtr
    /// on its own InteractInfo, at MountLayout::kInteractInfo. Retail sends
    /// it when the rider gets on, never in the open.
    static protocol::emit::BunchWriter rider_block(const protocol::emit::FIntrepidNetworkGUID& actor,
                                                   const protocol::emit::FIntrepidNetworkGUID& rider);

    /// The mount's own `CharacterMesh0`, exported alone in a reliable bunch
    /// right before the seat block, the way retail's own attach carries it
    /// in the same ch-9 bunch as the reference (pkts 1105, 1832, 2321, 3090,
    /// 3859). `mesh` is MountLayout::at(actor, MountLayout::kMesh). No
    /// checksum here (flags 3, not retail's 7 + 0xb876932f): this server's
    /// generated component exports carry none, and the client only checks
    /// one when it is stored non-zero (client_routine.txt:453).
    static protocol::emit::BunchWriter mount_mesh_export(const protocol::emit::FIntrepidNetworkGUID& mesh,
                                                          const protocol::emit::FIntrepidNetworkGUID& actor);

    /// `AActor::ReplicatedMovement` for a creature, as
    /// `FRepMovement::NetSerialize` writes it: the value of handle 7 of any
    /// actor's own rep layout, in the shape a retail Sickly Goblin's open
    /// carries it (npc_templates/goblin_languid_goblin.h, actor bits 58-174)
    /// and a retail guard's run does (protocol/emit/captured_actor_movement.h).
    /// ActorMovementCodec at a Character's quantisation: location in
    /// hundredths of a centimetre, velocity in whole centimetres a second, a
    /// byte of yaw.
    ///
    /// The spawn header's position is not this. It places the actor once;
    /// this is what the client puts a simulated creature back to whenever
    /// the engine re-applies replicated movement -- and it does that the
    /// moment a root-motion montage ends. Left at its default, that is the
    /// world origin.
    ///
    /// The unit is the class's own `LocationQuantizationLevel`. A character
    /// replicates hundredths of a centimetre; a plain actor keeps the
    /// engine's default of whole centimetres -- an Emberspring's open says
    /// so with a 22-bit component where the goblin's took 28
    /// (docs/embersprings.md).
    ///
    /// `pitch_deg` and `roll_deg` go in the rotation's other two bytes: zero
    /// for everything but a station set on a slope (a crafting station's
    /// `send_pitch`, docs/crafting.md C1).
    enum class LocationPrecision { RoundTwoDecimals, RoundWholeNumber };
    static protocol::emit::BunchWriter rep_movement(double x_cm, double y_cm, double z_cm,
                                                    double yaw_deg, double vx_cm_s = 0,
                                                    double vy_cm_s = 0, double vz_cm_s = 0,
                                                    LocationPrecision precision =
                                                        LocationPrecision::RoundTwoDecimals,
                                                    double pitch_deg = 0, double roll_deg = 0);

    /// One movement update for a creature already open on a channel: the
    /// content block retail sends, alone, as the whole payload of an
    /// unreliable bunch on the creature's channel, every 62.5 ms while it
    /// moves (a guard running at a player, channel 37 of combat_npc_trigger/
    /// "Aggro Guard Action Kill Player"; docs/replicated-movement.md):
    ///
    ///     [1][1][SIP stream bits]
    ///     { 0, [SIP 2, 1], SIP 7, FRepMovement, [SIP 31, float],
    ///       [SIP 67, 4 bits], SIP 0 }
    ///
    /// `with_replicate_movement` writes bReplicateMovement (handle 2) as
    /// well. Retail never does in an update -- it went once, in the open,
    /// which `build_monster_payload` now writes too -- so it is off except
    /// as `!nudge`'s fallback. `server_time` is handle 31,
    /// `ReplicatedServerLastTransformUpdateTimeStamp`; retail sends it in
    /// some updates, not all. `movement_input` is handle 67,
    /// `CurrentMovementInput`, four bits retail sends only on change (values
    /// 0, 1, 5 and 9 seen) and, together with a non-zero `ReplicatedMovement`
    /// velocity, drives the client's own `Moving` (docs/replicated-
    /// movement.md, "Handle 67 is half of `Moving`"). Both handle numbers are
    /// the guard's; a Goblin_C shares them only if superclass-first handle
    /// order holds, which has not been re-derived for it with
    /// design generator.
    ///
    /// Pinned byte for byte against six of the guard's updates by
    /// test_npc_emitter.
    ///
    /// `base`, for another player's pawn: ReplicatedBasedMovement.BaseID (handle 23, uint16) and .MovementBase (handle 28,
    /// the whole 128-bit reference, null when the pawn stands on nothing the server names), written after handle 7 and
    /// before 31 as retail's updates do (every change rides in an ordinary unreliable update next to handle 7:
    /// docs/remote-players.md "The floor base"). Null: not written, the bits a creature's update always had.
    /// `replicated_mode`: ReplicatedMovementMode (handle 33, one raw byte) after handle 31, before 67; nullopt: not written.
    /// `root_motion`: ACharacter::RepRootMotion (handles 40, 41, 44, 45, 46, 51: protocol/emit/rep_root_motion_codec.h) after
    /// handle 33 and before 67, where retail puts it (design generator:
    /// h7, h31, h44, h45, h46, h51, h67; rm04 and rm06 carry h33 ahead of h44). Null: not written, the bits an update
    /// always had.
    ///
    /// `relative`, for a pawn on a base that moves (a ship's deck, docs/boats.md 4.12 "On the deck"): the rest of
    /// ReplicatedBasedMovement in the shape ShipOpenCodec::attached_actor_state gives a fish tank on the Corsair's mesh
    /// (boats.md:417) -- h24 bServerHasBaseComponent 1, h25 bRelativeRotation, h27 BoneName "Root" when the move named it,
    /// h28, h29 the Location on the base (hundredths of a centimetre) and h30 the Rotation. Handles 23 to 30 are ACharacter's,
    /// so they are the player pawn's numbers too. h25 is 0 here, where the tank's is 1: the rotation is the pawn's own in the
    /// world, so a ship's facing (INFERRED, GameServer::deck_move) never turns a passenger. INFERRED: the engine places a based
    /// simulated proxy from h28 and h29 and not from h7's location.
    struct MovementBase {
        uint16_t id = 0;
        protocol::emit::FIntrepidNetworkGUID object;   // object id 0: no base
        struct Relative {
            bool root_bone = false;
            std::array<double, 3> location{};
            double yaw_deg = 0;
            bool hull_bone = false;
        };
        std::optional<Relative> relative;
    };
    static protocol::emit::BunchWriter movement_update(double x_cm, double y_cm, double z_cm,
                                                       double yaw_deg, double vx_cm_s,
                                                       double vy_cm_s, double vz_cm_s,
                                                       bool with_replicate_movement,
                                                       std::optional<float> server_time,
                                                       std::optional<uint8_t> movement_input = std::nullopt,
                                                       const MovementBase* base = nullptr,
                                                       std::optional<uint8_t> replicated_mode = std::nullopt,
                                                       const protocol::emit::RepRootMotion* root_motion = nullptr);

    /// Where component `index` of an NPC sits: `mint` puts them at +6, +8, ...
    /// Index 2 is BaseCharacterInfo in every template (villagers, goblins)
    /// and in every generated monster, whose catalog binds its NPCInfo
    /// component there (world/monster_catalog.h).
    static constexpr uint64_t component_offset(size_t index) { return 6 + 2 * index; }
    /// A population actor's CharacterMesh0, exported so an attached character can name it as AttachComponent.
    /// Free in this mint: components +6..+16 (the last is stats), floating text +4, appearance +20, collision +22,
    /// interactable +24, node plot +26. +18 is inside the 256-id block and even, so it is a dynamic object.
    /// MountLayout::kMesh (+16) is the summoned-mount layout, not this one — there +16 is already stats.
    static constexpr uint64_t kCharacterMeshOffset = 18;
    static constexpr size_t kCharacterInfoComponent = 2;

    /// Whether `write_spawn_transform` writes `bSerializeRotation` clear when
    /// the whole rotation compresses to zero (`Omitted`, `ANodeLayoutReplicator`'s
    /// own SerializeNewActor -- docs/node-layout-wire.md, "SerializeNewActor
    /// and the actor's own properties": "retail writes the has-rotation bit
    /// `0` outright when yaw is zero") or always writes it set and lets the
    /// three per-axis flags do the omitting, one bit apiece (`Sent`, every
    /// creature open this codebase has captured). `Sent` is the default: no
    /// existing caller's bits move. With a pitch or roll, `Omitted` omits
    /// only when all three axes compress to zero.
    enum class ZeroRotation { Sent, Omitted };

    /// The transform half of SerializeNewActor, everything after the three
    /// GUIDs: the quantized location in tenths of a centimetre, the rotation
    /// as compressed shorts, the scale only when it is not one, no velocity
    /// (docs/npc-actor-open-format.md section 3). Throws
    /// std::invalid_argument for a position outside the world or a
    /// non-finite angle or scale.
    static void write_spawn_transform(protocol::emit::BunchWriter& out, double x_cm, double y_cm,
                                      double z_cm, double yaw_deg, double scale = 1.0,
                                      ZeroRotation zero_rotation = ZeroRotation::Sent);
    /// The same with a pitch and a roll, which are zero for everything but
    /// an actor set on a slope: a crafting station's `send_pitch`
    /// (docs/crafting.md C1), a pick-up, a quest object.
    static void write_spawn_transform(protocol::emit::BunchWriter& out, double x_cm, double y_cm,
                                      double z_cm, double yaw_deg, double scale, double pitch_deg,
                                      double roll_deg, ZeroRotation zero_rotation = ZeroRotation::Sent);
    /// The same with a scale per axis (ClassSpawnOptions::scale3): retail's
    /// Rowboat opens at 0.5 x 0.4 x 0.75, as unquantized doubles.
    static void write_spawn_transform_scaled(protocol::emit::BunchWriter& out, double x_cm, double y_cm,
                                             double z_cm, double yaw_deg, const std::array<double, 3>& scale);

    /// A plain reliable bunch on an actor channel, for what follows an open.
    static void write_bunch_header(protocol::emit::BunchWriter& out, uint32_t channel, uint32_t ch_sequence,
                                   uint32_t bunch_data_bits);

    /// The object id an asset path carries in our own exports. The retail
    /// server's ids are content addressed and stable across sessions; ours
    /// only have to be stable and collision free, so they are derived from
    /// the path itself.
    static uint64_t asset_object_id(const std::string& path);
    /// The static GUID of the innermost link of a `ClassSpawnOptions::object_chains` entry: an odd id (the way a
    /// stably named asset's is) minted from the chain's key, server id and randomizer 0 like retail's static ids
    /// (15563028905446250017/0/0).
    static protocol::emit::FIntrepidNetworkGUID chain_reference(const aoc::world::ObjectChain& chain) {
        return {asset_object_id(chain.key()), 0, 0};
    }
    /// The export entry of that chain, as `build_class_payload` writes it: every link has_path, no_load and
    /// has_checksum with the link's own checksum -- retail's flags 7 on all five links of a landscape chain
    /// (Revive Home pkt 499, test_remote_players pins the bits) -- the outermost's outer null.
    static protocol::emit::ExportEntry chain_export(const aoc::world::ObjectChain& chain);
    /// The static GUID a class exported by ClassSpawnOptions::class_exports
    /// goes by: "<package>.<Class>" -> {asset id of Class@package, 0, 0}.
    static protocol::emit::FIntrepidNetworkGUID class_reference(const std::string& path) {
        const auto dot = path.rfind('.');
        if (dot == std::string::npos) return {};
        return {asset_object_id(path.substr(dot + 1) + "@" + path.substr(0, dot)), 0, 0};
    }

    /// The id an asset exported by its "<package>.<object>" path carries
    /// (`ClassSpawnOptions::assets`): `asset_object_id("<object>@<package>")`,
    /// the formula the class default and a rider's animation class already
    /// use, so a reference to the asset and its export agree.
    static uint64_t asset_path_object_id(const std::string& path);

    /// An asset's export entry: its id and path, with the flags and the
    /// checksum `object` gives it.
    static protocol::emit::ExportEntry asset_entry(const protocol::actors::NpcTemplateObject& object);

    /// The level every world actor names, as the chain an export section
    /// carries it in: PersistentLevel <- Verra_World_Master <- its package,
    /// each with bNoLoad and bHasNetworkChecksum and a checksum of zero
    /// (docs/npc-actor-open-format.md section 2). The ids are
    /// bootstrap::NetGUIDAllocator's, the level the player's own spawn
    /// names, and they change with a client patch: build_class_payload and
    /// an Emberspring's open both take them from here.
    static protocol::emit::ExportEntry level_export();

    /// First reliable sequence number on a freshly opened channel in our
    /// session -- the PC, pawn and PlayerState channels all start here.
    static constexpr uint32_t kFirstChannelSequence = 954;
    /// Where an actor open on a channel starts, given the last reliable
    /// sequence this connection sent on it, or nothing if it has sent none.
    /// A channel used before continues its count: the client drops any
    /// reliable bunch at or below its InReliable[ch] without a word, and that
    /// survives the channel being closed, so a reopen that restarted at 954
    /// would never reach the actor serializer. Only a channel untouched this
    /// connection starts at the captured first sequence. The population's
    /// reopen found this first; a mount's channel is reused the same way
    /// (docs/mounts.md).
    ///
    /// Nothing, not 0: a count that wrapped to exactly 0 is a used channel
    /// like any other. 0 used to stand for "nothing yet", and a reopen after
    /// a close sent at 0 went out at 954, 70 behind the client's InReliable,
    /// and was dropped with everything after it on that index (review of
    /// branch 28, 2026-09-23).
    static constexpr uint32_t first_open_sequence(std::optional<uint16_t> last_sent) {
        return last_sent ? (*last_sent + 1u) & 1023u : kFirstChannelSequence;
    }
    /// EName index of NAME_Actor, the ChName of every actor channel.
    static constexpr uint32_t kNameActor = 102;
    /// The close reason this server's connection-level closes (population
    /// expiry, relevancy) sent before the 2026-09-23 structure audit, read
    /// off the client's own closes: not an EChannelCloseReason at all, and
    /// never written by retail. GameServer::send_channel_close still passes
    /// it (with paused set) unless told otherwise; `write_close_header`'s
    /// own default is retail's, kCloseReasonDestroyed with paused clear.
    static constexpr uint32_t kCloseReasonDefault = 7;
    /// `EChannelCloseReason::Relevancy`: a channel let go because its actor
    /// is no longer near enough. Four bits, like Destroyed: SerializeInt
    /// stops early only once the value is close enough to its maximum, at 7.
    static constexpr uint32_t kCloseReasonRelevancy = 3;
    /// `EChannelCloseReason::Dormancy`, case label 2 of `LexToString`
    /// (`client_routine`, `protocol notes`): a foliage
    /// cell's post-harvest reopen closes with this reason, not the default
    /// (docs/gathering-wire.md "Depletion on the wire").
    static constexpr uint32_t kCloseReasonDormancy = 1;
    /// `EChannelCloseReason::Destroyed` -- any reason other than 1 sets the
    /// channel Dormant flag only for 1 (`ReceivedNextBunch`,
    /// `protocol notes/client_routine.txt:595-598`), so every other value destroys
    /// the actor on `ConditionalCleanUp`. A pile whose 300s expiry runs out
    /// with nobody taking it is closed with this reason, after its own
    /// reopen (SerializeNewActor included -- `LootPileCodec::reopen_payload`)
    /// so the close lands on a live channel (docs/gathering-wire.md
    /// "Destroying a dormant actor"). `write_close_header`'s default:
    /// retail's own close for a creature put away
    /// (mobloot_corpse_destroy_breakhold_pkt2192, test_mob_loot_codec).
    static constexpr uint32_t kCloseReasonDestroyed = 0;

private:
    IGameServerHost& host_;
    std::string      client_key_;
};

}} // namespace aoc::net
