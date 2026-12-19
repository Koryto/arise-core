#pragma once
// design/spawn-npcs.json as the creature adds read it (design generator, from the client's CacheDB): the effects that
// list SpawnNPC records (FEffectRecordBase::SpawnNPCsIds, +0x568) and those records (FSpawnNPCRecordBase,
// client type layout). Only what the rules in docs/creature-ai.md "Adds: effects that stand
// creatures" read is kept.
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::creature_adds {

// ESpawnLocationType: LOC_RelativeOffset 0, LOC_LocalOffset 1, LOC_Absolute 2 (client type layout, "enum class ESpawnLocationType").
enum class LocationType { RelativeOffset, LocalOffset, Absolute };

struct SpawnRecord {
    std::string name;
    std::string actor;   // the class, "/Game/<package>.<Class>_C"; empty for a record that names none (3 of the 94)
    LocationType location_type = LocationType::RelativeOffset;
    std::array<double, 3> location{};
    double yaw_deg = 0;
    std::string location_expression;   // may be empty
    double radius_cm = 0;
    int level_offset = 0;
    bool absolute_level = false;
    bool add_threats = false;
    bool copy_threats = false;
    bool persists_after_instigator = false;
    bool faces_instigator = false;
};

class SpawnNpcCatalog {
public:
    static constexpr const char* kFile = "spawn-npcs.json";

    /// A missing or malformed file throws; the caller logs it and runs without adds.
    static SpawnNpcCatalog load(const std::filesystem::path& file);

    /// The records an effect stands, in the file's order; empty for an effect that lists none.
    const std::vector<const SpawnRecord*>& for_effect(uint64_t effect_id) const;
    size_t effects() const { return by_effect_.size(); }
    size_t spawns() const { return records_.size(); }

    // by_effect_ points into records_; a move keeps the elements where they are, a copy would not.
    SpawnNpcCatalog(SpawnNpcCatalog&&) = default;
    SpawnNpcCatalog& operator=(SpawnNpcCatalog&&) = default;
    SpawnNpcCatalog(const SpawnNpcCatalog&) = delete;
    SpawnNpcCatalog& operator=(const SpawnNpcCatalog&) = delete;

private:
    SpawnNpcCatalog() = default;
    std::vector<SpawnRecord> records_;
    std::unordered_map<uint64_t, std::vector<const SpawnRecord*>> by_effect_;
};

}  // namespace aoc::creature_adds
