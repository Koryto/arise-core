#pragma once

#include "world/npc.h"
#include "util/runtime_paths.h"

#include <filesystem>
#include <fstream>

namespace aoc::net {

struct LoadedNpcRoster {
    std::filesystem::path path;
    world::NpcRoster roster;
};

// One lookup policy for bootstrap and combat. Explicit paths never fall back
// to the bundled roster; an intentional empty world uses {"npcs":[]}.
LoadedNpcRoster load_npc_roster(const std::string& configured = {});

} // namespace aoc::net
