#pragma once
// Guild storage as the server keeps it (docs/guilds.md "Guild storage"): the items of a container by slot, one row of the ledger, and the
// constants of the retail traffic they are carried in. Plain values, no network and no database: the wire forms are
// features/guilds/wire/guild_storage_codec.h, the tables features/guilds/storage/guild_storage_store.h.
#include "features/guilds/data/guild_types.h"
#include "items/inventory.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace aoc::guilds {

/// One container's items by slot (the guild's item chunk or its material tab).
using StorageSlots = std::map<uint32_t, aoc::items::ItemInstance>;

/// EItemLocation values (client type layout, _MAX 25, so 5 bits on the wire: captured_guild_storage_item_payload_102 sends 21,
/// captured_guild_storage_resource_payload_104 sends 22). The carried locations are the ones the client names in a service event's source and
/// target container (client type layout FItemStorageServiceEvent: SourceLocation).
inline constexpr uint8_t kLocationBackpack = 3, kLocationResource0 = 11, kLocationResource1 = 12, kLocationResource2 = 13,
                         kLocationGuildItemWarehouse = 21, kLocationGuildResourceWarehouse = 22;

/// EGuildStorageLedgerOperation (client type layout, _MAX 2: two bits on the wire, CeilLogTwo(_MAX + 1); the 100 captured rows hold 0 and 1).
enum class LedgerOperation : uint8_t { Deposit = 0, Withdrawal = 1 };

/// The ledger holds the newest 100 rows: captured_guild_storage_ledger_103 (the 103 of open_guild_storage.pcap, pkt 186-209) carries exactly 100,
/// oldest first. That 100 is the cap, or the size the log had reached: one capture says nothing more.
inline constexpr size_t kLedgerCapacity = 100;

/// One row of the guild storage ledger (FGuildStorageLedgerRow, client type layout).
struct LedgerEntry {
    std::string player_name;
    std::string player_id;      // the character's id: its FGuid in 32 hex digits
    LedgerOperation operation = LedgerOperation::Deposit;
    uint64_t node = 0;            // the node record of the clerk the move was made at (stored; not on the wire)
    uint64_t container = 0;       // the item chunk's or material tab's record (stored; not on the wire)
    int32_t component_index = 0;  // StorageComponentIndex: the item chunk's / tab's index (0 for the guild's one); wire only
    int64_t area = 0;             // AssociatedArea: 0 in 97 captured rows, the node record (Joeva) in three: assumed to be the material tab's rows; wire only (the service fills it from `container`)
    aoc::items::ItemInstance item;
    uint32_t tempering = 0;     // the item's tempering, not yet modelled by ItemInstance; kept for captured ledger rows
    int32_t slot = 0;             // StorageComponentSlot
    int64_t at = 0;               // unix seconds; the wire carries "YYYY.MM.DD-HH.MM.SS" UTC
    bool operator==(const LedgerEntry&) const = default;
};

}  // namespace aoc::guilds
