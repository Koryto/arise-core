#pragma once
// What a creature's crowd control looks like to the client: the stats
// component's `CrowdControlState` (docs/abilities.md, "What makes a tripped
// creature fall").
//
// `UAoCStatsComponent::CrowdControlState` is an `FCrowdControlState`, a
// plain replicated struct with a RepNotify (client type layout
// 45789, structs.hpp 35739-35763). The rep layout flattens it one handle per
// member, an FGuid as four, from 21:
//
//   21 StatusFlags            u8, ECrowdControlStatus flags
//   22 rooted; 23 override; 24 previous override (23 observed below)
//   25 CurrentAnimationRequest u8, ECrowdControlAnimationRequest
//   26 CrowdControlRecordToAnimate  int64, a crowd-control record
//   27 custom animation; 28 displacement record; 29-36 push CharacterGuids
//   37 SnareValue             f32, the share of its speed a snare takes away
//                             (protocol notes)
//   38 SyncStartAnimTime      f64, the shared clock
//   39 Duration               f32
//   40 EndAnimTime            f64
//   42 SyncStartPushTime      f64
//   43-44 InitialOriginTransform rotation XYZ / translation, f64 triples
//
// `displacement_properties` is the independently observed 898-bit group
// from wire fixture's Mage Tempestuous push, frames 162/192 (docs/abilities.md,
// "Displacement crowd-control state"). It does not infer a changed scale or
// moving base, and sending it alone does not implement authoritative motion.
//
// NOT ONE SHAPE -- THE HANDLES THAT CHANGED
// ------------------------------------------
// A protocol observations never sends all seven handles together, and it does not
// send a fixed pair for a snare either: it sends whichever handles actually
// moved. 21+25+26+38-40 travel as one group whenever the *animating* lock
// changes -- a stun or a trip lands, is replaced by a higher-priority one,
// or the last one comes off (`properties`, 297 bits, every trip/stun/snare
// capture below). 21+37 travel together, on their own (`snare_properties`,
// 65 bits, frame 615), only when a snare's own landing or leaving also
// changes StatusFlags -- gaining or losing bit 16. When a *different*
// snare of the same StatusFlags replaces one already standing -- a
// Tank_Grapple_Snare tier upgrading without any other lock around --
// StatusFlags does not move and only 37 travels, alone (`snare_value_properties`,
// 49 bits, frames 471/547 below). `combined` decides every group's values
// from everything standing on the creature; which of the three shapes to
// send is `GameServer::send_crowd_control_state`'s choice, not this codec's.
//
// THE CAPTURES
// ------------
// All from the tank capture (captures.zip, combat_ability_rotation/
// aoc_tank_ability_rotation_20260203_165606.pcap) unless noted, and all
// unreliable bunches on the creature's stats component. `test_crowd_control_state_codec`
// rebuilds every one of them bit for bit.
//
//   471/547  Tank_Grapple_Snare_2 then _3 replaces the grapple snare already
//        standing: 49 bits, h37 SnareValue 0.5 then 0.25 alone -- no h21,
//        because StatusFlags stays 16 throughout.
//   610  Status_Stunned lands over a standing Tank_Grapple_Snare_3: flags
//        23 (7 stun | 16 snare), request 0 Stunned, record General_Stun.
//   615  the snare alone comes off: flags 7, h37 SnareValue 0.0 -- the
//        21+37 shape, not 21+25+26+38-40, because StatusFlags loses bit 16.
//   394/4750  a snare lands where none stood: flags 0 -> 16, the 21+37 shape.
//   710  a snare lands over a standing stun: flags 7 -> 23, the same shape.
//   806  the stun comes off with Status_Snared still standing: flags 16,
//        request 255 None, record 0 -- the OR of what is left, not zero.
//   4512 Status_Tripped lands: flags 7, request 1 Tripped, record General_Trip.
//   4717 the trip comes off with nothing else standing: every field zero.
//   4867 Status_Tripped lands over a standing Status_Snared: flags 23, the
//        297-bit animating shape -- no SnareValue travels here at all,
//        because nothing about the snare itself changed.
//   5064 the trip comes off with the snare still standing: flags 16.
//   243/839 (aoc_mage_ability_rotation_slumber.pcap) Status_Incapacitated
//        lands and leaves exactly as a Status_Stunned does -- same record
//        (General_Stun), same request (0, Stunned, not 2 Sleep): the
//        animation is the crowd-control record's, not the effect's.
//
// what makes a tripped creature fall (docs/abilities.md) is `AnimationRequest`
// alone: the client resolves `CrowdControlMontages[request]` on the
// creature's own animation Blueprint (`ABaseCharacter::RequestPlayAnimation`,
// protocol-ref) and recomputes `EndAnimTime` itself when it plays it
// (protocol-ref: `movsd [rdi+0x1428],xmm1` right after computing
// SyncStartAnimTime + Duration - max(sectionLen, 0); docs/abilities.md, "What
// makes a tripped creature fall", has the objdump range that shows it).
// `end_anim_time` here is this server's own placement of that field before
// the client overwrites it, not a claim about what the client will show
// once it does.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_info_codec.h"
#include "protocol/emit/crowd_control_animation_request.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

