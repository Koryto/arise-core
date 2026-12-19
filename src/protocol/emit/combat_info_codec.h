#pragma once
// A character's death as its own `UCharacterCombatInfo` carries it
// (docs/abilities.md, "A player's death").
//
// `bIsDead` is declared once, on `UCharacterCombatInfo`, and the two
// components that replicate it -- `UNPCCombatInfo` on a mob,
// `UPlayerCombatInfo` on a player's pawn -- are sibling subclasses of it
// (SDK `client type layout`, 56248 / 56315 / 56851). So the bit,
// its handle and its RepNotify are the same for both, and so is the stream
// that carries it:
//
//   [0 checksum][SIP 5][bIsDead][SIP 0]           18 bits
//
// Handle 5 was read out of the running client on `NPCCombatInfo`
// (`design generator NPCCombatInfo`). On `PlayerCombatInfo` it is
// derived: the base class counts to exactly 22 handles, which is what lands
// `PrimaryClassId` on the 23 read live (docs/class-identity-replication.md).
// Three retail deaths agree -- the guard capture's packet 328 (`14 02 00` on
// subobject 944628, the Bard's pawn + 6) and the tank capture's packet 2071
// (`14 02 00` on 1888678) byte for byte, the PvP capture's 310/311 with
// `bInCombat` 16 cleared in the same stream -- and the tank capture's
// respawn chain (3080-3111) sends `bIsDead` 0 explicitly at the same
// handle, before `PrimaryClassId` at 23. `test_player_death_codec` pins both.
//
// What differs is only how the component is addressed. A mob's is a stably
// named subobject of an actor opened at run time and needs its whole
// network GUID (`NpcCombatCodec`). A player's is the pawn's own, at player
// block base+22 with server id 0 and randomizer 0, exactly as
// `ClassIdentityCodec::component` reaches it -- but not *through* that
// codec, which always writes handles 23 and 24 again and writes nothing at
// all for a class name it does not know, so a death routed through it could
// silently never arrive.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class CombatInfoCodec {
public:
    static constexpr uint32_t kIsDead = 5;
    /// `bInvulnerable`, on UCharacterCombatInfo: handle 12 (matches MountLinkCodec::kInvulnerable).
    static constexpr uint32_t kInvulnerable = 12;
    // CL439850 UCharacterCombatInfo registration protocol-ref: bPvPForceFlag
    // is base property 14. ServerSetPvpFlag (protocol-ref) changes this bit.
    static constexpr uint32_t kPvpForceFlag = 14;
    /// `bInCombat`, on the same base class: handle 16, cleared beside bIsDead
    /// in the PvP capture's 310/311 and set on creatures in the Lance Feb 7
    /// guard capture (a victim's death packet carries 5 and 16 both).
    static constexpr uint32_t kInCombat = 16;
    /// `bInPVPCombat`, on UCharacterCombatInfo: handle 17 (handle 15 is `InPvpSuppressionArea`;
    /// docs/game/re/other-player-layout.json:3075-3103, client type layout).
    static constexpr uint32_t kInPvpCombat = 17;
    /// `bNotTargetable`, which ABaseCharacter::IsTargetable reads (CombatInfo +0x146 bit 0,
    /// protocol notes): handle 18, as retail writes it on an escaping fish's
    /// UNPCCombatInfo (design generator).
    static constexpr uint32_t kNotTargetable = 18;

    /// The property stream alone, the part a mob and a player share. `not_targetable`, when set, adds
    /// handle 18 with its value after bIsDead (handles go in ascending order); unset leaves the class default.
    static BunchWriter is_dead_properties(bool dead, std::optional<bool> not_targetable = std::nullopt);
    /// Unconditional `bIsDead` (h5), `bInvulnerable` (h12) and `bNotTargetable` (h18) in ascending handle order:
    /// always writes both targetability bits even when clearing to `0/0` (unlike `MountLinkCodec::creature_combat`,
    /// which omits h12/h18 when both are false). 36 bits total.
    static BunchWriter targetability_properties(bool dead, bool invulnerable, bool not_targetable);
    /// `bInCombat` alone: [0 checksum][SIP 16][bInCombat][SIP 0], 18 bits.
    static BunchWriter in_combat_properties(bool in_combat);
    /// `bInCombat` (h16) and/or `bInPVPCombat` (h17) in ascending handle order.
    static BunchWriter combat_flags_properties(std::optional<bool> in_pvp_combat, std::optional<bool> in_combat);
    static BunchWriter pvp_force_properties(bool forced);

    /// A creature's `UNPCCombatInfo` targetability update (Firebrand flight, Skla'Risha submerge, Tumok planted
    /// totem tree): unconditionally writes `bIsDead` (h5), `bInvulnerable` (h12), and `bNotTargetable` (h18).
    static BunchWriter creature_targetability(uint64_t combat_info, uint32_t server_id, uint32_t randomizer,
                                              bool dead, bool invulnerable, bool not_targetable);
    static BunchWriter creature_targetability(const FIntrepidNetworkGUID& combat_info, bool dead, bool invulnerable,
                                              bool not_targetable);

    /// The player's own `PlayerCombatInfo`: a rep layout block on the pawn
    /// channel, addressed to player block base+22.
    static BunchWriter player_is_dead(uint64_t combat_info_guid, bool dead) {
        // Server id and randomizer are 0, as every player-block component.
        return write_subobject_rep_layout_block({combat_info_guid, 0, 0}, is_dead_properties(dead));
    }
};
}
