// ============================================================================
//  net/emitters/emberspring_emitter.h
//
//  The open of one Emberspring, the attunable respawn shrine: an
//  `AttuneableCharacterRespawnBP_C`, which is an `AAoCAttunablePlayerSpawner`
//  and so a plain actor, not a character. The monster path cannot carry it --
//  no health, no combat, no AI, no pawn -- and does not need to: retail opens
//  it with three exports, a SerializeNewActor, one 419-bit actor block and a
//  442-bit InteractableComponent rep layout. Its home opens also append two
//  per-viewer fast maps to that component
//  (docs/embersprings.md has every bit of it, with frame citations).
//
//  What goes on the wire, as retail sent it (capture 238 f565 + f571, the
//  Kal Torhum shrine; capture 15 f3131 + f3132, Wildport):
//
//    fragment 0  [open bunch header, bPartialInitial, bHasPackageMapExports]
//                [export section: the class default object and its package,
//                 PersistentLevel <- Verra_World_Master <- its package,
//                 InteractableComponent, outer = the actor]           3209 bits
//    fragment 1  [continuation header, bPartialFinal]
//                [SerializeNewActor: actor / archetype / level GUIDs,
//                 quantized location, compressed rotation]
//                [actor block: movement, SpawnerGuid, AttuneRecordId]
//                [InteractableComponent block, stably named]
//
//  The split is the end of the export section, where retail split both
//  captured opens and where NpcEmitter splits a creature's.
//
//  Retail opens a shrine for a client that already has the class resolved
//  without the export section, in one unpartial bunch -- captures 244 f149,
//  283 f13 and 316 f32 open the same Kal Torhum shrine that way, 1516 bits
//  each. This server always sends the exports, as a monster's reopen does
//  (world_objects.inl), so only the two-fragment open is built here.
//
//  Everything here is a pure static builder, so the test can build the bits
//  with the captured GUIDs, channel and sequence and hold them against the
//  capture (test_emberspring_emitter).
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc { namespace net {

/// Everything that makes one Emberspring different from another.
struct EmberspringPlacement {
    /// Dynamic; its InteractableComponent is the GUID at ObjectId + 2, the
    /// way retail laid out 62/64 (capture 238) and 54312/54314 (capture 15).
    protocol::emit::FIntrepidNetworkGUID actor;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    /// `AttuneRecordId.Guid`: the CacheDB table-19 record the shrine attunes
    /// to (0x5429e86528060003 is NODE_ANV_Kal_Torhum).
    uint64_t attune_record = 0;
    /// `AAoCPlayerSpawner::SpawnerGuid`, A to D. Retail's is a random FGuid per
    /// spawner; `spawner_guid_for` derives a stable one from the record.
    std::array<uint32_t, 4> spawner_guid{};
};

class EmberspringEmitter {
public:
    // ── The class, as retail exports it (identical in captures 238 and 15,
    //    two sessions on two servers: these ids are content addressed) ──
    static constexpr const char* kClassPackage = "/Game/GameBlueprints/AttuneableCharacterRespawnBP";
    static constexpr uint64_t    kClassPackageId = 2697406190279125539ULL;
    static constexpr const char* kClassDefault = "Default__AttuneableCharacterRespawnBP_C";
    static constexpr uint64_t    kClassDefaultId = 11777231703737483085ULL;
    static constexpr uint32_t    kClassDefaultChecksum = 3375144724u;
    static constexpr uint32_t    kInteractableChecksum = 2170799233u;

    /// Bits of the component's stream, as captured.
    static constexpr size_t kInteractableBits = 442;

    /// A shrine's own `InteractionInputData` element -- there is one zone, not
    /// a mount's rider zone -- and so the fast maps' own key when a viewer is
    /// sent (`interact-panel.md`, "Recommended change", step 3; evidence:
    /// captures 238/15's home-shrine tail, "[0].PlayerInteractDefinition.Guid").
    static constexpr int64_t kShrineZone = 0;

    /// The shrine's GUIDs out of a NetGuidAllocator block: the actor at the
    /// block's base with the session's ServerId and randomizer, exactly as
    /// NpcEmitter mints a creature's.
    static protocol::emit::FIntrepidNetworkGUID mint(const protocol::PlayerNetGuidBlock& block);

    /// The shrine's InteractableComponent: the actor's GUID two object ids on
    /// (docs/embersprings.md, "the InteractableComponent is the actor + 2").
    /// Defined here so emberspring_attunement.cpp, a member of aoc_embersprings,
    /// does not need this class's .cpp -- and with it the NPC emitter -- on the
    /// link line of whatever pulls that member.
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor) {
        return {actor.ObjectId + 2, actor.ServerId, actor.Randomizer};
    }

    /// A SpawnerGuid for a shrine retail never showed us: stable per record,
    /// never zero. What the client does with it is not known; see
    /// docs/embersprings.md.
    static std::array<uint32_t, 4> spawner_guid_for(uint64_t attune_record);

    /// The actor's own rep-layout stream, 419 bits for both captured shrines.
    static protocol::emit::BunchWriter actor_state(const EmberspringPlacement& shrine);

    /// The InteractableComponent's stream: the 442-bit non-home variant,
    /// verbatim from capture 244 f149, plus -- with a viewer -- the two fast
    /// maps retail's home-shrine opens append, `{kShrineZone: {viewer: true}}`
    /// (GuidBoolMapCodec, protocol/emit/guid_bool_map_codec.h). Unset: the
    /// unchanged 442 bits, retail's own non-home shape (captures 244/283/316).
    static protocol::emit::BunchWriter interactable_state(
        const std::optional<std::array<uint32_t, 4>>& viewer_guid = std::nullopt);

    /// The two fragments of the open, headers included, ready to send: the
    /// export section in the first, SerializeNewActor, the actor block and
    /// the component block in the second. `ch_sequence` is the first
    /// fragment's and has to continue the connection's count on this channel
    /// (see NpcEmitter::build_monster_open). `viewer_guid` is the connection's
    /// own CharacterGuid: unset at startup, when every placement's open is
    /// built once just to check it does not throw and no connection exists
    /// yet; set on every per-connection open the world-object tick builds
    /// (net/game_server/world_objects.inl), so the open is built once per
    /// connection, as it already was.
    static std::vector<protocol::emit::BunchWriter> build_open(
        const EmberspringPlacement& shrine, uint32_t channel, uint32_t ch_sequence,
        const std::optional<std::array<uint32_t, 4>>& viewer_guid = std::nullopt);
};

}} // namespace aoc::net
