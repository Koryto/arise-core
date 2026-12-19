// Holds the bodies moved out of gatherable_actor_pids.h.
// The header's own file comment explains the thing.
#include "world/gathering/gatherable_actor_pids.h"

namespace aoc::world {

GatherableActorPidCatalog GatherableActorPidCatalog::load(const std::filesystem::path& path) {
    GatherableActorPidCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    // Bound to a local: `.items()` on the temporary `value()` returns
    // would iterate a destroyed object (the same rule gathering.h's own
    // loader follows).
    const auto defs = document.value("defs", nlohmann::json::object());
    for (const auto& [label, entry] : defs.items()) {
        const auto def_id_text = entry.value("gatherable_actor_def_id", std::string{});
        const auto pid_text = entry.value("player_interaction_def_id", std::string{});
        if (def_id_text.empty() || pid_text.empty()) continue;
        try {
            catalog.entries_.push_back(
                {label, std::stoull(def_id_text, nullptr, 0), std::stoull(pid_text, nullptr, 0)});
        } catch (const std::exception&) { continue; }
    }
    return catalog;
}

const uint64_t* GatherableActorPidCatalog::find(uint64_t gatherable_actor_def_id) const {
    for (const auto& e : entries_)
        if (e.gatherable_actor_def_id == gatherable_actor_def_id) return &e.player_interaction_def_id;
    return nullptr;
}

}  // namespace aoc::world
