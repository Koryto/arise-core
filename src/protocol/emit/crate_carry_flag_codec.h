#pragma once
// A crate on the back removes PvP opt-in protection (docs/trading.md, the
// pickup table; design generator).
//
// While equipment slot 53 holds a crate, the pawn's UAoCStatsComponent sends
// bRemovePVPOptInProtection = 1 (stats handle 3) and CurrentEffects gains
// Player_CrateEquipped_Effect (0x5429e87a6919000e, "Encumbered",
// design/effect-records.json) only when its item's EquippedEffects lists
// it at the worn quality's rarity (design/item-equipped-effects.json).
// The carry bit clears when the crate leaves the back; the icon also clears
// on a change to an item or rarity that grants no effect.
// The other-player layout reads handle 3 as 18 stream bits, the same
// [0 checksum][SIP handle][bool][SIP 0] shape CombatInfoCodec uses for
// bIsDead. Handle 3 fits in one SIP byte, so the stream is 18 bits either
// way.
//
// This is not bInCombat (handle 16) and not bPvPForceFlag (handle 14).
// Carrying a crate does flag the carrier. The other server's note that
// carrying no longer flags is not retail, and is not what this sends.
//
// The bit also stands while a crate mule is out and for a re-grant delay after
// (features/pvp/data/opt_in_protection.h, GameServer::replicate_crate_carry),
// and the same 18-bit stream reaches the views of the player on its body's
// stats component (RemotePlayers::opt_in_removed_changed; handle 3 of
// docs/game/re/other-player-layout.json layout 32).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>

namespace aoc::protocol::emit {

class CrateCarryFlagCodec {
public:
    /// UAoCStatsComponent::bRemovePVPOptInProtection. Not a combat-info handle.
    static constexpr uint32_t kRemoveOptInProtection = 3;
    /// design/effect-records.json, Player_CrateEquipped_Effect. No stat mods;
    /// the icon is "Encumbered" and the duration is infinite.
    static constexpr uint64_t kCrateEquippedEffect = 0x5429e87a6919000eULL;
    static constexpr const char* kCrateEquippedEffectName = "Player_CrateEquipped_Effect";

    /// The property stream alone: [0][SIP 3][carrying][SIP 0], 18 bits.
    static BunchWriter properties(bool carrying) {
        BunchWriter body;
        body.write_bit(0);
        body.write_sip(kRemoveOptInProtection);
        body.write_bit(carrying);
        body.write_sip(0);
        return body;
    }

    /// The owner's stats component, player-block base + 19, server id 0 and
    /// randomizer 0, the same address show_effect uses for CurrentEffects.
    static BunchWriter owner_block(uint64_t stats_component_guid, bool carrying) {
        return write_subobject_rep_layout_block({stats_component_guid, 0, 0}, properties(carrying));
    }
};

}  // namespace aoc::protocol::emit
