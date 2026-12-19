#pragma once
// The guild storage traffic (docs/guilds.md "Guild storage traffic"; RESEARCH 2026-10-03-guilds section 3 and probe 7), decoded from two
// protocol observations under pcaps/wire fixture-main/ui_menues_inventory_management/ and held bit for bit by test_guild_storage_codec:
//
//   open_guild_storage.pcap                  the clerk's window: pawn 169 ServerOpenGuildStorage, guild 36 ServerRequestGuildStorageLedger, then the
//                                            pawn's 102 (item chunk), 104 (material tab), 103 (ledger) and the guild's 13 (tabs)
//   guild_storage_move_item_tab_1_location_* twelve moves of one item inside the item chunk: the controller's 810 and the guild's 11
//
// Fixtures: src/protocol/tools/captured_guild_storage_*.{bin,json}, written by design generator.
//
// Parameter rule: protocol/emit/rpc_parameters.h (a written bit per parameter, a bool only its value bit, an array a raw u16 count, a struct
// flattened into its leaves unless it has a native serializer). An enum is CeilLogTwo(_MAX + 1) bits, as everywhere on this wire.
//
// What the payloads are (all decoded to the last bit, "bit-exact" below):
//  * 102 FGuildItemStoragePersistentRecord = FStorageContainerData {u5 EItemLocation, u16 n, n x FStorageContainerItemData, i32 Revision} +
//    i64 WarehouseItemChunkRecordId, i32 NodeItemStorageComponentIndex, i32 MaximumItems, FGuid CharacterGuid, i64 FDateTime CreatedAt, FGuid GuildGuid.
//    A slot is {i32 Slot, FItemData2}: the PERSISTENCE form of an item (client type layout), not the FItemInstance of a 236:
//    i64 ItemRecord, i64 NodeGuidPurchasedFrom, i32 Quantity, Quality, EnchantmentLevel, TemperingValue, u16 SocketedGems, f32 Durability, FString
//    Guid (32 UPPERCASE hex digits), FString CreationTime ("YYYY.MM.DD-HH.MM.SS"), u1 bIsStolen, FGuid CrateGuid, i64 LockExpiration, u16 PersistedStats,
//    u16 PersistedItemInstanceCustomData, f64 SynchronizedTimestamp. Only the occupied slots are listed.
//  * 104 FGuildResourceStoragePersistentRecord = FWarehouseContainerPersistenceData {i64 MaterialTabRecordId, FGuid PlayerGuid, i32 MaxEquipmentSize} +
//    FStorageContainerData + i32 ResourceStorageComponentIndex, i64 SpecializedWarehouseTabDetailsRecordId, u2 EResourceStorageType, FWarehouseId
//    {u3, i64}, u1 bIsMemberStorage, i64 CreatedAt, FGuid GuildGuid.
//  * 103 [u1 HasPermission][u1 LegerAvailable][written][u16 n] n x FGuildStorageLedgerRow {FGuid Guild, FString PlayerName, FGuid Player, u2
//    Operation, i32 StorageComponentIndex, i64 AssociatedArea, FItemInstance (the 236's native form), i32 StorageComponentSlot, FString Timestamp}.
//  * 13 TArray<FWarehouseId>; 169 [written][i64 node]; 36 no parameters.
//  * 810 ServerRequestStorageServiceEvent(FItemStorageEvent, FItemStorageServiceEvent): the 808's event with its two containers named by the
//    client's own local component ("GuildItemStorageComponent_2147391606": a NetGUID export, below), then the service event. 11 is the
//    service event alone, the answer.
//  * FItemStorageServiceEvent: [written][u3 EItemStorageEventType], two FStorageEventServiceContainer {FGuid OrgGuid, u5 SourceLocation, u16 n, n x
//    {i32 Slot, i32 Count, FGuid Instance}, u3 + i64 FWarehouseId, u4 EItemStorageErrors, i32 WarehouseSlot}, FItemInstance ItemData,
//    FItemInstance OptionalOtherItemInstance (each starts with its own present bit: one 0 bit for none), FGuid InstigatingClient,
//    u2 EItemStorageProcessingState (PlayerInitialized 0 in a request, ServiceProcessed 1 in the captured answer).
//
// A container the client names in the 808 half: a local, non-replicated component has an odd (static) ObjectId, which UE exports with its path:
// [u64 ObjectId = 1][u32 ServerId][u32 Randomizer][u8 export flags = 5: path + network checksum][the outer's FIntrepidNetworkGUID, here the guild
// component][FString path][u32 checksum], then the plain container tail [u32 n][n x {u32 slot, u32 quantity, FGuid}][u8 status]. DERIVED from
// the 24 captured containers (every one is that shape) and UE's InternalWriteObject; the rule "odd ObjectId means an export follows" is UE's.
#include "features/guilds/data/guild_storage_types.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// FGuildItemStoragePersistentRecord, the pawn's 102.
struct GuildItemChunkPayload {
    aoc::guilds::StorageSlots slots;
    int32_t revision = 0;
    int64_t chunk_record = 0;     // WarehouseItemChunkRecordId
    int32_t component_index = 0;
    int32_t maximum_items = 0;
    int64_t created_at = 0;       // FDateTime ticks; 0 in the capture
    aoc::guilds::Guid guild{};
    bool operator==(const GuildItemChunkPayload&) const = default;
};