struct CrowdControlState {
    uint8_t status_flags = 0;
    uint8_t animation_request = 255;   // None
    int64_t record_to_animate = 0;
    double sync_start = 0;
    float duration = 0;
    double end_anim_time = -1.0;
    // SnareValue: never written by `properties` -- it travels alone, on
    // whatever a snare's own change sends (`snare_properties`). Kept here so
    // `combined` has one place to put it.
    float snare_value = 0;
};

// The displacement leaves observed in Mage push start/clear, separate from
// the existing animation/snare groups. These GUIDs are CharacterGuid FGuids,
// never FIntrepidNetworkGUID actor/component addresses. The caller resolves
// the native origin; the captured translation is 98 cm below capsule centre.
struct CrowdControlDisplacement {
    bool override_client_auth_movement = false;
    int64_t record_to_displace = 0;
    std::array<uint32_t, 4> instigator_guid{};
    std::array<uint32_t, 4> source_guid{};
    double sync_start = 0;
    // FQuat NetSerialize sends XYZ doubles with W implied. Preserve the
    // resolved quaternion's serialized XYZ; this is not an Euler rotation.
    std::array<double, 3> origin_rotation_xyz{};
    std::array<double, 3> origin_translation{};
};

class CrowdControlStateCodec {
public:
    static constexpr uint32_t kStatusFlags = 21;
    // wire fixture cb283618, Mage Tempestuous push frames162/192; SDK
    // client type layout (docs/abilities.md).
    static constexpr uint32_t kOverrideClientAuthMovement = 23;
    static constexpr uint32_t kRecordToDisplace = 28;
    static constexpr uint32_t kPushInstigatorGuid = 29;  // four consecutive words
    static constexpr uint32_t kPushSourceGuid = 33;      // four consecutive words
    static constexpr uint32_t kSyncStartPushTime = 42;
    static constexpr uint32_t kInitialOriginRotation = 43;
    static constexpr uint32_t kInitialOriginTranslation = 44;
    static constexpr uint32_t kAnimationRequest = 25;
    static constexpr uint32_t kRecordToAnimate = 26;
    static constexpr uint32_t kSyncStartAnimTime = 38;
    static constexpr uint32_t kDuration = 39;
    static constexpr uint32_t kEndAnimTime = 40;
    // SnareValue: sent beside StatusFlags when a snare's landing or leaving
    // also flips bit 16 (`snare_properties`, frames 394/615/710/4750), or
    // alone when it does not (`snare_value_properties`, frames 471/547) --
    // see the file comment. Never part of `properties`.
    static constexpr uint32_t kSnareValue = 37;

