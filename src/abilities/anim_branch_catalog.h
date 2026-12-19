#pragma once
// Which montage an ability's anim branch plays, when its record holds more than one
// (design/ability-branches.json, design generator).
//
// An anim branch record is not one montage and one section. `FAnimBranchRecordBase::AnimMontages`
// is a `TArray<FAbilityMontage>` (docs/client type layout, client type layout, 19917), and
// each entry carries an `AnimExpression`: the first that holds is the one played. Eight records of
// the game's 204 hold more than one, six of them named by an ability. `Fighter_Whirlwind_End`, the
// branch the Whirlwind's spin ends on, holds two:
//
//     !Climactic && (!Overdrive || Momentum <= 10.0)   Exit10 of ABLT_Whirlwind_Notify_Montage
//      Climactic && (!Overdrive || Momentum <= 10.0)   the start of ABLT_WhirlwindClimactic_Notify_Montage
//
// with `Climactic` = GetSkillPurchased(GetInstigator(), Fighter, Fighter_Passive_Whirlwind_Climactic).
// The second montage is the talent's whole effect -- the passive's granted effect has no stat mod
// and no reaction -- and it is the final swing: hit key 2 (`Fighter_Whirlwind_2`, 1.75 and
// Status_Staggered) in targeting key 2 (`Prototype_Fighter_Whirlwind_FinalTargeting`, a box ahead
// of the Fighter) at 0.4661, AoCAnimEnd at 1.0349. This server knew the first entry's section and
// nothing else, so it always sent `Exit10`, and "that final swing does not happen" (Discord,
// Mertzkuless, 2026-10-10).
//
// Who picks: Whirlwind's montage reaches the anim branch through its `ConditionalBranch` notify,
// whose record (`Fighter_Whirlwind`, trigger `true`, evaluated on tick) is not predicted on the
// owner's client (`bPredictedOnAutonomousClient` 0, CacheDB table 67). So the client does not
// branch by itself; the server evaluates the variant and replicates it, the way retail re-sends a
// use's item with the branch record's own montage (Tank_Charge, pcaps/captures.zip,
// aoc_tank_ability_rotation_20260203_165606 f3727: `CM_M_ABLT_Charge_Proxy_Montage` at its
// LoopEnd, jump 1, counter + 1; docs/re/client-end-ability/retail-ability-component-blocks-tank-165606.txt:213).
//
// `server_branch` is that rule and no more: a conditional branch the owner's client does not
// predict, whose anim branch offers a variant on another montage that the export could time.
// Among the players' abilities only `Fighter_Whirlwind` has one (test_whirlwind_climactic_branch);
// a variant on the step's own montage at its own resume point is the jump `release_cast` always
// sent, and is left to it.
#include "abilities/timing_catalog.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

struct AbilityDefinition;

/// Native capped hold: elapsed wall time must exceed MaximumHoldTime.
std::optional<int32_t> capped_hold_branch_key(const AbilityDefinition& ability, double held_seconds);

/// One entry of `FAnimBranchRecordBase::AnimMontages`.
struct BranchVariant {
    std::string expression;   // AnimExpression; an empty one always holds
    std::string section;      // StartSectionName; "None" is the montage's start
    std::string montage;      // the asset, ABLT_WhirlwindClimactic_Notify_Montage
    std::string path;         // its package, /Game/Characters/Animations/00_ABLT/Fighter/...
    /// Whether the export read this montage's own notifies (`timing` in the file, written for every
    /// variant of a record that has more than one).
    bool timed = false;
    /// Where `section` starts, montage seconds: what the jump's `MontagePosition` is.
    float start = 0;
    /// The montage's own notifies: point hits with their keys and `TargetingKey`s, AoCAnimEnd,
    /// AoCProgressEnd, lock windows, sections.
    AbilityTiming timing;
};

/// One anim branch an ability names in `AnimBranchesIds`, under its key.
struct AnimBranch {
    int key = 0;
    std::string record;
    uint64_t record_id = 0;
    std::vector<BranchVariant> variants;
};

