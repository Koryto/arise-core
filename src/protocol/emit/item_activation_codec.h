#pragma once
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {
// CL439850 APlayerCharacter::ServerActivateItem(EItemLocation Storage, int32
// Slot, FGuid ExpectedItem, int32 RequestedEquipSlot), the pawn RPC the client
// sends when the player activates an item (double-click, drag between the
// character panel and the backpack). ServerItemUsed carries the same
// parameters. Wire evidence: docs/storage-events-wire.md.
struct ItemActivationWire {
    uint8_t storage = 0;          // EItemLocation: 3 = Backpack, 4 = Equipment
    int32_t slot = 0;
    std::string expected_item;    // FGuid as 32 hex characters
    int32_t requested_equip_slot = -1;
};
class ItemActivationCodec {
public:
    // EItemLocation (client type layout): Resource0..2 are the
    // three worn resource bags, Quest the quest storage (retail's use of the
    // treasure map from its Quest Items tab names 18, docs/inventory-domain.md
    // "Quest items").
    enum class Location : uint8_t { Backpack = 3, Equipment = 4, Resource0 = 11, Resource1 = 12, Resource2 = 13,
                                    Quest = 18 };
    // EItemLocation is packed into five bits by the enum's own serializer.
    static constexpr int kLocationBits = 5;

    static ItemActivationWire decode(const uint8_t* data, size_t bit_count, size_t& pos);
};
}
