#pragma once
// The PvP RPCs the server sends the flagged player's controller (docs/pvp-flag.md).
//
// `AAoCPlayerController::NotifyFlaggingReason(ETargetingIntention Intention, const ABaseCharacter* Target)`
// (client type layout; GameSystemsPlugin_parameters.hpp:14264-14272) is controller field 361
// (net_function_table.inc:334). Retail sends it in the packet that switches the player to Combatant, before the
// alignments (Lance Feb 5 combat_pvp "Flagging Up" pkt 412 ch3; pcap_zip_all Action/PvP "aoc action FLAG
// combatant purple hit" pkt 296). Both blocks are 158 bits and decode the same way:
//
//   [SerializeInt field 361, 10 bits][SIP 132][parameters, protocol/emit/rpc_parameters.h]
//     Intention  [1 written][2 bits]     -- 1 Harm in both
//     Target     [1 written][128-bit FIntrepidNetworkGUID] -- the character that was hit
//
// The enum is two bits because ETargetingIntention ends at 3 (None 0, Harm 1, Support 2, _MAX;
// client type layout); the two captures fill 132 parameter bits exactly with it.
// A null Target is left at its default, its one 0 bit (rpc_parameters.h); the intention is always written, as in
// both captures (no capture shows None).
//
// The two Corruption RPCs on the same controller (docs/pvp-corruption.md "Wire"):
//
//   NotifyCorruptionDeltaForKill(float CorruptionDelta, const ABaseCharacter* Target), field 359 -- Go Corrupt pkt 275
//   ch3: 188 bits = the 10-bit field, [SIP 162][1][f32 1.5][1][128-bit target]. Four packets before the switch to
//   Corrupted (pkt 279). Action/PvP "corrupt red hit" pkt 1197: 188 bits, f32 1.0.
//   NotifyCorruptionLostForDying(float CorruptionLost), field 360 -- "aoc action FLAG corrupt red killed" pkt 319: 51
//   bits = the 10-bit field, [SIP 33][1][f32 1.0]; NonCombatant follows at pkt 321. Killed Corrupt/aoc_fighter player
//   corrupt KILLED.pcap pkt 300: f32 1.5.
//
// src/net/captured_pvp_corruption.h holds the four blocks, and test_pvp_corruption writes them back bit for bit.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <optional>

namespace aoc::pvp {

/// `ETargetingIntention` (client type layout).
enum class TargetingIntention : uint8_t { None = 0, Harm = 1, Support = 2 };

class PvpRpcCodec {
public:
    static constexpr uint32_t kNotifyFlaggingReason = 361;
    // net_function_table.inc:332-333 (361 is :334); client type layout, GameSystemsPlugin_parameters.hpp:
    // 14244-14262. The captured blocks (src/net/captured_pvp_corruption.h) carry the numbers in their first 10 bits.
    static constexpr uint32_t kNotifyCorruptionDeltaForKill = 359;
    static constexpr uint32_t kNotifyCorruptionLostForDying = 360;
    static constexpr int kIntentionBits = 2;

    /// NotifyFlaggingReason's parameters. No `target`: the parameter is left null (a GM switch hit no one).
    /// `intention` is Harm or Support; None would be omitted by the sender's default rule, which no capture shows.
    static aoc::protocol::emit::BunchWriter flagging_reason(
        TargetingIntention intention, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target);

    /// NotifyCorruptionDeltaForKill's parameters: the Corruption the kill added and the character that was killed
    /// (the body as the killer's client holds it); no `target` leaves the parameter null.
    static aoc::protocol::emit::BunchWriter corruption_delta_for_kill(
        float delta, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target);

    /// NotifyCorruptionLostForDying's parameters: the Corruption the death took off.
    static aoc::protocol::emit::BunchWriter corruption_lost_for_dying(float lost);
};

}  // namespace aoc::pvp
