#pragma once
// The twelve RPCs of a player trade: the window two players put items and copper into (docs/player-trade.md; not the commodity trade at the
// nodes, docs/trading.md). One player asks (812; the asked one is told by a 251), the other answers (813; a refusal comes back to the asker as a
// 211), the server opens the window on both sides (126), each side offers (1010, shown to both players as a 313), locks (1011, told as a 178) and
// confirms (1011, told as a 294), and the server closes the window (139). Who asks whom, which guid names whom and the order of it all:
// docs/player-trade.md sections 2, 3, 6 and 7.
//
// Field indices: 117 + (net_function_table.inc line - 90), the rule of features/party/wire/party_rpc_codec.h:5-6 (docs/player-trade.md
// section 1, "Conventions"). The inc lines are src/net/rpc/net_function_table.inc's and the signatures the SDK's,
// client type layout (sdk:<line>). All twelve are reliable on the controller channel.
//
// Parameters follow docs/rpc-parameter-wire.md:10-20 (protocol/emit/rpc_parameters.h): per parameter a "written" bit, then the value, and a
// parameter still at its default is a single 0 bit. An FGuid is four u32 and an enum has the width of data/trade_enums.h. The blocks, in bits
// (docs/player-trade.md sections 4 and 5; the fixtures are src/protocol/tools/captured_player_trade_*, listed in section 12):
//
//   C>S  812  ServerRequestTrade(FGuid CharacterGuid)                                   129       [1][guid: the player asked]
//             captured, S1Au pkt158.
//        813  ServerRequestTradeResponse(FGuid TargetCharacterGuid, ETradeRequestResponse Response)
//                                                                                        130, 134  [1][guid: the requester][0]  or  [1][guid][1][4 bits]
//             ACCEPT (130, the response is the default and left out) captured, R1Au pkt370; DECLINE (134) captured, CANCEL pkt223; the values 2 to 7
//             are DERIVED (the DECLINE form with another value in [130,134)).
//        1010 ServerUpdateTradeItems(FGuid TradeGuid, FTradeItems TradeItems)           402, 1498 [1][trade guid][1][FTradeItems]
//             captured, S1Cu pkt514 (three), pkt625, S1Au pkt499, SI1 pkt608.
//        1011 ServerUpdateTradeTransaction(FGuid TradeCharacterGuid, FGuid TradeGuid, ETradeTransactionRequest Request)
//                                                                                        262, 259  [1][partner guid][1][trade guid][1][3 bits]
//             LOCK_TRADE and FINALIZE_TRADE captured, S1Au pkt695 and pkt1107. CANCEL_TRADE and UNLOCK_TRADE are DERIVED (the same 262 bits with their
//             value). OPEN_TRADE is DERIVED too: its value is the default, so [258] is a 0 bit and the block is 259 bits.
//   S>C  251  ClientRequestTrade(FGuid CharacterGuid)                                   129       [1][guid: the requester]
//             captured, R1Au pkt268.
//        211  ClientProcessTradeRequestResponse(FGuid CharacterGuid, ETradeRequestResponse RequestResponse)
//                                                                                        134       [1][guid: the player who answered][1][4 bits]
//             DECLINE captured, REJECT pkt422; PLAYER_NOT_FOUND 2 to REJECT_CORRUPTED 7 are DERIVED (the same 134 bits with their value). An ACCEPT
//             would be 130 bits (DERIVED); retail sends none.
//        126  ClientBeginTrade(FGuid TradeRequestGuid, FGuid TargetGuid)                 258       [1][trade guid][1][guid: the other player]
//             captured, 13 of 13 (S1Au pkt363, R1Au pkt391).
//        313  ClientUpdateTrade(FGuid CharacterGuid, FTradeItems Items)                  402, 1498 [1][guid: whose offer][1][FTradeItems]
//             captured, S1Cu pkt632, S1Au pkt506, SI1 pkt617 (the player's own, echoed), R1Au pkt524, RI1 pkt702 (the partner's). The own 313 is the
//             1010 it answers from bit 129 on, Version included (49 of 49).
//        178  ClientLockTrade(FGuid CharacterGuid)                                       129       [1][guid: who locked]
//             captured, S1Au pkt702 (own) and pkt844 (partner).
//        296  ClientUnlockTrade(FGuid CharacterGuid)                                     129       [1][guid: who unlocked]
//             DERIVED from the 178: the same signature (classes.hpp:11384, :11260). Never captured.
//        294  ClientTradeConfirmed(FGuid CharacterGuid)                                  129       [1][guid: who confirmed]
//             captured, S1Au pkt1115 (own) and R1Ag pkt965 (partner).
//        139  ClientCloseTrade(ETradeStatus Status)                                      3, 1      [1][2 bits]  or  [0]
//             SUCCESS (3 bits) captured, S1Au pkt1194; FAILURE is DERIVED: the status is then at its default and the block is the single bit 0.
//
// FTradeItems (structs.hpp:12393-12403) is {Items: TArray<FItemInstance>; Money: FCurrencyContainer; Version: int32}. After its written bit it is
// [u16 n] n x FItemInstance (ItemInstanceCodec::encode_plain, its present bit first; 1096 bits for an item whose four SIPs are one byte each),
// then the Money map [u32 1][u64 Money tier][u64 CurrencyTierDef TypeId][u64 copper], then [i32 Version]. That is 402 bits with no item and 1498
// with one (section 5). "No money" is the one entry with value 0, never a map of no entry: 149 of 149 offers.
//
// Every reader takes the parameters from bit `pos` to bit `end` (the end position of the block, not a count). It returns nullopt for a short
// read, for bits left over after the last parameter, for a number the SDK's enum does not name, and for an offer this server does not model or
// would not write back as it came: an item ItemInstanceCodec::decode_plain refuses; an item ItemInstanceCodec::encode_plain refuses (a quantity of
// 0, a NaN durability, ...) or writes to other bits than it was read from (a bIsStolen that is set, a SerializeIntPacked of more
// bytes than its value needs); a Money map that is not the one entry of the Money tier (a map of no entry too: retail always writes the entry, at
// 0 for no money). An offer that was written and is read is therefore one the writers reproduce bit for bit, so the 313 that echoes a 1010 is
// that 1010 from bit 129 on. None of the readers throws. A parameter that was not written reads as its default: the zero guid, the enum's 0, an
// offer with no item, no copper and Version 0 (which client_update_trade writes out in full, 402 bits).
// Every writer returns the parameter block. It throws std::invalid_argument for a value the wire cannot hold: a number the SDK's enum does not
// name, an item ItemInstanceCodec::encode_plain refuses, more than 65535 items. The zero guid is a parameter at its default and is written as
// a 0 bit; no captured guid is zero. The server only reads the four C>S blocks (812, 813, 1010, 1011), so none has a writer: a test writes an 812,
// an 813 or a 1010 through the S>C RPC that has its layout (251, 211, 313; docs/player-trade.md section 4, "Layouts").
#include "features/player_trade/data/trade_enums.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::player_trade {

