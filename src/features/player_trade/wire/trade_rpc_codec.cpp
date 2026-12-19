#include "features/player_trade/wire/trade_rpc_codec.h"

#include "protocol/emit/rpc_parameters.h"
#include "protocol/emit/vendor_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::player_trade {

namespace {

namespace emit = aoc::protocol::emit;
using emit::ItemInstanceCodec;
using emit::RpcParameterReader;
using emit::RpcParameterWriter;
using emit::VendorCodec;

// ---- writing ----

// An FGuid parameter: four u32. The zero guid is the struct's default and is left out as a 0 bit (docs/rpc-parameter-wire.md:10-20); no guid in
// the captures is zero (docs/player-trade.md section 4, "Presence").
void write_guid(RpcParameterWriter& w, const Guid& guid) {
    if (guid == Guid{}) {
        w.skipped();
        return;
    }
    w.structure([&](BunchWriter& out) {
        for (const auto word : guid) out.write_uint32(word);
    });
}

// An enum parameter: 0, its default, is left out as a 0 bit; any other value is `bits` bits (trade_enums.h). A number the SDK's enum does not
// name is refused: the client's enum has no such value to read it as.
template <typename Enum>
void write_enum(RpcParameterWriter& w, Enum value, int bits, const char* what) {
    if (!is_known(value)) throw std::invalid_argument(std::string(what) + ": not a value the client's enum names");
    const auto number = static_cast<uint8_t>(value);
    if (number == 0) {
        w.skipped();
        return;
    }
    w.structure([&](BunchWriter& out) { out.write_bits(number, bits); });
}

// FTradeItems after its written bit (docs/player-trade.md section 5): the items, the Money map, the Version. The 1010 carries the same body, which is
// why the 313 equals the 1010 from bit 129 on.
void write_trade_items(BunchWriter& out, const TradeItems& offer) {
    if (offer.items.size() > 0xFFFF) throw std::invalid_argument("FTradeItems: at most 65535 items");
    out.write_uint16(static_cast<uint16_t>(offer.items.size()));  // TArray<FItemInstance>: a raw u16 count (docs/rpc-parameter-wire.md:15)
    for (const auto& item : offer.items) {
        const auto wire = ItemInstanceCodec::encode_plain(item);  // its present bit first
        out.write_bit_range(wire.data(), 0, wire.bit_pos());
    }
    // Money, TMap<FCurrencyTierDefId, uint64>: a u32 count, and per entry the key's Guid and TypeId (no name) and the value. One entry in 149 of
    // 149 offers, "no money" being that entry at 0 (section 5).
    out.write_uint32(1);
    out.write_uint64(VendorCodec::kMoneyTier);
    out.write_uint64(TradeRpcCodec::kCurrencyTierDefTypeId);
    out.write_uint64(offer.copper);
    out.write_int32(offer.version);
}

// [1][guid]: the shape of the 251, the 178, the 296 and the 294.
BunchWriter write_guid_only(const Guid& guid) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_guid(w, guid);
    return out;
}

// ---- reading ----

// An FGuid parameter. Not written is the zero guid, the default.
Guid read_guid(RpcParameterReader& in) {
    Guid guid{};
    if (!in.present()) return guid;
    for (auto& word : guid) word = static_cast<uint32_t>(in.leaf(32));
    return guid;
}

// An enum parameter. Not written is 0, the default. nullopt for a number the SDK's enum does not name.
template <typename Enum>
std::optional<Enum> read_enum(RpcParameterReader& in, int bits) {
    auto value = static_cast<Enum>(0);
    if (in.present()) value = static_cast<Enum>(in.leaf(bits));
    if (!is_known(value)) return std::nullopt;
    return value;
}

// Whether the `count` bits of `a` from bit `a_at` are the bits of `b` from bit `b_at`, up to 64 at a time.
bool same_bits(const uint8_t* a, size_t a_at, const uint8_t* b, size_t b_at, size_t count) {
    const size_t a_len = (a_at + count + 7) / 8;
    const size_t b_len = (b_at + count + 7) / 8;
    for (size_t done = 0; done < count; done += 64) {
        const int n = static_cast<int>(std::min<size_t>(64, count - done));
        if (ue5::read_bits_at(a, a_len, a_at + done, n) != ue5::read_bits_at(b, b_len, b_at + done, n)) return false;
    }
    return true;
}

