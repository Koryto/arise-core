#pragma once
// The lawless zones of influence as design data (docs/lawless-zones.md; design/zoi-entry-rules.json, written by
// design generator from CacheDB t363, FZOIRecord): per zone, the alignments a character is given on entering it
// (AlignmentsAssignedUponEnteringIds, FZOIRecordBase +0xF8) and the actor effects it carries with no condition (ActorEffects,
// +0x250). Ids are the file's hex strings. Nothing here says WHERE a zone is: a bounding box is not a zone (docs/lawless-zones.md
// section 3), so the file's extents are not read; the shape of a zone is the voxel map's (design/creature-zones.json).
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::lawless {

struct LawlessZone {
    uint64_t zoi_id = 0;
    std::string name;
    /// The alignment records the zone gives whoever enters it; none for a zone that only has the gated buff.
    std::vector<uint64_t> alignments;
    /// The effect records the zone applies to whoever is inside it with no condition: availability expression `true`, no required
    /// alignment, neither bRequireAllAlignments nor bRequireOrgAffiliation. A gated effect is not listed.
    std::vector<uint64_t> unconditional_effects;
};

class LawlessZoneCatalog {
public:
    /// The record's name in the design directory.
    static constexpr const char* kFile = "zoi-entry-rules.json";

    /// Throws std::runtime_error when the file cannot be read or is malformed: a key missing or of the wrong type, an id that is
    /// not a nonzero 0x<hex> number of 64 bits, a ZOI id twice.
    ///
    /// A row is a lawless zone when it assigns an alignment or names Lawless_Buff in one of its actor effects. Any other row of the
    /// file (Narrative_Benchmark_ZOI: its own effect, no alignment) is left out.
    static LawlessZoneCatalog load(const std::filesystem::path& path);
    static LawlessZoneCatalog from_json(const std::string& text);

    size_t size() const { return zones_.size(); }

    /// The zone with ZOI record id `zoi_id`, or nullptr for any other id (a ZOI that carries neither member included).
    const LawlessZone* find(uint64_t zoi_id) const;

private:
    std::vector<LawlessZone> zones_;  // the file's order
};

}  // namespace aoc::lawless
