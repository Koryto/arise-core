#pragma once
// Which mount cosmetic a player wears, as its PlayerInfo tells the client
// (docs/mounts.md, "Mount cosmetics").
//
// `UPlayerInfo` carries one `FItemId` per mount kind -- GroundMountCosmetic-
// ItemGuid, AquaticMountCosmeticItemGuid, FlyingMountCosmeticItemGuid (SDK
// client type layout 33049-33051), Net and RepNotify. An FItemId is
// an FDesignDataObjectId: Guid, TypeId and Name, three rep layout handles
// each, so the three Guids are handles 44, 47 and 50 -- counted back from
// HomeAttunement's 57 (protocol/emit/world_attunements_codec.h) over
// HeldItems (53, one custom-delta handle), SportFishingData (54, 55) and
// CurrentFishingGrounds (56).
//
// Retail sends the Guid alone, the item record's id, when the slot is
// equipped and 0 when it is emptied -- `pcap_zip_all.zip`, "Creation of
// Ashes/Equipment/aoc character equipment equip costume mount" and "...
// unequip costume mount", pawn channel 14, each the PlayerInfo stream
//
//   [0 no checksum][SIP 44][u64 0x5429e8657868004d][SIP 0]     equip
//   [0 no checksum][SIP 44][u64 0][SIP 0]                      unequip
//
// (the Steed of the Frayed Copse), beside the two ClientReceiveStorageEvent
// of the move and nothing else: no appearance entry. 47 and 50 are the
// count's, not a capture's.
//
// What the client does with it is small: OnRep (protocol-ref) looks the
// record up and has the StreamableManager load its MountCosmeticBP ahead of
// time, or releases it on 0. It does not change a mount already out, and it
// is not what dresses the next one -- the server's summon opens the
// cosmetic's class (world/mount_catalog.h, `dress_mount`). So this is the
// client being ready for that class before the open names it.
#include "protocol/emit/bunch_writer.h"

#include <array>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class MountCosmeticCodec {
public:
    static constexpr uint32_t kGroundMountCosmeticItemGuid = 44;
    static constexpr uint32_t kAquaticMountCosmeticItemGuid = 47;
    static constexpr uint32_t kFlyingMountCosmeticItemGuid = 50;

    /// The PlayerInfo handle of an equipment slot's cosmetic: 70 ground,
    /// 73 aquatic, 72 flying (items/inventory.h EquipSlot).
    static std::optional<uint32_t> handle_of_slot(uint8_t slot) {
        switch (slot) {
        case 70: return kGroundMountCosmeticItemGuid;
        case 73: return kAquaticMountCosmeticItemGuid;
        case 72: return kFlyingMountCosmeticItemGuid;
        default: return std::nullopt;
        }
    }

    /// What the three slots hold, record ids by handle order: ground,
    /// aquatic, flying. 0 is an empty slot.
    using Worn = std::array<uint64_t, 3>;
    static constexpr std::array<uint32_t, 3> kHandles{kGroundMountCosmeticItemGuid, kAquaticMountCosmeticItemGuid,
                                                      kFlyingMountCosmeticItemGuid};

    /// The PlayerInfo stream for a client that holds `held` to hold `now`:
    /// every Guid that differs, in handle order, closed by 0. Empty (no bits
    /// at all) when nothing differs, which is not a stream to send.
    static BunchWriter properties(const Worn& held, const Worn& now) {
        BunchWriter out;
        if (held == now) return out;
        out.write_bit(0);   // no checksum
        for (size_t i = 0; i < now.size(); ++i) {
            if (held[i] == now[i]) continue;
            out.write_sip(kHandles[i]);
            out.write_uint64(now[i]);
        }
        out.write_sip(0);
        return out;
    }
};

}  // namespace aoc::protocol::emit
