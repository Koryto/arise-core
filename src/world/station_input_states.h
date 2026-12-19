#pragma once
// Which h15 CurrentInputStates a station's InteractableComponent sends. Shared by the
// crafting catalog (world/crafting_catalog.h, per class) and the plot station
// emitter (features/plots/wire/station_h15.h); the bits are written by
// CraftingStationEmitter::write_input_states.
#include <optional>
#include <string_view>

namespace aoc::world {

/// The h15 CurrentInputStates a station's InteractableComponent sends, a
/// diff against its class's Blueprint IC template (docs/crafting.md section
/// 1 and "Scribing and the station prompt"):
///  * None: nothing -- a crafting or trade class whose template holds the
///    states already, or the C1 probe;
///  * TemplateOverride: a processing class's input 0 CachedState 0 alone,
///    for the seven whose template holds the states;
///  * FourPublic: CurrentState PublicInteraction on all four inputs
///    (processing: Alchemy_T1 and Stonemasonry_T1);
///  * CraftingPublic: FourPublic and input 0's CachedState
///    PublicInteraction, for a crafting class whose template leaves them
///    Busy (Scribing_T1, Weaponsmithing_T1) -- without it F sends nothing.
enum class StationInputStates { None, TemplateOverride, FourPublic, CraftingPublic };

inline std::string_view station_input_states_name(StationInputStates states) {
    switch (states) {
    case StationInputStates::None: return "none";
    case StationInputStates::TemplateOverride: return "template_override";
    case StationInputStates::FourPublic: return "four_public";
    case StationInputStates::CraftingPublic: return "crafting_public";
    }
    return "none";
}

inline std::optional<StationInputStates> station_input_states_named(std::string_view name) {
    for (const auto states : {StationInputStates::None, StationInputStates::TemplateOverride,
                              StationInputStates::FourPublic, StationInputStates::CraftingPublic})
        if (station_input_states_name(states) == name) return states;
    return std::nullopt;
}

}  // namespace aoc::world
