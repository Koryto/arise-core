// Holds the bodies moved out of item_storage_event_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/item_storage_event_codec.h"

#include <array>
#include <bit>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

const char* ItemStorageEventCodec::rarity_style(uint8_t rarity_tier) {
        static constexpr std::array<const char*, 7> styles{
            "Item_Common", "Item_Uncommon", "Item_Rare", "Item_Heroic", "Item_Epic", "Item_Legendary", "Item_Artifact"};
        return styles[rarity_tier < styles.size() ? rarity_tier : styles.size() - 1];
}

ItemStorageEventWire ItemStorageEventCodec::decode(const uint8_t* data, size_t bit_count, size_t& pos) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos};
        if (!in.bit()) throw std::invalid_argument("Storage event parameter is not sent");
        auto event = read_event_body(in);
        pos = in.pos;
        return event;
}

std::vector<ItemStorageEventWire> ItemStorageEventCodec::decode_loot_request(const uint8_t* data, size_t bit_count, size_t& pos) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos};
        if (!in.bit()) { pos = in.pos; return {}; }
        const auto count = in.bits(16);
        if (count > 64) throw std::invalid_argument("Too many loot request events");
        std::vector<ItemStorageEventWire> events;
        events.reserve(count);
        for (uint64_t i = 0; i < count; ++i) events.push_back(read_event_body(in));
        pos = in.pos;
        return events;
}

BunchWriter ItemStorageEventCodec::encode_batch(const std::vector<ItemStorageEventWire>& events) {
    if (events.size() > 0xFFFF) throw std::invalid_argument("Too many storage events in a batch");
    BunchWriter out;
    if (events.empty()) { out.write_bit(0); return out; }
    out.write_bit(1);
    out.write_uint16(static_cast<uint16_t>(events.size()));
    for (const auto& event : events) {
        const auto body = encode(event);  // its leading Send bit is not part of an array element
        out.write_bit_range(body.data(), 1, body.bit_pos() - 1);
    }
    return out;
}

BunchWriter ItemStorageEventCodec::encode(const ItemStorageEventWire& event) {
        BunchWriter out;
        out.write_bit(1);
        write_container(out, event.source);
        if (event.item) {
            const auto item = ItemInstanceCodec::encode_plain(*event.item);
            out.write_bit_range(item.data(), 0, item.bit_pos());
        } else {
            out.write_bit(0);
        }
        // A presence flag: the loot toast follows when it is set.
        if (event.loot) {
            if (!event.item) throw std::invalid_argument("A loot toast without an ItemData to copy into ItemAssociated");
            out.write_uint32(1);
            write_loot(out, *event.loot, *event.item);
        } else {
            out.write_uint32(0);
        }
        out.write_uint8(event.event_type);
        write_guid_hex(out, event.instigating_client);
        for (int i = 0; i < 2; ++i) out.write_uint32(0);
        if (event.transaction_ids.size() > 8) throw std::invalid_argument("Too many storage event transaction ids");
        out.write_uint32(static_cast<uint32_t>(event.transaction_ids.size()));
        for (const auto& transaction : event.transaction_ids) write_guid_hex(out, transaction);
        out.write_uint32(static_cast<uint32_t>(event.targets.size()));
        for (const auto& target : event.targets) write_container(out, target);
        return out;
}

BunchWriter ItemStorageEventCodec::encode_remove_listener(const FIntrepidNetworkGUID& loot_actor) {
        BunchWriter out;
        out.write_bit(1);
        write_intrepid_guid(out, loot_actor);
        return out;
}

uint64_t ItemStorageEventCodec::Reader::bits(int n) {
            if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("Storage event truncated");
            return ue5::read_bits(data, bytes, pos, n);
}

uint64_t ItemStorageEventCodec::Reader::sip() {
            if (pos + 8 > bit_count) throw std::invalid_argument("Storage event truncated");
            return ue5::read_sip(data, bytes, pos);
}

std::string ItemStorageEventCodec::read_guid_hex(ItemStorageEventCodec::Reader& in) {
        const uint32_t a = in.u32(), b = in.u32(), c = in.u32(), d = in.u32();  // wire order
        return GuidHex::format({a, b, c, d});  // the zero guid is ""
}

