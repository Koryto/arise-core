#pragma once
// Whether a character stands in a go-to area: the rule a GoTo objective is moved on by. The story
// quests ask it (world/story_quest_state.h `arrived`, which net/game_server/story_quests.inl
// `settle_story_quests` calls for each character once a second); it lives here, apart from them,
// so that it can be asked and tested on its own.
#include <array>
#include <optional>
#include <vector>

namespace aoc::world {

/// One area of a GoTo objective: a location of its GoToData's MapMarkerData, an
/// FObjectiveIndicatorCluster (client type layout,
/// :15562-15575), reduced to the two fields that decide arrival -- its Center (+0x28, three doubles)
/// and its Radius (+0x40, a float), both in cm. What else the cluster carries (the display, the
/// points) is how the client draws it.
struct GoToArea {
    std::array<double, 3> center{};
    float radius = 0;
};

/// How far outside an area's radius a character may stand and still be in it, in cm. This server's
/// own allowance, not a retail value: no capture holds a GoTo objective succeeding
/// (protocol/emit/quest_codec.h lists the forms captured, and none is one), so how close retail
/// asks a character to come is not in the sources.
inline constexpr double kGoToSlackCm = 200;

/// The character stands at (x, y): the distance in cm from there to the centre of the first area
/// whose radius plus kGoToSlackCm reaches it, or nothing when no area does (an empty list
/// included). The first that holds wins, in the order given, and the answer is its distance, not
/// the nearest area's. There is no z: arrival is measured on the ground plane alone.
std::optional<double> goto_reached(const std::vector<GoToArea>& areas, double x, double y);

}  // namespace aoc::world
