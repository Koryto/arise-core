#include "world/quest_object_interrupt.h"

#include "world/gathering/harvest_interrupt.h"

namespace aoc::world {

bool quest_object_channel_is_row_chosen(const QuestObjectPlacement& o) { return o.input_pid != 0; }

bool quest_object_use_moved(const QuestObjectPlacement& o, std::chrono::steady_clock::time_point began,
                            std::chrono::steady_clock::time_point last_moved_at) {
    return quest_object_channel_is_row_chosen(o) && harvest_broken(began, last_moved_at, /*dead=*/false) != nullptr;
}

bool quest_object_use_yields_to_client(const QuestObjectPlacement& o) { return quest_object_channel_is_row_chosen(o); }

bool quest_object_opens_for(bool sent, bool used, bool absent, double distance_cm, double open_radius_cm) {
    return sent && !used && !absent && distance_cm <= open_radius_cm;
}

}  // namespace aoc::world