void ItemStorageEventCodec::write_guid_hex(BunchWriter& out, const std::string& hex) { GuidHex::write(out, hex); }

StorageEventContainerWire ItemStorageEventCodec::read_container(ItemStorageEventCodec::Reader& in) {
        StorageEventContainerWire container;
        container.storage.ObjectId = in.u64();
        container.storage.ServerId = in.u32();
        container.storage.Randomizer = in.u32();
        const auto count = in.u32();
        // A slot reference is 192 bits (u32 Slot, u32 Quantity, FGuid); a count the rest of the payload cannot hold is
        // refused before any is read (the u32 above leaves pos <= bit_count). No fixed cap: the client plans a loot take
        // of Dull Glint x560 as 56 cells, 24 of them in one bag's container (Alfred's 796, live log 2026-11-30 18:49:49
        // UTC; #1756), which the old cap of 16 refused whole.
        if (count > (in.bit_count - in.pos) / 192) throw std::invalid_argument("Too many storage slot references");
        for (uint32_t i = 0; i < count; ++i) {
            StorageSlotReference reference;
            reference.slot = in.u32();
            reference.quantity = in.u32();
            reference.instance_id = read_guid_hex(in);
            container.slots.push_back(reference);
        }
        container.status = static_cast<uint8_t>(in.bits(8));
        return container;
}

void ItemStorageEventCodec::write_container(BunchWriter& out, const StorageEventContainerWire& container) {
        out.write_uint64(container.storage.ObjectId);
        out.write_uint32(container.storage.ServerId);
        out.write_uint32(container.storage.Randomizer);
        out.write_uint32(static_cast<uint32_t>(container.slots.size()));
        for (const auto& reference : container.slots) {
            out.write_uint32(reference.slot);
            out.write_uint32(reference.quantity);
            write_guid_hex(out, reference.instance_id);
        }
        out.write_uint8(container.status);
}

std::optional<PlainItemWireState> ItemStorageEventCodec::read_item(ItemStorageEventCodec::Reader& in) {
        return ItemInstanceCodec::decode_plain(in.data, in.bit_count, in.pos);
}

void ItemStorageEventCodec::write_loot(BunchWriter& out, const LootCalloutWire& loot, const PlainItemWireState& item) {
        out.write_uint32(0);   // FText flags
        out.write_uint8(0xff); // HistoryType: no history
        out.write_uint32(0);   // bHasCultureInvariantString
        ChatMessageCodec::write_fstring(out, loot.text);
        out.write_uint64(0); out.write_uint32(0); // 96 zero bits
        out.write_uint8(loot.type);
        out.write_int32(LootCalloutWire::kUnknownI32);
        out.write_uint8(LootCalloutWire::kChatCategory);
        ChatMessageCodec::write_fstring(out, loot.text); // an identical second copy
        out.write_uint64(0); out.write_uint32(0); out.write_uint8(0); // 104 zero bits
        auto item_associated = item;
        item_associated.quantity = loot.quantity;
        const auto associated = ItemInstanceCodec::encode_plain(item_associated);
        out.write_bit_range(associated.data(), 0, associated.bit_pos());
        for (int i = 0; i < 5; ++i) out.write_uint64(0); // 320 zero bits
        out.write_uint64(loot.ticks);
}

LootCalloutWire ItemStorageEventCodec::read_loot(ItemStorageEventCodec::Reader& in) {
        LootCalloutWire out;
        (void)in.bits(32); // FText flags
        (void)in.bits(8);  // HistoryType
        (void)in.bits(32); // bHasCultureInvariantString
        out.text = ChatMessageCodec::read_fstring(in.data, in.bit_count, in.pos);
        (void)in.bits(64); (void)in.bits(32); // 96 zero bits
        out.type = static_cast<uint8_t>(in.bits(8));  // ECalloutType: Loot 6 or Loot_Removed 16
        (void)in.bits(32); // i32
        (void)in.bits(8);  // EChatCategory
        (void)ChatMessageCodec::read_fstring(in.data, in.bit_count, in.pos); // identical copy, discarded
        (void)in.bits(64); (void)in.bits(32); (void)in.bits(8); // 104 zero bits
        const auto item_associated = read_item(in); // ItemAssociated: its own quantity is the added delta
        if (item_associated) out.quantity = item_associated->quantity;
        for (int i = 0; i < 5; ++i) (void)in.bits(64); // 320 zero bits
        out.ticks = in.u64();
        return out;
}

