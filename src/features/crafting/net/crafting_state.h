#pragma once
// A station craft the server accepted and has not finished: the 943 as
// validated, and when retail's silence ends (features/crafting/net/station_craft.h).
#include "features/crafting/wire/crafting_station_codec.h"
#include "protocol/emit/crafting_codec.h"

#include <chrono>
#include <optional>

struct CraftingState {
    struct Pending {
        aoc::protocol::emit::StartCraftRequest request;
        std::chrono::steady_clock::time_point due;
        /// A commodity crate's 943, whole (it carries TagResources, which `request`'s reader does not model): `request` then names only the station and recipe.
        std::optional<aoc::protocol::emit::StartCraft> crate;
    };
    std::optional<Pending> pending;

    void reset() { pending.reset(); }
};
