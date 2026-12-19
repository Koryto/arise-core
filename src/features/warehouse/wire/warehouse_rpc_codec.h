#pragma once
// The warehouse RPCs (docs/warehouse.md, section 2), from two protocol observations
// (pcaps/wire fixture-main/ui_menues_inventory_management and transport_crates, "storage" flows). Fixtures:
// src/protocol/tools/captured_warehouse_*.{bin,json}, written by design generator,
// held bit for bit in test_warehouse_rpc_codec.
//
// Parameter rule: RpcParameterWriter (protocol/emit/rpc_parameters.h). FWarehouseId (client type layout)
// is one struct parameter: a present bit, then its leaves, [u3 EWarehouseArea][i64 AreaRecordGuid]. Enum widths are the bits
// of the enum's _MAX value (EWarehouseArea MAX 5 -> 3, EStorageAccessConfig MAX 33 -> 6, EResourceStorageType MAX 3 -> 2,
// EWarehouseError MAX 12 -> 4: client type layout, 1199, 2221, 6957), each confirmed by a capture except the error.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// FWarehouseId. Area 1 = EWarehouseArea::Node (1012 f141: area 1, Kal Torhum's city-node record). Area 2 =
/// EWarehouseArea::Freehold (client type layout): the client's own 814 named {2, estate} at a freehold's chest
/// (docs/freeholds.md:768-770, probe 2026-10-14). A 239 or a 206 for it is INFERRED, in no capture; the id's area is three
/// bits wide either way, so the codec below needs no change for it.
struct WarehouseId {
    uint8_t area = 1;
    int64_t record = 0;
    bool operator==(const WarehouseId&) const = default;
};

/// ServerVisitWarehouse (1012, C>S) and ClientOpenWarehouseWindow (206, S>C): the same parameter list
/// (FWarehouseId, EStorageAccessConfig; client type layout and :11289). 1012 f141 is captured with
/// cfg 7 (GlobalItems|NodeMaterials|NodeCrates); 206 never is, its bits are the 1012's by that list.
struct WarehouseVisit {
    WarehouseId id;
    uint8_t access_config = 0;
};

/// PlayerCharacter::ServerFetchWarehouse (158): FWarehouseId, EResourceStorageType (omitted when General), config.
struct WarehouseFetch {
    WarehouseId id;
    uint8_t storage_type = 0;
    uint8_t access_config = 0;
};

/// AoCPlayerController::ServerSpecializeWarehouseContainer (941, GameSystemsPlugin_parameters.hpp:20381-20387): the SWTD record the tab becomes, the tab's
/// ResourceStorageComponentIndex (omitted = 0; the client's own default is -1) and its EResourceStorageType (omitted = General).
struct WarehouseSpecialize {
    int64_t record = 0;
    int32_t index = 0;
    uint8_t storage_type = 0;
};

struct WarehouseCostWire {
    int64_t currency = 0;  // an FCurrencyDefId's record guid
    double value = 0;      // whole units (5.0 Gold)
};
/// FWarehouseItemChunkSummary / FWarehouseMaterialTabSummary (client type layout, :22705).
struct WarehouseSummaryEntry {
    int64_t record = 0;
    bool available = false;
    std::vector<WarehouseCostWire> costs;
};
/// FWarehouseSummary (client type layout), the parameter of ClientReceiveWarehouseSummary (239).
struct WarehouseSummary {
    WarehouseId id;
    int64_t resource_def = 0;
    int64_t crate_def = 0;
    std::vector<WarehouseSummaryEntry> item_chunks, material_tabs, crate_tabs;
};

class WarehouseRpcCodec {
public:
    // AoCPlayerController functions, net_function_table.inc line + 27 (docs/classnetcache-field-index.md); the test
    // checks each against the generated table. Captured: 1012, 814, 239, 754, 755, 440 (f188 of put_crate). Not captured: 206.
    static constexpr uint32_t kOpenWindow = 206;       // ClientOpenWarehouseWindow (S>C)
    static constexpr uint32_t kReceiveSummary = 239;   // ClientReceiveWarehouseSummary (S>C)
    static constexpr uint32_t kCloseWarehouse = 440;   // ServerCloseWarehouse (C>S)
    static constexpr uint32_t kPurchaseChunk = 754;    // ServerPurchaseWarehouseStorageItemChunk (C>S)
    static constexpr uint32_t kPurchaseTab = 755;      // ServerPurchaseWarehouseStorageMaterialTab (C>S)
    static constexpr uint32_t kRequestSummary = 814;   // ServerRequestWarehouseSummary (C>S)
    static constexpr uint32_t kVisit = 1012;           // ServerVisitWarehouse (C>S)
    // PlayerCharacter functions (pawn channel), net_function_table.inc line - 918.
    static constexpr uint32_t kReportError = 110;      // ClientReportWarehouseError (S>C, never captured)
    static constexpr uint32_t kFetchWarehouse = 158;   // ServerFetchWarehouse (C>S)
    static constexpr uint32_t kSpecialize = 941;       // ServerSpecializeWarehouseContainer (C>S), net_function_table.inc:914 + 27 (the controller offset of the 206..1012 above)
    static constexpr uint32_t kRequestStorageData = 177;  // ServerRequestStorageData (C>S): [1][guid128]

    // The cost currency's FCurrencyDefId carries a second i64 after its guid, the same in all 14 captured 239s
    // (aoc_inventory_move_crate_to_warehouse_storage f150, ...): the Currency design type id, also
    // design/warehouses.json "types" of the live export.
    static constexpr uint64_t kCurrencyDefType = 0x031b614702f93f9cULL;

    // EStorageAccessConfig bits (client type layout), the 6-bit config of the 206, the 1012 and the 158.
    static constexpr uint8_t kAccessGlobalItems = 1;
    static constexpr uint8_t kAccessNodeMaterials = 2;
    static constexpr uint8_t kAccessNodeCrates = 4;
    static constexpr uint8_t kAccessFreeholdMaterials = 8;
    static constexpr uint8_t kAccessFreeholdCrates = 16;
    // The config of the storage chest's own ActionResponse (Freehold_OpenStorageChest): GlobalItems | FreeholdMaterials. Not
    // inferred: docs/freeholds.md:768-770 names it, and the probe 2026-10-14 sent it with a node id and the window worked (:773-779).
    static constexpr uint8_t kFreeholdChestAccess = kAccessGlobalItems | kAccessFreeholdMaterials;

    // S>C
    static BunchWriter open_window(const WarehouseVisit& v);
    static BunchWriter summary(const WarehouseSummary& s);
    static BunchWriter report_error(uint8_t error);  // EWarehouseError, 4 bits

    // C>S and 239 read back. Never throw; a truncated payload is nullopt, an omitted parameter its default.
    static std::optional<WarehouseVisit> read_visit(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<WarehouseId> read_summary_request(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<WarehouseFetch> read_fetch(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<WarehouseSpecialize> read_specialize(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<int64_t> read_purchase(const uint8_t* data, size_t bit_count, size_t pos);  // 754 and 755
    static std::optional<WarehouseSummary> read_summary(const uint8_t* data, size_t bit_count, size_t pos);
};

}  // namespace aoc::protocol::emit
