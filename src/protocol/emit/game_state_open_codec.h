#pragma once
// The property stream of the GameState's native open (send_client_restart_native): bReplicatedHasBegunPlay and
// CombatSettings.Abilities.WeaponComboTag.
//
// ## Why the tag
//
// UGeneralActionsBarUMG::HandleTriggerAbility (protocol-ref) returns at protocol-ref unless
// HasTag(record+0x40 AbilityTags, GameState+0x4C0 CombatSettings .Abilities(+0xE0).WeaponComboTag(+0x4)) (protocol-ref;
// client type layout, client type layout and :11790). The
// client fills CombatSettings itself only under Authority (protocol-ref-protocol-ref, gated by protocol-ref), so a
// client gets it only by replication. All client addresses here are from an objdump of
// game client (no docs/protocol notes file). Without it the bar never advances the combo step icon
// (docs/open-defects.md, "The general actions bar shows no combo step").
//
// ## The handles
//
// `AOC_CLIENT_EXE=<live game client> python3 -I design generator handles ...` on the
// live client: bReplicatedHasBegunPlay = 21, CombatSettings' first leaf = 30; FGameCombatSettings.General has 11
// leaves, then Abilities = {ServerActivationDistanceLeeway (41), WeaponComboTag (42)}. So 42 is
// CombatSettings.Abilities.WeaponComboTag, the same handle retail's open carries.
//
// ## Retail's bytes
//
// fixtures/reference trace, channel 6, packet 28 (`decode_actor_open.decode("fixtures/reference trace", 6, 28)`),
// reassembled-bunch bit 5546 (content payload bit 1659; the payload starts at 3887, protocol notes:100-107):
//
//     [sip 42][bit 0][int32 20]["ability.weaponcombo\0"][int32 0]  then sip 43 at 5779
//
// sip 42 is bits 5546-5553; the FName is 5554-5778: the not-hardcoded bit 5554, the int32 length 20 at 5555-5586,
// the 20 chars with NUL at 5587-5746, the int32 Number 0 at 5747-5778.
//
// An FGameplayTag is written as an FName string: [0 bit][FString][int32 Number]
// (BunchWriter::write_fname_string).
#include "protocol/emit/bunch_writer.h"

#include <cstdint>

namespace aoc::protocol::emit {

// class_registration.py handles, live client; see above.
inline constexpr uint32_t kBegunPlayHandle = 21;
// class_registration.py handles, live client; CombatSettings.Abilities.WeaponComboTag.
inline constexpr uint32_t kWeaponComboTagHandle = 42;
// fixtures/reference trace ch 6 pkt 28, reassembled bits 5554-5778 (bit 0, length, chars, Number).
inline constexpr const char* kWeaponComboTag = "ability.weaponcombo";

/// The GameState open's property stream: [0 checksums][sip 21][1][sip 42][tag][sip 0]. Handles ascend; the
/// terminating SIP(0) ends at bit_pos().
inline BunchWriter game_state_open_properties() {
    BunchWriter out;
    out.write_bit(0);  // checksums disabled
    out.write_sip(kBegunPlayHandle);
    out.write_bit(1);  // bReplicatedHasBegunPlay
    out.write_sip(kWeaponComboTagHandle);
    out.write_fname_string(kWeaponComboTag, 0);
    out.write_sip(0);
    return out;
}

}  // namespace aoc::protocol::emit
