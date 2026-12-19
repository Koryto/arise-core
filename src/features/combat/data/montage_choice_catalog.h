#pragma once

#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

struct MontageChoice {
    std::string expression;
    std::vector<std::string> animation_paths;
    int targeting_key = 0;
    std::vector<int> hit_keys;
};

struct MontageChoiceResult {
    const MontageChoice* choice = nullptr;
    bool known = false;
    bool refused = false;
};

// An ability chooses the first matching FAbilityMontage entry. Entries with
// no animation can still fire HitKeys: Protect's caster-owned cancel does.
class MontageChoiceCatalog {
public:
    static MontageChoiceCatalog load(const std::filesystem::path& path);
    MontageChoiceResult select(std::string_view ability,
        const std::function<std::optional<double>(const std::string&)>& evaluate, uint64_t ability_id = 0) const;
    const MontageChoice* choose(std::string_view ability,
        const std::function<std::optional<double>(const std::string&)>& evaluate, uint64_t ability_id = 0) const {
        return select(ability, evaluate, ability_id).choice;
    }
    bool contains(std::string_view ability, uint64_t ability_id = 0) const {
        return choices_for(ability, ability_id) != nullptr;
    }
    bool has_instant(std::string_view ability, uint64_t ability_id = 0) const;
    const std::vector<MontageChoice>* choices_for(std::string_view ability, uint64_t ability_id = 0) const;
    /// Verify an animated AoE step on an ability that mixes locked-melee and AoE steps.
    /// When `requested` selects a non-locked (AoE) step whose authored choice expression
    /// explicitly evaluates to 0.0 on the server, returns the first matching locked-melee
    /// step whose expression is empty or evaluates non-zero. Fails open (keeps `requested`)
    /// for locked-melee steps, unknown abilities, or unevaluable expressions.
    int resolve_animated_aoe_step(std::string_view ability, int requested,
        const std::function<bool(size_t)>& is_locked_melee_step,
        const std::function<std::optional<double>(const std::string&)>& evaluate,
        uint64_t ability_id = 0) const;
    size_t size() const { return abilities_.size(); }

private:
    std::map<std::string, std::vector<MontageChoice>, std::less<>> abilities_;
    std::map<std::string, uint64_t, std::less<>> ability_ids_;
};

}  // namespace aoc::abilities
