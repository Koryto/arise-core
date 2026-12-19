#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {
// CL439850 FItemStorageEvent (native NetSerialize protocol-ref): the parameter
// of the client's ServerRequestStorageEvent and of the server's
// ClientReceiveStorageEvent. Layout evidence: docs/storage-events-wire.md.
struct StorageSlotReference {
    uint32_t slot = 0;
    uint32_t quantity = 0;
    std::string instance_id; // 32 lowercase hex characters, empty for an empty slot
    bool operator==(const StorageSlotReference&) const = default;
};
struct StorageEventContainerWire {
    FIntrepidNetworkGUID storage;             // the UItemStorageComponent's NetGUID
    std::vector<StorageSlotReference> slots;  // hidden 24-byte slot references
    uint8_t status = 14;                      // EItemStorageErrors; 14 (NumErrors) = unset
};
// The loot toast ClientReceiveStorageEvent optionally carries after ItemData:
// the "Acquired ..." line at the bottom right when an item arrives, the
// "Removed ..." one when it leaves. One block for every toast this server
// sends -- gathering's grants (origin/develop's AcquiredCalloutWire, merged
// in here), trades, crafts, vendors, glint and corpse loot -- bit for bit
// against reference wire vector (docs/gathering-wire.md
// "Loot toast (236 acquired block)") and six more retail events in
// test_item_storage_event_codec. `text` is the whole formatted FString
// (`ItemStorageEventCodec::loot_text`), written twice. `quantity` is
// ItemAssociated's own: the amount added or removed, which for a merge onto
// an existing stack is less than ItemData's post-merge total
// (docs/storage-events-wire.md "Reply events"; ~40 decoded retail toasts
// agree). For a fresh grant the two are equal.
struct LootCalloutWire {
    // ECalloutType::Loot, "Acquired" (every Add toast captured,
    // client type layout), and ::Loot_Removed, "Removed"
    // (captured_trade_crate_remove_coa_sell_pkt308).
    static constexpr uint8_t kLoot = 6, kLootRemoved = 16;
    // Unverified: whether this i32 is PointSize. 38 decoded retail toasts
    // across 5 captures, Add or Remove, agree on it and on every other
    // constant in the block (FText 0/0xFF/0, the two zero runs, EChatCategory
    // 141) -- docs/gathering-wire.md "Loot toast".
    static constexpr int32_t kUnknownI32 = 36;
    // EChatCategory::ITEM_REWARD_INFO, client type layout.
    static constexpr uint8_t kChatCategory = 141;

    std::string text;
    uint8_t type = kLoot;   // ECalloutType (client type layout), a whole byte here
    uint32_t quantity = 0;  // ItemAssociated's quantity: the added (or removed) delta, not ItemData's total
    uint64_t ticks = 0;     // FDateTime ticks, the send time
};
struct ItemStorageEventWire {
    uint8_t event_type = 2;                   // EItemStorageEventType, 2 = Move
    StorageEventContainerWire source;
    std::optional<PlainItemWireState> item;   // FItemInstance ItemData
    std::optional<LootCalloutWire> loot;      // the optional loot toast
    std::string instigating_client;           // FGuid as 32 hex characters
    // The FGuids after the instigator's two empty arrays (the third optional
    // u32 is their count): a crafted item's Add carries one, the
    // ClientTransactionId of the 943 ServerStartCraft that made it
    // (design generator craft_236_add_crate_slot53_
    // {coa_pkt1123,tank170313_pkt520,lumber_pkt991}, and
    // reference wire vector, docs/crafting-wire.md:
    // [u32 0][u32 0][u32 1][FGuid], the GUID the craft's 943 sent). Every
    // other event captured sends the count 0. 32 hex characters each; the
    // zero guid is "" (GuidHex). origin/develop's single `transaction_id`
    // is this list's one entry.
    std::vector<std::string> transaction_ids;
    std::vector<StorageEventContainerWire> targets;
};

class ItemStorageEventCodec {
public:
    static constexpr uint8_t kStatusUnset = 14;
    enum class EventType : uint8_t { Add = 0, Remove = 1, Move = 2, Fill = 3, Swap = 4 };

