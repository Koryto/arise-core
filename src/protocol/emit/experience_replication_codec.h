#pragma once
#include "protocol/emit/bunch_writer.h"
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {
// CL439850 ULevelingComponent.ExperienceFastMap. See experience-progress.md.
// This codec owns version-specific wire details; callers supply total XP.
// One entry of the map: a leveling type -- adventuring, or a weapon's
// (design/leveling-types.json) -- and the experience earned on it. The
// replication id is the item's stable identity in the client's array.
struct ExperienceItem {
    uint32_t replication_id = 0;
    uint64_t leveling_type = 0;
    int64_t total = 0;
};

class ExperienceReplicationCodec {
public:
    static constexpr uint64_t kAdventuring = 0x62d14d5b567aULL;
    static constexpr uint64_t kLevelingTypeRecordType = 0x52923a2d78d37dafULL;
    // ULevelingComponent's FClassNetCache field indices (max 11,
    // docs/abilities.md "LevelingCertificationsFastMap"); Certifications
    // (5) is the same item struct as Experience (2) with the value holding
    // a certification-tier record guid instead of an XP total (confirmed
    // bit-exact against reference wire vector, docs/gathering-wire.md
    // "Certification gate").
    static constexpr uint32_t kExperienceField = 2;
    // SDK ULevelingComponent.ExperienceDebtFastMap, field4; same int64
    // map item as Experience (wire fixture harvest/death component updates).
    static constexpr uint32_t kDebtField = 4;
    static constexpr uint32_t kCertificationField = 5;

    /// The adventuring entry alone, as the map was first sent.
    static BunchWriter component(int64_t total, uint64_t guid, uint32_t array_key) {
        return component(std::vector<ExperienceItem>{{1, kAdventuring, total}}, guid, array_key, kExperienceField);
    }

    /// The whole map: adventuring and every other clock the character has
    /// earned on -- a weapon's, a profession's. Sent complete every time
    /// (base -1), so the items are whatever the character has now, and a
    /// weapon's experience reaches the client the way adventuring's does:
    /// without it the weapon bar stayed at zero while the server counted
    /// (2026-09-16). `field` selects which FastArray this item shape is
    /// written under -- Experience by default, or Certifications.
    ///
    /// `base_key` is the BaseReplicationKey: -1 is the complete state this
    /// server always sent; a retail delta names the key the client already
    /// holds and carries `array_key == base_key + 1` with only the changed
    /// item (pkt236/pkt387/pkt227, design generator).
    /// `leading_bit` is the bit in front of the FastArray header: this server
    /// wrote 0 from the start, retail writes 1 on every field of the block
    /// (reference wire vector and the three captures above). The reader that
    /// consumes it is not located (docs/open-defects.md "The FastArray bit
    /// before ArrayReplicationKey"), so it is a parameter, not a decision.
    /// The defaults are what every caller before the certification delta got.
    static BunchWriter component(const std::vector<ExperienceItem>& items, uint64_t guid, uint32_t array_key,
                                  uint32_t field = kExperienceField, int32_t base_key = -1,
                                  bool leading_bit = false);
};

}
