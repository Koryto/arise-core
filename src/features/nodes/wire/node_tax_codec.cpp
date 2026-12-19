#include "features/nodes/wire/node_tax_codec.h"

#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"

#include <bit>
#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

struct Reader {
    const uint8_t* data;
    size_t bit_count;
    size_t pos;
    uint64_t bits(int n) {
        if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("Tax parameter truncated");
        return ue5::read_bits(data, (bit_count + 7) / 8, pos, n);
    }
};

}  // namespace

void NodeTaxCodec::write_details(BunchWriter& out, const NodeTaxDetails& details) {
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        if (details.entries.size() > kMaxEntries) throw std::invalid_argument("Too many tax entries");
        w.write_uint64(static_cast<uint64_t>(details.node));
        w.write_int32(static_cast<int32_t>(details.entries.size()));
        for (const auto& e : details.entries) {
            ChatMessageCodec::write_fstring(w, e.tag);
            w.write_uint64(static_cast<uint64_t>(e.record_id));
            w.write_int32(e.flat);
            w.write_uint32(std::bit_cast<uint32_t>(e.tax_percent));
            w.write_uint32(std::bit_cast<uint32_t>(e.owning_percent));
            w.write_uint32(e.unlocked ? 1 : 0);
            w.write_uint32(e.use_override ? 1 : 0);
        }
    });
}

BunchWriter NodeTaxCodec::tax_details_reply(const NodeTaxDetails& details) {
    BunchWriter out;
    write_details(out, details);
    return out;
}

BunchWriter NodeTaxCodec::set_tax_override_request(const NodeTaxDetails& details) {
    return tax_details_reply(details);  // 918 and 259 carry the same FNodeTaxDetails
}

BunchWriter NodeTaxCodec::tax_request(int64_t node) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) { w.write_uint64(static_cast<uint64_t>(node)); });
    return out;
}

std::optional<NodeTaxDetails> NodeTaxCodec::read_set_tax_override(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in{data, bit_count, pos};
        NodeTaxDetails out;
        if (in.bits(1) == 0) return in.pos == bit_count ? std::optional(out) : std::nullopt;
        out.node = static_cast<int64_t>(in.bits(64));
        const auto count = static_cast<int32_t>(in.bits(32));
        if (count < 0 || static_cast<size_t>(count) > kMaxEntries) return std::nullopt;
        if (static_cast<size_t>(count) > (bit_count - in.pos) / kEntryMinBits) return std::nullopt;
        out.entries.reserve(static_cast<size_t>(count));
        for (int32_t i = 0; i < count; ++i) {
            NodeTaxEntry e;
            e.tag = ChatMessageCodec::read_fstring(data, bit_count, in.pos);
            if (e.tag.size() > kMaxTagChars) return std::nullopt;
            e.record_id = static_cast<int64_t>(in.bits(64));
            e.flat = static_cast<int32_t>(in.bits(32));
            e.tax_percent = std::bit_cast<float>(static_cast<uint32_t>(in.bits(32)));
            e.owning_percent = std::bit_cast<float>(static_cast<uint32_t>(in.bits(32)));
            e.unlocked = in.bits(32) != 0;
            e.use_override = in.bits(32) != 0;
            out.entries.push_back(std::move(e));
        }
        if (in.pos != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<int64_t> NodeTaxCodec::read_tax_request(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in{data, bit_count, pos};
        int64_t node = 0;
        if (in.bits(1) != 0) node = static_cast<int64_t>(in.bits(64));
        if (in.pos != bit_count) return std::nullopt;
        return node;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<TaxDetailsRequest> NodeTaxCodec::read_details_request(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in{data, bit_count, pos};
        TaxDetailsRequest out;
        if (in.bits(1) != 0) out.node = static_cast<int64_t>(in.bits(64));
        if (in.bits(1) != 0) out.record = static_cast<int64_t>(in.bits(64));
        if (in.bits(1) != 0) out.interaction = static_cast<uint8_t>(in.bits(3));
        if (out.interaction > 2 || in.pos != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter NodeTaxCodec::details_reply(const RuntimeTaxDetails& details) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) { write_runtime_tax_details(w, details); });
    return out;
}

Callout NodeTaxCodec::rates_updated_callout(std::string_view node_name, uint64_t creation_ticks,
                                            const std::array<uint32_t, 4>& key) {
    Callout callout;
    callout.type = kCalloutTypeNode;
    callout.chat_category = kChatCategoryNode;
    callout.creation_ticks = creation_ticks;
    callout.key = key;
    callout.text = CalloutFormatText{kRatesUpdatedNamespace, kRatesUpdatedKey, kRatesUpdatedFormat,
                                     {{kRatesUpdatedArgument, std::string(node_name)}}};
    return callout;
}

}  // namespace aoc::protocol::emit