    // How long before a lock's animation is over its own EndAnimTime is
    // placed, so a montage that is still in its "End" section when the lock
    // comes off is not left hanging (docs/abilities.md, "What makes a
    // tripped creature fall"). Cited from the Minotaur's own montages, the
    // only creature a capture or a decoded animation Blueprint gives one
    // for: `NPC_Minotaur_Shaman_KnockDown_Montage`'s End section is
    // 2.0329523 s, matching both captured trips (frames 4512, 4867, 3.108 s
    // each) to within 4 microseconds; `Minotaur_Stun_Montage`'s is
    // 1.400593 s, matching both captured stuns (frames 610, duration 3.108 s;
    // 243, duration 10.161 s) exactly. A goblin's own montages give
    // different leads (`Goblin_Knockdown_Montage` 1.6666667 s,
    // `Goblin_Stun_Montage` 2.0 s) -- not used here, because nothing in this
    // repository names which creature is which without inventing a per-creature
    // table no capture backs. The client recomputes `EndAnimTime` itself the
    // moment it plays the montage (protocol-ref), so this is this server's own
    // placement of the field before that happens, not a claim the client
    // keeps it: right for a Minotaur, an approximation for anything else.
    static constexpr double kTripEndLead = 2.032948;
    static constexpr double kStunEndLead = 1.400593;

    /// The end-of-animation lead for a wire request code, or nothing for a
    /// request without a measured end lead (`Sleep`, `Custom`, and
    /// `None`, which does not animate at all). Cited, not invented: see
    /// `kTripEndLead` / `kStunEndLead` above.
    static std::optional<double> end_lead(uint8_t request);

    /// A crowd-control record's own fields, as the caller resolved them out
    /// of `CrowdControlRecordCatalog` (src/abilities/crowd_control_record_catalog.h)
    /// -- this layer only combines what it is handed, the way every other
    /// codec here is told what to write rather than where from.
    struct StandingLock {
        uint64_t record_id = 0;
        uint8_t applied_status = 0;
        uint8_t animation_request = static_cast<uint8_t>(CrowdControlAnimationRequest::kNone);
        int32_t priority = 0;
        bool snares = false;
        // The record's SnareStrength times the effect's own stack count: what
        // retail weighs each standing snare by (protocol notes,
        // protocol-ref; `world::standing_crowd_control` fills it).
        float snare_value = 0;
        double start = 0;      // the effect's own StartTime
        float duration = 0;    // the effect's own Duration
    };

    /// Every crowd-control effect currently standing on a creature, OR'd
    /// into one state the way retail's own StatusFlags is (docs/abilities.md):
    /// flags are the union of every standing record's `AppliedStatus`
    /// (snare 16 over a stun or a trip's 7 gives 23, frames 610, 710, 4867);
    /// the animating fields come from the highest-`Priority` standing record
    /// whose request has a cited lead (`end_lead`) or uses its own Custom montage;
    /// `SnareValue` is the
    /// strongest standing snare's own value -- never the sum of them, never
    /// the first one standing, and never below zero -- because that is how
    /// retail's server-side rebuild of the state weighs them: from 0, each
    /// snare instance's SnareStrength times its EffectStacks replaces the
    /// value only where it is larger (protocol notes,
    /// protocol-ref). Frames 471/547 hold one Tank_Grapple_Snare
    /// tier at a time -- each tier replaces the one before it by a stacking
    /// override (design/effect-records.json, `STACK_OverrideAlways`), not by
    /// the record's own `end`, which is loaded (`EffectRecord::end`,
    /// effect_record_catalog.h:365) but fired nowhere (docs/open-defects.md,
    /// "A tripped creature does not fall down") -- so no capture shows two
    /// snares at once. A record `relevant_crowd_control`
    /// refuses (`Sleep` and the flags-15 records
    /// `General_BearRavageStun` / `General_BearRavageTripped` among them)
    /// never reaches `standing` at all, so it contributes nothing here, not
    /// even its flags (docs/abilities.md).
    ///
    /// Retail's server-side rebuild picks the highest `Priority` standing,
    /// strictly; a tie goes to whichever instance's own StartTime + Duration
    /// is later, also strictly -- never on an equal `Priority` alone, and
    /// never on an equal end time either (comisd xmm6,xmm7 / jbe,
    /// client_routine.txt, protocol-ref: the running winner is replaced only
    /// past it, so an exact tie of both leaves whichever was already
    /// animating in place). `standing`'s own order is `EffectHolder::hold`'s
    /// append order, oldest first, so an exact tie leaves the oldest of the
    /// two animating, not the newest.
    ///
    /// Two casters' Status_Tripped stand together at the same `Priority`
    /// (`compare_source`, both General_Trip at 300) with the same duration,
    /// so the later-landing trip is also the one with the later end and
    /// carries its own clock, not the first trip's repeated back at the
    /// caller -- what the removed `tripped()` used to send on its own. The
    /// two rules agree there, and wherever else two tied locks last equally
    /// long; a shorter lock landing on a longer one of the same `Priority`
    /// is where they part, and retail's own rule -- the longer one stays
    /// animated -- is the one this now runs.
    static CrowdControlState combined(const std::vector<StandingLock>& standing);

