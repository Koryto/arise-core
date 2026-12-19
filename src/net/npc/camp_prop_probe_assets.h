#pragma once
#include <array>
#include <string_view>

namespace aoc::net {
// Diagnostic inputs only, not a world-placement catalog. Source: private
// AshesOfCreation/extracted/design-data/PopulationAsset.json:263806-263808
// (6064632632562156560) and :235086-235088 (6064632065681457153).
// The Blueprint-generated class names come from the matching extracted/json
// CSQ_INTS_NEW/CSQ_PROP_SecondSwordWatchtower.json and
// SQ_0030_FieldAndStream/SM_HuVaelune_Tent_CAMP_Props_Blueprint.json.
// Class acceptance is the manual test's question, not a claim of this table.
struct CampPropProbeAsset {
    std::string_view name;
    std::string_view class_path;
    double offset_x_cm;  // Chosen test spacing, not a retail placement.
    std::string_view sight;  // What the tester looks for, read off the class name.
};
inline constexpr std::array<CampPropProbeAsset, 2> kCampPropProbeAssets{{
    {"tower", "/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/"
              "CSQ_PROP_SecondSwordWatchtower.CSQ_PROP_SecondSwordWatchtower_C", 2000.0,
     "a Second Sword watchtower"},
    {"tent", "/Game/DesignAssets/Quests/SidequestAssets/SQ_0030_FieldAndStream/"
             "SM_HuVaelune_Tent_CAMP_Props_Blueprint.SM_HuVaelune_Tent_CAMP_Props_Blueprint_C", -2000.0,
     "a Vaelune camp tent"},
}};
}  // namespace aoc::net
