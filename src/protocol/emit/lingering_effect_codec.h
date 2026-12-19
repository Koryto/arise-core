#pragma once
// The pool of lava itself: `AAoCAbilityLingeringEffect` (docs/abilities.md).
//
// A lingering zone is two separate things. The damage is the server's -- a
// lifetime, a tick rate, a radius and the hits each tick applies, all read
// out of the design database (abilities/lingering_zone_catalog.h). What the
// player *sees* is an actor the client spawns and drives itself: the record
// names `LingeringEffectClass AoCAbilityLingeringEffect`, and the string pool
// spells that out as `/Script/GameSystemsPlugin.AoCAbilityLingeringEffect`.
//
// So the server opens a channel for one and tells it which field it is. The
// class replicates eight properties of its own, read statically out of the
// shipping client's class registration (`design generator`,
// which walks the generated `FClassParams` records rather than a running
// process):
//
//     LingeringEffectGuid    handles 19-22  FGuid, four leaves
//     bFadingOut             handle 23
//     LingeringEffectId      handle 24      the design record: which field this is
//     SourceRecordGuid       handle 25      what spawned it
//     SourceRecordType       handle 26      and of what kind
//     bPvPForceFlag          handle 27
//     LingeringZoneInstGuid  handles 28-31  FGuid, four leaves
//     ActivationFxCount      handle 32
//
// (Those numbers were wrong here for as long as this file has existed -- the
// static walk's 22/26/27/28/29/30/31/35 -- while the code below used the
// corrected ones from the table further down. The captures settle it: the
// table is right.)
//
// with `Instigator`, handle 18, coming down from `AActor` -- the client's own
// `AAoCAbilityLingeringEffect::BeginPlay()` logs `Instigator=`,
// `LingeringEffectId=` and `LingeringEffect=` together, which is the actor
// resolving the second into the third.
//
// The numbers come from the client naming them, after three attempts that
// guessed and a fourth that asked.
//
// The asking was one bool and nothing else: `bFadingOut` where the counting
// put it, handle 25, one bit, terminator. A wrong handle then has nowhere to
// hide, because the client reports the property it resolved:
//
//     ReceiveProperties_r: Failed to receive property, BunchIsError -
//         Property=SourceRecordGuid, Parent=16, Cmd=24, ReadHandle=25
//
// Handle 25 is `SourceRecordGuid`, two lower than the counting said, and
// three other things in that one line agree. `Cmd=24` against `ReadHandle=25`
// says a handle is a one-based command index. `Parent=16` is the property
// index -- `AActor` declares thirteen replicated properties, 0 to 12, and
// then `LingeringEffectGuid` 13, `bFadingOut` 14, `LingeringEffectId` 15,
// `SourceRecordGuid` 16. And the whole layout so numbered explains all three
// earlier refusals: handle 11 is `RelativeScale3D`, which is why the client
// said `AttachmentReplication`; handles 27 and 26 land on `bPvPForceFlag`,
// which is a bool, so a stream that wrote sixty-four bits there desynced on
// the spot and stopped early, exactly as both of those did.
//
// So `AActor` is eighteen commands, not twenty, and `FRepAttachment` is six:
// `FRotator` is one command. That is worth saying plainly, because the
// registration record says the opposite -- `FRotator` carries no native
// struct ops, the same as `FGuid`, which expands into four. The layout
// special-cases rotators and vectors whatever their struct ops say, and no
// static reading of the records was going to produce that.
//
//     1  AuthServerIDReplicated      10  LocationOffset       19  LingeringEffectGuid.A
//     2  bReplicateMovement          11  RelativeScale3D      20  .B
//     3  bHidden                     12  RotationOffset       21  .C
//     4  bTearOff                    13  AttachSocket         22  .D
//     5  bCanBeDamaged               14  AttachComponent      23  bFadingOut
//     6  bReplicates                 15  Owner                24  LingeringEffectId
//     7  ReplicatedMovement          16  Role                 25  SourceRecordGuid
//     8  RemoteRole                  17  NetDormancy          26  SourceRecordType
//     9  AttachParent                18  Instigator           27  bPvPForceFlag
//
// `RemoteRole` at 8 is the mount emitter's, written correctly since it was
// built, and it falls out of the same count.
//
// Initial state includes the record/source pair, roles, two stable FGuids
// and the actual viewer's Instigator reference when available. Static
// Absorption FX can run with null Instigator: its FX Source is the field
// actor. Attached fields can also supply their actual component and offset;
// Aegis uses CharacterMesh0 rather than the actor-root fallback.
// ActivationFxCount is an authoritative count of separate secondary FX
// activations, not a request to initialize the main persistent bubble.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"   // the shared FRepAttachment encoders

