#pragma once
// Where a cast montage holds, and where it has to be sent next.
//
// A cast montage does not run start to finish. It carries composite sections
// and the middle one loops until something moves the montage on:
//
//     ABLT_Mage_MagmaField_Montage
//         Default        0.0000
//         CastLoopStart  1.9338     -- AoCProgressEnd sits at 1.9324
//         CastComplete   2.9327     -- AoCAbilityHit sits at 2.9418
//
// Measured against a live client, this is the whole of the cast-animation
// bug: every montage the player played ended by itself -- Blink 2.37 s,
// Frostbolt 0.93, ArcaneVolley 1.49, three Fireball steps, Sprint -- and
// `ABLT_Mage_MagmaField_Montage` never once did. It ended a quarter second
// after whatever moment the server chose to end the ability, and thirty
// seconds when the server chose none. Blink is the control: one section,
// `Default`, and it runs to its end every time.
//
// Answering is not enough on its own, and the measurement that shows it is
// worth keeping: `Mage_Frostbolt` and `Mage_ArcaneVolley` carry the very same
// three sections and their clients *do* ask -- field 27,
// `ServerRequestBranchVerification`, arriving with "finished casting 2.153s
// after its trigger" against a montage that fills at 1.334 -- and their
// montages run to the end. `Mage_MagmaField`'s client never asks at all, in
// any session logged. Nor does it send `ServerNotifyLocationTargeted` (25) or
// `ServerNotifyLocationUpdated` (26), the two calls that exist for exactly
// the kind of ability it is. What separates it from the two that work is that
// it is aimed at the ground, and that is where the next reading starts.
//
// Three states have been measured, and none of them is right yet:
//
//     bBranchPredictedOnAutonomous set, unanswered -> the montage holds
//     cleared                                      -> no cast at all, the
//                                                     field lands instantly
//     set and answered on a timer                  -> the montage still holds
//
// That reading was drawn from a capture of `Mage_ArcaneCircle` and it was the
// wrong witness: `bIsAOEClickedAbility` is 0 for Arcane Circle, so it says
// nothing about a ground-clicked ability. The right one is
// `pcaps/mage_combat_ability_rotation.zip`, which carries a capture of Magma
// Field itself, and it decodes to something this server was not sending:
//
//     Mage_MagmaField   Targets 0   TargetTransforms 1  (-1021841.8,
//                                                         490610.6, 13126.5)
//     Mage_Frostbolt    Targets 1   TargetTransforms 0
//     General_Sprint    Targets 0   TargetTransforms 0
//
// So the aim point does belong in the confirmation, for exactly the abilities
// whose record sets `bIsAOEClickedAbility` -- 55 of the game's 2128, all of
// them ground-placed. The two earlier attempts earned "NetDeltaSerialize -
// Mismatch read" because they wrote an FQuat: an FTransform on this wire is
// nine doubles, not ten (protocol/emit/active_ability_codec.h).
//
// Retail does send the montage on: its Magma Field item goes out four times
// -- MontagePosition 0.0 twice, then 2.932727 with bMayJumpToPosition set,
// which is `CastComplete` in the asset to four decimals -- and its Frostbolt
// item carries 2.3333981, which is Frostbolt's. `AnimationCounter` runs up
// one per update (438, 439, 440), which this server sent as a constant zero.
//
// It reaches the caster's own client too, but only once `AnimationCounter`
// changes: `OnPostReplicatedAbilityChange` compares it against the one the
// ability instance last handled and skips the whole montage block when they
// match (protocol analysis in `release_cast`, net/game_server.h). A constant zero
// is why these updates looked inert for so long.
//
// They are not inert. Sending the jump to an ability that already branched
// throws its `CastComplete` back to the start, which cost `Mage_Frostbolt`
// its projectile until the release learned to yield to the client's own
// `ServerRequestBranchVerification`.
//
// What the client does on its own is reach the branch: `Mage_Frostbolt` and
// `Mage_ArcaneVolley` send `ServerRequestBranchVerification` (field 27) at
// exactly `AoCProgressEnd / PlayRate` after the trigger -- 1.3251 / 0.6128 =
// 2.163 s against 2.153 measured, 0.998 / 0.5632 = 1.772 against 1.772 --
// which is also the proof that the client honours the replicated play rate.
// `Mage_MagmaField` sends neither that nor `ServerNotifyLocationTargeted`
// (25) or `ServerNotifyLocationUpdated` (26), and its montage holds at full
// weight -- `Montage_Play` reaches Weight 1.00 in four frames and stays -- so
// it is not an animation blend.
//
// So the animation holds at its cast pose and the cast bar stands still,
// because the bar is an `AoCProgress` notify inside a montage that is not
// advancing. 349 abilities carry such a montage; `design generator`
// reads them out of the game's own assets.
//
// The names differ and the shape does not: section 1 is the entry, section 2
// is where it loops, section 3 is where it goes when the cast is done --
// `CastLoopStart -> CastComplete`, `Loop -> Release`, `LoopStart -> LoopEnd`.
// So the jump target is the third section, by position, not by name.
#include "abilities/anim_branch_catalog.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

class CastSectionCatalog {
public:
    /// One step's montage: the asset's name and the package it lives in.
    struct Montage {
        std::string name;   // ABLT_Mage_MagmaField_Montage
        std::string path;   // /Game/Characters/Animations/00_ABLT/Mage/ABLT_...
        bool exportable() const { return !name.empty() && !path.empty(); }
    };

    static CastSectionCatalog load(const std::filesystem::path& path);

