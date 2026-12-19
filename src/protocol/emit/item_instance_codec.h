#pragma once
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_guid_codec.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {
// Initial supported wire subset: a plain, non-stolen item, with no gems or
// persisted cooldowns. A traded item's origin -- CrateGuid and
// NodeGuidPurchasedFrom -- travels on `instance.crate` (docs/trading.md 4.3),
// and a fish crate's length and weight in `custom_data`. A dead mount's lock
// and its persisted stats are written (`lock_expiration`, `persisted_stats`);
// `decode_plain` reads a lock back but still refuses persisted stats, as the
// trade and deconstruction readers rely on. Values whose gameplay defaults
// are not confirmed must be supplied by the caller.
struct PlainItemWireState {
    items::ItemInstance instance;
    uint32_t quantity=1, quality=0, enchantment=0, tempering=0;
    float durability=0;
    uint64_t creation_time=0;
    double synchronized_time=0;
    // PersistedItemInstanceCustomData: one FPersistedItemUniqueData per entry,
    // [u8 EItemUniqueDataType][FString] (client type layout,
    // 1489) -- a sportfishing crate's FishLength 6 and FishWeight 7
    // (captured_trade_crate_add_fish_pkt309). ASCII, as every captured one is.
    struct CustomData {
        uint8_t type=0;
        std::string content;
        bool operator==(const CustomData&) const = default;
    };
    std::vector<CustomData> custom_data;
    // LockExpiration, unix seconds (an int64 on the wire): a dead mount's item
    // carries its death + the self-revive cooldown, which the bag's icon draws
    // as "Reviving" and the tooltip counts down (UItemIcon::SetItem protocol-ref,
    // its refresh protocol-ref-protocol-ref). 0 is none, as every other item.
    int64_t lock_expiration=0;
    // PersistedStats: [u64 stat id][float value] each, the count in 6 bits
    // (so at most 63). Retail's mount items carry [Health, Mana] (the dead
    // Wolf, captured_item_dead_wolf_tank0203_pkt219). Empty is none.
    std::vector<std::pair<uint64_t,float>> persisted_stats;
    bool operator==(const PlainItemWireState&) const = default;
};
class ItemInstanceCodec {
public:
    static PlainItemWireState from_owned(const items::ItemInstance& item);
    static BunchWriter empty() { BunchWriter out;out.write_bit(0);return out; }
    // CL439850 FItemInstance::NetSerialize at protocol-ref. Preserve the
    // repeated GUID/time/crate fields: the receiving code reads both copies.
    // The crate's own GUID is written in both, NodeGuidPurchasedFrom once
    // between them -- bit for bit against a crate picked up off the ground
    // (captured_trade_crate_add_pickup_pkt225, bits [169,1265)) and a
    // certificate bought at Bonfire (captured_trade_certificate_add_bonfire_pkt690).
    static BunchWriter encode_plain(const PlainItemWireState& item);
    // Mirror of encode_plain: reads one FItemInstance starting at its present bit
    // (nullopt when it is 0), `pos` advances past it. Rejects payloads with arrays
    // this server does not model (gems, persisted stats/cooldowns/custom data)
    // rather than skipping them, and one whose repeated GUID/time copies disagree.
    // LockExpiration is read into `lock_expiration`, so a locked item that is
    // read is written again to the same bits (the trade reader's check).
    static std::optional<PlainItemWireState> decode_plain(const uint8_t* data, size_t bit_count, size_t& pos);
};
}