using aoc::protocol::emit::BunchWriter;

/// An FGuid: four u32 words, A to D, each LSB-first on the wire (docs/player-trade.md section 1, "FGuid"); the words CharacterGuidCodec::parse gives.
using Guid = std::array<uint32_t, 4>;

/// FTradeItems (structs.hpp:12393-12403): one side's offer.
struct TradeItems {
    /// Items. Each is written and read by ItemInstanceCodec (docs/player-trade.md section 5, "The item").
    std::vector<aoc::protocol::emit::PlainItemWireState> items;
    /// Money: the map's one entry, in the Money tier, in copper (1 silver is 100, 1 gold 10000; section 5).
    uint64_t copper = 0;
    /// Version: each side's own count of its updates in a trade, from 1 (section 5, "Version").
    int32_t version = 0;
    bool operator==(const TradeItems&) const = default;
};

/// What the 813 ServerRequestTradeResponse carries.
struct RequestTradeResponse {
    /// TargetCharacterGuid: the requester the answer is for (docs/player-trade.md section 6; the SDK's name for it is the other way round).
    Guid requester{};
    TradeRequestResponse response = TradeRequestResponse::Accept;
    bool operator==(const RequestTradeResponse&) const = default;
};

/// What the 1010 ServerUpdateTradeItems carries.
struct UpdateTradeItems {
    /// TradeGuid: the trade, as the 126 handed it to the client (docs/player-trade.md section 6).
    Guid trade{};
    TradeItems items;
    bool operator==(const UpdateTradeItems&) const = default;
};

/// What the 1011 ServerUpdateTradeTransaction carries.
struct UpdateTradeTransaction {
    /// TradeCharacterGuid: the other player in the trade (docs/player-trade.md section 6).
    Guid partner{};
    /// TradeGuid: the trade, as the 126 handed it to the client.
    Guid trade{};
    TradeTransactionRequest request = TradeTransactionRequest::OpenTrade;
    bool operator==(const UpdateTradeTransaction&) const = default;
};

class TradeRpcCodec {
public:
    // S>C. Controller fields (net_function_table.inc:<line> -> 117 + (line - 90)); the signatures are client type layout:<line>. The
    // count is how many of the 265 trade RPCs in the 15 captures it is (docs/player-trade.md section 2).
    static constexpr uint32_t kClientBeginTrade = 126;                   // inc:99; sdk:11210 (FGuid TradeRequestGuid, FGuid TargetGuid); captured, 13
    static constexpr uint32_t kClientCloseTrade = 139;                   // inc:112; sdk:11223 (ETradeStatus Status); captured, 12 (all SUCCESS)
    static constexpr uint32_t kClientLockTrade = 178;                    // inc:151; sdk:11260 (FGuid CharacterGuid); captured, 24
    static constexpr uint32_t kClientProcessTradeRequestResponse = 211;  // inc:184; sdk:11294 (FGuid CharacterGuid, ETradeRequestResponse RequestResponse); captured, 1
    static constexpr uint32_t kClientRequestTrade = 251;                 // inc:224; sdk:11334 (FGuid CharacterGuid); captured, 9
    static constexpr uint32_t kClientTradeConfirmed = 294;               // inc:267; sdk:11382 (FGuid CharacterGuid); captured, 13
    static constexpr uint32_t kClientUnlockTrade = 296;                  // inc:269; sdk:11384 (FGuid CharacterGuid); never captured
    static constexpr uint32_t kClientUpdateTrade = 313;                  // inc:286; sdk:11401 (FGuid CharacterGuid, FTradeItems Items); captured, 100