    /// Timeout waited past `fills_at` before `GameServer::release_cast` jumps a
    /// looping cast montage itself when the client never sends
    /// `ServerRequestBranchVerification`.
    static constexpr std::chrono::milliseconds kBranchGrace{500};

    /// How long `GameServer::release_cast` waits past `fills_at` for the
    /// client's `ServerRequestBranchVerification` before sending its own jump.
    ///
    /// Targeted casts wait `kBranchGrace` (500 ms) so the safety net does not
    /// fire into a live client's own branch (observed 15-21 ms late). Capped
    /// holds (e.g. `Fighter_Whirlwind`) and ground-clicked AoE casts (e.g.
    /// `Mage_MagmaField`, `Cleric_ChainsOfRestraint`, `Summoner_Void`,
    /// `Summoner_MassAffliction`) never send `ServerRequestBranchVerification`;
    /// waiting 500 ms pushes `release_cast` past `animation_free_at`, allowing
    /// a parked auto-attack to unpark and cancel the cast before release
    /// (#2037). Returns 0 ms for capped holds and ground/location casts, and
    /// `kBranchGrace` otherwise.
    static std::chrono::milliseconds branch_verification_grace(
        bool capped_hold, bool has_target_location, bool is_ground_aoe);

    /// Where this ability's montage must be sent when its cast is done, in
    /// montage seconds. Zero when it has no loop to leave.
    float resume_at(std::string_view ability, int step) const;

    /// Where this ability's montage jumps to on exit / cancellation (e.g. Exit section
    /// for channels whose target died, or CastComplete / resume_at fallback).
    float exit_at(std::string_view ability, int step) const;

    /// Whether this step's montage enters a loop section strictly before
    /// `notify_at` (in montage seconds). Used when a branchless cast enters a
    /// loop ahead of its spawn notify without a resume section to leave to, so
    /// the cast-end stand can jump past the loop to the notify.
    bool has_loop_section_before(std::string_view ability, int step, float notify_at) const;

    /// The montage asset that step plays: its name and its package path.
    ///
    /// The path is what a NetGUID export has to carry, because
    /// `FReplicatedAbilityInfo::Montage` is an object reference and a jump
    /// sent with a null one is a jump the client cannot place. Retail fills
    /// it on every update that carries `bMayJumpToPosition`, and leaves it
    /// null only on the update that ends the use
    /// (protocol/emit/active_ability_codec.h).
    /// A montage for an ability the sections do not cover.
    ///
    /// The sections file holds 349 abilities and the build holds 2171 montage
    /// assets; joining the client's own montage names against them resolves
    /// 531, of which 409 are not in the sections. Those 409 were confirmed
    /// with a null montage, and a null montage stops the client at the first
    /// gate of `ApplyReplicatedAbilityAnimationState` -- no animation, and
    /// with it no aim point and no cast length. `Tank_Wall` was one of them
    /// and `Mage_MagmaField` was not, which is what made the pair look like a
    /// targeting problem for two days.
    ///
    /// Only the montage and its path: this file knows nothing about sections
    /// or resume points, so a step other than the first still falls back to
    /// the one montage it has.
    void add_montage_paths(const std::filesystem::path& file);

    /// How many abilities got their montage from the fallback rather than
    /// from a cast section.
    size_t fallback_montages() const { return fallbacks_; }

    /// Whether this ability is one the sections never saw.
    ///
    /// The sections come from a running client, so an ability missing from
    /// them is one the client's own cast path never ran -- which is also why
    /// it predicts no montage for it, and why the server's has to be applied
    /// rather than deferred to a prediction that never happens.
    bool only_fallback(std::string_view ability) const {
        return fallback_only_.count(std::string(ability)) != 0;
    }

    /// Whether this ability's montage is played once, leaving by an exit,
    /// rather than looping for as long as a key is held: no section named
    /// for a loop, and at least one named `Exit...`. `General_Guard`
    /// (`Loop`, `EndLoop`) holds for as long as the key does. A held ability
    /// of the first kind is not held past its animation
    /// (`ClientState::hold_cap`), and the server says when it is over: the
    /// names do not show it, but `ABLT_Whirlwind_Notify_Montage` links
    /// `Exit8` to itself (its CompositeSections, read from the client's
    /// containers), so `Fighter_Whirlwind` spins there until it is moved on
    /// to `Exit10` or ended -- the client sends nothing to do it
    /// (net/connection/predicted_use_end.h).
    bool plays_once(std::string_view ability) const {
        return plays_once_.count(std::string(ability)) != 0;
    }

    Montage montage(std::string_view ability, int step) const;

    /// Every variant of the abilities' anim branches, and their conditional
    /// branches (design/ability-branches.json, abilities/anim_branch_catalog.h).
    /// `resume_at` is the first variant's section, which is all this catalog
    /// knew; a branch the server picks itself may play another montage
    /// instead -- `Fighter_Whirlwind_End`'s final swing -- and `release_cast`
    /// asks this which.
    void add_branches(const std::filesystem::path& file) { branches_ = AnimBranchCatalog::load(file); }
    const AnimBranchCatalog& branches() const { return branches_; }

    size_t size() const { return resume_.size(); }

private:
    AnimBranchCatalog branches_;
    std::map<std::string, std::vector<float>> resume_;
    std::map<std::string, std::vector<float>> exit_;
    std::map<std::string, std::vector<float>> loop_start_;
    std::map<std::string, std::vector<Montage>> montages_;
    size_t fallbacks_ = 0;
    std::set<std::string> fallback_only_;
    std::set<std::string> plays_once_;
};
}