// An FTradeItems parameter, written bit included. Not written is the default offer. An item is read by ItemInstanceCodec::decode_plain on a
// cursor of its own, so the reader is put down again where that stopped (as DeconstructionCodec::read_request does).
//
// An item is kept only when ItemInstanceCodec::encode_plain writes it again to the very bits it was read from. decode_plain takes more than
// encode_plain writes (a quantity of 0, a NaN or negative durability, a number above INT32_MAX, non-ASCII custom data, an item id or a guid of 0:
// encode_plain throws, and the try of the reader that called this turns it into nullopt), drops what encode_plain does not carry (bIsStolen)
// and reads a form it never writes (a SerializeIntPacked of more bytes than its value needs). A LockExpiration is read and written again, so a
// dead mount's item is offered with the lock the client holds (ItemInstanceCodec::decode_plain). An item kept without this check
// would be echoed as a 313 that throws inside the RPC dispatch, or that leaves with other bits than the 1010 had (docs/player-trade.md section 5,
// "The 1010 and the 313 are one value").
//
// The Money map is the one entry of the Money tier that retail writes, 149 of 149 offers: "no money" is that entry at 0, never a map of no entry
// (section 5). A map of no entry, or of more than one, is not modelled and is refused.
std::optional<TradeItems> read_trade_items(RpcParameterReader& in, const uint8_t* data, size_t end) {
    TradeItems offer;
    if (!in.present()) return offer;
    const auto count = in.leaf(16);
    size_t at = in.position();
    for (uint64_t i = 0; i < count; ++i) {
        const size_t start = at;
        // Throws for an item cut short or one with gems, stats or cooldowns, or whose copies disagree; nullopt for a present bit of 0. Each item
        // is at least 1096 bits, so a count the bits cannot hold ends in the throw before it grows the vector.
        auto item = ItemInstanceCodec::decode_plain(data, end, at);
        if (!item) return std::nullopt;
        // Throws for an item the writers refuse; writes the one form of every other.
        const auto again = ItemInstanceCodec::encode_plain(*item);
        if (again.bit_pos() != at - start || !same_bits(again.data(), 0, data, start, at - start)) return std::nullopt;
        offer.items.push_back(std::move(*item));
    }
    in = RpcParameterReader(data, end, at);
    const auto entries = in.leaf(32);
    if (entries != 1) return std::nullopt;
    const auto tier = in.leaf(64);
    const auto type_id = in.leaf(64);
    const auto copper = in.leaf(64);
    if (tier != VendorCodec::kMoneyTier || type_id != TradeRpcCodec::kCurrencyTierDefTypeId) return std::nullopt;
    offer.copper = copper;
    offer.version = static_cast<int32_t>(in.leaf(32));
    return offer;
}

}  // namespace

// ---- C>S, read ----

std::optional<Guid> TradeRpcCodec::read_server_request_trade(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        const Guid target = read_guid(in);
        if (in.position() != end) return std::nullopt;
        return target;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<RequestTradeResponse> TradeRpcCodec::read_server_request_trade_response(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        RequestTradeResponse out;
        out.requester = read_guid(in);
        const auto response = read_enum<TradeRequestResponse>(in, kTradeRequestResponseBits);
        if (!response || in.position() != end) return std::nullopt;
        out.response = *response;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<UpdateTradeItems> TradeRpcCodec::read_server_update_trade_items(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        UpdateTradeItems out;
        out.trade = read_guid(in);
        auto items = read_trade_items(in, data, end);
        if (!items || in.position() != end) return std::nullopt;
        out.items = std::move(*items);
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<UpdateTradeTransaction> TradeRpcCodec::read_server_update_trade_transaction(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        UpdateTradeTransaction out;
        out.partner = read_guid(in);
        out.trade = read_guid(in);
        const auto request = read_enum<TradeTransactionRequest>(in, kTradeTransactionRequestBits);
        if (!request || in.position() != end) return std::nullopt;
        out.request = *request;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ---- S>C, written ----

BunchWriter TradeRpcCodec::client_request_trade(const Guid& requester) { return write_guid_only(requester); }

BunchWriter TradeRpcCodec::client_process_trade_request_response(const Guid& target, TradeRequestResponse response) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_guid(w, target);
    write_enum(w, response, kTradeRequestResponseBits, "ETradeRequestResponse");
    return out;
}

BunchWriter TradeRpcCodec::client_begin_trade(const Guid& trade, const Guid& other) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_guid(w, trade);
    write_guid(w, other);
    return out;
}

BunchWriter TradeRpcCodec::client_update_trade(const Guid& character, const TradeItems& items) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_guid(w, character);
    w.structure([&](BunchWriter& b) { write_trade_items(b, items); });
    return out;
}

BunchWriter TradeRpcCodec::client_lock_trade(const Guid& character) { return write_guid_only(character); }

BunchWriter TradeRpcCodec::client_unlock_trade(const Guid& character) { return write_guid_only(character); }

BunchWriter TradeRpcCodec::client_trade_confirmed(const Guid& character) { return write_guid_only(character); }

BunchWriter TradeRpcCodec::client_close_trade(TradeStatus status) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_enum(w, status, kTradeStatusBits, "ETradeStatus");
    return out;
}

}  // namespace aoc::player_trade
