#pragma once
// The world's Env_Hit_Volume_C actors -- lava, the kill floors under a dungeon -- as design/env-hit-volumes.json holds
// them (tools/pak --env-hit, tools/pak/EnvHit.cs; docs/env-hit-volumes.md).
//
// SEEN in the client's paks (CL439850): /Game/DesignAssets/World/Env_Hit_Volume's ReceiveTick, on the server only, adds
// DeltaSeconds to one clock per volume and, each time the clock reaches TickInterval, takes TickInterval off it and lands
// the HitId record on every PlayerPawn_C its Box overlaps (design generator Env_Hit_Volume,
// ExecuteUbergraph_Env_Hit_Volume 0x1a2-0x301). 43 are placed, 30 of them in and under Befallen Forge.
//
// Pure: no GameServer, no stats. The server asks which volumes fire this tick and whether a character's capsule
// touches one; what a hit takes off is its side (features/players/net/game_server_env_hits.cpp).
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace aoc::players {

struct EnvHitVolume {
    std::string name;                              // the actor, for the log
    uint64_t hit = 0;                              // the AbilityHitRecord it lands (HitId)
    double tick_s = 2.0;                           // TickInterval
    std::array<double, 3> center{};
    std::array<std::array<double, 3>, 3> axes{};   // the box's own x, y, z in the world, scale included
    std::array<double, 3> extent{};                // BoxExtent: half its size along each axis, in its own units

    /// Whether a standing character's capsule (its centre at `p`; `radius_cm`, `half_height_cm`) overlaps the box:
    /// the centre within the box grown by the radius across and by the half-height along the box's own z.
    // ponytail: a grown box, not a capsule-box sweep -- a corner reads up to a radius generous; exact if it ever matters.
    bool touches(const std::array<double, 3>& p, double radius_cm, double half_height_cm) const;
};

class EnvHitVolumes {
public:
    /// design/env-hit-volumes.json's document ("format": "aoc-env-hit/1"). Throws std::runtime_error on anything else,
    /// a volume without a hit, a positive tick or a finite box, or none at all.
    static EnvHitVolumes parse(const nlohmann::json& document);
    static EnvHitVolumes load(const std::filesystem::path& path);

    const std::vector<EnvHitVolume>& volumes() const { return volumes_; }

    /// Retail's ReceiveTick for every volume: `dt` seconds onto its clock, and `fire` once for each that reaches its
    /// TickInterval (the interval taken off; a tick longer than two intervals still fires once, as retail's does).
    void tick(double dt, const std::function<void(const EnvHitVolume&)>& fire);

private:
    std::vector<EnvHitVolume> volumes_;
    std::vector<double> clocks_;
};

}  // namespace aoc::players
