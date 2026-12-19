#include "features/guilds/wire/guild_storage_codec.h"

#include "features/guilds/wire/guild_cursor.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <bit>
#include <cstdio>

namespace aoc::protocol::emit {

using aoc::guilds::Guid;
using aoc::guilds::LedgerEntry;
using aoc::guilds::LedgerOperation;
using aoc::guilds::StorageSlots;

namespace {

// ---- bit widths: CeilLogTwo(_MAX + 1) of the enum (client type layout), each confirmed by the captures ----
constexpr int kLocationBits = 5;        // EItemLocation _MAX 25: captured 21 and 22 in 102 and 104, 21 in 11
constexpr int kEventTypeBits = 3;       // EItemStorageEventType _MAX 6: captured Move (2) in 11
constexpr int kStatusBits = 4;          // EItemStorageErrors _MAX 15: captured 14 (810) and 0 (11)
constexpr int kAreaBits = 3;            // EWarehouseArea _MAX 5 (docs/warehouse.md): captured Node (1) in 13 and 104
constexpr int kStorageTypeBits = 2;     // EResourceStorageType _MAX 3: captured General (0) in 104
constexpr int kProcessingStateBits = 2; // EItemStorageProcessingState _MAX 2: CeilLogTwo(3) = 2, captured 0 in 11
constexpr int kLedgerOperationBits = 2; // EGuildStorageLedgerOperation _MAX 2: CeilLogTwo(_MAX + 1) = 2, captured in the 100 rows of 103

[[noreturn]] void refuse(const char* what) { throw std::invalid_argument(what); }

std::string upper_hex(const std::string& id) {
    const auto words = CharacterGuidCodec::parse(id);
    if (!words) refuse("a guild storage item needs a 32-digit instance id");
    return GuidHex::format_upper(*words);
}

void write_guid(BunchWriter& out, const Guid& guid) {
    for (const auto word : guid) out.write_uint32(word);
}
void write_guid_text(BunchWriter& out, const std::string& id) {
    if (id.empty()) return write_guid(out, Guid{});
    const auto words = CharacterGuidCodec::parse(id);
    if (!words) refuse("not a 32-digit guid");
    write_guid(out, *words);
}

// ---- unix seconds <-> "YYYY.MM.DD-HH.MM.SS" (days from civil, H. Hinnant's algorithm) ----
int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

}  // namespace

std::string GuildStorageCodec::timestamp_text(int64_t unix_seconds) {
    int64_t days = unix_seconds / 86400, rest = unix_seconds % 86400;
    if (rest < 0) { rest += 86400; --days; }
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int64_t doe = days - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp + (mp < 10 ? 3 : -9);
    const int64_t year = yoe + era * 400 + (month <= 2);
    char text[32];
    std::snprintf(text, sizeof text, "%04lld.%02lld.%02lld-%02lld.%02lld.%02lld", static_cast<long long>(year),
                  static_cast<long long>(month), static_cast<long long>(day), static_cast<long long>(rest / 3600),
                  static_cast<long long>(rest % 3600 / 60), static_cast<long long>(rest % 60));
    return text;
}

std::optional<int64_t> GuildStorageCodec::timestamp_seconds(const std::string& text) {
    int y, mo, d, h, mi, s;
    char tail;
    if (std::sscanf(text.c_str(), "%4d.%2d.%2d-%2d.%2d.%2d%c", &y, &mo, &d, &h, &mi, &s, &tail) != 6) return std::nullopt;
    if (text.size() != 19 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 59) return std::nullopt;
    return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}

namespace {

// ---- FItemData2, the persistence form of one slot ----
void write_slot(BunchWriter& out, uint32_t slot, const aoc::items::ItemInstance& item) {
    if (!item.creation) refuse("a guild storage item needs its creation state");
    item.creation->validate();
    if (item.variant.variation_id || !item.variant.item_id || !item.quantity || item.quantity > INT32_MAX ||
        item.creation->quality > INT32_MAX || item.enchantment > INT32_MAX ||
        item.creation->creation_time < GuildStorageCodec::kUnixEpochTicks)
        refuse("unsupported guild storage item");
    const int64_t creation_seconds = static_cast<int64_t>((item.creation->creation_time - GuildStorageCodec::kUnixEpochTicks) / 10000000ULL);
    out.write_int32(static_cast<int32_t>(slot));
    out.write_uint64(item.variant.item_id);                                 // ItemRecord
    out.write_uint64(item.crate ? item.crate->node_purchased_from : 0);    // NodeGuidPurchasedFrom
    out.write_int32(static_cast<int32_t>(item.quantity));
    out.write_int32(static_cast<int32_t>(item.creation->quality));
    out.write_int32(static_cast<int32_t>(item.enchantment));                // EnchantmentLevel
    out.write_int32(0);                                                     // TemperingValue
    out.write_uint16(0);                                                    // SocketedGems: count 0
    out.write_float(item.creation->durability);
    ChatMessageCodec::write_fstring(out, upper_hex(item.id));               // Guid
    ChatMessageCodec::write_fstring(out, GuildStorageCodec::timestamp_text(creation_seconds));  // CreationTime
    out.write_bit(0);                                                       // bIsStolen
    write_guid_text(out, item.crate ? item.crate->crate_guid : std::string());  // CrateGuid
    out.write_uint64(0);                                                    // LockExpiration
    out.write_uint16(0);                                                    // PersistedStats: count 0
    out.write_uint16(0);                                                    // PersistedItemInstanceCustomData: count 0
    out.write_double(0.0);                                                  // SynchronizedTimestamp
}

std::pair<uint32_t, aoc::items::ItemInstance> read_slot(GuildCursor& in) {
    aoc::items::ItemInstance item;
    const auto slot = static_cast<int32_t>(in.bits(32));
    if (slot < 0) refuse("negative slot");
    item.variant.item_id = in.bits(64);
    const auto node = in.bits(64);
    const auto quantity = static_cast<int32_t>(in.bits(32));
    const auto quality = static_cast<int32_t>(in.bits(32));
    if (quantity <= 0 || quality < 0) refuse("bad quantity or quality");
    const auto enchantment = static_cast<int32_t>(in.bits(32));
    if (enchantment < 0) refuse("negative enchantment");
    if (in.bits(32) != 0) refuse("tempering is not modelled");
    if (in.bits(16) != 0) refuse("socketed gems are not modelled");
    const auto durability = std::bit_cast<float>(static_cast<uint32_t>(in.bits(32)));
    const auto guid = in.fstring();
    const auto created = in.fstring();
    if (in.bit()) refuse("stolen items are not modelled");
    const auto crate = in.guid();
    if (in.bits(64) != 0) refuse("lock expirations are not modelled");
    if (in.bits(16) != 0 || in.bits(16) != 0) refuse("persisted stats and custom data are not modelled");
    if (in.bits(64) != 0) refuse("a synchronized timestamp is not modelled");
    const auto words = CharacterGuidCodec::parse(guid);
    const auto seconds = GuildStorageCodec::timestamp_seconds(created);
    if (!words || !seconds || guid != upper_hex(guid)) refuse("bad guid or creation time");
    item.id = GuidHex::format(*words);
    item.quantity = static_cast<uint32_t>(quantity);
    item.enchantment = static_cast<uint32_t>(enchantment);
    item.creation = aoc::items::ItemCreationState{static_cast<uint32_t>(quality), durability,
                                                  GuildStorageCodec::kUnixEpochTicks + static_cast<uint64_t>(*seconds) * 10000000ULL};
    if (node || crate != Guid{}) item.crate = aoc::items::CrateOrigin{GuidHex::format(crate), node};
    return {static_cast<uint32_t>(slot), std::move(item)};
}

// FStorageContainerData: {u5 location, u16 n, n slots, i32 revision}. The revision is the last leaf of the struct, written after the slots.
void write_container_data(BunchWriter& out, uint8_t location, const StorageSlots& slots, int32_t revision) {
    if (slots.size() > 0xFFFF) refuse("too many slots");
    out.write_bits(location, kLocationBits);
    out.write_uint16(static_cast<uint16_t>(slots.size()));
    for (const auto& [slot, item] : slots) write_slot(out, slot, item);
    out.write_int32(revision);
}

// The slot list and revision of FStorageContainerData; the location is checked by the caller.
StorageSlots read_container_data(GuildCursor& in, uint8_t expected_location, int32_t& revision) {
    if (in.bits(kLocationBits) != expected_location) refuse("not the expected container location");
    const auto count = in.count(in.bits(16), 8 * 32);
    StorageSlots slots;
    for (size_t i = 0; i < count; ++i) {
        auto [slot, item] = read_slot(in);
        if (!slots.emplace(slot, std::move(item)).second) refuse("a slot twice");
    }
    revision = static_cast<int32_t>(in.bits(32));
    return slots;
}

// A guild's own payloads send the whole struct as one written parameter.
template <typename Fn>
auto read_parameter(const uint8_t* data, size_t bit_count, size_t pos, Fn&& fn) -> decltype(fn(std::declval<GuildCursor&>())) {
    try {
        GuildCursor in{data, bit_count, pos};
        if (!in.present()) return std::nullopt;
        return fn(in);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ---- FItemInstance rows and service containers ----
void write_item(BunchWriter& out, const std::optional<PlainItemWireState>& item) {
    if (!item) return out.write_bit(0);
    const auto bits = ItemInstanceCodec::encode_plain(*item);
    out.write_bit_range(bits.data(), 0, bits.bit_pos());
}

std::optional<PlainItemWireState> read_item(GuildCursor& in) {
    return ItemInstanceCodec::decode_plain(in.data, in.bit_count, in.pos);
}

void write_slot_refs(BunchWriter& out, const std::vector<StorageSlotReference>& slots) {
    for (const auto& slot : slots) {
        out.write_int32(static_cast<int32_t>(slot.slot));
        out.write_int32(static_cast<int32_t>(slot.quantity));
        write_guid_text(out, slot.instance_id);
    }
}

void write_service_container(BunchWriter& out, const GuildServiceContainer& c) {
    if (c.slots.size() > 0xFFFF) refuse("too many slot references");
    write_guid(out, c.org);
    out.write_bits(c.location, kLocationBits);
    out.write_uint16(static_cast<uint16_t>(c.slots.size()));
    write_slot_refs(out, c.slots);
    out.write_bits(c.area, kAreaBits);
    out.write_uint64(static_cast<uint64_t>(c.node));
    out.write_bits(c.status, kStatusBits);
    out.write_int32(c.warehouse_slot);
}

GuildServiceContainer read_service_container(GuildCursor& in) {
    GuildServiceContainer c;
    c.org = in.guid();
    c.location = static_cast<uint8_t>(in.bits(kLocationBits));
    const auto count = in.count(in.bits(16), 192);
    for (size_t i = 0; i < count; ++i) {
        StorageSlotReference ref;
        ref.slot = static_cast<uint32_t>(in.bits(32));
        ref.quantity = static_cast<uint32_t>(in.bits(32));
        ref.instance_id = GuidHex::format(in.guid());
        c.slots.push_back(std::move(ref));
    }
    c.area = static_cast<uint8_t>(in.bits(kAreaBits));
    c.node = static_cast<int64_t>(in.bits(64));
    c.status = static_cast<uint8_t>(in.bits(kStatusBits));
    c.warehouse_slot = static_cast<int32_t>(in.bits(32));
    return c;
}

// The body of an FItemStorageServiceEvent after its written bit; shared by 11 and the second half of 810.
GuildServiceEvent read_service_body(GuildCursor& in) {
    GuildServiceEvent e;
    e.type = static_cast<uint8_t>(in.bits(kEventTypeBits));
    e.source = read_service_container(in);
    e.target = read_service_container(in);
    e.item = read_item(in);
    e.other = read_item(in);
    e.instigating_client = GuidHex::format(in.guid());
    e.processing_state = static_cast<uint8_t>(in.bits(kProcessingStateBits));
    return e;
}

}  // namespace

bool GuildStorageCodec::storable(const aoc::items::ItemInstance& item) {
    try {
        BunchWriter out;
        write_slot(out, 0, item);
        (void)ItemInstanceCodec::encode_plain(ItemInstanceCodec::from_owned(item));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

BunchWriter GuildStorageCodec::item_payload(const GuildItemChunkPayload& p) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& b) {
        write_container_data(b, aoc::guilds::kLocationGuildItemWarehouse, p.slots, p.revision);
        b.write_uint64(static_cast<uint64_t>(p.chunk_record));
        b.write_int32(p.component_index);
        b.write_int32(p.maximum_items);
        write_guid(b, Guid{});  // CharacterGuid: the guild's, not a character's
        b.write_uint64(static_cast<uint64_t>(p.created_at));
        write_guid(b, p.guild);
    });
    return out;
}

BunchWriter GuildStorageCodec::resource_payload(const GuildMaterialTabPayload& p) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& b) {
        b.write_uint64(static_cast<uint64_t>(p.tab_record));   // FWarehouseContainerPersistenceData
        write_guid(b, Guid{});                                  // PlayerGuid
        b.write_int32(0);                                       // MaxEquipmentSize
        write_container_data(b, aoc::guilds::kLocationGuildResourceWarehouse, p.slots, p.revision);
        b.write_int32(p.component_index);
        b.write_uint64(static_cast<uint64_t>(p.specialized_record));
        b.write_bits(p.storage_type, kStorageTypeBits);
        b.write_bits(p.area, kAreaBits);
        b.write_uint64(static_cast<uint64_t>(p.node));
        b.write_bit(p.member_storage);
        b.write_uint64(static_cast<uint64_t>(p.created_at));
        write_guid(b, p.guild);
    });
    return out;
}

