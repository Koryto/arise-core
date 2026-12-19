#include "world/npc_display_name.h"

#include "world/monster_definition.h"
#include "world/npc.h"

namespace aoc::world {

const std::string& npc_display_name(const NpcPlacement& placement) {
    const auto* definition = placement.monster_definition.get();
    // A class renamed by a house rule is shown by that name wherever its row only repeats the class's own (#1768);
    // a row the population renamed keeps its name.
    if (definition && !definition->display_name_override.empty() &&
        (placement.display_name.empty() || placement.display_name == definition->display_name))
        return definition->display_name_override;
    if (!placement.display_name.empty() || !definition) return placement.display_name;
    return definition->display_name;
}

bool is_name(std::string_view text) { return !text.empty() && text != "0"; }

bool shows_hidden_nameplate(const NpcPlacement& placement) {
    return placement.monster_definition && placement.monster_definition->hides_nameplate &&
           is_name(placement.display_name) && placement_has_appearance(placement);
}

std::string_view open_class_path(const NpcPlacement& placement) {
    constexpr std::string_view kNameless =
        "/Game/DesignAssets/Population/NPC/PCRaces/Quest_NPC_Master_Nameless.Quest_NPC_Master_Nameless_C";
    constexpr std::string_view kQuestNpcMaster =
        "/Game/DesignAssets/Population/NPC/PCRaces/Quest_NPC_Master.Quest_NPC_Master_C";
    const std::string& own = placement.monster_definition->class_path;
    return own == kNameless && shows_hidden_nameplate(placement) ? kQuestNpcMaster : std::string_view(own);
}

}  // namespace aoc::world