    /// The property stream: the six members a lock moves, in handle order
    /// (297 bits in every capture this is tested against). Never carries
    /// `SnareValue` -- that travels alone (`snare_properties`).
    static BunchWriter properties(const CrowdControlState& state);

    /// The observed displacement start/clear property group (898 bits),
    /// including the union of standing StatusFlags supplied by the caller.
    /// Other animation/snare leaves and unchanged scale/base are omitted.
    /// `GameServer::send_npc_displacement` sends it for a creature's push,
    /// built by `aoc::combat::push_displacement` (#438).
    static BunchWriter displacement_properties(uint8_t status_flags,
                                               const CrowdControlDisplacement& state);

    static BunchWriter component_at_displacement(uint64_t component_guid, uint32_t server_id,
                                                 uint32_t randomizer, uint8_t status_flags,
                                                 const CrowdControlDisplacement& state);

    /// The property stream a snare's own change sends beside StatusFlags
    /// (65 bits, frame 615: StatusFlags 7, SnareValue 0.0, the last snare
    /// leaving) -- only when the snare landing or leaving also flips bit 16.
    /// `status_flags` is the OR of everything still standing, the same as
    /// `properties` would carry if the animating group were sent too.
    static BunchWriter snare_properties(uint8_t status_flags, float snare_value);

    /// The shortest property stream, `SnareValue` on its own (49 bits,
    /// frames 471/547: 0.5 then 0.25, an override re-application replacing
    /// one Tank_Grapple_Snare tier with the next) -- what retail sends when
    /// a snare's own strength changes but StatusFlags does not (see the
    /// file comment). Choosing this over `snare_properties` is
    /// `GameServer::send_crowd_control_state`'s own call, made per
    /// connection against what it was last actually sent
    /// (net/connection/crowd_control_shadow.h, `decide_crowd_control_send`)
    /// -- not this codec's (see the file comment).
    static BunchWriter snare_value_properties(float snare_value);

    /// The block on a creature's stats component, a rep layout stream
    /// addressed by the owner triple, as the effect entries under its health
    /// bar are (protocol/emit/effect_instance_codec.h).
    static BunchWriter component_at(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                    const CrowdControlState& state) {
        if (!component_guid) throw std::invalid_argument("A crowd-control state needs its component");
        return CharacterInfoCodec::block({component_guid, server_id, randomizer}, properties(state));
    }

    /// The same block, carrying only the snare's own change (`snare_properties`)
    /// -- what a snare landing or leaving sends on its own when StatusFlags
    /// also moves (frames 394/615/710/4750).
    static BunchWriter component_at_snare(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                          uint8_t status_flags, float snare_value);

    /// The same block, carrying only `SnareValue` (`snare_value_properties`)
    /// -- what a snare replacing one of the same flags sends on its own
    /// (frames 471/547). See `snare_value_properties`'s own comment for who
    /// chooses this over `component_at_snare` and when.
    static BunchWriter component_at_snare_value(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                                float snare_value);
};
}