#include <array>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// What a standing field is, as the client's actor holds it.
struct LingeringEffectState {
    uint64_t record = 0;         // LingeringEffectId: the lingering design record
    uint64_t source_record = 0;  // SourceRecordGuid: what actually spawned it
    uint64_t source_type = 0;    // SourceRecordType: and that record's type
    // The actor-level state retail puts in every zone open, and this server
    // sent none of. Decoded from three Tank opens in the captures -- t03
    // Tank_AbsorptionField pkt 199 ch 9, t13 Tank_IntimidatingAura_Linger
    // pkt 130 ch 11, t14 Tank_IronAura pkt 111 ch 9 -- each walked
    // handle-by-handle and each closing exactly on its block length.
    // handle 18: the casting pawn. Optional, as develop's 2b3f0f47 has it
    // (a dance's field names its Bard so the client can play its particle
    // effect, Bard round 11); written only when set and valid.
    std::optional<FIntrepidNetworkGUID> instigator;
    std::array<uint32_t, 4> effect_guid{};    // handles 19-22
    std::array<uint32_t, 4> zone_inst_guid{}; // handles 28-31
    // Whoever the field hangs on, for a record whose `attach` names a
    // person -- Tank_Aegis, Tank_IronAura, Tank_IntimidatingAura. Retail's
    // own opens for the last two carry the whole FRepAttachment set, and
    // this is the half that decides whether the thing is VISIBLE: an
    // unwritten `RelativeScale3D` reads as (0,0,0), which is a dome at zero
    // size. The mount codec learnt the same lesson the same way, from a
    // rider who vanished when their seat block stopped writing it.
    FIntrepidNetworkGUID attached_to{};       // handle 9: AttachParent
    FIntrepidNetworkGUID attached_component{}; // handle 14, when actually known
    std::array<double, 3> attachment_offset{}; // handle 10, authored relative location
    // Explicit native initial dump value, independent of NetGUID.ServerId.
    std::optional<uint32_t> auth_server_id;
};

class LingeringEffectCodec {
public:
    // The class the client spawns, verbatim from the design string pool.
    static constexpr const char* kClassPath = "/Script/GameSystemsPlugin.AoCAbilityLingeringEffect";
    static constexpr uint32_t kAuthServerId = 1;

    // `bFadingOut`, the one property in this class whose width cannot be in
    // doubt: a bool is one bit whatever else is true.
    static constexpr uint32_t kRemoteRole = 8;
    static constexpr uint32_t kAttachParent = 9;
    static constexpr uint32_t kLocationOffset = 10;
    static constexpr uint32_t kRelativeScale = 11;
    static constexpr uint32_t kRotationOffset = 12;
    static constexpr uint32_t kAttachComponent = 14;
    static constexpr uint32_t kRole = 16;
    static constexpr uint32_t kInstigator = 18;
    static constexpr uint32_t kLingeringEffectGuid = 19;    // .A; .B/.C/.D follow
    static constexpr uint32_t kFadingOut = 23;
    static constexpr uint32_t kLingeringEffectId = 24;
    static constexpr uint32_t kSourceRecordGuid = 25;
    static constexpr uint32_t kSourceRecordType = 26;
    static constexpr uint32_t kLingeringZoneInstGuid = 28;  // .A; .B/.C/.D follow
    static constexpr uint32_t kActivationFxCount = 32;