BunchWriter GuildStorageCodec::ledger(const GuildLedgerPayload& p) {
    BunchWriter out;
    RpcParameterWriter w(out);
    w.boolean(p.has_permission);
    w.boolean(p.available);
    if (p.rows.empty()) { w.skipped(); return out; }  // an empty array is left unwritten (rpc_parameters.h)
    w.array(p.rows, [&](BunchWriter& b, const LedgerEntry& row) {
        write_guid(b, p.guild);
        ChatMessageCodec::write_fstring(b, row.player_name);
        write_guid_text(b, row.player_id);
        b.write_bits(static_cast<uint8_t>(row.operation), kLedgerOperationBits);
        b.write_int32(row.component_index);
        b.write_uint64(static_cast<uint64_t>(row.area));
        auto wire = ItemInstanceCodec::from_owned(row.item);
        wire.tempering = row.tempering;
        const auto item = ItemInstanceCodec::encode_plain(wire);
        b.write_bit_range(item.data(), 0, item.bit_pos());
        b.write_int32(row.slot);
        ChatMessageCodec::write_fstring(b, timestamp_text(row.at));
    });
    return out;
}

BunchWriter GuildStorageCodec::tabs(const std::vector<std::pair<uint8_t, int64_t>>& warehouses) {
    BunchWriter out;
    RpcParameterWriter(out).array(warehouses, [](BunchWriter& b, const std::pair<uint8_t, int64_t>& id) {
        b.write_bits(id.first, kAreaBits);
        b.write_uint64(static_cast<uint64_t>(id.second));
    });
    return out;
}

