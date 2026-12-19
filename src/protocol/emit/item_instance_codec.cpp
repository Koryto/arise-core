// Holds the bodies moved out of item_instance_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/item_instance_codec.h"

#include "items/item_locks.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/wire/ue5_primitives.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

namespace aoc::protocol::emit {

namespace {
struct BitReader {
    const uint8_t* data;
    size_t bit_count;
    size_t& pos;
    uint64_t bits(int n) {
        if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("Item instance truncated");
        return ue5::read_bits(data, (bit_count + 7) / 8, pos, n);
    }
    bool bit() { return bits(1) != 0; }
    uint32_t u32() { return static_cast<uint32_t>(bits(32)); }
    uint64_t u64() { return bits(64); }
    uint64_t sip() {
        if (pos + 8 > bit_count) throw std::invalid_argument("Item instance truncated");
        return ue5::read_sip(data, (bit_count + 7) / 8, pos);
    }
    std::string guid_hex() {
        const uint32_t a = u32(), b = u32(), c = u32(), d = u32();  // wire order
        return GuidHex::format({a, b, c, d});
    }
};
}  // namespace


PlainItemWireState ItemInstanceCodec::from_owned(const items::ItemInstance& item) {
    if(!item.creation) throw std::invalid_argument("Owned item has no creation state");
    item.creation->validate();
    PlainItemWireState wire;wire.instance=item;wire.quantity=item.quantity;wire.quality=item.creation->quality;
    wire.durability=item.creation->durability;wire.creation_time=item.creation->creation_time;
    wire.enchantment=item.enchantment;
    // A sport-fishing crate's FishLength and FishWeight (docs/sport-fishing.md).
    // Server-only tags (>= kServerOnlyCustomDataMin, e.g. Corrupted-drop return block) never go on the wire.
    for(const auto& [type,content]:item.custom_data)
        if(items::is_wire_custom_data(type)) wire.custom_data.push_back({type,content});
    // A dead mount's item while its self-revive lock runs (items/item_locks.h): its LockExpiration and the death as
    // its SynchronizedTimestamp, as retail's InterServerReceivePersistedMountData writes them (protocol-ref-protocol-ref).
    // Every delivery of the item comes through here, so the bag keeps its "Reviving" overlay through a move, a
    // re-delivery and a relog.
    auto& locks=items::ItemLocks::instance();
    if(!locks.empty())
        if(const auto words=CharacterGuidCodec::parse(item.id)) {
            const auto now=std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            if(const auto lock=locks.running(*words,now)) {
                wire.lock_expiration=lock->expiration;
                wire.synchronized_time=static_cast<double>(lock->synchronized);
            }
        }
    return wire;
}

BunchWriter ItemInstanceCodec::encode_plain(const PlainItemWireState& item) {
    const auto guid=CharacterGuidCodec::parse(item.instance.id);
    if (!guid || !item.instance.variant.item_id || item.instance.variant.variation_id ||
        !item.quantity || item.quantity>INT32_MAX || item.quality>INT32_MAX ||
        item.enchantment>INT32_MAX || item.tempering>INT32_MAX ||
        !std::isfinite(item.durability) || item.durability<0 ||
        !std::isfinite(item.synchronized_time) || item.synchronized_time<0)
        throw std::invalid_argument("Unsupported plain item wire state");
    std::array<uint32_t,4> crate{};
    uint64_t node=0;
    if (item.instance.crate) {
        node=item.instance.crate->node_purchased_from;
        if (!item.instance.crate->crate_guid.empty()) {
            const auto words=CharacterGuidCodec::parse(item.instance.crate->crate_guid);
            if (!words) throw std::invalid_argument("Unsupported crate GUID");
            crate=*words;
        }
    }
    for (const auto& entry:item.custom_data)
        for (const unsigned char c:entry.content)
            if (c>=0x80) throw std::invalid_argument("Custom item data must be ASCII");
    // The PersistedStats count is 6 bits on the wire: 63 is the most it says.
    if (item.persisted_stats.size()>63) throw std::invalid_argument("Too many persisted stats");
    for (const auto& [stat,value]:item.persisted_stats)
        if (!std::isfinite(value)) throw std::invalid_argument("Persisted stat is not a number");
    BunchWriter out;
    auto write_guid=[&] {for (auto word:*guid) out.write_uint32(word);};
    auto write_crate=[&] {for (auto word:crate) out.write_uint32(word);};
    out.write_bit(1);
    out.write_uint64(item.instance.variant.item_id);
    out.write_sip(item.quantity);out.write_sip(item.quality);
    out.write_sip(item.enchantment);out.write_sip(item.tempering);
    out.write_uint32(0); // SocketedGems TArray count.
    out.write_float(item.durability);
    out.write_uint32(0); // Archive bool bIsStolen, first copy (32 bits).
    write_guid();out.write_uint64(item.creation_time);write_crate(); // CrateGuid, first copy.
    out.write_bit(0); // bIsStolen, second copy (SerializeBits).
    write_guid();out.write_uint64(item.creation_time);
    out.write_uint64(node); // NodeGuidPurchasedFrom, this copy alone.
    write_crate(); // CrateGuid again.
    out.write_uint64(static_cast<uint64_t>(item.lock_expiration)); // LockExpiration, an int64.
    // PersistedStats: the count in SerializeBits, BSR(0x3d)+1 = 6, then each
    // [u64 stat id][float] (the dead Wolf, captured_item_dead_wolf_tank0203_pkt219).
    out.write_bits(static_cast<uint32_t>(item.persisted_stats.size()),6);
    for (const auto& [stat,value]:item.persisted_stats) {
        out.write_uint64(stat);
        out.write_float(value);
    }
    out.write_uint32(0); // PersistedCooldowns TArray count.
    out.write_uint32(static_cast<uint32_t>(item.custom_data.size())); // PersistedItemInstanceCustomData.
    for (const auto& entry:item.custom_data) {
        out.write_uint8(entry.type);
        if (entry.content.empty()) out.write_int32(0); // an empty FString is its length alone
        else out.write_fstring_ansi(entry.content);
    }
    out.write_double(item.synchronized_time);
    return out;
}

// Moved out of ItemStorageEventCodec::read_item; the layout is encode_plain's.
// A traded item's origin -- CrateGuid, in both copies, and NodeGuidPurchasedFrom
// -- is kept on `instance.crate` (absent when both are zero), and a fish
// crate's custom data on `custom_data` (captured_trade_crate_add_fish_pkt309).
std::optional<PlainItemWireState> ItemInstanceCodec::decode_plain(const uint8_t* data, size_t bit_count, size_t& pos) {
    BitReader in{data, bit_count, pos};
    if (!in.bit()) return std::nullopt;
    PlainItemWireState item;
    item.instance.variant.item_id = in.u64();
    item.quantity = static_cast<uint32_t>(in.sip());
    item.quality = static_cast<uint32_t>(in.sip());
    item.enchantment = static_cast<uint32_t>(in.sip());
    item.tempering = static_cast<uint32_t>(in.sip());
    if (in.u32() != 0) throw std::invalid_argument("Socketed gems are not supported");
    item.durability = std::bit_cast<float>(in.u32());
    (void)in.u32(); // bIsStolen, 32-bit archive bool copy
    const auto guid = in.guid_hex();
    item.creation_time = in.u64();
    const auto crate = in.guid_hex(); // CrateGuid, first copy ("" for none)
    (void)in.bit(); // bIsStolen, second copy
    const auto guid_again = in.guid_hex();
    const auto created_again = in.u64();
    const auto node = in.u64(); // NodeGuidPurchasedFrom
    const auto crate_again = in.guid_hex();
    // LockExpiration, kept: a dead mount's item carries one, and the client's copy keeps it after the lock is over (the
    // retail Wolf's was six days old, captured_item_dead_wolf_tank0203_pkt219), so an item offered or moved with it is
    // written again as it came.
    item.lock_expiration = static_cast<int64_t>(in.u64());
    if (in.bits(6) != 0) throw std::invalid_argument("Persisted stats are not supported");
    if (in.u32() != 0) throw std::invalid_argument("Persisted cooldowns are not supported");
    const auto custom = in.u32();
    if (custom > 16) throw std::invalid_argument("Too much custom item data");
    for (uint32_t i = 0; i < custom; ++i) {
        PlainItemWireState::CustomData entry;
        entry.type = static_cast<uint8_t>(in.bits(8));
        entry.content = ChatMessageCodec::read_fstring(data, bit_count, pos);
        item.custom_data.push_back(std::move(entry));
    }
    item.synchronized_time = std::bit_cast<double>(in.u64());
    if (guid != guid_again || item.creation_time != created_again || crate != crate_again)
        throw std::invalid_argument("Item instance copies disagree");
    item.instance.id = guid;
    item.instance.enchantment = item.enchantment;
    item.instance.creation = items::ItemCreationState{item.quality, item.durability, item.creation_time};
    if (!crate.empty() || node) item.instance.crate = items::CrateOrigin{crate, node};
    return item;
}

}  // namespace aoc::protocol::emit