    /// The property stream an actor-open carries, ready to be spliced into
    /// the bunch: no checksum, then handle-and-value pairs in handle order,
    /// closed by a handle of zero. Empty when there is nothing to say, so a
    /// caller can hand the result straight through without testing it.
    static BunchWriter initial_state(const LingeringEffectState& state) {
        BunchWriter out;
        if (!state.record) return out;
        out.write_bit(0);                          // no checksum
        if (state.auth_server_id) {
            out.write_sip(kAuthServerId);
            out.write_uint32(*state.auth_server_id);
        }
        // Handles ascend. Retail's open is a full initial-state dump and not
        // a delta: three Tank opens decoded out of the captures carry 1, 7
        // (or 9-14 where the field is attached), 8, 16, 18, 19-22, 24, 25,
        // 26 and 28-31 -- sixteen handles where this wrote four, which is
        // why no field this server stood up has ever drawn anything.
        //
        // The role first, for the reason npc_emitter.cpp already gives about
        // mounts: the client decides at creation whether an actor is its own
        // to drive, and RepLayout swaps these two on receive. With neither
        // sent the zone keeps its class defaults and reads as the authority
        // on the client, which skips every not-authority cosmetic branch.
        out.write_sip(kRemoteRole);
        out.write_bits(1u, 3);                     // ROLE_SimulatedProxy
        // A field that hangs on somebody, as retail's own opens for
        // Tank_IronAura and Tank_IntimidatingAura carry it. The scale is the
        // load-bearing member: unwritten it reads (0,0,0), and an attached
        // actor at zero size is a dome nobody can see.
        // The caller supplies the actual component and authored offset when
        // known. Aegis hangs on CharacterMesh0, not the capsule/root fallback.
        if (state.attached_to.is_valid()) {
            out.write_sip(kAttachParent);
            write_intrepid_guid(out, state.attached_to);
            out.write_sip(kLocationOffset);
            if (state.attached_component.is_valid())
                MountLinkCodec::write_packed_vector(out, state.attachment_offset[0],
                    state.attachment_offset[1], state.attachment_offset[2], 100.0, 1);
            else
                MountLinkCodec::write_packed_vector(out, state.attachment_offset[0],
                    state.attachment_offset[1], state.attachment_offset[2]);
            out.write_sip(kRelativeScale);
            if (state.attached_component.is_valid())
                MountLinkCodec::write_packed_vector(out, 1.0, 1.0, 1.0, 100.0, 1);
            else
                MountLinkCodec::write_packed_vector(out, 1.0, 1.0, 1.0);
            out.write_sip(kRotationOffset);
            MountLinkCodec::write_compressed_rotation(out, 0, 0, 0);
            if (state.attached_component.is_valid()) {
                out.write_sip(kAttachComponent);
                write_intrepid_guid(out, state.attached_component);
            }
        }
        out.write_sip(kRole);
        out.write_bits(4u, 3);                     // ROLE_Authority, before the swap
        // Who cast it. `PlayLingeringFX` takes an `FAbilityFXRecord` and the
        // class resolves it through `GetInstigatingAbilityComponent()`; the
        // client's own `BeginPlay` prints `Instigator=` beside
        // `LingeringEffect=`. Retail's value decodes as a plain 128-bit
        // `FIntrepidNetworkGUID`, the encoding npc_emitter.cpp already writes
        // on this very handle for a mount -- so the worry recorded above,
        // that an object reference here had an encoding this had never
        // written, turned out to be a reference it writes elsewhere.
        if (state.instigator && state.instigator->is_valid()) {
            out.write_sip(kInstigator);
            write_intrepid_guid(out, *state.instigator);
        }
        for (uint32_t leaf = 0; leaf < 4; ++leaf) {
            out.write_sip(kLingeringEffectGuid + leaf);
            out.write_uint32(state.effect_guid[leaf]);
        }
        out.write_sip(kLingeringEffectId);
        out.write_uint64(state.record);
        if (state.source_record) {
            out.write_sip(kSourceRecordGuid);
            out.write_uint64(state.source_record);
            out.write_sip(kSourceRecordType);
            out.write_uint64(state.source_type);
        }
        // An all-zero FGuid is `FGuid::IsValid() == false`, and
        // `UAoCAbilityComponent::AddLingeringZoneInst` keys on this one. A
        // zone that never registers there never fires the BlueprintAssignable
        // `OnLingeringZoneSpawned`, which is how a Blueprint like
        // `BP_Tank_Wall_C` drives its own Niagara components.
        for (uint32_t leaf = 0; leaf < 4; ++leaf) {
            out.write_sip(kLingeringZoneInstGuid + leaf);
            out.write_uint32(state.zone_inst_guid[leaf]);
        }
        // No fabricated initial activation count. Main persistent FX plays
        // from BeginPlay; native Tick increments this separate count only
        // after a valid secondary tracking FX activation. Its OnRep plays
        // that secondary FX and appends the result to its transient array;
        // the array need not contain a previous result. Aegis and Absorption
        // have no secondary record and no handle32 in their captured opens.
        out.write_sip(0);                          // end of the stream
        return out;
    }

