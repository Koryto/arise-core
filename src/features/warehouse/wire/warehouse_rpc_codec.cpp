#include "features/warehouse/wire/warehouse_rpc_codec.h"

#include <cstring>
#include <stdexcept>

namespace aoc::protocol::emit {

namespace {
constexpr int kAreaBits = 3;     // EWarehouseArea, client type layout (MAX 5)
constexpr int kConfigBits = 6;   // EStorageAccessConfig, :1185 (MAX 33); 1012 f141 is 75 bits
constexpr int kStorageBits = 2;  // EResourceStorageType, :2221 (MAX 3); 158 f130 is 78 bits
constexpr int kErrorBits = 4;    // EWarehouseError, :6957 (MAX 12)

void write_id_leaves(BunchWriter& b, const WarehouseId& id) {
    b.write_bits(id.area, kAreaBits);
    b.write_uint64(static_cast<uint64_t>(id.record));
}
WarehouseId read_id_leaves(RpcParameterReader& in) {
    WarehouseId id;
    id.area = static_cast<uint8_t>(in.leaf(kAreaBits));
    id.record = static_cast<int64_t>(in.leaf(64));
    return id;
}
// A struct parameter that is the default (all zero) is omitted; Area 0 is Unknown.
bool is_default(const WarehouseId& id) { return id.area == 0 && id.record == 0; }

void write_id(RpcParameterWriter& w, const WarehouseId& id) {
    if (is_default(id)) w.skipped();
    else w.structure([&](BunchWriter& b) { write_id_leaves(b, id); });
}
WarehouseId read_id(RpcParameterReader& in) {
    return in.present() ? read_id_leaves(in) : WarehouseId{0, 0};
}
void write_small(RpcParameterWriter& w, uint8_t value, int bits) {
    if (value == 0) w.skipped();
    else w.structure([&](BunchWriter& b) { b.write_bits(value, bits); });
}
uint8_t read_small(RpcParameterReader& in, int bits) {
    return in.present() ? static_cast<uint8_t>(in.leaf(bits)) : 0;
}

// An array of summary entries: raw u16 count, then per element
// [i64 record][u32 bIsAvailable][u32 cost count]{[i64 currency][i64 type][f64 value]}.
// Layout as captured (aoc_inventory_move_crate_to_warehouse_storage f150, 6068 bits, all 14 samples).
void write_entries(BunchWriter& b, const std::vector<WarehouseSummaryEntry>& entries) {
    if (entries.size() > 0xFFFF) throw std::invalid_argument("warehouse summary: too many entries");
    b.write_uint16(static_cast<uint16_t>(entries.size()));
    for (const auto& e : entries) {
        b.write_uint64(static_cast<uint64_t>(e.record));
        b.write_uint32(e.available ? 1 : 0);
        b.write_uint32(static_cast<uint32_t>(e.costs.size()));
        for (const auto& c : e.costs) {
            b.write_uint64(static_cast<uint64_t>(c.currency));
            b.write_uint64(WarehouseRpcCodec::kCurrencyDefType);
            b.write_double(c.value);
        }
    }
}
constexpr uint32_t kMaxCosts = 16;  // sanity bound for a hostile reader; the captured maps hold one
std::vector<WarehouseSummaryEntry> read_entries(RpcParameterReader& in) {
    std::vector<WarehouseSummaryEntry> out;
    const auto count = in.leaf(16);
    for (uint64_t i = 0; i < count; ++i) {
        WarehouseSummaryEntry e;
        e.record = static_cast<int64_t>(in.leaf(64));
        e.available = in.leaf(32) != 0;
        const auto costs = in.leaf(32);
        if (costs > kMaxCosts) throw std::invalid_argument("warehouse summary: cost count");
        for (uint64_t j = 0; j < costs; ++j) {
            WarehouseCostWire c;
            c.currency = static_cast<int64_t>(in.leaf(64));
            (void)in.leaf(64);  // the currency design type
            const auto bits = in.leaf(64);
            std::memcpy(&c.value, &bits, sizeof c.value);
            e.costs.push_back(c);
        }
        out.push_back(std::move(e));
    }
    return out;
}
}  // namespace

BunchWriter WarehouseRpcCodec::open_window(const WarehouseVisit& v) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_id(w, v.id);
    write_small(w, v.access_config, kConfigBits);
    return out;
}

BunchWriter WarehouseRpcCodec::summary(const WarehouseSummary& s) {
    BunchWriter out;
    out.write_bit(1);  // the one struct parameter, always written (f150 bit 0)
    write_id_leaves(out, s.id);
    out.write_uint64(static_cast<uint64_t>(s.resource_def));
    out.write_uint64(static_cast<uint64_t>(s.crate_def));
    write_entries(out, s.item_chunks);
    write_entries(out, s.material_tabs);
    write_entries(out, s.crate_tabs);
    return out;
}

BunchWriter WarehouseRpcCodec::report_error(uint8_t error) {
    BunchWriter out;
    RpcParameterWriter w(out);
    // ponytail: an enum parameter's wire form is by the SDK's width rule, not captured; General (0) is skipped.
    write_small(w, error, kErrorBits);
    return out;
}

std::optional<WarehouseVisit> WarehouseRpcCodec::read_visit(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        WarehouseVisit v;
        v.id = read_id(in);
        v.access_config = read_small(in, kConfigBits);
        return v;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarehouseId> WarehouseRpcCodec::read_summary_request(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        return read_id(in);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarehouseFetch> WarehouseRpcCodec::read_fetch(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        WarehouseFetch f;
        f.id = read_id(in);
        f.storage_type = read_small(in, kStorageBits);
        f.access_config = read_small(in, kConfigBits);
        return f;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarehouseSpecialize> WarehouseRpcCodec::read_specialize(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        WarehouseSpecialize s;
        s.record = static_cast<int64_t>(in.int64().value_or(0));
        s.index = in.int32().value_or(0);
        s.storage_type = read_small(in, kStorageBits);
        return s;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<int64_t> WarehouseRpcCodec::read_purchase(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        return static_cast<int64_t>(in.int64().value_or(0));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarehouseSummary> WarehouseRpcCodec::read_summary(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        WarehouseSummary s;
        if (!in.present()) return s;
        s.id = read_id_leaves(in);
        s.resource_def = static_cast<int64_t>(in.leaf(64));
        s.crate_def = static_cast<int64_t>(in.leaf(64));
        s.item_chunks = read_entries(in);
        s.material_tabs = read_entries(in);
        s.crate_tabs = read_entries(in);
        return s;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
