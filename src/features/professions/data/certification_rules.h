#pragma once
// When a profession may change its certification tier (Novice .. Grandmaster, design/profession-certifications.json)
// and whether a character's stored certifications stay within each tier's MaximumAllowable cap.
// Pure functions of the catalog and what the character holds -- no state, no network, no database.
//
// UNVERIFIED -- no protocol observations states the rules, only that a Promote/Demote dialogue action exists
// (EDialogueActionType::SetCertificationLevel, ECertificationAction Promote 0 / Demote 1,
// client type layout, :5402-5407) and what the tier records carry (MinLevel/MaxLevel/
// HasMaximumAllowable/MaximumAllowable, :17560-17571). Every rule below is an assumption that needs a retail probe:
//  - the level condition (the profession's level has reached the MaxLevel of the tier it holds),
//  - the MaximumAllowable cap counted cumulatively (professions at that tier OR HIGHER),
//  - a demotion steps down one tier and costs nothing (the XP past the lower tier's cap comes down to it: GameServer's
//    hold_experience_to_certification, certifications.cpp, #1214),
//  - the refusal texts.
#include "world/leveling_types.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::professions {

/// What a character holds above Novice: leveling type -> certification guid. A profession with no entry is at the
/// starting tier (player.character_certifications has no row for Novice).
using HeldCertifications = std::map<uint64_t, uint64_t>;

/// The tier a request ends at, or why it does not happen (`target` null, `refusal` the player-facing text).
struct CertificationChange {
    const aoc::world::CertificationRecord* target = nullptr;
    std::string refusal;
};

/// One tier whose cumulative MaximumAllowable cap a character currently exceeds (professions at `tier` or higher).
struct TierCapBreach {
    int tier = 0;
    std::string tier_name;
    int held = 0;
    int limit = 0;
};

/// Result of auditing a character's held certifications against design/profession-certifications.json's cumulative caps.
struct CapAudit {
    std::vector<TierCapBreach> breaches;

    bool exceeded() const { return !breaches.empty(); }
    /// Compact log description such as "Apprentice 6/5, Journeyman 5/4" (empty when within all caps).
    std::string summary() const;
};

/// Audits `held` against every capped tier in `catalog` (Apprentice 5, Journeyman 4, Master 3, Grandmaster 2, counted
/// cumulatively for professions at that tier or higher). Professions at Novice (tier 0) or unknown guids are ignored.
CapAudit audit_caps(const aoc::world::LevelingCatalog& catalog, const HeldCertifications& held);

/// The tier one above the one `type` holds in `held`, for a profession at `experience`. Refused at the top tier, below
/// the held tier's MaxLevel (Novice -> Apprentice needs level 10 = 40,000 XP, design/profession-level-curves.json),
/// and, while `capped` (AOC_CERTIFICATION_CAPS=retail, the default), when the target tier or a lower capped one would
/// then be held by more professions than its MaximumAllowable.
CertificationChange promotion(const aoc::world::LevelingCatalog& catalog, const aoc::world::LevelingType& type,
                              int64_t experience, const HeldCertifications& held, bool capped = true);

/// One tier below `certification`; refused at the starting tier. No cost; the commit holds the XP to the lower tier's
/// cap (only on demotion, never on promotion).
CertificationChange demotion(const aoc::world::LevelingCatalog& catalog, uint64_t certification);

}  // namespace aoc::professions
