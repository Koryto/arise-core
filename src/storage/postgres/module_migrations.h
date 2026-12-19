#pragma once
// Generic seam through which linked private modules contribute database migrations to
// storage/postgres/schema.h without hardcoding module names in the public core.
//
// The definition of registered_module_migrations() is generated at configure time by
// cmake/AocModules.cmake into the aoc_module_migrations static archive (linked by
// aoc_postgres_connection). In a pure public-core build (-DAOC_ENABLE_PRIVATE_MODULES=OFF),
// it returns an empty vector.
#include "storage/postgres/migration_plan.h"

#include <vector>

namespace aoc::storage::pg {

/// Every database migration contributed by linked modules (either legacy numbered entries with
/// module == "core" or module-namespaced entries with module == "<name>").
const std::vector<Migration>& registered_module_migrations();

}  // namespace aoc::storage::pg
