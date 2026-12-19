#pragma once
// The characters as a world the effect engine writes to (world/status_effects.h,
// net/effect_engine.h).
//
// The engine knows an actor by a number and asks the world for it; a
// character is known by its id string and lives behind `WorldState`'s lock,
// copied out as a snapshot and changed through `mutate`. This is the adapter
// between the two: an actor id per logged-in character, bound when the
// character comes into the world and unbound when the connection restarts,
// and every one of the engine's writes turned into one `mutate`.
//
// The actor id is the pawn's block base, the guid the client knows its own
// pawn by; the server has it from the moment the character logs in and it
// is unique per connection. The mobs' actor guids come from another range,
// so the two worlds never claim the same number
// (`world::CompositeEffectWorld`).
#include "net/world_state/world_state.h"
#include "stats/stat_design_data.h"
#include "world/status_effects.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::net {

class CharacterEffectWorld : public aoc::world::IEffectWorld {
public:
    explicit CharacterEffectWorld(world_state::WorldState& characters) : characters_(characters) {}

    /// The stat design, for reading a character's sheet by a stat's name
    /// when an expression asks `GetStat(GetTarget(), ...)` of it. Set once
    /// it has been read; until then the moved stats answer alone.
    void set_stat_design(const aoc::stats::StatDesignData* design) { design_ = design; }

    /// The alignments every character carries: `PlayerPawn_C`'s starting
    /// set, `Player` and `NonCombatant`, which `send_alignments` replicates
    /// and `HasAlignment(GetTarget(), ...)` asks of a character. Nothing until
    /// the design data has them, and then the question is refused.
    void set_alignments(std::optional<std::vector<uint64_t>> alignments) { alignments_ = std::move(alignments); }

    /// Live recipient movement for `IsMoving(GetTarget())`; absent means unknown.
    void set_moving(std::function<std::optional<bool>(const std::string&)> moving) { moving_ = std::move(moving); }

    /// A character comes into the world under an actor id (maintains O(1) reverse lookup by character id).
    void bind(uint64_t actor, std::string character_id);
    void unbind(uint64_t actor);
    void unbind_character(const std::string& character_id);
    std::optional<uint64_t> actor_of(const std::string& character_id) const;
    std::optional<std::string> character_of(uint64_t actor) const {
        const auto it = actors_.find(actor);
        return it == actors_.end() ? std::nullopt : std::optional<std::string>(it->second);
    }

    // ---- IEffectWorld ----

    std::optional<aoc::world::EffectTargetView> view(uint64_t actor) const override;
    bool has(uint64_t actor) const override;
    bool alive(uint64_t actor) const override;
    float move_stat(uint64_t actor, const std::string& stat, float by,
                    std::optional<float> low, std::optional<float> high) override;
    aoc::world::HoldResult hold_effect(uint64_t actor, aoc::world::StatusEffect effect,
                                       const aoc::world::StackOrder& order = {}) override;
    float restore(uint64_t actor, float amount) override;
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> expired(
            std::chrono::steady_clock::time_point now) override;
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> due_ticks(
            std::chrono::steady_clock::time_point now) override;

private:
    world_state::WorldState& characters_;
    const aoc::stats::StatDesignData* design_ = nullptr;
    std::optional<std::vector<uint64_t>> alignments_;
    std::function<std::optional<bool>(const std::string&)> moving_;
    std::map<uint64_t, std::string> actors_;
    std::unordered_map<std::string, uint64_t> by_character_;
};

}  // namespace aoc::net
