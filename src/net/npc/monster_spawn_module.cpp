// Holds the bodies moved out of monster_spawn_module.h.
// The header's own file comment explains the thing.
#include "net/npc/monster_spawn_module.h"

#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::net {

const world::MonsterCatalog& MonsterSpawnModule::reload(const std::string& configured) {
    const auto path = configured.empty()
        ? util::resolve_runtime_directory("config/monsters/blueprints")
        : std::filesystem::path(configured);
    // Read once per reload: the outfits are a few hundred rows and the
    // catalog is the only thing that needs them.
    const auto gear = world::NpcAppearanceCatalog::load(
        util::resolve_runtime_directory("design") / "npc-appearances.json");
    auto candidate = std::make_shared<world::MonsterCatalog>(
        world::MonsterCatalog::load(
            path, &gear,
            util::resolve_config_file("design-corrections.json", path.parent_path().parent_path())));
    // A broken dependency graph must not replace the last usable catalog.
    if (candidate->definitions().empty()) {
        const auto reason = candidate->rejected().empty() ? "no Blueprint classes found"
            : candidate->rejected().front().class_path + ": " + candidate->rejected().front().reason;
        throw std::runtime_error("No supported monsters in " + path.string() + ": " + reason);
    }
    // Say what got dressed: an outfit file that failed to resolve, or a
    // record whose gear is not in it, is otherwise only visible as a
    // creature standing there naked in the game.
    size_t dressed = 0;
    for (const auto& [path, definition] : candidate->definitions())
        if (!definition->gear.empty()) ++dressed;
    spdlog::info("[Population] Outfits: {} records, {} of {} creatures dressed",
                 gear.size(), dressed, candidate->definitions().size());
    catalog_ = std::move(candidate);
    return *catalog_;
}

}  // namespace aoc::net
