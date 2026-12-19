#pragma once
// The numbers and texts of a duel (docs/duels.md). Two kinds of source, and each constant says which:
//
//   SETTINGS  FGameCombatDuelSettings (AoCGameStateBP_C handles 158-170, client type layout). Retail never sends them
//             (three GameState opens checked), so the client runs on its constructor's defaults: client_routine, the Duels part from
//             protocol-ref. The values below are those defaults. Their UNIT is not in the constructor: a distance named "75" or "300" is read
//             here as metres (x 100 = cm), INFERRED; seconds are seconds.
//   CAPTURE   what the one retail duel shows (pcaps/wire fixture-main/combat/combat_pvp/duel/aoc_rogue_pvp_duel_20260204_081930.pcap).
//
// What no source gives (the length of an unanswered invite, the centre's height) is this server's own and says so.
#include <chrono>
#include <cstdint>
#include <string_view>

namespace aoc::duels {

/// StartTimer 5.0 (SETTINGS). The capture agrees: SyncBeginTime at frame 264, bIsActive at frame 598, 5.03 s later (docs/duels.md, "The sequence").
inline constexpr double kStartSeconds = 5.0;

/// EndOfDuelHealthRecoveryPercentage 0.1 (SETTINGS). The capture agrees: the loser's Health after the last hit is the float 0x43a52667, 330.3, which is
/// MaxHealth 3303 x 0.1 (docs/duels.md, frame 1694). The loser is set to this fraction of MaxHealth instead of dying.
inline constexpr double kLoserHealthRatio = 0.1;

/// MinimumStartDistance 20.0 (SETTINGS, unit INFERRED metres): the furthest apart two players may be for a request. In the capture they stood 445 cm apart.
inline constexpr double kMostRequestDistanceCm = 2000.0;

/// MinimumDistanceToCenter 75.0 and DistanceForfeitCountdownTimer 10.0 (SETTINGS, unit INFERRED metres): a duelist further than this from the centre for
/// this long without a break forfeits (EDuelResult Flee, client type layout). Kept on the server: the wire's ExitRadiusTimestamp
/// (docs/duels.md, "The DuelCenter") is never changed in the capture, so what it carries is not known and it is left at -1.0.
inline constexpr double kFleeDistanceCm = 7500.0;
inline constexpr double kFleeCountdownSeconds = 10.0;

/// RequestCooldown 20.0 and DuelRequestCooldown 20.0 (SETTINGS): a player who requested a duel may not request another within this.
inline constexpr double kRequestCooldownSeconds = 20.0;

/// MaxDuelDuration 600.0 (SETTINGS): an active duel ends after this with no winner (EDuelResult TimeOut). Retail's callout for it is not captured, so none is sent.
inline constexpr double kMaxDurationSeconds = 600.0;

/// DuelResultBroadcastRadius 300.0 (SETTINGS, unit INFERRED metres): the Won callout goes to the players within this of the centre, the duelists included
/// (that reading of the name is INFERRED; the capture is the requester's side and shows only its own callout).
inline constexpr double kResultBroadcastRadiusCm = 30000.0;

/// How long an invite nobody answers stands before the duel is dropped. Not in any source: this server's own value, as the player trade's request (65 s,
/// features/player_trade/data/trade_rules.h kRequestTimeout) is: the client's own invite popup times out at 60 s there, and the same 5 s of slack are kept.
inline constexpr std::chrono::seconds kInviteTimeout{65};

/// The DuelCenter stands at the midpoint of the two players in x and y and this far below the mean of their z (capture, frame 170: z 99.4 cm below). That it is
/// a ground trace or the capsule's half height is INFERRED.
inline constexpr double kCenterZOffsetCm = 99.4;

/// The Duel alignment's record (design/character-relationships.json:586, Duel -> Duel Hostile, combat_permissions Harm, flagging_actions 0) and the
/// instance timer's record type are in the codec (AlignmentCodec::kTimerAlignmentType, kDuelTimerKey).
inline constexpr uint64_t kDuelAlignmentRecord = 0x5429e464a054037dULL;

/// The Won callout: LocalizedMessage table "Duels", key "Won", FormatArgs Winner and Loser (character names), ECalloutType 1 General, EChatCategory 4
/// STATUS, no toast (captured, frame 1695, src/protocol/tools/captured_duel_callout_115_won_f1695.json).
inline constexpr std::string_view kWonTable{"Duels"}, kWonKey{"Won"}, kWinnerArgument{"Winner"}, kLoserArgument{"Loser"};
inline constexpr uint8_t kWonCalloutType = 1, kWonChatCategory = 4;

}  // namespace aoc::duels