    // Retail's loot-toast style names, indexed by ItemDefinitionCatalog::rarity's
    // tier (0=Common .. 6=Artifact) -- the item's own quality curve, not a hand
    // range (docs/gathering-wire.md "Loot toast"). Captures evidence Common
    // through Legendary only; Artifact is the SDK enum's own name
    // (client type layout), unverified against a capture.
    // ItemDefinitionCatalog::rarity already clamps its result into [0, 6];
    // the table clamps too, so a tier out of range is Artifact, never a read
    // past the end.
    static const char* rarity_style(uint8_t rarity_tier);
    // The word the toast opens with, by its ECalloutType.
    static const char* loot_verb(uint8_t callout_type) {
        return callout_type == LootCalloutWire::kLootRemoved ? "Removed" : "Acquired";
    }
    // The toast's FString exactly as retail writes it, byte for byte:
    //
    //   <verb> <a id="Item" style="<style>" metaType="ItemLink" metaGUID="<record, decimal>"
    //   metaItemQuality="<quality>" metaEnchantLevel="0" metaTemperingPercent="0"
    //   metaDurability="<durability>" metaSockets=""> [<name>]</>
    //
    // A single item closes "]</>" (every crate and certificate captured:
    // captured_trade_crate_add_pickup_pkt225, ..._certificate_add_bonfire_pkt690,
    // ..._crate_remove_coa_sell_pkt308); a stack of several "] </>x<n>"
    // (captured_storage_event_acquired_pkt719, Oak Wood x2). origin/develop's
    // acquired_text wrote " </>x1" for a single item too; retail does not.
    // The durability is the item's own, a whole number in every capture (0
    // and 100); a fraction's rounding is not captured, and it is cut off here.
    static std::string loot_text(std::string_view verb, const std::string& style, uint64_t item_id, uint32_t quality,
                                 float durability, const std::string& display_name, uint32_t quantity) {
        const auto whole = std::isfinite(durability) && durability > 0 ? static_cast<long long>(durability) : 0LL;
        return std::string(verb) + " <a id=\"Item\" style=\"" + style + "\" metaType=\"ItemLink\" metaGUID=\"" +
               std::to_string(item_id) + "\" metaItemQuality=\"" + std::to_string(quality) +
               "\" metaEnchantLevel=\"0\" metaTemperingPercent=\"0\" metaDurability=\"" + std::to_string(whole) +
               "\" metaSockets=\"\"> [" + display_name + (quantity > 1 ? "] </>x" + std::to_string(quantity) : "]</>");
    }
    // The count an event moved: its first target's slot reference, else
    // ItemData's own quantity. For an Add onto a stack already held,
    // StorageEventReplies writes the stack's post-merge total in ItemData and
    // the share that joined it in the slot reference
    // (docs/storage-events-wire.md "Reply events"), and retail's toast says
    // the share -- the Seal of Valor's x11 and x9 onto one stack, in the
    // text's x<n> and in ItemAssociated (docs/gathering-wire.md "Loot
    // toast"). For a new stack, and a Remove that does not carry the whole
    // stack in ItemData (whole_stack_on_partial_remove), the two agree.
    static uint32_t moved_quantity(const ItemStorageEventWire& event) {
        if (!event.targets.empty() && !event.targets[0].slots.empty()) return event.targets[0].slots[0].quantity;
        return event.item ? event.item->quantity : 0;
    }

    // Decodes one RPC parameter payload starting at the Send bit; `pos`
    // advances to the end of the event. Throws on malformed or unsupported input.
    static ItemStorageEventWire decode(const uint8_t* data, size_t bit_count, size_t& pos);

    // Encodes the parameter payload (Send bit included) for ClientReceiveStorageEvent.
    static BunchWriter encode(const ItemStorageEventWire& event);

