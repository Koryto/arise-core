#pragma once
// The three enums the player trade's RPCs take as parameters, spelled the way the SDK spells them
// (client type layout; "structs.hpp" below), each with the width it has on the wire.
// docs/player-trade.md section 4, "Enum widths".
//
// An enum parameter takes min(8, CeilLogTwo(_MAX + 1)) bits (docs/rpc-parameter-wire.md:66-68; features/party/wire/party_rpc_codec.h:48 does
// the same sum for EAoCGroupType). Its first value, 0, is the enum's default, and a parameter at its default is left out of the block as a
// single 0 bit (docs/rpc-parameter-wire.md:10-20): ACCEPT, FAILURE and OPEN_TRADE are the three such values here.
//
// The SDK ends each enum with cCount and <Enum>_MAX. They count the values and are not values anyone sends, so is_known() is false for them
// and for everything above them; that is how the codec refuses a value the client's enum does not name.
#include <cstdint>

namespace aoc::player_trade {

/// ETradeRequestResponse (structs.hpp:351-365): what the asked player answered a request with. ACCEPT 0 to REJECT_CORRUPTED 7, cCount 8, _MAX 9.
/// Which value goes with which condition on this server is docs/player-trade.md section 14, "A request (812)".
enum class TradeRequestResponse : uint8_t {
    Accept = 0,
    Decline = 1,
    PlayerNotFound = 2,
    Timeout = 3,
    Busy = 4,
    Reject = 5,
    RejectDistance = 6,
    RejectCorrupted = 7,
};
/// CeilLogTwo(_MAX 9 + 1) = 4. Captured: DECLINE sits in [130,134) of the 813 of CANCEL pkt223
/// (src/protocol/tools/captured_player_trade_server_request_trade_response_decline_cancel_pkt223) and of the 211 of REJECT pkt422
/// (captured_player_trade_client_process_trade_request_response_decline_reject_pkt422).
inline constexpr int kTradeRequestResponseBits = 4;

/// ETradeStatus (structs.hpp:956-964): how a trade ended, as ClientCloseTrade (139) tells it. FAILURE 0, SUCCESS 1, cCount 2, _MAX 3.
enum class TradeStatus : uint8_t {
    Failure = 0,
    Success = 1,
};
/// CeilLogTwo(_MAX 3 + 1) = 2. Captured: SUCCESS in [1,3) of the 139 of S1Au pkt1194
/// (captured_player_trade_client_close_trade_success_s1au_pkt1194).
inline constexpr int kTradeStatusBits = 2;

/// ETradeTransactionRequest (structs.hpp:2397-2408): the step a player asks for in ServerUpdateTradeTransaction (1011). OPEN_TRADE 0 to
/// FINALIZE_TRADE 4, cCount 5, _MAX 6.
enum class TradeTransactionRequest : uint8_t {
    OpenTrade = 0,
    CancelTrade = 1,
    LockTrade = 2,
    UnlockTrade = 3,
    FinalizeTrade = 4,
};
/// CeilLogTwo(_MAX 6 + 1) = 3. Captured: LOCK_TRADE 2 and FINALIZE_TRADE 4 in [259,262) of the 1011 of S1Au pkt695 and pkt1107
/// (captured_player_trade_server_update_trade_transaction_lock_s1au_pkt695, ..._finalize_s1au_pkt1107).
inline constexpr int kTradeTransactionRequestBits = 3;

/// Whether `value` is one the SDK's enum names (not its cCount, not its _MAX, not a number the width merely has room for).
constexpr bool is_known(TradeRequestResponse value) { return value <= TradeRequestResponse::RejectCorrupted; }
constexpr bool is_known(TradeStatus value) { return value <= TradeStatus::Success; }
constexpr bool is_known(TradeTransactionRequest value) { return value <= TradeTransactionRequest::FinalizeTrade; }

}  // namespace aoc::player_trade