BunchWriter GuildStorageCodec::service_event(const GuildServiceEvent& e) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& b) {
        b.write_bits(e.type, kEventTypeBits);
        write_service_container(b, e.source);
        write_service_container(b, e.target);
        write_item(b, e.item);
        write_item(b, e.other);
        write_guid_text(b, e.instigating_client);
        b.write_bits(e.processing_state, kProcessingStateBits);
    });
    return out;
}

std::optional<GuildItemChunkPayload> GuildStorageCodec::read_item_payload(const uint8_t* data, size_t bit_count, size_t pos) {
    return read_parameter(data, bit_count, pos, [](GuildCursor& in) {
        GuildItemChunkPayload p;
        p.slots = read_container_data(in, aoc::guilds::kLocationGuildItemWarehouse, p.revision);
        p.chunk_record = static_cast<int64_t>(in.bits(64));
        p.component_index = static_cast<int32_t>(in.bits(32));
        p.maximum_items = static_cast<int32_t>(in.bits(32));
        if (in.guid() != Guid{}) refuse("a guild's chunk has no character");
        p.created_at = static_cast<int64_t>(in.bits(64));
        p.guild = in.guid();
        return std::optional(std::move(p));
    });
}

std::optional<GuildMaterialTabPayload> GuildStorageCodec::read_resource_payload(const uint8_t* data, size_t bit_count, size_t pos) {
    return read_parameter(data, bit_count, pos, [](GuildCursor& in) {
        GuildMaterialTabPayload p;
        p.tab_record = static_cast<int64_t>(in.bits(64));
        if (in.guid() != Guid{} || in.bits(32) != 0) refuse("a guild's tab has no player and no equipment size");
        p.slots = read_container_data(in, aoc::guilds::kLocationGuildResourceWarehouse, p.revision);
        p.component_index = static_cast<int32_t>(in.bits(32));
        p.specialized_record = static_cast<int64_t>(in.bits(64));
        p.storage_type = static_cast<uint8_t>(in.bits(kStorageTypeBits));
        p.area = static_cast<uint8_t>(in.bits(kAreaBits));
        p.node = static_cast<int64_t>(in.bits(64));
        p.member_storage = in.bit();
        p.created_at = static_cast<int64_t>(in.bits(64));
        p.guild = in.guid();
        return std::optional(std::move(p));
    });
}

