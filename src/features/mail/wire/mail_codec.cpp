#include "features/mail/wire/mail_codec.h"

#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace aoc::protocol::emit {

namespace {

// A cursor over [pos, end) that throws on a short read; every public reader catches it.
struct Reader {
    const uint8_t* data;
    size_t end;
    size_t pos;
    uint64_t bits(int n) {
        if (n < 0 || pos + static_cast<size_t>(n) > end) throw std::invalid_argument("mail parameters truncated");
        return ue5::read_bits(data, (end + 7) / 8, pos, n);
    }
    bool bit() { return bits(1) != 0; }
    MailGuid guid() {
        MailGuid out{};
        for (auto& word : out) word = static_cast<uint32_t>(bits(32));
        return out;
    }
    uint64_t sip() {
        // SerializeIntPacked: 7 bits a byte, the low bit says another follows (ue5::read_sip), at most five bytes.
        uint64_t value = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            const auto byte = bits(8);
            value |= (byte >> 1) << shift;
            if (!(byte & 1)) return value;
        }
        throw std::invalid_argument("a packed int of more than five bytes");
    }
    uint32_t serialize_int(uint32_t bound) {
        // FBitReader::SerializeInt: LSB-first, a bit per mask while value + mask < bound.
        uint32_t value = 0;
        for (uint32_t mask = 1; mask && value + mask < bound; mask <<= 1)
            if (bit()) value |= mask;
        return value;
    }
    std::string fstring() {
        auto text = ChatMessageCodec::read_fstring(data, end, pos);
        if (text.size() > MailCodec::kMaxStringChars) throw std::invalid_argument("a mail string over its bound");
        return text;
    }
    MailLocalizedWire localized() {
        MailLocalizedWire out;
        out.table = fstring();
        out.key = fstring();
        const auto args = bits(16);
        for (uint64_t i = 0; i < args; ++i) {
            auto key = fstring();
            auto value = fstring();
            out.format_args.emplace_back(std::move(key), std::move(value));
        }
        if (bits(16) != 0) throw std::invalid_argument("an FLocalizedMessage LookupArg: never captured, not read");
        return out;
    }
    // Parameters, each [1][value] or [0] at its default.
    MailGuid p_guid() { return bit() ? guid() : MailGuid{}; }
    uint32_t p_u32() { return bit() ? static_cast<uint32_t>(bits(32)) : 0; }
    int32_t p_i32() { return bit() ? static_cast<int32_t>(static_cast<uint32_t>(bits(32))) : 0; }
    std::vector<MailGuid> p_guids() {
        std::vector<MailGuid> out;
        if (!bit()) return out;
        const auto n = bits(16);
        if (n > MailCodec::kMaxGuidsPerRequest) throw std::invalid_argument("too many mail guids in one request");
        for (uint64_t i = 0; i < n; ++i) out.push_back(guid());
        return out;
    }
    void finish() const {
        if (pos != end) throw std::invalid_argument("mail parameters: bits left over");
    }
};

