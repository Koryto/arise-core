#pragma once
// The crowd-control records a lock or a snare animates by
// (design generator, design/crowd-control-records.json,
// docs/abilities.md "What makes a tripped creature fall").
//
// `FEffectRecordBase::CrowdControlId` (+0x5A8) names one of these
// (`EffectRecordCatalog::EffectRecord::crowd_control_id`,
// design generator) instead of the game telling the
// server in its tags what a lock does. `FCrowdControlRecordBase`
// (docs/client type layout client type layout) is what it names: the
// flags a lock or a snare puts on the creature (`AppliedStatus`), which
// montage slot it animates (`AnimationRequest`), how strong a snare is
// (`SnareStrength`) and, where more than one lock stands, which one wins
// the animation (`Priority`).
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "protocol/emit/crowd_control_animation_request.h"

namespace aoc::abilities {

using CrowdControlAnimationRequest = aoc::protocol::emit::CrowdControlAnimationRequest;

/// One row of `design/crowd-control-records.json`.
struct CrowdControlRecord {
    uint64_t id = 0;
    std::string name;
    // ECrowdControlStatus flags (design generator): 1
    // DisableMovement, 2 DisableRotation, 4 DisableAbilities, 8 Emplace, 16
    // Snare, 32 Displace, 64 Controlled, 128 System.
    uint8_t applied_status = 0;
    // The enum's own text, as the export spells it -- "Stunned", "Tripped",
    // "Sleep", "Custom" or "None" -- kept as a string because a record this
    // server has no wire code for (there are none among the 69 today) is
    // better refused by name than silently coerced to one that exists.
    std::string animation_request;
    // SnareStrength, an expression that is almost always a plain number
    // ("0.25"); empty where the record carries none.
    std::string snare_strength;
    int32_t priority = 0;
    // FCrowdControlRecordBase.AbilitiesToDisableId (+0x48) and the linked
    // FAbilityDisableRecordBase.Filter (+0x40), exported by member name.
    // Native IsAbilityDisabled1460E0C80 evaluates this for the actual
    // ability, even when AnimationRequest is None (docs/abilities.md).
    uint64_t ability_disable_id = 0;
    std::string ability_disable_filter;
    // Unknown in an older export; current rows carry the actual bool.
    // Native14611AF00 reads this after Boss/self/SuperArmour checks.
    std::optional<bool> ignore_noncombatant_immunity;
    // A displacing record's bOverrideClientAuthMovement (+0xD0) and its
    // OriginTransform's OriginLocation / OriginOrientation (+0xD8), as the
    // enum spells them ("Source", "Target", "TargetToOriginZ", ...); empty
    // for a record that does not displace (docs/abilities.md,
    // "Displacement crowd-control state").
    bool override_client_auth_movement = false;
    std::string origin_location;
    std::string origin_orientation;
    // The push itself, for a record that displaces: PushParameterization
    // as the enum spells it ("Force", "Acceleration", "Velocity", "Time"),
    // PushMagnitude's expression, PushDirection in the origin's frame,
    // PushArrivalDistance and bEndPushAtArrival. The client does not play
    // a push on a creature, so the server moves the creature by these
    // (`aoc::combat::push_path`; docs/abilities.md, "Who moves a pushed
    // creature").
    std::string push_parameterization;
    std::string push_magnitude;
    std::array<double, 3> push_direction{};
    double push_arrival_distance = 0;
    bool end_push_at_arrival = false;

    static constexpr uint8_t kDisableMovement = 1;
    static constexpr uint8_t kDisableRotation = 2;
    static constexpr uint8_t kDisableAbilities = 4;
    static constexpr uint8_t kSnareStatus = 16;
    static constexpr uint8_t kDisplaceStatus = 32;
    bool displaces() const { return (applied_status & kDisplaceStatus) != 0; }
    // A push from the caster's own location and facing, the one origin a
    // capture shows (Mage_ConeOfCold_Push, docs/abilities.md "Displacement
    // crowd-control state"): the only displacement this server sends, starts,
    // clears or counts in StatusFlags.
    bool displaces_from_source() const {
        return displaces() && origin_location == "Source" && origin_orientation == "Source";
    }
    bool snares() const { return (applied_status & kSnareStatus) != 0 && !snare_strength.empty(); }
    // What `world/crowd_control.h`'s swing gate and chase/walk hold ask of a
    // standing effect's own record, beside the tag test they already made:
    // `General_Stun`'s 7 sets both and is animated, so it locks both either
    // way. Beyond that the two ask differently -- `disables_abilities()`
    // through the filtered `resolved_crowd_control`, `disables_movement()`
    // through the unfiltered `own_crowd_control` -- because a movement lock
    // has no partial-filter record the way `DisableAbilities` has
    // `AbilitiesToDisableId`, so the bit alone decides for movement. Records
    // that carry only one bit exist today -- `General_Root`,
    // `Tank_Grapple_Root` (`DisableMovement` alone), `Status_Silence`,
    // `Status_Disarm`, `Status_Exhaust`, `Summoner_PhaseOut`
    // (`DisableAbilities` alone) -- and every one has `AnimationRequest`
    // `None`: the `DisableAbilities`-alone four still never reach
    // `disables_abilities()`, filtered out by `relevant_crowd_control`
    // (world/crowd_control.h) same as before, but the `DisableMovement`-alone
    // two -- and `Status_Frozen_Root`, `DisableMovement` with
    // `DisableRotation`/`Emplace` -- reach `disables_movement()` regardless
    // (fixed 2026-09-25, docs/open-defects.md).
    bool disables_abilities() const { return (applied_status & kDisableAbilities) != 0; }
    bool disables_movement() const { return (applied_status & kDisableMovement) != 0; }
    bool disables_rotation() const { return (applied_status & kDisableRotation) != 0; }

    /// The wire code for `animation_request`, or `kNone` for a spelling this
    /// table has never carried (docs/client type layout client type layout).
    CrowdControlAnimationRequest request() const;
};

class CrowdControlRecordCatalog {
public:
    /// Reads the export; a missing file leaves the catalog empty, which
    /// means every effect's `crowd_control_id` resolves to nothing and no
    /// lock's state is sent -- the same rule every other catalog here follows.
    static CrowdControlRecordCatalog load(const std::filesystem::path& path);

    const CrowdControlRecord* find(uint64_t id) const;

    size_t size() const { return records_.size(); }

private:
    std::map<uint64_t, CrowdControlRecord> records_;
};
}