    // C>S.
    static constexpr uint32_t kServerRequestTrade = 812;                 // inc:785; sdk:12439 (FGuid CharacterGuid); captured, 6
    static constexpr uint32_t kServerRequestTradeResponse = 813;         // inc:786; sdk:12440 (FGuid TargetCharacterGuid, ETradeRequestResponse Response); captured, 9
    static constexpr uint32_t kServerUpdateTradeItems = 1010;            // inc:983; sdk:12636 (FGuid TradeGuid, FTradeItems TradeItems); captured, 49
    static constexpr uint32_t kServerUpdateTradeTransaction = 1011;      // inc:984; sdk:12637 (FGuid TradeCharacterGuid, FGuid TradeGuid, ETradeTransactionRequest Request); captured, 29

    /// FCurrencyTierDefId's TypeId in the Money entry of an offer: the id of the CurrencyTierDef table (docs/npc-interaction-vendor-quest.md:817;
    /// design generator:84, 15 rows, Money among them). Captured in every offer, 149 of 149 (docs/player-trade.md
    /// section 5), for one at bits [242,306) of S1Au pkt499 (src/protocol/tools/captured_player_trade_server_update_trade_items_money_s1au_pkt499).
    /// The entry's Guid is the Money tier, which is VendorCodec::kMoneyTier (protocol/emit/vendor_codec.h:126-128): this codec uses that one and
    /// keeps no copy.
    static constexpr uint64_t kCurrencyTierDefTypeId = 0x06552b2fa833b901ULL;

    /// Whether `field` is one of the four the client sends (812, 813, 1010, 1011).
    static constexpr bool handles(uint32_t field) {
        return field == kServerRequestTrade || field == kServerRequestTradeResponse || field == kServerUpdateTradeItems ||
               field == kServerUpdateTradeTransaction;
    }

    // ---- C>S, what the server reads ----

    /// 812: the guid of the player asked.
    static std::optional<Guid> read_server_request_trade(const uint8_t* data, size_t end, size_t pos);
    /// 813.
    static std::optional<RequestTradeResponse> read_server_request_trade_response(const uint8_t* data, size_t end, size_t pos);
    /// 1010.
    static std::optional<UpdateTradeItems> read_server_update_trade_items(const uint8_t* data, size_t end, size_t pos);
    /// 1011.
    static std::optional<UpdateTradeTransaction> read_server_update_trade_transaction(const uint8_t* data, size_t end, size_t pos);

    // ---- S>C, what the server sends ----

    /// 251, to the player asked: [1][the requester's guid], 129 bits. Captured (R1Au pkt268).
    static BunchWriter client_request_trade(const Guid& requester);
    /// 211, to the requester: [1][the guid of the player who answered][response]. DECLINE is 134 bits and captured (REJECT pkt422); another value is
    /// the same 134 bits with it (DERIVED); ACCEPT would leave the response out and be 130 bits (DERIVED).
    static BunchWriter client_process_trade_request_response(const Guid& target, TradeRequestResponse response);
    /// 126, to each player: [1][the trade's guid][1][the other player's guid], 258 bits. Captured (S1Au pkt363, R1Au pkt391). `other` is the other
    /// player as the receiving client sees them, whoever asked (docs/player-trade.md section 6).
    static BunchWriter client_begin_trade(const Guid& trade, const Guid& other);
    /// 313: [1][the guid of the player whose offer it is][1][FTradeItems]. Captured, 402 bits with no item and 1498 with one. Bit for bit the 1010
    /// that carried the offer from bit 129 on, when read_server_update_trade_items read the offer; the 1010 has this layout with the trade's guid in
    /// front.
    static BunchWriter client_update_trade(const Guid& character, const TradeItems& items);
    /// 178: [1][the guid of the player who locked], 129 bits. Captured (S1Au pkt702, pkt844).
    static BunchWriter client_lock_trade(const Guid& character);
    /// 296: [1][the guid of the player who unlocked], 129 bits. DERIVED from the 178 (the same signature); never captured.
    static BunchWriter client_unlock_trade(const Guid& character);
    /// 294: [1][the guid of the player who confirmed], 129 bits. Captured (S1Au pkt1115, R1Ag pkt965).
    static BunchWriter client_trade_confirmed(const Guid& character);
    /// 139: SUCCESS is [1][2 bits 1], 3 bits (captured, S1Au pkt1194); FAILURE is the single bit 0 (DERIVED).
    static BunchWriter client_close_trade(TradeStatus status);
};

}  // namespace aoc::player_trade