    /// One bool and nothing else, to separate two questions that have so far
    /// only ever been asked together.
    ///
    /// Everything about the numbering says `LingeringEffectId` is 26: the
    /// registration walk with RepSkip counted, and `FRepAttachment` at eight
    /// commands because `FRotator` carries no native struct ops in the
    /// registration record -- the same test that says `FGuid` expands, which
    /// is live-verified at handles 3-6, and that `FRepMovement` does not,
    /// which is live-verified by `RemoteRole` at 8.
    ///
    /// Yet 26 with an int64 behind it stopped the reader early. Which leaves
    /// the value, not the handle: an `FInt64Property` has no command type of
    /// its own and falls to the generic one, and what that writes is the
    /// thing this has never read back.
    ///
    /// `bFadingOut` at 25 has no such doubt. A bool is one bit whatever else
    /// is true, so if the stream survives, the framing and the numbering are
    /// both right and the int64 is the whole problem. If it does not, the
    /// numbering is, and everything above it is wrong together.
    /// The eruption, as a DELTA rather than as initial state.
    ///
    /// `ActivationFxCount` is `Net` with a `RepNotify` -- the client's own
    /// handler is called `OnRepActivationFx` -- and a RepNotify fires on a
    /// CHANGE. Written into the actor's open it arrives as initial state, on
    /// an actor built that instant whose `LingeringActivationFXs` is still
    /// the empty Transient array it was constructed with, and nothing plays.
    /// Sent a tick later the count moves 0 -> 1 on a live actor, which is
    /// the only shape in which that notify has anywhere to put its result.
    ///
    /// Retail writes handle 32 in none of the twenty zone opens decoded from
    /// the captures, which is consistent with this: the open is not where it
    /// belongs.
    static BunchWriter activation_fx(int32_t count) {
        BunchWriter out;
        out.write_bit(0);                          // no checksum
        out.write_sip(kActivationFxCount);
        out.write_int32(count);
        out.write_sip(0);                          // end of the stream
        return out;
    }

    /// One actor's own properties, wrapped for a channel it is already open
    /// on: the same three-part shape an actor's open ends with
    /// (net/npc_emitter.cpp, `build_class_payload`) -- the rep-layout flag,
    /// the channel's-own-actor flag, the stream's length, the stream.
    static BunchWriter actor_block(const BunchWriter& properties) {
        BunchWriter out;
        if (!properties.bit_pos()) return out;
        out.write_bit(1);                          // bHasRepLayout
        out.write_bit(1);                          // the channel's own actor
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    static BunchWriter fading_out_probe() {
        BunchWriter out;
        out.write_bit(0);                          // no checksum
        out.write_sip(kFadingOut);
        out.write_bit(0);                          // not fading: one bit
        out.write_sip(0);
        return out;
    }
};
}