std::optional<GuildLedgerPayload> GuildStorageCodec::read_ledger(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        GuildLedgerPayload p;
        p.has_permission = in.bit();
        p.available = in.bit();
        if (!in.present()) return p;
        const auto count = in.count(in.bits(16), 2 * 128 + 32 + 1 + 32 + 64 + 1096 + 32 + 32);
        for (size_t i = 0; i < count; ++i) {
            const auto guild = in.guid();
            if (i == 0) p.guild = guild;
            else if (guild != p.guild) refuse("a ledger of two guilds");
            LedgerEntry row;
            row.player_name = in.fstring();
            row.player_id = GuidHex::format(in.guid());
            row.operation = static_cast<LedgerOperation>(in.bits(kLedgerOperationBits));
            row.component_index = static_cast<int32_t>(in.bits(32));
            row.area = static_cast<int64_t>(in.bits(64));
            const auto item = read_item(in);
            if (!item) refuse("a ledger row without an item");
            row.item = item->instance;
            row.item.quantity = item->quantity;
            row.tempering = item->tempering;
            row.slot = static_cast<int32_t>(in.bits(32));
            const auto at = timestamp_seconds(in.fstring());
            if (!at) refuse("a ledger timestamp of another shape");
            row.at = *at;
            p.rows.push_back(std::move(row));
        }
        return p;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<std::pair<uint8_t, int64_t>>> GuildStorageCodec::read_tabs(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        std::vector<std::pair<uint8_t, int64_t>> out;
        if (!in.present()) return out;
        const auto count = in.count(in.bits(16), kAreaBits + 64);
        for (size_t i = 0; i < count; ++i) {
            const auto area = static_cast<uint8_t>(in.bits(kAreaBits));
            out.emplace_back(area, static_cast<int64_t>(in.bits(64)));
        }
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<int64_t> GuildStorageCodec::read_open(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        if (!in.present()) return std::nullopt;
        return static_cast<int64_t>(in.bits(64));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<GuildServiceEvent> GuildStorageCodec::read_service_event(const uint8_t* data, size_t bit_count, size_t pos) {
    return read_parameter(data, bit_count, pos, [](GuildCursor& in) { return std::optional(read_service_body(in)); });
}

std::optional<GuildStorageRequest> GuildStorageCodec::read_request(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        GuildCursor in{data, bit_count, pos};
        GuildStorageRequest request;
        if (!in.present()) return std::nullopt;
        // The 808 half (FItemStorageEvent, docs/storage-events-wire.md): read to find where the service event starts; only the paths are kept.
        const auto container = [&]() {
            const auto id = in.bits(64);
            (void)in.bits(32);  // ServerId
            (void)in.bits(32);  // Randomizer
            std::string path;
            if (id & 1) {       // a static ObjectId: UE exports the object with its path (see the header)
                const auto flags = in.bits(8);
                if (flags & ~uint64_t{5}) refuse("unknown export flags");
                if (flags & 1) {
                    (void)in.guid();  // the outer's FIntrepidNetworkGUID
                    path = in.fstring();
                    if (flags & 4) (void)in.bits(32);  // network checksum
                }
            }
            request.named.push_back(std::move(path));
            const auto count = in.count32(192);
            for (size_t i = 0; i < count; ++i) { (void)in.bits(64); (void)in.guid(); }
            (void)in.bits(8);  // status
        };
        container();
        (void)read_item(in);
        if (in.bits(32) != 0) refuse("a loot toast is not part of a guild storage request");
        (void)in.bits(8);   // EventType
        (void)in.guid();    // InstigatingClient
        if (in.bits(32) != 0 || in.bits(32) != 0) refuse("unsupported optional fields");
        const auto transactions = in.count32(128);
        for (size_t i = 0; i < transactions; ++i) (void)in.guid();
        const auto targets = in.count32(264);
        if (targets > 8) refuse("too many targets");
        for (size_t i = 0; i < targets; ++i) container();
        if (!in.present()) return std::nullopt;
        request.service = read_service_body(in);
        return request;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