/// FGuildResourceStoragePersistentRecord, the pawn's 104.
struct GuildMaterialTabPayload {
    aoc::guilds::StorageSlots slots;
    int32_t revision = 0;
    int64_t tab_record = 0;       // MaterialTabRecordId
    int32_t component_index = 0;
    int64_t specialized_record = 0;
    uint8_t storage_type = 0;     // EResourceStorageType: General 0
    uint8_t area = 1;             // FWarehouseId.Area: Node 1
    int64_t node = 0;             // FWarehouseId.AreaRecordGuid
    bool member_storage = false;
    int64_t created_at = 0;
    aoc::guilds::Guid guild{};
    bool operator==(const GuildMaterialTabPayload&) const = default;
};

/// The pawn's 103: whether the viewer may read the ledger, and its rows.
struct GuildLedgerPayload {
    bool has_permission = false;
    bool available = false;
    aoc::guilds::Guid guild{};   // every row's GuildGuid
    std::vector<aoc::guilds::LedgerEntry> rows;
    bool operator==(const GuildLedgerPayload&) const = default;
};

/// One of the service event's two containers (FStorageEventServiceContainer).
struct GuildServiceContainer {
    aoc::guilds::Guid org{};     // the guild's guid for a guild container
    uint8_t location = 0;        // EItemLocation
    std::vector<StorageSlotReference> slots;
    uint8_t area = 0;            // FWarehouseId, unset (0, 0) in every capture
    int64_t node = 0;
    uint8_t status = 14;         // EItemStorageErrors: 14 (NumErrors) in the request, 0 (Success) in the answer
    int32_t warehouse_slot = 0;
};

/// FItemStorageServiceEvent, the parameter of 11 and the second one of 810.
struct GuildServiceEvent {
    uint8_t type = 2;            // EItemStorageEventType: Move 2 in every capture
    GuildServiceContainer source, target;
    std::optional<PlainItemWireState> item;
    std::optional<PlainItemWireState> other;
    std::string instigating_client;  // the character's id (32 hex digits), "" for the zero guid
    uint8_t processing_state = 0;    // EItemStorageProcessingState: PlayerInitialized 0
};

/// What a decoded 810 holds: the service event, and the paths the client named its two components by (the 808 half), for the log.
struct GuildStorageRequest {
    GuildServiceEvent service;
    std::vector<std::string> named;  // the export paths of the 808 half, in order; "" for a container named by a plain NetGUID
};

