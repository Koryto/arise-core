#pragma once
// Retail `ReplicatedMovement` updates, kept so the layout can be tested
// without a game running.
//
// Reading `FRepMovement::NetSerialize` out of the client says what the
// fields are; only a capture says that the writer here produces the same
// bits. The first two are property streams pulled out of
// `pcaps/wire fixture-main/server_workers/mount_movement/` with
//
//     python3 src/protocol/tools/pcap_to_jsonl.py <capture>.pcap /tmp/c.jsonl
//     python3 src/protocol/tools/scan_actor_movement.py /tmp/c.jsonl
//
// which decoded 8 656 updates in that one capture and 10 977 across seven,
// every one of them landing exactly on the last bit of its stream.
//
// The rest are a creature's: whole content blocks of the retail guard that
// ran at a Bard and killed them (`pcaps/Lance Bulk Pcap Feb 5.zip`,
// combat_npc_trigger/"Aggro Guard Action Kill Player", channel 37), which is
// the one capture of a server moving a monster. They are what
// `NpcEmitter::movement_update` is held to, bit for bit.
//
// A movement update is a position, a facing and a velocity in a session that
// ended months ago. It carries no account, no name and nothing that means
// anything outside its own world.
#include <array>
#include <cstddef>
#include <cstdint>

namespace aoc::protocol::emit {

// An actor standing still, whose stream carries the movement and nothing
// else: 137 bits -- the checksum bit, handle 7, the struct, the terminator.
// Location (-179567662, 82156334, 1130375) in the class's own units, yaw
// 144.84375 deg, at rest. Those units are hundredths of a centimetre --
// (-1795676.62, 821563.34, 11303.75) cm, eighteen kilometres out. This file
// used to call them centimetres, which put the actor 1 800 km from the
// origin; the bits are the same either way, only the reading changed
// (actor_movement_codec.h, "A Character does not").
inline constexpr size_t kCapturedRestingMovementBits = 137;
inline constexpr std::array<uint8_t, 18> kCapturedRestingMovement{
    0x1c, 0xa0, 0x2b, 0x3d, 0xc0, 0x54, 0x5d, 0x36, 0xcb,
    0xc9, 0xe1, 0x4f, 0x04, 0xf0, 0x4c, 0x10, 0x00, 0x00};

// A mount in motion. Its stream carries a second property after the
// movement, so only the movement's own 150 bits are kept -- the checksum
// bit, handle 7 and the struct, without the terminator that does not follow
// it there. Location (-177092780, 79373445, 1123897) hundredths of a cm,
// yaw 237.65625 deg, velocity (-67, -107, 0) whole cm/s.
inline constexpr size_t kCapturedMovingMovementBits = 150;
inline constexpr std::array<uint8_t, 19> kCapturedMovingMovement{
    0x1c, 0xa0, 0x4b, 0x75, 0x1c, 0x57, 0x0b, 0x49, 0x76, 0x49,
    0x8e, 0x49, 0x04, 0x30, 0x15, 0xb2, 0xb7, 0x12, 0x00};

// One update of the retail guard: the whole payload of an unreliable,
// non-partial bunch on its channel, which is one content block and nothing
// else --
//
//     [1 rep layout][1 the actor itself][SIP stream bits]
//     [0 no checksum][SIP 7][FRepMovement]
//     [SIP 31][float ReplicatedServerLastTransformUpdateTimeStamp]
//     [SIP 67][4 bits CurrentMovementInput]      only in some updates
//     [SIP 0]
//
// Never handle 2: retail wrote bReplicateMovement once, in the open. The
// location is in hundredths of a centimetre, the yaw a byte of 256 steps,
// the velocity whole centimetres a second, and vz is zero in every one of
// the guard's updates, even over a 99 cm drop (packet 192). All 530
// movement updates in the capture, on 13 channels, are unreliable; the only
// ten with a vertical velocity are one jump's parabola on channel 126,
// packets 291-332, which is not the guard.
// The timestamp is kept as the float's own bits so the comparison cannot be
// lost to a decimal rounding.
struct CapturedCreatureUpdate {
    int packet;               // the capture's packet index
    size_t block_bits;        // the whole content block
    size_t movement_bits;     // FRepMovement alone
    int64_t location[3];      // hundredths of a centimetre
    uint8_t yaw;              // compressed, 360/256 degrees a step
    int32_t velocity[3];      // centimetres a second
    uint32_t server_time;     // IEEE float bits, seconds
    int movement_input;       // handle 67's value, or -1 when absent
    std::array<uint8_t, 32> block;
};

inline constexpr std::array<CapturedCreatureUpdate, 6> kCapturedGuardUpdates{{
    // Starting its run, 1.24 m/s along its first heading.
    {153, 225, 138, {-107761478, 50989217, 1282048}, 246, {124, -33, 0}, 0x48b657dcu, 1,
      {0x7f, 0x0a, 0x70, 0x00, 0xae, 0x2e, 0xec, 0x64, 0x86, 0x22, 0x28, 0x0c,
       0x00, 0xe4, 0x04, 0x68, 0x0f, 0xc9, 0xf7, 0x0d, 0xc0, 0x87, 0xfb, 0xca,
       0x16, 0xc9, 0x30, 0x00, 0x00}},
    // At full tilt onto the player, 1800 cm/s.
    {234, 237, 150, {-107788737, 50923443, 1265423}, 158, {-1329, -1210, 0}, 0x48b65801u, 1,
      {0xdf, 0x0a, 0x70, 0x00, 0xee, 0x8f, 0xd1, 0x64, 0xce, 0x1e, 0x24, 0xcc,
       0xc3, 0xd3, 0x04, 0xe8, 0x89, 0xf9, 0xac, 0x46, 0x0b, 0x00, 0x7c, 0x02,
       0xb0, 0x6c, 0x91, 0x0c, 0x03, 0x00}},
    // Standing after the kill: no velocity, and nothing after the timestamp.
    // Its movement is the same 117 bits a creature's open carries.
    {413, 192, 117, {-107861315, 50857368, 1267692}, 158, {0, 0, 0}, 0x48b65859u, -1,
      {0x77, 0x09, 0x70, 0x00, 0x6e, 0xaf, 0x8a, 0x64, 0x62, 0x16, 0x20, 0x0c,
       0xfb, 0xd5, 0x04, 0xe8, 0x29, 0x08, 0x3e, 0x59, 0x58, 0xb6, 0x48, 0x00}},
    // Walking home at NPCPawn's MaxRunSpeed: |(446, 402)| is 600 cm/s.
    {486, 231, 144, {-107850306, 50867297, 1267387}, 38, {446, 402, 0}, 0x48b6587du, 9,
      {0xaf, 0x0a, 0x70, 0x00, 0xae, 0x6f, 0x95, 0x64, 0x86, 0xb1, 0x20, 0xcc,
       0xae, 0xd5, 0x04, 0x68, 0x42, 0xe9, 0x9b, 0x64, 0x00, 0xf0, 0xe9, 0xc3,
       0xb2, 0x45, 0x32, 0x4c, 0x00}},
    // The next update but one of that walk, without handle 67 -- the shape
    // `!walk` sends.
    {490, 219, 144, {-107847522, 50869809, 1267293}, 38, {446, 402, 0}, 0x48b6587fu, -1,
      {0x4f, 0x0a, 0x70, 0x00, 0xae, 0x27, 0x98, 0x64, 0xc6, 0xd8, 0x20, 0x4c,
       0x97, 0xd5, 0x04, 0x68, 0x42, 0xe9, 0x9b, 0x64, 0x00, 0xf0, 0xf9, 0xc3,
       0xb2, 0x45, 0x02, 0x00}},
    // Turning at the end of the capture.
    {652, 234, 147, {-107736123, 50974528, 1260312}, 95, {164, 577, 0}, 0x48b658d1u, 9,
      {0xc7, 0x0a, 0x70, 0x00, 0x6e, 0xf1, 0x04, 0x65, 0x02, 0x3d, 0x27, 0x0c,
       0xc6, 0xce, 0x04, 0xf8, 0x65, 0x49, 0x8a, 0x20, 0x01, 0x80, 0x4f, 0x34,
       0x96, 0x2d, 0x92, 0x61, 0x02, 0x00}},
}};

}  // namespace aoc::protocol::emit