template <typename Read>
auto read_all(const uint8_t* data, size_t end, size_t pos, Read&& read)
    -> std::optional<decltype(read(std::declval<Reader&>()))> {
    try {
        if (pos > end) return std::nullopt;
        Reader in{data, end, pos};
        auto out = read(in);
        in.finish();
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ---- writing ----

void put_guid(BunchWriter& out, const MailGuid& guid) {
    for (const auto word : guid) out.write_uint32(word);
}

void p_guid(RpcParameterWriter& w, const MailGuid& guid) {
    if (guid == MailGuid{}) w.skipped();
    else w.structure([&](BunchWriter& out) { put_guid(out, guid); });
}

void p_u32(RpcParameterWriter& w, uint32_t value) {
    if (value == 0) w.skipped();
    else w.structure([&](BunchWriter& out) { out.write_uint32(value); });
}

void p_i32(RpcParameterWriter& w, int32_t value) {
    if (value == 0) w.skipped();
    else w.int32(value);
}

void p_guids(RpcParameterWriter& w, const std::vector<MailGuid>& guids) {
    if (guids.empty()) w.skipped();
    else w.array(guids, [](BunchWriter& out, const MailGuid& guid) { put_guid(out, guid); });
}

void put_i64(BunchWriter& out, int64_t value) { out.write_uint64(static_cast<uint64_t>(value)); }

void put_localized(BunchWriter& out, const MailLocalizedWire& text) {
    if (text.format_args.size() > 0xFFFF) throw std::invalid_argument("mail: too many format arguments");
    ChatMessageCodec::write_fstring(out, text.table);
    ChatMessageCodec::write_fstring(out, text.key);
    out.write_uint16(static_cast<uint16_t>(text.format_args.size()));
    for (const auto& [key, value] : text.format_args) {
        ChatMessageCodec::write_fstring(out, key);
        ChatMessageCodec::write_fstring(out, value);
    }
    out.write_uint16(0);  // LookupArgs: none
}

void put_header(BunchWriter& out, const MailHeaderWire& h) {
    put_guid(out, h.mail);
    ChatMessageCodec::write_fstring(out, h.sender);
    ChatMessageCodec::write_fstring(out, h.title);
    put_localized(out, h.localized_title);
    out.write_uint32(h.has_attachments);
    out.write_uint32(h.flags);
    put_i64(out, h.expires_ms);
    put_i64(out, h.issued_ms);
}

MailHeaderWire read_header(Reader& in) {
    MailHeaderWire h;
    h.mail = in.guid();
    h.sender = in.fstring();
    h.title = in.fstring();
    h.localized_title = in.localized();
    h.has_attachments = static_cast<uint32_t>(in.bits(32));
    h.flags = static_cast<uint32_t>(in.bits(32));
    h.expires_ms = static_cast<int64_t>(in.bits(64));
    h.issued_ms = static_cast<int64_t>(in.bits(64));
    return h;
}

void put_item(BunchWriter& out, const std::optional<PlainItemWireState>& item) {
    if (!item) {
        out.write_bit(0);
        return;
    }
    const auto bits = ItemInstanceCodec::encode_plain(*item);  // its present bit first
    out.write_bit_range(bits.data(), 0, bits.bit_pos());
}

void put_mail(BunchWriter& out, const MailDataWire& m) {
    if (m.items.size() > 0xFFFF || m.currency.size() > 0xFFFF) throw std::invalid_argument("mail: too many attachments");
    put_guid(out, m.id);
    put_guid(out, m.player);
    put_guid(out, m.global);
    ChatMessageCodec::write_fstring(out, m.world_id);
    out.write_uint8(m.status);
    out.write_uint32(m.flags);
    put_i64(out, m.issued_ms);
    put_i64(out, m.expires_ms);
    put_i64(out, m.node);  // NodeId is written here, before Sender, though it sits at +0x110 in memory (SEEN code)
    ChatMessageCodec::write_fstring(out, m.sender);
    ChatMessageCodec::write_fstring(out, m.message.title);
    put_localized(out, m.message.localized_title);
    ChatMessageCodec::write_fstring(out, m.message.body);
    put_localized(out, m.message.localized_message);
    out.write_uint32(m.message.system);
    out.write_uint32(static_cast<uint32_t>(m.items.size()));
    for (const auto& item : m.items) {
        put_item(out, item.item);
        out.write_uint32(item.claimed);
    }
    out.write_uint32(static_cast<uint32_t>(m.currency.size()));
    for (const auto& entry : m.currency) {
        out.write_uint64(entry.tier);
        out.write_uint64(entry.type_id);
        out.write_uint64(entry.value);
    }
    out.write_uint32(m.currency_claimed);
    out.write_int32(m.version);
}

MailDataWire read_mail(Reader& in) {
    MailDataWire m;
    m.id = in.guid();
    m.player = in.guid();
    m.global = in.guid();
    m.world_id = in.fstring();
    m.status = static_cast<uint8_t>(in.bits(8));
    m.flags = static_cast<uint32_t>(in.bits(32));
    m.issued_ms = static_cast<int64_t>(in.bits(64));
    m.expires_ms = static_cast<int64_t>(in.bits(64));
    m.node = static_cast<int64_t>(in.bits(64));
    m.sender = in.fstring();
    m.message.title = in.fstring();
    m.message.localized_title = in.localized();
    m.message.body = in.fstring();
    m.message.localized_message = in.localized();
    m.message.system = static_cast<uint32_t>(in.bits(32));
    const auto items = in.bits(32);
    if (items > 64) throw std::invalid_argument("too many attached items");
    for (uint64_t i = 0; i < items; ++i) {
        MailItemWire item;
        if (in.end <= in.pos) throw std::invalid_argument("mail item truncated");
        size_t at = in.pos;
        const bool present = ue5::read_bits(in.data, (in.end + 7) / 8, at, 1) != 0;
        if (present) {
            item.item = ItemInstanceCodec::decode_plain(in.data, in.end, in.pos);
            if (!item.item) throw std::invalid_argument("an attached item decode_plain refuses");
        } else {
            in.bits(1);
        }
        item.claimed = static_cast<uint32_t>(in.bits(32));
        m.items.push_back(std::move(item));
    }
    const auto entries = in.bits(32);
    if (entries > 16) throw std::invalid_argument("too many currency entries");
    for (uint64_t i = 0; i < entries; ++i) {
        MailCurrencyWire entry;
        entry.tier = in.bits(64);
        entry.type_id = in.bits(64);
        entry.value = in.bits(64);
        m.currency.push_back(entry);
    }
    m.currency_claimed = static_cast<uint32_t>(in.bits(32));
    m.version = static_cast<int32_t>(static_cast<uint32_t>(in.bits(32)));
    return m;
}

// An object reference inside a C>S content block (net/rpc/content_block_walk.h read_object_reference): the 128-bit GUID; the
// default GUID (ObjectId 1) carries an export record, its flags then its outer, its path and its checksum. `path` and `outer`
// are the first record's.
void read_reference(Reader& in, MailComponentCall& call, int depth) {
    if (depth > 8) throw std::invalid_argument("an object reference nested too deep");
    FIntrepidNetworkGUID guid;
    guid.ObjectId = in.bits(64);
    guid.ServerId = static_cast<uint32_t>(in.bits(32));
    guid.Randomizer = static_cast<uint32_t>(in.bits(32));
    if (depth == 0) call.object = guid;
    else if (depth == 1) call.outer = guid.ObjectId;
    if (guid.ObjectId != 1) return;
    const auto flags = in.bits(8);
    if (!(flags & 1)) return;
    read_reference(in, call, depth + 1);
    auto path = in.fstring();
    if (flags & 4) in.bits(32);
    if (depth == 0) {
        call.by_path = true;
        call.path = std::move(path);
    }
}

}  // namespace

// ---- S>C -----------------------------------------------------------------------------------------------------------------

BunchWriter MailCodec::open_parameters(const MailGuid& mailbox) {
    BunchWriter out;
    RpcParameterWriter w(out);
    p_guid(w, mailbox);
    return out;
}

BunchWriter MailCodec::headers_parameters(const MailHeadersWire& list) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (list.headers.empty()) w.skipped();
    else w.array(list.headers, [](BunchWriter& b, const MailHeaderWire& h) { put_header(b, h); });
    if (list.version == 0) w.skipped();
    else w.int64(list.version);
    w.boolean(list.complete);
    return out;
}

