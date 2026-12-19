#pragma once
// ============================================================================
//  net/captured_pvp_corruption.h
//
//  The two Corruption RPCs on the player's controller as the retail server
//  wrote them (docs/pvp-corruption.md "Wire"), byte for byte: two
//  `NotifyCorruptionDeltaForKill` blocks (controller field 359, 188 bits) and
//  two `NotifyCorruptionLostForDying` blocks (field 360, 51 bits).
//  test_pvp_corruption rebuilds every one of them with PvpRpcCodec.
//
//  Cut out of the capture zips with the repo's own reassembly
//  (design generator `load` + `bunches`, then the content
//  block walk of src/protocol/tools/attack_timing.py): the block's payload,
//  from its first bit to its last, packed LSB first. Bits past `bits` are 0.
//  Each is [SerializeInt field, 10 bits][SIP parameter bits][parameters]:
//  what PawnRpcCodec::fields writes against the controller's bound (1032).
//
//  Go Corrupt     pcaps/Lance Bulk Pcap Feb 5.zip
//                 "combat_pvp/Go Corrupt/aoc_fighter Player CORRUPT Red.pcap"
//                 pkt 275 ch3: 359, CorruptionDelta 1.5, Target
//                 800308/33/1883470349. Four packets before the switch to
//                 Corrupted (pkt 279).
//  Corrupt red hit  pcaps/pcap_zip_all.zip "Creation of Ashes/Action/PvP/aoc
//                 action FLAG corrupt red reference trace" pkt 1197 ch3: 359,
//                 CorruptionDelta 1.0, Target 656954/36/2048669115.
//  Corrupt red killed  the same zip, ".../Action/PvP/aoc action FLAG corrupt
//                 red reference trace" pkt 319 ch3: 360, 1.0. NonCombatant
//                 follows at pkt 321.
//  Killed Corrupt  pcaps/Lance Bulk Pcap Feb 5.zip "combat_pvp/Killed
//                 Corrupt/aoc_fighter player corrupt KILLED.pcap" pkt 300
//                 ch3: 360, 1.5.
// ============================================================================
#include <cstddef>
#include <cstdint>

namespace aoc::net::captured_pvp_corruption {

inline constexpr size_t kGoCorruptDeltaBits = 188;
inline constexpr uint8_t kGoCorruptDelta[] = {
    0x67, 0x15, 0x09, 0x04, 0x00, 0x00, 0xfe, 0x49, 0x63, 0xc3, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x10, 0x02, 0x00, 0x00, 0xd0, 0xa0, 0x37, 0x04, 0x07,
};

inline constexpr size_t kCorruptRedHitDeltaBits = 188;
inline constexpr uint8_t kCorruptRedHitDelta[] = {
    0x67, 0x15, 0x09, 0x04, 0x00, 0x00, 0xfc, 0xa9, 0x63, 0xa0, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0xb0, 0x5b, 0xc3, 0xa1, 0x07,
};

inline constexpr size_t kCorruptRedKilledLostBits = 51;
inline constexpr uint8_t kCorruptRedKilledLost[] = {
    0x68, 0x09, 0x05, 0x00, 0x00, 0xfc, 0x01,
};

inline constexpr size_t kCorruptKilledLostBits = 51;
inline constexpr uint8_t kCorruptKilledLost[] = {
    0x68, 0x09, 0x05, 0x00, 0x00, 0xfe, 0x01,
};

}  // namespace aoc::net::captured_pvp_corruption
