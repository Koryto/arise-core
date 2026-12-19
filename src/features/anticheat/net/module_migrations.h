#pragma once
// The one function of the seam (module.h) that storage/postgres/schema.h reaches, declared here on its own because schema.h is included by a hundred files and module.h
// pulls in the JSON library and the dev tools' forward declarations. module.h includes this header; nothing else belongs in it.
#include "storage/postgres/migration_plan.h"

#include <vector>

namespace aoc::anticheat {

/// The module's database migrations, in ascending version order, under the versions they have in the shipped list (schema.h migrations() merges them with the core's by
/// version, so the core's own list has gaps there). The public default (no_module.cpp) has none.
const std::vector<aoc::storage::pg::Migration>& private_migrations();

}  // namespace aoc::anticheat
