#include "features/citizenship/wire/citizenship_rpc_codec.h"

#include "protocol/emit/chat_message_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

namespace {
void int64_or_skip(RpcParameterWriter& w, int64_t value) {
    if (value != 0) w.int64(static_cast<uint64_t>(value));
    else w.skipped();
}
void int32_or_skip(RpcParameterWriter& w, int32_t value) {
    if (value != 0) w.int32(value);
    else w.skipped();
}
}  // namespace

BunchWriter CitizenshipRpcCodec::add_dialog(const AddNodeCitizenshipDialog& d) {
    BunchWriter out;
    RpcParameterWriter w(out);
    int64_or_skip(w, d.node);
    int32_or_skip(w, d.citizenship_cost);
    int64_or_skip(w, d.dues_due_time);
    bool any = false;
    for (const auto word : d.interaction_npc) any = any || word != 0;
    if (any) {
        w.structure([&](BunchWriter& b) { for (const auto word : d.interaction_npc) b.write_uint32(word); });
    } else {
        w.skipped();
    }
    int64_or_skip(w, d.vendor_def);
    return out;
}

BunchWriter CitizenshipRpcCodec::toast(int64_t node, bool renouncing) {
    BunchWriter out;
    RpcParameterWriter w(out);
    int64_or_skip(w, node);
    w.boolean(renouncing);
    return out;
}

BunchWriter CitizenshipRpcCodec::application_successful(int32_t dues_fulfilled) {
    BunchWriter out;
    RpcParameterWriter w(out);
    int32_or_skip(w, dues_fulfilled);
    return out;
}

BunchWriter CitizenshipRpcCodec::dues_successful(int32_t fulfilled) {
    return application_successful(fulfilled);  // the same one int32 parameter
}

std::optional<CitizenshipApplication> CitizenshipRpcCodec::read_application(const uint8_t* data, size_t bit_count,
                                                                            size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        CitizenshipApplication out;
        out.node = static_cast<int64_t>(in.int64().value_or(0));
        out.num_dues_to_fulfill = in.int32().value_or(0);
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<RemoveNodeCitizen> CitizenshipRpcCodec::read_remove_citizen(const uint8_t* data, size_t bit_count,
                                                                          size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        RemoveNodeCitizen out;
        out.node = static_cast<int64_t>(in.int64().value_or(0));
        if (in.present()) {
            size_t at = in.position();
            out.player_name = ChatMessageCodec::read_fstring(data, bit_count, at);
        }
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<int32_t> CitizenshipRpcCodec::read_fulfill_dues(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        return in.int32().value_or(0);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
