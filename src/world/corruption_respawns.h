// ============================================================================
//  world/corruption_respawns.h
//
//  Where a corrupted player gets up. A character holding Corruption stacks who
//  dies is not offered the Embersprings: retail puts it at one of the
//  corruption respawn points of the ZOI (zone of influence) it died in. The
//  class is AoCCorruptedPlayerRespawner; the points are the placed population
//  instances whose RespawnDataId is a table-253 respawn record of RespawnType
//  CorruptedRespawn, and that record's PlayerSpawn.ZOIRecordId names the zone
//  it belongs to (docs/pvp-corruption.md).
//
//  The choice is retail's GetRandomCorruptionShrineInZoiLocation (protocol-ref,
//  protocol-ref-protocol-ref, a static protocol analysis of the shipping client): one
//  of the corruption respawns of the ZOI, each equally likely. This file only
//  holds the points and makes that choice from a roll the caller hands in; it
//  has no random source of its own, so the choice is a function of its
//  arguments and a test can name every outcome.
//
//  The points are `config/world/corruption-respawns.json`, which
//  tools/import_embersprings.py writes from the client's CacheDB (table 253,
//  the respawn records; tables 230, 234 and 361, where the groups place them).
//  A respawn record that no group places, and one that is not on the world map,
//  is listed in the file's provenance and has no entry here.
//
//  The set loads as EmberspringSet does (world/embersprings.h): `load` and
//  `from_json`, a file that is not what it claims refused whole, and a limit
//  on its entries.
// ============================================================================
#pragma once
#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// One place a corrupted player can get up at.
struct CorruptionRespawnPoint {
    /// The table-253 respawn record. One record can stand at several points
    /// (the importer lists one entry per placed instance), so this is not a
    /// key: two entries of a ZOI can carry the same record.
    uint64_t respawn_record = 0;
    /// `PlayerSpawn.ZOIRecordId` of that record: the zone it is picked among.
    uint64_t zoi_record = 0;
    /// The record's name, `ANV_KalTorhum_Corruption_Respawn`; what the log says.
    std::string name;
    /// World location in centimetres, as the importer put it (x, y, z).
    std::array<double, 3> point{};
};

class CorruptionRespawnSet {
public:
    /// What every entry is. A file naming anything else was written for some
    /// other class and is refused, not reinterpreted.
    static constexpr const char* kClassPath =
        "/Game/GameBlueprints/AoCCorruptedPlayerRespawner.AoCCorruptedPlayerRespawner_C";
    /// A guard against a file that is not what it claims, not a limit the game
    /// sets: the world has 207 points today.
    static constexpr size_t kLimit = 2000;

    /// Throws std::runtime_error (or nlohmann's own exception for a field
    /// that is missing or of the wrong type) for a file that is not a
    /// well-formed corruption-respawns file: another schema_version or
    /// class_path, no name, an empty or longer-than-kLimit list, an id that is
    /// not "0x" and up to 16 hex digits, a respawn_record of 0, a point that
    /// is not three finite numbers inside the world.
    ///
    /// An entry whose zoi_record is absent or 0 is no point anyone could be
    /// sent to (the choice is among a ZOI's points, and ZOI 0 is "no zone");
    /// it is counted in `without_zone()` and left out of the index.
    static CorruptionRespawnSet from_json(const nlohmann::json& doc);

    static CorruptionRespawnSet load(const std::filesystem::path& path);

    const std::string& name() const { return name_; }

    /// Every indexed point, in file order.
    const std::vector<CorruptionRespawnPoint>& points() const { return points_; }

    /// How many entries of the file named no ZOI and were left out.
    size_t without_zone() const { return without_zone_; }

    /// The points of one ZOI, in file order; empty for a ZOI with none and for 0.
    std::vector<const CorruptionRespawnPoint*> points_in(uint64_t zoi) const;

    /// The point `roll` picks among the points of `zoi`: index `roll % n` for
    /// n points, so rolls 0..n-1 each name one point once and every roll names
    /// one. The probe of retail (protocol-ref-protocol-ref) reads the same
    /// choice as min(n - 1, roll * n / 32767) on a 15-bit roll; both are equal
    /// shares of the ZOI's points for the caller's random source, and the
    /// modulo stays in range for the full 32 bits of a generator's output.
    /// Nothing for a ZOI with no points and for ZOI 0.
    std::optional<CorruptionRespawnPoint> pick(uint64_t zoi, uint32_t roll) const;

private:
    std::string name_;
    std::vector<CorruptionRespawnPoint> points_;
    std::map<uint64_t, std::vector<size_t>> by_zoi_;   // index into points_, in file order
    size_t without_zone_ = 0;
};

} // namespace aoc::world
