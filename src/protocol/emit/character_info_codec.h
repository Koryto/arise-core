#pragma once
// UCharacterInfo, the component every character exports as BaseCharacterInfo
// -- NPCs as its subclass UNpcInfo, players as UPlayerInfo, both of which keep
// its handles first. Derived from the client's own registration records
// (design generator handles ..., CL439850):
//
//   3..6  CharacterGuid                FGuid, one command per word
//      8  CharacterName                FString (live: the player's own name)
//      9  CreatureOwnerName            FString
//     12  ServerId                     int32
//     14  DynamicLevelAmount           int32, +0x15C (node-curve offset; 0 is not written)
//     15  bHideNameplate               bool, +0x160
//     16  bHideNameplateWhenTargeted   bool, +0x161
//     17  bGmHidden                    +0x162, live-confirmed
//     18  bGmNoClip                    +0x163, live-confirmed
//
// 3..6, 8, 9 and 12 are also exactly what retail writes on a summoned
// mount's BaseCharacterInfo in all six mount opens of pcaps/captures.zip
// (captures/movement_mounts) -- a February build, whose handles for this
// component agree with these -- and in that order: the mount's own
// CharacterGuid, CharacterName on three of the six, CreatureOwnerName "Otso"
// and ServerId 36 (docs/mounts.md, "The open, as retail sends it"). 15 and 16
// have not been on the wire yet: they are the two bools before the pair that
// has, at the two offsets before theirs.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <cstdint>
#include <string>

namespace aoc::protocol::emit {

class CharacterInfoCodec {
public:
    static constexpr uint32_t kCharacterGuid = 3, kCharacterName = 8, kCreatureOwnerName = 9, kServerId = 12,
                              kDynamicLevelAmount = 14, kHideNameplate = 15, kHideNameplateWhenTargeted = 16;

    struct Identity {
        std::array<uint32_t, 4> guid{};  // CharacterGuid, A..D
        std::string name;                // CharacterName; empty: not written
        std::string owner_name;          // CreatureOwnerName; empty: not written
        uint32_t server_id = 0;
    };

    // Who a character is, in retail's order: the GUID's four words, the name,
    // the owner's name, the server id.
    static BunchWriter identity(const Identity& who);

    // `bHideNameplate` and nothing else: the `!nameplate` probe (N1).
    static BunchWriter hide_nameplate(bool hide);

    // Both `bHideNameplate` (h15) and `bHideNameplateWhenTargeted` (h16) together:
    // carried/planted attached characters (e.g. Tumok's Totem Tree).
    static BunchWriter hide_nameplate_and_targeted(bool hide);

    // The block a stream travels in: the component is a stably named
    // subobject, exported with its actor, addressed by its whole NetGUID.
    static BunchWriter block(const FIntrepidNetworkGUID& component, const BunchWriter& properties) {
        return write_subobject_rep_layout_block(component, properties);
    }
};
}
