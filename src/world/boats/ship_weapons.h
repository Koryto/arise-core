#pragma once
// A ship's weapon seat (docs/boats.md 4.16, #1785): who may man the Corsair's radar station, whose seat is its potion
// launcher's, and where and when the launcher's shot lands. Pure: no socket, no clock of its own.
//
// The numbers are the client's own design records; test_ship_weapons reads each one back out of design/ so a new export
// that changes them fails there:
//   PotionLauncher_Explosive 0x5429e7d96f9e0000  design/ability-definitions.json (cooldown "6"),
//     design/ability-gates.json (the montage fires its projectile at 0.0372 s),
//     design/ability-damage.json (key 2, PotionLauncher_Explosive_Damage, Health at DamageMod Base 0.625)
//   PotionLauncher_Projectile 0x5429e7d96f9e0001 design/projectile-records.json (HomingArcing, 2000 cm/s, range 10000 cm)
//   the targeting PotionLauncher_Explosive 0x5429e7dc47af11fa design/targeting-volumes.json (a 500 cm sphere where it lands)
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world::boats {

struct PotionLauncher {
    static constexpr uint64_t kAbility = 0x5429e7d96f9e0000ULL;          // PotionLauncher_Explosive
    static constexpr uint64_t kDamageHit = 0x5429e7dc45ea108fULL;        // PotionLauncher_Explosive_Damage, hit key 2
    static constexpr int kDamageKey = 2;
    static constexpr uint64_t kDismountGrounded = 0x5429e8664dcf0000ULL; // General_Dismount_Grounded, the radar's other record
    static constexpr double kCooldownSeconds = 6.0;
    static constexpr double kFireSeconds = 0.0372;
    static constexpr double kSpeedCmPerS = 2000.0;
    static constexpr double kRangeCm = 10000.0;
    static constexpr double kRadiusCm = 500.0;
};

/// The radar station's crew: the ship's owner, and anyone in the owner's party (#1785: the reporter's owner was in a party).
/// INFERRED: retail's NavalPotionLauncher_Interaction (0x5429e88a1ef90000) is Public on BP_RadarStation's own class defaults,
/// and the captured open narrows it to the ship (Cached Individual, deploy_open_radar_pkt2705); its predicate is not in the
/// design data. The fish tank's PID admits the owner, the party and the raid (`can_access_fish_tank`); a seat is the party's.
inline bool may_man(const std::string& who, const std::string& owner, const std::vector<std::string>& owner_party) {
    if (who.empty()) return false;
    return who == owner || std::find(owner_party.begin(), owner_party.end(), who) != owner_party.end();
}

/// Where a part on the ship stands in the world: the ship's place plus the part's offset, turned by the ship's yaw.
inline std::array<double, 3> part_at(const std::array<double, 3>& ship, double yaw_deg, const std::array<double, 3>& offset) {
    const double rad = yaw_deg * 3.14159265358979323846 / 180.0;
    const double c = std::cos(rad), s = std::sin(rad);
    return {ship[0] + offset[0] * c - offset[1] * s, ship[1] + offset[0] * s + offset[1] * c, ship[2] + offset[2]};
}

/// Seconds from the trigger to the shot's landing `distance_cm` away: the montage's fire notify, then the flight at the
/// projectile's speed. The arc is HomingArcing; it is flown straight here (INFERRED: the arc's height is not in the records).
inline double impact_seconds(double distance_cm) {
    return PotionLauncher::kFireSeconds + std::max(0.0, distance_cm) / PotionLauncher::kSpeedCmPerS;
}

/// Whether the launcher reaches `distance_cm`: the projectile's range.
inline bool in_range(double distance_cm) { return distance_cm <= PotionLauncher::kRangeCm; }

/// Whether `at` is inside the blast where the shot lands: the 500 cm sphere, with `body_cm` of the target's own radius.
inline bool in_blast(const std::array<double, 3>& impact, const std::array<double, 3>& at, double body_cm = 0) {
    const double dx = at[0] - impact[0], dy = at[1] - impact[1], dz = at[2] - impact[2];
    const double reach = PotionLauncher::kRadiusCm + std::max(0.0, body_cm);
    return dx * dx + dy * dy + dz * dz <= reach * reach;
}

}  // namespace aoc::world::boats