ItemStorageEventWire ItemStorageEventCodec::read_event_body(ItemStorageEventCodec::Reader& in) {
        ItemStorageEventWire event;
        event.source = read_container(in);
        event.item = read_item(in);
        if (in.u32() != 0) event.loot = read_loot(in);
        event.event_type = static_cast<uint8_t>(in.bits(8));
        event.instigating_client = read_guid_hex(in);
        for (int i = 0; i < 2; ++i)
            if (in.u32() != 0) throw std::invalid_argument("Storage event carries an unsupported optional field");
        const auto transactions = in.u32();
        if (transactions > 8) throw std::invalid_argument("Too many storage event transaction ids");
        for (uint32_t i = 0; i < transactions; ++i) event.transaction_ids.push_back(read_guid_hex(in));
        const auto targets = in.u32();
        if (targets > 8) throw std::invalid_argument("Too many storage event targets");
        for (uint32_t i = 0; i < targets; ++i) event.targets.push_back(read_container(in));
        return event;
}

namespace {

// One end of a request as the log prints it: the container's ids and the slots it names (their quantity and instance), what a live round reads to see what the client really sends.
std::string describe_end(const StorageEventContainerWire& end) {
    char head[96];
    std::snprintf(head, sizeof head, "container 0x%llx (server id %u, randomizer %u) slot ", static_cast<unsigned long long>(end.storage.ObjectId), end.storage.ServerId, end.storage.Randomizer);
    std::string slots;
    for (const auto& slot : end.slots) {
        if (!slots.empty()) slots += ", ";
        slots += std::to_string(slot.slot) + " (quantity " + std::to_string(slot.quantity) + ", instance " + (slot.instance_id.empty() ? std::string("none") : slot.instance_id) + ")";
    }
    return head + (slots.empty() ? std::string("none") : slots);
}

}  // namespace

const char* ItemStorageEventCodec::status_name(Status status) {
    switch (status) {
        case Status::Success: return "Success";
        case Status::Failed: return "Failed";
        case Status::SlotLimitReached: return "SlotLimitReached";
        case Status::AccessDenied: return "AccessDenied";
        case Status::NoItemInSlot: return "NoItemInSlot";
        case Status::InvalidQuantity: return "InvalidQuantity";
        case Status::InvalidSlot: return "InvalidSlot";
        case Status::InvalidItem: return "InvalidItem";
        case Status::InvalidContainer: return "InvalidContainer";
        case Status::InvalidEvent: return "InvalidEvent";
    }
    return "unknown";
}

std::optional<BunchWriter> ItemStorageEventCodec::refusal(ItemStorageEventWire request, Status status, std::string* error) {
    request.source.status = static_cast<uint8_t>(status);
    for (auto& target : request.targets) target.status = static_cast<uint8_t>(status);
    return try_encode(request, error);
}

const char* ItemStorageEventCodec::event_name(uint8_t type) {
    switch (static_cast<EventType>(type)) {
        case EventType::Add: return "Add";
        case EventType::Remove: return "Remove";
        case EventType::Move: return "Move";
        case EventType::Fill: return "Fill";
        case EventType::Swap: return "Swap";
    }
    return "unknown";
}

std::string ItemStorageEventCodec::describe(const ItemStorageEventWire& event) {
    std::string targets;
    for (const auto& target : event.targets) targets += (targets.empty() ? "" : "; ") + describe_end(target);
    return std::string("a ") + event_name(event.event_type) + " from " + describe_end(event.source) + " to " + (targets.empty() ? std::string("no container") : targets);
}

}  // namespace aoc::protocol::emit
