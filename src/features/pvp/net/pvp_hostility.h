#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <unordered_map>

namespace aoc::pvp {

/// Original player recipient of an admitted direct attack. Delayed hits copy
/// this value; later casts or selection changes cannot supply its intent.
struct PvpAttackIntent {
    std::string attacker;
    std::string target;
};

/// Directed personal aggression, recorded only after a confirmed targeted
/// attack. The caller checks original intent, harm admission and affiliation.
/// Incidental area hits and PvP tier changes never enter this component.
class PvpHostility {
public:
    /// Records attacker -> victim, refreshing that pair's explicit lifetime.
    /// Empty/self pairs and nonpositive windows are refused. No default window
    /// or repeated-incidental-hit promotion is inferred from native tier data.
    bool record_targeted_attack(const std::string& victim, const std::string& attacker,
        std::chrono::steady_clock::time_point now, std::chrono::milliseconds window);

    bool can_retaliate(const std::string& defender, const std::string& attacker,
        std::chrono::steady_clock::time_point now) const noexcept;
    bool has_personal_hostility(const std::string& first, const std::string& second,
        std::chrono::steady_clock::time_point now) const noexcept;

    /// Forget either endpoint on death, disconnect or character unseat.
    void clear_character(const std::string& character) noexcept;
    /// Forget both directions, for example when players join the same group.
    void clear_pair(const std::string& first, const std::string& second) noexcept;
    void prune_expired(std::chrono::steady_clock::time_point now) noexcept;

    std::size_t size() const noexcept { return pair_count_; }

private:
    void clear_direction(const std::string& victim, const std::string& attacker) noexcept;

    // Full character IDs remain the equality keys; a hash is never identity.
    // Nested maps let permission lookups use the original strings without
    // allocating a copied pair key on every candidate/hop.
    using Attackers = std::unordered_map<std::string, std::chrono::steady_clock::time_point>;
    std::unordered_map<std::string, Attackers> entries_;
    std::size_t pair_count_ = 0;
};

}  // namespace aoc::pvp