    // S>C controller 240 ClientRecieveBatchedStorageEvents (the client's own
    // spelling), net_function_table.inc:213 + 27: the events of a processing
    // claim, one batch a roll (docs/crafting.md 3.3 and C3,
    // docs/crafting-wire.md). A generic TArray parameter, so [1][u16 n] and
    // then each event's body exactly as 236 carries it after its Send bit
    // -- the 797 array shape; an empty batch is omitted (Send bit 0). Bit for
    // bit against design generator*,
    // xp/fixtures/rpc240_batched_storage_events_* and captured_loot_batch_240_*.bin.
    // Both names are the same field: playtest's and origin/develop's.
    static constexpr uint32_t kClientReceiveBatchedStorageEvents = 240;
    static constexpr uint32_t kBatchedField = kClientReceiveBatchedStorageEvents;
    static BunchWriter encode_batch(const std::vector<ItemStorageEventWire>& events);
    // The same events as several 240s, in order, when one would not `fit` (the caller's reliable payload cap,
    // ReliableActorFragments::kMaxPayloadBits): the run halved until each half fits, an event that does not fit alone
    // left alone for the send to refuse. One Add with its acquired toast is ~7.2 kbit (captured_loot_batch_240_*:
    // 7097-7241 bits a one-Add 240), so 37 of them pass the 262 144-bit cap: #1767's claim of 770 Grem Skin at 20 a
    // stack made 39, and its one 240 threw. No events: one empty batch, as encode_batch.
    template <class Fits>
    static std::vector<BunchWriter> encode_batches(const std::vector<ItemStorageEventWire>& events, const Fits& fits) {
        std::vector<BunchWriter> out;
        const auto pack = [&](const auto& self, size_t from, size_t to) -> void {
            auto batch = encode_batch({events.begin() + from, events.begin() + to});
            if (to - from <= 1 || fits(batch)) { out.push_back(std::move(batch)); return; }
            const size_t mid = from + (to - from) / 2;
            self(self, from, mid);
            self(self, mid, to);
        };
        pack(pack, 0, events.size());
        return out;
    }
    // 240 read back (the test's and a log's): throws on malformed input.
    static std::vector<ItemStorageEventWire> decode_batch(const uint8_t* data, size_t bit_count, size_t& pos) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos};
        std::vector<ItemStorageEventWire> events;
        if (!in.bit()) { pos = in.pos; return events; }
        const auto count = in.bits(16);
        if (count > 256) throw std::invalid_argument("Too many batched storage events");
        for (uint64_t i = 0; i < count; ++i) events.push_back(read_event_body(in));
        pos = in.pos;
        return events;
    }

    // The loot window's own RPCs (docs/mob-drops.md). Field numbers are the
    // controller's, from net/rpc/net_function_table.inc.
    static constexpr uint32_t kClientRemoveListenerFromStorage = 241;
    static constexpr uint32_t kServerCloseLoot = 439;
    static constexpr uint32_t kServerRequestLootStorageEvent = 796;
    static constexpr uint32_t kServerRequestLootStorageEvents = 797;

    // ServerRequestLootStorageEvents (field 797, C>S):
    // `[1 Send][u16 ArrayNum]` then `ArrayNum` elements back to back, each
    // the same FItemStorageEvent NetSerialize layout `decode` reads for one
    // event, but WITHOUT a per-element Send bit -- confirmed bit-exact
    // against reference wire vector (2 elements),
    // reference wire vector (8 elements, one carrying
    // two target containers), docs/gathering-wire.md "Loot piles across all
    // captures", and a corpse's take-all
    // (captured_mobloot_take_797_breakhold_pkt1925: a Breakhold Bandit's two
    // glint stacks, the client's own plan splitting the seven Dim Glint over
    // two bags). `pos` advances to the end of the array.
    //
    // The parameter omitted (Send bit 0) is an empty array, not a decode
    // failure -- the same "parameter still holds its default value" rule
    // every RPC on this wire follows (`rpc_parameters.h`): the client sends
    // that for a take with full bags (live, 2026-09-23: a 19-bit payload
    // with no events, previously logged as "Undecodable") and beside a 944
    // while an item waits for its roll
    // (captured_mobloot_take_797_empty_sower_pkt6612, 1 bit). `pos` still
    // advances past the Send bit.
    static std::vector<ItemStorageEventWire> decode_loot_request(const uint8_t* data, size_t bit_count, size_t& pos);

    // ClientRemoveListenerFromStorage (field 241, S>C):
    // `[1 Send][LootActor guid128]`, nothing else, 129 bits
    // (client type layout;
    // captured_loot_remove_listener_241_pkt177.meta.txt;
    // captured_mobloot_241_add_breakhold_pkt1936 [44,173)). Sent instead of a
    // 236 Remove for the last item taken out of a loot container, and it
    // closes the window (docs/gathering-wire.md "Loot piles across all
    // captures": pkt177's own element 1 gets a 241 where every other slot got
    // a 236 Remove).
    static BunchWriter encode_remove_listener(const FIntrepidNetworkGUID& loot_actor);

    // A world event's reward window (features/dynamic_events/README.md, M3; design generator/
    // reward_chest_claim.json). OpenStorage_Client (362, S>C, net_function_table.inc:335 + 27): `[1][Storage
    // guid128]`, 129 bits, sent in the packet of the 237 that fills the pawn's RewardStorageComponent, as its own
    // bunch (pkt140) -- the same shape as 241's. ServerRequestStorageEvents (809, C>S, :782 + 27): the window's Take
    // All, one Fill a stack from the reward storage, in the 797 array shape `decode_loot_request` reads (pkt210, two
    // Fills, no per-element Send bit).
    static constexpr uint32_t kOpenStorageClient = 362;
    static constexpr uint32_t kServerRequestStorageEvents = 809;
    static BunchWriter encode_open_storage(const FIntrepidNetworkGUID& storage) { return encode_remove_listener(storage); }

    // ServerCloseLoot (439, C>S): `[1][LootContainer guid128]`, the window
    // closed with items left in it (captured_mobloot_close_439_liffy_pkt4154).
    static std::optional<FIntrepidNetworkGUID> decode_close_loot(const uint8_t* data, size_t bit_count, size_t& pos) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos};
        if (!in.bit()) { pos = in.pos; return std::nullopt; }
        FIntrepidNetworkGUID container;
        container.ObjectId = in.u64();
        container.ServerId = in.u32();
        container.Randomizer = in.u32();
        pos = in.pos;
        return container;
    }

    // One FItemInstance through its NetSerialize (protocol-ref), presence bit
    // first: nothing when that bit is clear. For an FCraftItemState's
    // ItemRolls and FuelItems (protocol/emit/craft_state_codec.h). Throws on
    // malformed or unsupported input, as `decode` does.
    static std::optional<PlainItemWireState> decode_item(const uint8_t* data, size_t bit_count, size_t& pos) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos};
        auto item = read_item(in);
        pos = in.pos;
        return item;
    }