std::vector<MailHeadersWire> MailCodec::header_chunks(const std::vector<MailHeaderWire>& headers, uint64_t version,
                                                      size_t per_chunk) {
    if (!per_chunk) throw std::invalid_argument("mail: a header chunk holds at least one header");
    std::vector<MailHeadersWire> out;
    for (size_t at = 0; at < headers.size(); at += per_chunk) {
        MailHeadersWire chunk;
        chunk.headers.assign(headers.begin() + static_cast<std::ptrdiff_t>(at),
                             headers.begin() + static_cast<std::ptrdiff_t>(std::min(headers.size(), at + per_chunk)));
        chunk.version = version;
        out.push_back(std::move(chunk));
    }
    if (out.empty()) out.push_back(MailHeadersWire{{}, version, false});
    out.back().complete = true;
    return out;
}

BunchWriter MailCodec::claim_currency_parameters(const MailGuid& mail) {
    BunchWriter out;
    RpcParameterWriter w(out);
    p_guid(w, mail);
    return out;
}

BunchWriter MailCodec::claim_item_parameters(const MailGuid& mail, int32_t index) {
    BunchWriter out;
    RpcParameterWriter w(out);
    p_guid(w, mail);
    p_i32(w, index);
    return out;
}

BunchWriter MailCodec::mail_data_parameters(const MailDataWire& mail) {
    BunchWriter out;
    RpcParameterWriter w(out);
    w.structure([&](BunchWriter& b) { put_mail(b, mail); });
    return out;
}

BunchWriter MailCodec::status_parameters(const MailGuid& mail, uint32_t status) {
    BunchWriter out;
    RpcParameterWriter w(out);
    p_guid(w, mail);
    p_u32(w, status);
    return out;
}

BunchWriter MailCodec::unread_properties(int32_t count) {
    BunchWriter out;
    out.write_bit(0);  // the rep layout's leading bit, 0 in all 12 captured blocks
    out.write_sip(kUnreadHandle);
    out.write_int32(count);
    out.write_sip(0);  // end of the properties
    return out;
}

BunchWriter MailCodec::component_block(const FIntrepidNetworkGUID& component, uint32_t field, const BunchWriter& parameters) {
    if (field >= kFieldBound) throw std::invalid_argument("mail: a field past the SocialComponent's bound");
    BunchWriter payload;
    payload.write_serialize_int(field, kFieldBound);
    payload.write_sip(parameters.bit_pos());
    payload.write_bit_range(parameters.data(), 0, parameters.bit_pos());
    BunchWriter out;
    out.write_bit(0);  // no rep layout: an RPC
    out.write_bit(0);  // addressed to a subobject
    write_intrepid_guid(out, component);
    out.write_bit(1);  // stably named
    out.write_sip(payload.bit_pos());
    out.write_bit_range(payload.data(), 0, payload.bit_pos());
    return out;
}