class GuildStorageCodec {
public:
    // Pawn functions (net_function_table.inc line - 918; test_guild_storage_codec checks them against the generated table).
    static constexpr uint32_t kReceiveItemPayload = 102, kReceiveLedger = 103, kReceiveResourcePayload = 104, kResetGuildStorage = 111,
                              kCloseGuildStorage = 153, kOpenGuildResourceStorage = 168, kOpenGuildStorage = 169;
    // AAoCPlayerController (line + 27): ServerRequestStorageServiceEvent.
    static constexpr uint32_t kRequestStorageServiceEvent = 810;
    /// FDateTime ticks of 1970-01-01 (0001-01-01 is tick 0, 100 ns each).
    static constexpr uint64_t kUnixEpochTicks = 621355968000000000ULL;

    // S>C parameters. A parameter that cannot be written (an item without creation state, an id that is not 32 hex digits) throws.
    /// 102. Bit-exact: captured_guild_storage_item_payload_102 (99559 bits, 89 items).
    static BunchWriter item_payload(const GuildItemChunkPayload& payload);
    /// 104. Bit-exact: captured_guild_storage_resource_payload_104 (46269 bits, 41 items).
    static BunchWriter resource_payload(const GuildMaterialTabPayload& payload);
    /// 103. Bit-exact: captured_guild_storage_ledger_103 (178211 bits, 100 rows).
    static BunchWriter ledger(const GuildLedgerPayload& payload);
    /// 13, the guild component's: TArray<FWarehouseId>. Bit-exact: captured_guild_storage_tabs_13 (84 bits).
    static BunchWriter tabs(const std::vector<std::pair<uint8_t, int64_t>>& warehouses);
    /// 11: the service event. Bit-exact: the twelve captured answers.
    static BunchWriter service_event(const GuildServiceEvent& event);

    // Readers: nullopt for anything truncated, unsupported or not in the shape above. They are what the tests decode the captures with.
    static std::optional<GuildItemChunkPayload> read_item_payload(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<GuildMaterialTabPayload> read_resource_payload(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<GuildLedgerPayload> read_ledger(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<std::vector<std::pair<uint8_t, int64_t>>> read_tabs(const uint8_t* data, size_t bit_count, size_t pos);
    /// 169 ServerOpenGuildStorage(i64 NodeGuid): the node record. Captured: captured_guild_storage_open_169 (65 bits).
    static std::optional<int64_t> read_open(const uint8_t* data, size_t bit_count, size_t pos);
    /// 168 ServerOpenGuildResourceStorage(int64 NodeRecordGuid) (client type layout,
    /// APlayerCharacter_ServerOpenGuildResourceStorage, 0x8 bytes): one int64 like the 169's, so the same [written][i64 node], 65 bits.
    static std::optional<int64_t> read_open_resource(const uint8_t* data, size_t bit_count, size_t pos) { return read_open(data, bit_count, pos); }
    /// 11, and the second half of 810.
    static std::optional<GuildServiceEvent> read_service_event(const uint8_t* data, size_t bit_count, size_t pos);
    /// 810: both parameters. Captured: twelve moves (5224 bits each).
    static std::optional<GuildStorageRequest> read_request(const uint8_t* data, size_t bit_count, size_t pos);

    /// Whether the item can be written as a slot of 102 / 104 and as a ledger row: it has its creation state (from 1970 on), no variation and an instance id
    /// of 32 digits. A deposit refuses an item this says no to, so a stored item can always be sent.
    static bool storable(const aoc::items::ItemInstance& item);

    /// "YYYY.MM.DD-HH.MM.SS" (UTC, FDateTime::ToString's "%Y.%m.%d-%H.%M.%S") for unix seconds, and back; nullopt for text of another shape.
    static std::string timestamp_text(int64_t unix_seconds);
    static std::optional<int64_t> timestamp_seconds(const std::string& text);
};

}  // namespace aoc::protocol::emit