public:
    // `decode` accepts values `encode` refuses -- an all-zero
    // `InstigatingClient` (`write_guid_hex` throws for one, unlike an empty
    // string), or an `ItemData` `encode_plain` rejects (a zero instance
    // GUID, zero quantity/item_id, non-finite durability/time). None of
    // these come from the retail client, which only ever echoes its own
    // non-zero character GUID and items the server itself already encoded,
    // but a crafted one can send them. `handle_storage_event`
    // (game_server_inventory.inl) re-encodes a decoded event to answer a
    // refusal, so an unguarded `encode` there threw `std::invalid_argument`
    // straight out of the receive thread with nothing above it to catch it
    // (docs/open-defects.md, "A refused storage event could throw on
    // re-encode and crash the server"). This wraps that call so the
    // production call site and `test_item_storage_event_codec.cpp` share
    // one guard instead of the test only restating the asymmetry.
    static std::optional<BunchWriter> try_encode(const ItemStorageEventWire& event, std::string* error = nullptr) {
        try { return encode(event); }
        catch (const std::exception& ex) { if (error) *error = ex.what(); return std::nullopt; }
    }

    // ---- what a refusal and a log line say of a request ----

    /// EItemStorageErrors (client type layout): the status a refused request is answered with. The values EquipmentService::StorageError answers the player's own containers with, and
    /// the warehouse's, are the same numbers.
    enum class Status : uint8_t {
        Success = 0,
        Failed = 1,
        SlotLimitReached = 2,
        AccessDenied = 4,
        NoItemInSlot = 5,
        InvalidQuantity = 6,
        InvalidSlot = 7,
        InvalidItem = 10,
        InvalidContainer = 11,
        InvalidEvent = 12,
    };
    /// The status as a log line says it: its name, "unknown" for a number that is none of them.
    static const char* status_name(Status status);
    /// A refused request, answered the way every storage request this server refuses is (docs/storage-events-wire.md, "Errors are still answered with the request carrying the status"): the request
    /// itself with its source and every target marked with `status`. Nothing when the request cannot be written again (a crafted one: `try_encode`), and then `error`, when given, says why (try_encode's).
    static std::optional<BunchWriter> refusal(ItemStorageEventWire request, Status status, std::string* error = nullptr);
    /// Whether the client would carry out the echo of `request` as a removal -- a Remove, the client's delete --, so that a refused one must NOT be answered with `refusal`. The client's 236
    /// handler (protocol-ref -> protocol-ref -> protocol-ref) reads the event type and the target's slots and no status: it carries out an Add or a Remove and heals every other type by asking for
    /// the payload. An echoed Remove therefore takes the item out of the client's grid while the server keeps it (round 10: "the item vanishes from the UI but remains in the slot";
    /// docs/storage-events-wire.md, "A refused Remove"). Every caller of `refusal` asks this first and sends the named container's contents instead: the warehouse (whose
    /// AOC_WAREHOUSE_DELETE=off alone keeps the old echo), Pack Crates, the wagon's store and the carried containers. (An Add is the server's own event: the client builds none, and no
    /// capture has one.)
    static bool echo_would_remove(const ItemStorageEventWire& request) { return request.event_type == static_cast<uint8_t>(EventType::Remove); }
    /// The name of an EItemStorageEventType for a log line: "Add", "Remove", "Move", "Fill" or "Swap"; "unknown" for any other number.
    static const char* event_name(uint8_t type);
    /// A request as a log line tells it -- its type and both ends, the containers' ids and the slots they name -- so that a refusal can be read against what the client really sent.
    static std::string describe(const ItemStorageEventWire& event);

