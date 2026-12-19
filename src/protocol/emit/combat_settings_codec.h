#pragma once
// The player's account combat settings (Options > Combat: auto-attack, tab
// target, soft lock, held abilities, floating text, VFX, PvP), in both
// directions (docs/abilities.md "Account combat settings live on the
// controller").
//
// The client reads them from its own controller,
// AAoCPlayerController::CharacterInGameSettings.CombatSettings
// (FInGameSettings at PC+0x33E8, Net + RepNotify, SDK
// client type layout; FAccountCombatSettings at +0x20,
// _structs.hpp:17966). The getter (exe protocol-ref) returns
// &PC->CharacterInGameSettings + 0x20 on a client and falls back to the
// UCombatConfig CDO only when there is no AoC controller. A new controller
// starts from the FInGameSettings constructor, so auto-attack is off.
//
// Retail restores them with a round trip:
//   1. BeginPlay of the local controller sends
//      ServerUpdateAccountCombatSettings(FAccountCombatSettings), field 1006
//      on the controller (117 properties + function 889,
//      net_function_table.inc), carrying the copy the client keeps in
//      UISave_v9.sav. Changing an option sends it again
//      (UpdateAccountCombatSettings, exe protocol-ref).
//   2. The server's _Implementation (exe protocol-ref) copies the 0x90 bytes
//      into PC+0x3408, that is CharacterInGameSettings.CombatSettings.
//   3. The property replicates back to the owner, whose
//      OnRep_CharacterInGameSettings (exe protocol-ref) refreshes the HUD.
// A server that drops step 2 leaves the client on the constructor's
// defaults after every login: Runentals' "auto attack resets to OFF" (Discord
// #bugs, 2026-10-09).
//
// The RPC's parameters are [1 send bit][the 50 leaves below, in order],
// 594 bits. Two payloads are on record from our own server's captures
// (G:\Ashes\old-logs, capture-*.jsonl, read with the repo's phase1_parser):
// every login from 2026-09-27 to 2026-10-03 00:10 sent one, and every login
// after it (to 2026-10-08) the other -- the same settings with
// AutoAttack.bEnabled, bStartsAfterRangedAbility and bEnableHoverCasting
// switched on (test_combat_settings_codec holds both, byte for byte, with
// where they came from). Both decode to plausible values in every
// leaf (MaxDistance 3500, FocalPoint 0.1, MaxHistoryLength 5, a double
// WorldDistanceDivisor of 200), which is what pins the widths: a bool is 1
// bit, a float or int32 32, the double 64, the uint8 VisualsMask 8, and an
// enum CeilLogTwo(_MAX + 1) -- ETabTargetMethod 3, EAoETargetSetting 2,
// EHeldAbilityPressBehavior 2 (a uint32 enum, still 2), EAbilitySystemVFXOption 2.
// AccountMovementSettings has no members and takes no bits.
//
// Back to the client the same leaves are handles 88-137 of the controller's
// rep layout. CharacterInGameSettings is handles 58-138 (81 leaves: party
// 14, raid 15, squad 1, combat 50, UniqueIdentifierString 1), as
// design generator reads the CL439850 client's registration
// (`handles CharacterInGameSettings`: 58; MarkedTargets 139,
// CalloutQueueReplication 140, CurrentDialogueInstance 141). Both ends
// agree with the wire: dialogue blocks start at 141 (dialogue_codec.h), and
// retail's SummonCooldownTimer (52) and DefaultRespawnInfo's
// CorruptionReductionPercent (55) arrive as 32-bit leaves in the mount and
// PvP captures.
//
// The block always carries all 50 leaves. The client's controller starts
// from the constructor (or whatever the spliced bootstrap held), so there is
// nothing reliable to send a delta against, and the whole thing is 1 kbit.
// A copy equal to the one the connection already sent gets no block at all
// (`needs_echo`), as retail's replication sends nothing for an unchanged
// property.
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {

class CombatSettingsCodec {
public:
    /// One leaf of FAccountCombatSettings: its path in the struct and its
    /// width on the wire.
    struct Leaf {
        std::string_view name;
        int bits;
    };

    static constexpr size_t kLeafCount = 50;
    /// The rep-layout handle of the first leaf (General.LowHealthVignette.IntensityScale).
    static constexpr uint32_t kFirstHandle = 88;

    // In wire order: FAccountCombatSettings' members as declared
    // (_structs.hpp:17763-17975), nested structs flattened.
    static constexpr std::array<Leaf, kLeafCount> kLeaves{{
        {"General.LowHealthVignette.IntensityScale", 32},                      //  88 float
        {"Targeting.ClickTarget.bMayClearTargetByClickingOnNothing", 1},       //  89
        {"Targeting.ClickTarget.bMayRightClickTargetSelf", 1},                 //  90
        {"Targeting.TabTarget.bResetCycleAfterTime", 1},                       //  91
        {"Targeting.TabTarget.ResetTime", 32},                                 //  92 float
        {"Targeting.TabTarget.MayHarmAngle", 32},                              //  93 float
        {"Targeting.TabTarget.MayHelpAngle", 32},                              //  94 float
        {"Targeting.TabTarget.ProximityRadius", 32},                           //  95 float
        {"Targeting.TabTarget.MaxDistance", 32},                               //  96 float
        {"Targeting.TabTarget.ForwardOffset", 32},                             //  97 float
        {"Targeting.TabTarget.FocalPoint", 32},                                //  98 float
        {"Targeting.TabTarget.bPrioritizeTargetsInFront", 1},                  //  99
        {"Targeting.TabTarget.bHistoricalTabbingEnabled", 1},                  // 100
        {"Targeting.TabTarget.MaxHistoryLength", 32},                          // 101 int32
        {"Targeting.TabTarget.TabTargetMethod", 3},                            // 102 ETabTargetMethod, _MAX 4
        {"Targeting.TabTarget.WorldDistanceAndScreenDistanceSettings.WorldDistanceDivisor", 64},  // 103 double
        {"Targeting.TabTarget.WeightedScoreSettings.WorldDistanceWeight", 32},  // 104 float
        {"Targeting.TabTarget.WeightedScoreSettings.AngleWeight", 32},          // 105 float
        {"Targeting.bEnableHoverCasting", 1},                                  // 106
        {"Targeting.SoftLock.VisualsMask", 8},                                 // 107 uint8
        {"Targeting.SoftLock.bAllowInTabTargetMode", 1},                       // 108
        {"Targeting.bEnableDefensiveTarget", 1},                               // 109
        {"Targeting.AOETargetSetting", 2},                                     // 110 EAoETargetSetting, _MAX 3
        {"Targeting.TabCamera.bRequireTarget", 1},                             // 111
        {"Targeting.ActionCamera.bRequireTarget", 1},                          // 112
        {"Input.bEnableActionBuffer", 1},                                      // 113
        {"Input.BufferDuration", 32},                                          // 114 float
        {"Input.BufferActionLimit", 32},                                       // 115 int32
        {"Input.HeldAbilities.PressBehavior", 2},                              // 116 EHeldAbilityPressBehavior, _MAX 3
        {"Input.HeldAbilities.LongPressDuration", 32},                         // 117 float
        {"Input.HeldAbilities.bRecoverable", 1},                               // 118
        {"Input.HeldAbilities.TabCamera.bSpamIfHeld", 1},                      // 119
        {"Input.HeldAbilities.ActionCamera.bSpamIfHeld", 1},                   // 120
        {"Input.AutoAttack.bEnabled", 1},                                      // 121
        {"Input.AutoAttack.bToggle", 1},                                       // 122
        {"Input.AutoAttack.bStartsAfterMeleeAbility", 1},                      // 123
        {"Input.AutoAttack.bStartsAfterRangedAbility", 1},                     // 124
        {"Input.AutoAttack.bStopsAfterAbility", 1},                            // 125
        {"FloatingText.bShowEnterCombatFloatingText", 1},                      // 126
        {"FloatingText.bShowExitCombatFloatingText", 1},                       // 127
        {"FloatingText.bShowLethalFloatingText", 1},                           // 128
        {"VFX.GlobalCameraFXScale", 32},                                       // 129 float
        {"Rendering.bRenderStencilBasedMaterials", 1},                         // 130
        {"Rendering.SelfVFX", 2},                                              // 131 EAbilitySystemVFXOption, _MAX 2
        {"Rendering.PartyVFX", 2},                                             // 132
        {"Rendering.OtherVFX", 2},                                             // 133
        {"Rendering.TargetVFX", 2},                                            // 134
        {"PVP.bRequireForceFlagToHarmCombatants", 1},                          // 135
        {"PVP.bRequireForceFlagToSupportUnaffiliatedCombatants", 1},           // 136
        {"PVP.bMayHarmCombatantsWithNonTargetedAbilities", 1},                 // 137
    }};

    // The leaves the log names.
    static constexpr size_t kMayHarmAngle = 5;
    static constexpr size_t kMayHelpAngle = 6;
    static constexpr size_t kProximityRadius = 7;
    static constexpr size_t kEnableHoverCasting = 18;     // Targeting.bEnableHoverCasting, unit-frame mouseover (#1428)
    static constexpr size_t kEnableDefensiveTarget = 21;  // Targeting.bEnableDefensiveTarget, Dual Mode
    static constexpr size_t kAutoAttackEnabled = 33;
    static constexpr size_t kAutoAttackToggle = 34;
    static constexpr size_t kAutoAttackAfterMelee = 35;
    static constexpr size_t kAutoAttackAfterRanged = 36;
    static constexpr size_t kAutoAttackStopsAfterAbility = 37;
    // Leaves 47/48 are FInGameSettings +0xA9/+0xAA = controller +0x3491/+0x3492,
    // read natively at protocol-ref and protocol-ref
    // (protocol notes,144). Leaf 49 is
    // FAccountPvpSettings::bMayHarmCombatantsWithNonTargetedAbilities at +0x2
    // (client type layout); no dump shows a native read
    // of it. It is #1585's rule.
    static constexpr size_t kRequireForceToHarmCombatants = 47;
    static constexpr size_t kRequireForceToSupportUnaffiliatedCombatants = 48;
    static constexpr size_t kMayHarmCombatantsWithNonTargetedAbilities = 49;

    static constexpr size_t leaf_bits() {
        size_t total = 0;
        for (const auto& leaf : kLeaves) total += static_cast<size_t>(leaf.bits);
        return total;
    }
    /// The RPC's parameters: the send bit, then every leaf -- the 594 bits
    /// every logged ServerUpdateAccountCombatSettings carried (checked
    /// against the table below the class).
    static constexpr uint64_t kPayloadBits = 594;

    static constexpr uint32_t handle(size_t leaf) { return kFirstHandle + static_cast<uint32_t>(leaf); }

    /// Each leaf's raw bits, in kLeaves' order.
    using Values = std::array<uint64_t, kLeafCount>;

    /// ServerUpdateAccountCombatSettings' parameters at bit `pos`, or
    /// nothing when they are not the 594 bits of a sent struct. A clear send
    /// bit would mean an all-zero struct (UE compares an RPC parameter with
    /// zero), which no options menu can produce; it is refused rather than
    /// echoed, as are a short or long payload and one past the buffer.
    static std::optional<Values> parse(const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
        if (!data || payload_bits != kPayloadBits) return std::nullopt;
        if (pos > data_len * 8 || data_len * 8 - pos < kPayloadBits) return std::nullopt;
        if (ue5::read_bits(data, data_len, pos, 1) != 1) return std::nullopt;
        Values values{};
        for (size_t i = 0; i < kLeafCount; ++i) values[i] = ue5::read_bits(data, data_len, pos, kLeaves[i].bits);
        return values;
    }

    /// The parameters as the client writes them: the inverse of `parse`.
    static BunchWriter parameters(const Values& values) {
        BunchWriter out;
        out.write_bit(1);
        for (size_t i = 0; i < kLeafCount; ++i) out.write_bits(masked(values[i], kLeaves[i].bits), kLeaves[i].bits);
        return out;
    }

    /// CharacterInGameSettings.CombatSettings for the controller's channel:
    /// [1 rep layout][1 the channel's actor][SIP payload bits], then the
    /// payload [0 no checksum], each leaf as [SIP handle][value] in
    /// ascending handle order, and SIP 0 -- the framing of
    /// MountLinkCodec::controls_external and DialogueCodec::instance_update.
    static BunchWriter property_block(const Values& values) {
        BunchWriter properties;
        properties.write_bit(0);  // no checksum
        for (size_t i = 0; i < kLeafCount; ++i) {
            properties.write_sip(handle(i));
            properties.write_bits(masked(values[i], kLeaves[i].bits), kLeaves[i].bits);
        }
        properties.write_sip(0);  // end of the changed handles
        BunchWriter out;
        out.write_bit(1);  // a rep layout stream
        out.write_bit(1);  // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    /// Whether a ServerUpdateAccountCombatSettings carrying `incoming` needs
    /// an answer. `held` is what this connection keeps, and `sent` says
    /// whether `held` reached the controller. Retail's _Implementation only
    /// assigns the struct, and replication sends nothing when nothing
    /// differs from what the connection was last sent. So an unchanged copy
    /// gets no answer here either, and an echo that made the client send
    /// again could not turn into a loop. A copy that never went out (`sent`
    /// false) is always answered. Every world entry is a new handshake that
    /// empties `held` (ClientState::init_sequences), so a new controller's
    /// first copy is always answered too.
    static bool needs_echo(const std::optional<Values>& held, bool sent, const Values& incoming) {
        return !sent || !held || *held != incoming;
    }

    static bool flag(const Values& values, size_t leaf) { return values[leaf] != 0; }
    static float as_float(const Values& values, size_t leaf) {
        const auto raw = static_cast<uint32_t>(values[leaf]);
        float out = 0;
        std::memcpy(&out, &raw, sizeof(out));
        return out;
    }

private:
    static constexpr uint64_t masked(uint64_t value, int bits) {
        return bits >= 64 ? value : value & ((uint64_t{1} << bits) - 1);
    }
};

static_assert(CombatSettingsCodec::kPayloadBits == 1 + CombatSettingsCodec::leaf_bits(),
              "the send bit and the 50 leaves make the 594 bits the client sends");

}  // namespace aoc::protocol::emit
