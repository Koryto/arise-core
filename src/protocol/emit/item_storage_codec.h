#pragma once
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <map>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {
// Narrow full-container snapshot for ordinary personal storage. Loot rules,
// impulses, weight limits and the override matrix remain empty; a resource
// bag additionally carries its grid as Dimension (docs/resource-bag-wire.md).
// Capacity and vector version must come from the caller's verified profile.
struct StorageDimension { double width = 0, height = 0; };
struct PlainStorageWireState {
    uint16_t capacity;
    std::map<uint32_t, PlainItemWireState> occupied_slots;
    std::string container_name;
    StorageDimension dimension{};
    std::vector<std::vector<int32_t>> override_matrix; // FTetrisColumn per grid column, for shaped bags
    // ClientReceiveLootStoragePayload (field 224) only: one ItemLootPermission
    // GUID, written on every slot (occupied or not) the same way
    // captured_loot_payload_pkt87.meta.txt's two occupied slots both carry it
    // -- a mob-loot container restricted to the instigating player alone,
    // until it opens up (docs/gathering-wire.md "Loot piles across all
    // captures"). Absent writes today's bCheckItemLootPermission=0/count=0
    // bits (every non-loot caller of `parameters`, unchanged).
    std::optional<std::array<uint32_t, 4>> loot_permission;
    // The permission per slot, which a creature's loot needs: its glint is
    // the killer's and everything else anyone's (docs/mob-drops.md;
    // captured_mobloot_payload_224_deer_pkt1558: Dim and Dull Glint
    // [bCheck 1][u16 1][killer], the Droppings [bCheck 0][u16 0]). A slot
    // named here takes this over `loot_permission`.
    std::map<uint32_t, std::array<uint32_t, 4>> slot_loot_permission;
    // bClientRetrieveOnly: false writes today's bit (every existing,
    // non-loot caller). captured_loot_payload_pkt87.meta.txt and
    // captured_playerlootpile_payload_224_pkt72.meta.txt both send 1 for a
    // loot payload, with or without a per-slot loot_permission.
    bool client_retrieve_only = false;
    // A warehouse payload writes Slot 0 into every EMPTY slot, not its index (retail, 3 captures: the 8 empty
    // slots of an item chunk, the 128 of a material tab, docs/warehouse.md "Payloads"). Off writes the index,
    // as every other container this server sends. The trade wagon's crate store is a warehouse-class container too: the 14 warehouse
    // payloads of the purchase (3) and of A__MOVE (11) hold 871 empty entries, every one with Slot 0, and 556 occupied ones with their own
    // index, and the three empty entries of every F window's 195 and 108 are 0 as well (docs/caravans-rpcs.md 3.4,
    // design generator*.json).
    bool empty_slot_index_zero = false;
};
// FLootAllocationMethods (23 bits total): the Default allocation rule (2
// bits) plus one 3-bit ELootAllocationMethod per rarity tier, Common through
// Artifact -- the same seven tiers `ItemStorageEventCodec::rarity_style`
// indexes (client type layout). Sent at the end of a 224
// ClientReceiveLootStoragePayload (docs/gathering-wire.md "Loot piles across
// all captures"; captured_loot_payload_pkt87.meta.txt [3639,3663),
// captured_playerlootpile_payload_224_pkt72.meta.txt [2110,2134)).
struct FLootAllocationMethods {
    uint8_t default_method = 0;             // 2 bits
    std::array<uint8_t, 7> rarity_method{};  // Common..Artifact, 3 bits each
};
class ItemStorageCodec {
public:
    enum class VectorFormat { Float32, Float64 };
    static BunchWriter parameters(const FIntrepidNetworkGUID& target,
                                 const PlainStorageWireState& storage,
                                 VectorFormat vectors);
    // ClientReceiveLootStoragePayload (field 224): [1][LootActor guid128]
    // [1] ItemStorageData, then [1][FLootAllocationMethods, 23 bits] --
    // `parameters` already writes the first two (the "TargetStorage"/
    // "LootActor" parameter is the same wire shape either way, just a
    // different field name); this appends the tail
    // (captured_loot_payload_pkt87.meta.txt [3639,3663);
    // captured_playerlootpile_payload_224_pkt72.meta.txt [2110,2134)).
    static BunchWriter storage_payload(const FIntrepidNetworkGUID& loot_actor,
                                       const PlainStorageWireState& storage,
                                       VectorFormat vectors,
                                       const FLootAllocationMethods& methods);
private:
    static void write_coordinate(BunchWriter& out,double value,VectorFormat vectors);
};
}
