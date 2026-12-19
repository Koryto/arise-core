#pragma once
// One use of an ability, and every hit it lands, as the server log writes
// them for a script to read: the `[Ability]` lines.
//
// A player presses a key and the server decides whether the use happens
// (cooldown, cost, lock, requirement) and then lands its hits over the
// montage's timeline. The log already says all of that, but in sentences
// written for a person, spread over `[Combat]`, `[Timing]` and `[Gain]`
// lines. A test run that casts a whole class kit on its own (`!cast`,
// docs/self-testing.md) needs the same facts in one fixed shape, keyed by the
// use, so a script can tell "refused on cooldown" from "landed 28 and put
// Shaken on" without a regex per sentence:
//
//     [Ability] Muffzz use=14 Bard_Dance_Maddening accepted cost=114 Mana cd=25.0s
//     [Ability] Muffzz use=15 Bard_Saga refused(cooldown) 71.2s, 0 of 1 charges
//     [Ability] use=14 key=2 t=1.40 hit=Bard_Dance_Maddening_LingerTick -> gm-2 dmg=28 effects+=Status_Shaken
//
// `use` is the instance the use was confirmed as -- the client's own
// `ClientInstanceId`, or the one `!cast` hands a server-made press -- and
// every hit of that use carries it (`PendingHit::instance`). A field says
// field=... and the zone's instance instead, because a zone's ticks outlive
// the use that stood it. Only the text is here, so a test can check it with
// no server; the server writes each line through spdlog where the fact
// happens.
#include "abilities/timing_log.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// The outcome of one press.
struct UseTrace {
    std::string who;                          // the character's name
    int64_t use = 0;                          // the confirmed instance
    std::string ability;                      // the record name
    std::optional<abilities::Refusal> refused;
    std::string detail;                       // a refusal's own words: "71.2s, 0 of 1 charges"
    std::string cost;                         // what was paid, "114 Mana"; empty when free
    std::optional<double> cooldown;           // seconds, when the record has one
};

/// One hit landed.
struct HitTrace {
    int64_t use = 0;
    int key = 0;                              // the notify's HitKey
    double t = 0;                             // its mark in the montage, seconds
    std::string hit;                          // the hit record
    std::string target;                       // "gm-2", or the character's name
    std::optional<int64_t> damage;
    std::optional<double> heal;
    std::vector<std::string> added, removed;  // effects that went on / came off the target
    int projectile = 0;                       // the projectile key that carried it; 0 for none
    std::string field;                        // the lingering zone, for a field's tick
};

/// The press being decided: its use number and what it has paid, for its
/// accepted line. Every use starts one (`begin`), whichever way it came --
/// the client's key press or `!cast` -- so a series of presses never carries
/// the last one's cost into the next ("cost=114 Mana+114 Mana+114 Mana" on
/// the third `!cast ... x3`, the local review of feature/bard-pass).
struct UseLedger {
    int64_t use = 0;
    /// The design record the press asked for (0 where it came by no trigger, or the trigger could not be read): what the telemetry books a refusal under.
    uint64_t ability = 0;
    std::string cost;
    // Whether this use's `[Ability]` line has been written. A refusal said
    // once per lock or per reason writes none for a repeat, and `!cast`'s
    // reply must not point at a line that is not there.
    bool traced = false;
    bool admitted = false;
    void begin(int64_t use_number, uint64_t ability_id = 0) {
        use = use_number;
        ability = ability_id;
        cost.clear();
        traced = false;
        admitted = false;
    }
    /// One stat paid: "114 Mana", joined with "+" to anything paid before in
    /// the same use.
    void paid(double amount, const std::string& stat);
};

std::string use_line(const UseTrace& trace);
std::string hit_line(const HitTrace& trace);

/// A use accepted but landing nothing on its selection, and why, with where
/// the selection stood from the caster: metres, and the bearing from where
/// the caster looked (0 ahead, + right; net/world_view.h):
///
///     [Ability] use=14 Mage_ConeOfCold missed -> gm-2 (out of reach) dist=12.3m bearing=-40.0
std::string miss_line(int64_t use, const std::string& ability, const std::string& target, const std::string& why,
                      double distance_m, double bearing);

/// A hit taken back out of the queue because its target was gone before it
/// came due (`GameServer::drain_pending_hits`, net/game_server/
/// game_server_combat.inl). The same shape `hit_line` writes, so a landing
/// that will not happen sits in the log where the ones that did, and with
/// `dropped` and the reason where the damage would have been:
///
///     [Ability] use=900001 key=2 t=0.35 dropped 1 of 6: WeaponCombo_Melee_1H_Sword_Pierace -> gm-2 (target gone before it landed)
///
/// Said at info rather than left out. The same lost landing used to be said
/// at `debug` and only as a count of hits, while a landing that came due
/// into nothing warned with the actor it wanted -- so one lost press read as
/// silent and another as noisy depending on a tenth of a second of timing,
/// and a reader could not tell "the target was gone" from "the hit was never
/// queued" (docs/bunny/combat-20261001-071614-analysis.md, F2).
struct DroppedTrace {
    int64_t use = 0;                          // the trigger instance (`PendingHit::instance`)
    int key = 0;                              // the notify's HitKey
    double t = 0;                             // its mark in the montage, seconds
    std::string ability;                      // the ability's own record name
    std::string target;                       // the NPC's id, or its actor in hex when it is gone
    int shot = 0;                             // which projectile of the volley this is
    int shots = 1;
};

std::string dropped_line(const DroppedTrace& trace);

/// Which effect names went on and which came off, between two readings of
/// what stands on a target: one name per standing entry, repeated for a
/// record with separate stacks. Each difference is reported once, sorted.
void effects_changed(const std::vector<std::string>& before, const std::vector<std::string>& after,
                     std::vector<std::string>& added, std::vector<std::string>& removed);

}  // namespace aoc::net