private:
    struct Reader {
        const uint8_t* data; size_t bytes; size_t bit_count; size_t pos;
        uint64_t bits(int n);
        bool bit() { return bits(1) != 0; }
        uint32_t u32() { return static_cast<uint32_t>(bits(32)); }
        uint64_t u64() { return bits(64); }
        uint64_t sip();
    };
    static std::string read_guid_hex(Reader& in);
    static void write_guid_hex(BunchWriter& out, const std::string& hex);
    static StorageEventContainerWire read_container(Reader& in);
    static void write_container(BunchWriter& out, const StorageEventContainerWire& container);
    // Mirror of ItemInstanceCodec::encode_plain; rejects payloads with arrays
    // this server does not model rather than skipping them
    // (ItemInstanceCodec::decode_plain). A traded item's origin -- CrateGuid,
    // in both copies, and NodeGuidPurchasedFrom -- is kept on
    // `instance.crate`, and a fish crate's custom data on `custom_data`.
    static std::optional<PlainItemWireState> read_item(Reader& in);
    // The optional loot toast, after the presence flag the caller has read
    // (pickup pkt225 bits [1297,6873); payload-relative bits [1265, 6457) of
    // reference wire vector, EventType following at 6457):
    //
    //   [u32 FText flags 0][u8 history 0xff][u32 no culture-invariant string]
    //   [FString text][96 zero bits][u8 ECalloutType][i32 36][u8 EChatCategory 141]
    //   [FString text, the same][104 zero bits][FItemInstance ItemAssociated]
    //   [320 zero bits][u64 FDateTime ticks]
    //
    // FStrings go through ChatMessageCodec, the same writer and reader every
    // other FString on this wire uses. ItemAssociated is ItemData with the
    // toast's own quantity (LootCalloutWire).
    static void write_loot(BunchWriter& out, const LootCalloutWire& loot, const PlainItemWireState& item);
    static LootCalloutWire read_loot(Reader& in);
    // The event body after the presence/Send bit -- shared by `decode` (one
    // event, its own leading Send bit), `decode_loot_request` and
    // `decode_batch` (whole arrays with no per-element Send bit at all).
    static ItemStorageEventWire read_event_body(Reader& in);
};
}
