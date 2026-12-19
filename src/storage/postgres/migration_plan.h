#pragma once
// Which migrations a database still needs, decided from version keys alone
// so that it can be tested without a database (test_schema_migrations).
//
// A migration runs whenever its (module, version) key is missing from
// public.schema_version, not only when it is above the newest one applied.
// Core migrations (module == "core") always run before non-core module
// namespaces ("shop", "anticheat", "accounts", "management", "qol", ...), so
// private modules can evolve their own version sequences (1, 2, 3, ...)
// without colliding with core version numbers or bumping core test pins.
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::storage::pg {

// One migration: its number, what it does, its SQL, and the module namespace
// it belongs to ("core" by default for core and legacy numbered migrations).
struct Migration {
    int version;
    const char* description;
    const char* statements;
    const char* module = "core";
};

inline std::string migration_module_of(const Migration& migration) {
    return (migration.module && *migration.module) ? std::string(migration.module) : std::string("core");
}

inline bool has_migration(const std::vector<Migration>& list, std::string_view module, int version) {
    for (const auto& migration : list) {
        const std::string_view mod =
            (migration.module && *migration.module) ? std::string_view(migration.module) : std::string_view("core");
        if (mod == module && migration.version == version) return true;
    }
    return false;
}

// Legacy single-namespace plan (kept for tests of the original core ordering rule).
struct MigrationPlan {
    std::vector<int> to_run;   // known and not applied yet, ascending
    std::vector<int> unknown;  // applied, but not a migration this build has
};

inline MigrationPlan plan_migrations(const std::set<int>& applied, const std::vector<int>& known) {
    const std::set<int> known_set(known.begin(), known.end());
    MigrationPlan plan;
    for (const int version : known_set)
        if (!applied.count(version)) plan.to_run.push_back(version);
    for (const int version : applied)
        if (!known_set.count(version)) plan.unknown.push_back(version);
    return plan;
}

// Module-namespaced key in public.schema_version(module, version).
// Ordering: "core" always precedes non-core modules; within a module, ascending by version.
struct MigrationKey {
    std::string module = "core";
    int version = 0;

    bool operator==(const MigrationKey&) const = default;
    bool operator<(const MigrationKey& other) const {
        const bool a_core = (module == "core");
        const bool b_core = (other.module == "core");
        if (a_core != b_core) return a_core;
        if (module != other.module) return module < other.module;
        return version < other.version;
    }
};

struct ModuleMigrationPlan {
    std::vector<MigrationKey> to_run;   // known and not applied yet, core first then module-ascending
    std::vector<MigrationKey> unknown;  // applied in DB, but not known to this build
};

inline ModuleMigrationPlan plan_module_migrations(const std::set<MigrationKey>& applied,
                                                  const std::vector<MigrationKey>& known) {
    const std::set<MigrationKey> known_set(known.begin(), known.end());
    ModuleMigrationPlan plan;
    for (const auto& key : known_set)
        if (!applied.count(key)) plan.to_run.push_back(key);
    for (const auto& key : applied)
        if (!known_set.count(key)) plan.unknown.push_back(key);
    return plan;
}

}  // namespace aoc::storage::pg
