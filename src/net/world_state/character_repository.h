#pragma once
#include "world/character.h"
#include <optional>
#include <string>

namespace aoc::net::world_state {
// Metadata storage is a boundary, not a dependency of the domain object.
// The implementation is aoc::storage::pg::CharacterStore (docs/persistence.md);
// the lobby and the world write the same row, each owning its own columns.
/// A character's `Corruption` and `Corruption_Blight` as stored (docs/pvp-corruption.md).
struct StoredCorruption {
    float corruption = 0;
    float blight = 0;
};

class ICharacterRepository {
public:
    virtual ~ICharacterRepository() = default;
    // Read on every request so lobby refreshes see awards from the running world.
    uint32_t display_level(const std::string& id, uint32_t legacy_level,
                           const world::ExperienceCurve& curve) const {
        const auto total = experience(id);
        return total ? curve.level_for(*total) : legacy_level;
    }
    virtual std::optional<int64_t> experience(const std::string& id) const = 0;
    virtual void save_experience(const std::string& id, int64_t total) = 0;
    // A live name is published only after its metadata write succeeds. A repository without that ability
    // must refuse rather than acknowledge a rename that would disappear on the next login.
    virtual void save_name(const std::string&, const std::string&) { throw std::invalid_argument("Character names cannot be saved by this repository"); }
    // The XP total and the level it reaches, in one write (the level-up path: `characters.level` is what the
    // account's highest level reads). A repository that keeps no level stores the total only.
    virtual void save_progress(const std::string& id, int64_t total, uint32_t /*level*/) { save_experience(id, total); }
    virtual std::optional<int64_t> experience_debt(const std::string& /*id*/) const { return std::nullopt; }
    // Debt repayment and the resulting XP/level are one durable change.
    virtual void save_progress(const std::string& id, int64_t total, uint32_t level, int64_t /*debt*/) {
        save_progress(id, total, level);
    }
    /// What the character was last left holding; nothing for a character the repository does not know. A repository
    /// that keeps none reads as nothing, and the character starts at 0.
    virtual std::optional<StoredCorruption> corruption(const std::string& /*id*/) const { return std::nullopt; }
    /// Writes both values in one statement. A repository that keeps none forgets them, as `save_progress` forgets the
    /// debt: it exists for the database store and for tests that need no persistence.
    virtual void save_corruption(const std::string& /*id*/, float /*corruption*/, float /*blight*/) {}
    virtual std::optional<world::CharacterIdentity> find(const std::string& id) const = 0;
};
}
