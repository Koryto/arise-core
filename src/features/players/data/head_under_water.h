#pragma once
// The "head under water" signal for the underwater-breath rules (docs/breath.md, "Where the head is"): the value
// `BreathInput::head_under_water` (breath.h) takes, worked out from the character's movement mode, its position and
// the world's water (design/water-volumes.json, world/water_volumes.h). Pure: no GameServer, no tick, no send, no
// state; the WaterVolumes instance is handed in. BreathService::observe calls it (features/players/net/breath_service.h).
//
// The server has no signal from the client for it: the client sends no breath or underwater field
// (protocol/wire/packed_character_move.h holds none and no RPC carries one), so the server decides for itself.
//
// Retail's own answer, from the read of the retail client (see docs/breath.md): a character is "swimming at
// top" when IsSwimming and ImmersionDepth - 0.0001 <= 0.8, and ImmersionDepth is the fraction of the capsule the water
// box covers (retail traces the box's top between the capsule's top and bottom). So the head is under when the box's
// top lies above the capsule's bottom + 1.6 * half-height = the position's z + 0.6 * half-height, with the capsule
// half-height 96 (Default__PlayerCharacter, docs/character-customization-wire.md:128), that is z + 57.6 cm. The
// 0.6 and the 57.6 are our reading of that trace, INFERRED, not a captured number.
#include <array>
#include <cstdint>

namespace aoc::world {
class WaterVolumes;
}

namespace aoc::players {

struct HeadUnderWaterConstants {
    // EMovementMode::MOVE_Swimming (client type layout). The same value the ship opens and
    // the fish call kMoveSwimming (protocol/emit/boats/ship_open_codec.h, world/fishing/sport_wire.h).
    static constexpr uint8_t kMoveSwimming = 4;
    // The mode byte is UE's PackNetworkMovementMode, as world/contender_ground.h reads it: below this a mode is its low
    // three bits (bit 3 flags a NavWalking ground mode), this and over is a custom mode.
    static constexpr uint8_t kFirstCustomMode = 16;
    // INFERRED (docs/breath.md): the head is under when the water's top is more than this over the position, the
    // capsule's centre: 0.6 * the capsule half-height of 96 (immersion 0.8 of the 192 cm capsule is 1.6 * 96 over its
    // bottom, which is 0.6 * 96 over its centre). A top at exactly this height is not under.
    static constexpr double kHeadLineCm = 57.6;
};

/// Whether a ServerMovePacked move's movement mode byte is MOVE_Swimming (4): the low three bits of a mode below 16,
/// with or without the NavWalking ground flag (bit 3); a custom mode (16 and over) is never swimming.
bool swimming_movement_mode(uint8_t packed_movement_mode);

/// Whether the character's head is under water: `BreathInput::head_under_water`.
///
/// False unless `packed_movement_mode` is swimming. Otherwise true when a water surface over `position` (x, y, z in
/// cm; z the capsule's centre, the position the server holds) lies more than HeadUnderWaterConstants::kHeadLineCm
/// above z. The surface is `WaterVolumes::surface_at`'s: a swim or sea box whose footprint holds (x, y) and whose
/// top lies at or over z, in no anti box at that surface. The box's bottom does not count, as in the nav mesh's water
/// (docs/navmesh.md "Water": a lake's box is 12 m deep, the floor under deeper water is still under water), so a
/// dive below the box is still under its surface, however deep.
///
/// Of several boxes over the point, the one whose top lies nearest above z decides (surface_at's rule): two
/// overlapping boxes with tops at 30 and 500 cm over z answer "not under", the lenient side. A swimming character at
/// a point no box covers, or whose every covering top lies under z, answers false: a gap in the data never drowns
/// anyone. Not finite numbers answer false.
bool head_under_water(uint8_t packed_movement_mode, const std::array<double, 3>& position,
                      const aoc::world::WaterVolumes& water);

}  // namespace aoc::players
