#pragma once
// config/citizenship.json: the Citizenship Manager's rules (docs/citizenship.md, sections 3 to 5) -- the fee, the
// minimum level, the renounce cooldown, the dues formula and schedule. Retail data with its sources in the file's
// "_sources"; our own deviations belong in a tuning file, not here. `load` throws when the file is missing or
// malformed: a server without these rules has no citizenship to offer.
#include <cstdint>
#include <filesystem>

namespace aoc::world {

struct CitizenshipRules {
    int32_t fee_vouchers = 0;                // 261 CitizenshipCost
    uint64_t tax_voucher_item = 0;           // the item a voucher is
    uint64_t tax_receipts_tier = 0;          // CurrencyTierDef the 266 callout names
    uint64_t add_response_id = 0;            // ActionResponse AddNodeCitizenship
    uint64_t remove_response_id = 0;         // ActionResponse RemoveNodeCitizenship
    uint64_t vendor_def = 0;                 // 261 VendorDefRecordGuid
    int32_t min_level = 0;
    int64_t renounce_cooldown_seconds = 0;

    // CitizenshipDuesDef
    int32_t base_vouchers = 0;
    int32_t level_divisor = 1;
    int32_t rank_divisor = 1;
    double non_property_owner_impact = 1.0;
    int32_t period_weeks = 2;
    int64_t anchor_unix = 0;                 // a due time on the schedule's grid
    int32_t overdue_days = 0;
    int32_t late_fee = 0;

    // The dues' tunables (config/citizenship.json "dues", docs/dev-settings.md): the defaults are the research's
    // finding on 48 retail 209s (docs/citizenship.md section 5); each is a switch in case it proves wrong.
    enum class Snapshot { PeriodRoll, Live };       // stored impacts retaken at the period roll | on every 209/payment
    enum class RankMode { Position, JoinOrder };    // the citizen's current place (compacts) | the join number
    enum class LevelMode { AccountHighest, Character };
    enum class Rounding { Floor, Round, Ceil };
    Snapshot snapshot = Snapshot::PeriodRoll;
    RankMode rank_mode = RankMode::Position;
    LevelMode level_mode = LevelMode::AccountHighest;
    Rounding rounding = Rounding::Floor;
    double minimum_impact = 1.0;

    /// The three factors of one dues amount and their floor.
    struct Dues {
        double level_impact = 1.0;
        double rank_impact = 1.0;
        double non_property_owner_impact = 1.0;
        int32_t required = 0;
    };
    /// Impacts from the level and the rank: each divisor quotient, at least `minimum_impact`.
    Dues dues(int32_t highest_level, int32_t rank) const;
    /// floor(base * level * rank * non-property-owner) from already known impacts (the 209 carries them as doubles).
    int32_t required_from(double level_impact, double rank_impact, double non_property_owner) const;
    /// The first due time on the grid strictly after `after` (unix seconds).
    int64_t next_due(int64_t after) const;
    /// A due time's late-fees date (the 209's LateFeesDueTime).
    int64_t late_fees_due(int64_t due) const { return due + static_cast<int64_t>(overdue_days) * 86400; }

    static CitizenshipRules load(const std::filesystem::path& path);
};

}  // namespace aoc::world