/// One conditional branch an ability names in `ConditionalBranchesIds` (`FConditionalBranchRecord`).
struct ConditionalBranch {
    int key = 0;
    std::string record;
    uint64_t record_id = 0;
    std::string trigger;              // BranchTrigger
    bool evaluate_on_tick = false;    // bEvaluateOnTick
    bool predicted = true;            // bPredictedOnAutonomousClient
    bool only_with_valid_target = false;
    // EAbilitySystemHitEvent bitmask (client type layout).
    uint8_t hit_events = 0;
    std::string anim_branch;          // AnimBranchId, by name
    uint64_t anim_branch_id = 0;
};

struct AbilityBranches {
    std::vector<AnimBranch> anim;                 // by key, as the export lists them
    std::vector<ConditionalBranch> conditional;   // likewise

    const AnimBranch* anim_record(uint64_t record_id) const {
        for (const auto& branch : anim)
            if (branch.record_id == record_id) return &branch;
        return nullptr;
    }
};

/// What a variant on another montage asks of the server: the jump, the hits that montage lands
/// and when its use is over.
struct BranchPlan {
    float position = 0;       // MontagePosition: where the variant's section starts
    double rate = 1.0;        // the rate that montage plays at for the caster (`AbilityTiming::play_rate`)
    /// Its point hits at or after `position`: `at` in wall seconds after the jump, `montage` the
    /// notify's own time, `key` the HitKey, `targeting` the TargetingKey.
    std::vector<AbilityEvent> hits;
    /// Wall seconds from the jump to its AoCAnimEnd; zero when the montage has none.
    double ends_after = 0;
    // Whole montage cleanup, distinct from the recovery marker above.
    double cleanup_after = 0;
    // State-hit notifies already active at the branch's entry position.
    std::vector<AbilityEvent> window_entries;
};

/// The plan of `variant` for a caster whose speed stat reads `speed` -- the `PlayRate` the item
/// carries (`cast_speed_stat`), from which the client derives the montage's own rate, as it does
/// for every montage (docs/montage-play-rate-formula.md).
BranchPlan plan_branch(const BranchVariant& variant, double speed);

/// The first variant whose expression `holds`, in the record's own order; an empty expression
/// holds. Nothing when none does.
template <typename Holds>
const BranchVariant* choose_variant(const AnimBranch& branch, Holds&& holds) {
    for (const auto& variant : branch.variants)
        if (variant.expression.empty() || holds(variant)) return &variant;
    return nullptr;
}

/// Whether a variant is the jump `release_cast` sent before any of this: the step's own montage,
/// from its own resume point (`CastSectionCatalog::resume_at`). The export rounds a section's
/// start to four decimals; the sections file keeps the float.
inline bool is_own_resume(const BranchVariant& variant, std::string_view own_montage, float resume) {
    return variant.montage == own_montage && variant.timed && std::abs(variant.start - resume) < 1e-3f;
}

class AnimBranchCatalog {
public:
    /// Reads the export; a missing file leaves the catalog empty, and every release jumps the way
    /// it always did.
    static AnimBranchCatalog load(const std::filesystem::path& path);

    const AbilityBranches* find(std::string_view ability) const {
        const auto it = abilities_.find(ability);
        return it == abilities_.end() ? nullptr : &it->second;
    }

    /// The anim branch whose variant the server picks for this ability: the one a conditional
    /// branch the owner's client does not predict names, when it offers a timed variant on another
    /// montage than its first. Nothing for every other ability.
    const AnimBranch* server_branch(std::string_view ability) const;

    /// Event-driven branches the owner does not predict, in record order.
    /// The caller evaluates their triggers against the actual incoming hit.
    std::vector<const ConditionalBranch*> hit_branches(std::string_view ability, uint8_t event) const;

    /// The ability's other anim branches that choose between exactly the same montages and
    /// sections as `branch`, in key order. `Fighter_Whirlwind`'s key 2 is one: the same two
    /// montages, on Climactic alone.
    std::vector<const AnimBranch*> same_choice(std::string_view ability, const AnimBranch& branch) const;

    size_t size() const { return abilities_.size(); }
    /// How many abilities `server_branch` answers for.
    size_t server_chosen() const;

private:
    std::map<std::string, AbilityBranches, std::less<>> abilities_;
};

}  // namespace aoc::abilities
