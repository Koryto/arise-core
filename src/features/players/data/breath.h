#pragma once
// Underwater breath, the rules (docs/breath.md): what `UPlayerInfo.bIsBreathing` (handle 60) and
// `UPlayerInfo.CurrentBreathingTime` (handle 61) carry, worked out the way retail's tick works them out.
// Pure rules, no I/O and no clock: a caller hands in the seconds that passed and what is true of the
// character, and gets back the two values to send and the edges to act on (the General_Drowning grant and
// revoke belong to the caller, through EffectEngine). BreathService (features/players/net/breath_service.h) runs it
// for every connected character.
//
// Protocol rules for underwater breathing and oxygen bar transitions:
//   * protocol-ref, the Authority breath tick, the only writer of bIsBreathing: asks protocol-ref, writes the
//     bool and reports it dirty when the answer changed; refills UPlayerInfo+0x57C at OxygenRecoveryRate,
//     drains it at OxygenConsumptionRate.
//   * protocol-ref, "can this character breathe": not swimming, or swimming on top (GetIsSwimmingOnTop), or on
//     a mount with bAllowsUnderwaterBreathing (+0x1118), or OxygenConsumptionRate ~ 0. The mount clause is NOT
//     carried: a rider is never observed and a mounting ends any bar (docs/breath.md, "Not answered"), so the
//     rule has nothing to be asked about.
//   * bIsBreathing = true means BREATHING AIR. The client's default is true (SDK: UPlayerInfo::bIsBreathing
//     0x0578, CurrentBreathingTime 0x057C, client type layout).
//   * protocol-ref, PopulateBar: hides the bar ONLY when |fraction - 1| <= 1e-8, so the bar closes at exactly a
//     full reserve and not on surfacing. A bool of false with no handle 61 behind it shows 0/30 forever.

namespace aoc::players {

struct BreathConstants {
    // FGameStatProfileRecordBase::MaxLungCapacity, profile +0x11AC, 30.0 in the record
    // (client type layout). The tick does not read EGameConstant
    // 109 (ASHES_DEFAULT_MAX_BREATHING_TIME); the max comes from the profile.
    static constexpr float kMaxSeconds = 30.0f;
    // FGameStatProfileRecordBase::OxygenRecoveryRate (profile +0x1200), 5.0 in the GameStatProfile record:
    // reserve seconds regained per second while the character can breathe. The value is the record's own (docs/breath.md).
    static constexpr float kRecoverySecondsPerSecond = 5.0f;
    // "OxygenConsumptionRate ~ 0" of protocol-ref counts as a rate at or below this. Retail's own bound is 1e-8 (the f64
    // at protocol-ref, which protocol-ref compares with); ours is 1e-4 and stays, since no rate between the two can arise: a
    // water-breathing potion's lowest is 0.1 (docs/breath.md, "The consumption rate"). The unit of the rate is read, not
    // inferred: reserve seconds lost per second (oxygen_consumption.h).
    static constexpr float kConsumptionEpsilon = 1e-4f;
};

/// What the client holds: PlayerInfo handles 60 (bIsBreathing) and 61 (CurrentBreathingTime). A snapshot is
/// sent whole -- 61 goes with 60, or the bar sticks at 0/30. The idle value is what a client that never
/// heard of breath holds: breathing air, the reserve full.
struct BreathSnapshot {
    bool is_breathing = true;
    float current_seconds = BreathConstants::kMaxSeconds;
    bool operator==(const BreathSnapshot&) const = default;
};

/// What is true of the character for one step.
struct BreathInput {
    /// Swimming and not on top of the water: retail's "not (not swimming or swimming on top)". Where the
    /// head is relative to the water is head_under_water.h's answer (docs/breath.md), not this file's.
    bool head_under_water = false;
    /// OxygenConsumptionRate (oxygen_consumption.h), reserve seconds lost per second under water; a potion lowers it,
    /// ~0 breathes.
    float consumption_rate = 1.0f;
};

/// What one step (or a clear) did, for the caller to send and to act on.
struct BreathStep {
    /// The snapshot differs from the one before: send both handles. While the reserve moves this is true
    /// on every step; how often to send is the caller's decision (the send rate is not known).
    bool dirty = false;
    /// The bool (60) flipped, retail's own "dirty" edge: 61 must go out in the same bunch.
    bool breathing_changed = false;
    /// The reserve reached empty with the head still under: grant General_Drowning, once.
    bool went_empty = false;
};

/// Retail's protocol-ref: whether the character gets air this step.
bool can_breathe(const BreathInput& input);

class BreathState {
public:
    const BreathSnapshot& snapshot() const { return snap_; }

    /// Advance `dt` seconds under `input`: refill at OxygenRecoveryRate while the character can breathe
    /// (clamped to EXACTLY kMaxSeconds, so the client's bar closes), drain at the consumption rate while it
    /// cannot (never below 0). A dead character is not stepped: BreathService clears it.
    BreathStep step(float dt, const BreathInput& input);

    /// Death, logout, teleport: the idle state (breathing, full reserve). Reports what really changed --
    /// nothing from the idle state -- so the caller can send; it never reports an edge that did not happen. The
    /// revoke of General_Drowning follows the snapshot, not the step: BreathService owes it from the grant until
    /// the reserve is not empty (`is_empty`) and the character is alive.
    BreathStep clear();

    /// Under water with nothing left: the state General_Drowning runs in.
    static bool is_empty(const BreathSnapshot& snapshot);

private:
    BreathStep report(const BreathSnapshot& before) const;

    BreathSnapshot snap_;
};

}  // namespace aoc::players