BunchWriter MailCodec::unread_block(const FIntrepidNetworkGUID& component, int32_t count) {
    return write_subobject_rep_layout_block(component, unread_properties(count));
}

// ---- C>S -----------------------------------------------------------------------------------------------------------------

std::optional<MailComponentCall> MailCodec::read_call(const uint8_t* data, size_t end, size_t pos) {
    try {
        Reader in{data, end, pos};
        if (in.bit() || in.bit()) return std::nullopt;  // a rep layout stream, or the actor's own block
        MailComponentCall call;
        read_reference(in, call, 0);
        const auto payload_bits = in.sip();
        const auto payload_start = in.pos;
        if (payload_bits > end - payload_start) return std::nullopt;
        const size_t payload_end = payload_start + static_cast<size_t>(payload_bits);
        Reader inner{data, payload_end, payload_start};
        call.field = inner.serialize_int(kFieldBound);
        call.parameter_bits = static_cast<size_t>(inner.sip());
        call.parameters_pos = inner.pos;
        if (call.parameter_bits > payload_end - inner.pos) return std::nullopt;
        return call;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<MailRequestWire> MailCodec::read_request(uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    if (!is_request_field(field)) return std::nullopt;
    return read_all(data, end, pos, [field](Reader& in) {
        MailRequestWire r;
        r.field = field;
        r.mailbox = in.p_guid();
        switch (field) {
        case kServerBulkUpdateMailStatus:
            r.mails = in.p_guids();
            r.status = in.p_u32();
            break;
        case kServerClaimAllMail: r.mails = in.p_guids(); break;
        case kServerClaimMailCurrency:
        case kServerGetMailData: r.mail = in.p_guid(); break;
        case kServerClaimMailItem:
            r.mail = in.p_guid();
            r.index = in.p_i32();
            break;
        case kServerRefreshMailHeaders: break;
        case kServerUpdateMailStatus:
            r.mail = in.p_guid();
            r.status = in.p_u32();
            break;
        default: throw std::invalid_argument("not a mail request");
        }
        return r;
    });
}

BunchWriter MailCodec::request_parameters(const MailRequestWire& r) {
    if (!is_request_field(r.field)) throw std::invalid_argument("mail: not a request field");
    BunchWriter out;
    RpcParameterWriter w(out);
    p_guid(w, r.mailbox);
    switch (r.field) {
    case kServerBulkUpdateMailStatus:
        p_guids(w, r.mails);
        p_u32(w, r.status);
        break;
    case kServerClaimAllMail: p_guids(w, r.mails); break;
    case kServerClaimMailCurrency:
    case kServerGetMailData: p_guid(w, r.mail); break;
    case kServerClaimMailItem:
        p_guid(w, r.mail);
        p_i32(w, r.index);
        break;
    case kServerRefreshMailHeaders: break;
    case kServerUpdateMailStatus:
        p_guid(w, r.mail);
        p_u32(w, r.status);
        break;
    default: break;
    }
    return out;
}

std::optional<MailGuid> MailCodec::read_open(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) { return in.p_guid(); });
}

std::optional<MailHeadersWire> MailCodec::read_headers(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) {
        MailHeadersWire list;
        if (in.bit()) {
            const auto n = in.bits(16);
            for (uint64_t i = 0; i < n; ++i) list.headers.push_back(read_header(in));
        }
        list.version = in.bit() ? in.bits(64) : 0;
        list.complete = in.bit();
        return list;
    });
}

std::optional<MailDataWire> MailCodec::read_mail_data(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) {
        if (!in.bit()) throw std::invalid_argument("a 8 at its default: no mail");
        return read_mail(in);
    });
}

std::optional<MailGuid> MailCodec::read_claim_currency(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) { return in.p_guid(); });
}

std::optional<std::pair<MailGuid, int32_t>> MailCodec::read_claim_item(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) {
        auto mail = in.p_guid();
        return std::make_pair(mail, in.p_i32());
    });
}

std::optional<std::pair<MailGuid, uint32_t>> MailCodec::read_status(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) {
        auto mail = in.p_guid();
        return std::make_pair(mail, in.p_u32());
    });
}

std::optional<int32_t> MailCodec::read_unread(const uint8_t* data, size_t end, size_t pos) {
    return read_all(data, end, pos, [](Reader& in) {
        if (in.bit() || in.sip() != kUnreadHandle) throw std::invalid_argument("not a NumUnreadMail block");
        const auto count = static_cast<int32_t>(static_cast<uint32_t>(in.bits(32)));
        if (in.sip() != 0) throw std::invalid_argument("a NumUnreadMail block with more properties");
        return count;
    });
}

}  // namespace aoc::protocol::emit
