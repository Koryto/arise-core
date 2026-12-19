#include "features/combat/net/friendly_target_order.h"

#include "abilities/targeting_catalog.h"
#include "features/combat/net/friendly_heal_chain.h"
#include "stats/stat_design_data.h"
#include "stats/stat_expression.h"
#include "world/npc_effect_context.h"
#include "world/status_effects.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace aoc::net {
namespace {

float distance(const FriendlyHealTarget& from, const FriendlyHealTarget& to) {
    // Native Distance sorter protocol-ref..37D and GetDistanceBetween:
    // double XYZ delta/square/sqrt, then one conversion to float32.
    const double dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    const auto result = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
    if (!std::isfinite(result)) throw aoc::stats::ExpressionError("non-finite friendly target distance");
    return result;
}

// This targeting expression has a distinct previous Source, not the
// original Instigator of the hit. Do not alias the caster in EffectUse.
class TargetOrderContext final : public aoc::world::EffectContext {
public:
    TargetOrderContext(const FriendlyHealTarget& from, const FriendlyHealTarget& to,
        const aoc::world::EffectTargetView& view, const aoc::stats::StatDesignData& design,
        const aoc::world::EffectUse* use)
        : EffectContext(view, &design, std::chrono::steady_clock::now(), use), from_(from), to_(to), use_(use) {}

    float call(std::string_view function, const std::vector<aoc::stats::Argument>& args) override {
        if (function == "GetSource" && args.empty()) return kSource;
        if (function == "GetDistanceBetween" && args.size() == 2) {
            const auto from = actor(args[0]);
            const auto to = actor(args[1]);
            return distance(from, to);
        }
        if (function == "GetStat" && !args.empty() && !args[0].record && !args[0].text
            && args[0].number == kSource) {
            // The previous hop has no supplied stat view; never substitute another actor's sheet.
            if (from_.actor != to_.actor)
                throw aoc::stats::ExpressionError("friendly sorting has no previous-source stat view");
            auto target = args;
            target[0].number = EffectContext::call("GetTarget", {});
            return EffectContext::call(function, target);
        }
        return EffectContext::call(function, args);
    }

private:
    FriendlyHealTarget actor(const aoc::stats::Argument& arg) const {
        if (!arg.record && !arg.text) {
            if (arg.number == kSource) return from_;
            if (arg.number == kTarget) return to_;
            if (arg.number == kInstigator && use_ && use_->caster_at) {
                const auto& at = *use_->caster_at;
                return {0, at[0], at[1], at[2]};
            }
        }
        throw aoc::stats::ExpressionError("unknown friendly sorting actor");
    }
    const FriendlyHealTarget& from_;
    const FriendlyHealTarget& to_;
    const aoc::world::EffectUse* use_;
};

int32_t integer_score(float value) {
    // protocol-ref calls protocol-ref; its CVTTSD2SI at protocol-ref
    // truncates toward zero. SSE's invalid/out-of-range result is INT_MIN.
    const double wide = value;
    if (!std::isfinite(wide) || wide < std::numeric_limits<int32_t>::min()
        || wide > std::numeric_limits<int32_t>::max()) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(value);
}

}  // namespace

std::vector<size_t> order_friendly_targets(const std::vector<FriendlyHealTarget>& targets,
    const FriendlyHealTarget& origin,
    const std::function<bool(const FriendlyHealTarget&, const FriendlyHealTarget&)>& reaches,
    const FriendlyHealPriorityOf& priority) {
    std::vector<size_t> order;
    if (!priority) {
        for (size_t i = 0; i < targets.size(); ++i)
            if (reaches(origin, targets[i])) order.push_back(i);
        const auto old_distance = [&](size_t i) {
            const auto& target = targets[i];
            return std::hypot(target.x - origin.x, target.y - origin.y, target.z - origin.z);
        };
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const auto da = old_distance(a), db = old_distance(b);
            return da != db ? da < db : targets[a].actor < targets[b].actor;
        });
        return order;
    }
    std::vector<std::pair<size_t, FriendlyHealPriority>> scored;
    for (size_t i = 0; i < targets.size(); ++i)
        if (reaches(origin, targets[i]))
            if (const auto score = priority(origin, targets[i])) scored.emplace_back(i, *score);
    // Native protocol-ref appends each matched tier before its unmatched
    // candidates enter the next tier. Score sorts signed integers high
    // first (protocol-ref..42), not health deficit or party membership.
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        return a.second.tier != b.second.tier ? a.second.tier < b.second.tier
                                             : a.second.score > b.second.score;
    });
    for (const auto& [i, score] : scored) order.push_back(i);
    return order;
}

std::optional<FriendlyHealPriority> friendly_target_priority(
    const std::vector<aoc::abilities::TargetSorting>& rules,
    const FriendlyHealTarget& source, const FriendlyHealTarget& target,
    const aoc::world::EffectTargetView& view, const aoc::stats::StatDesignData& design,
    const aoc::world::EffectUse* use) {
    TargetOrderContext context(source, target, view, design, use);
    if (rules.empty()) return FriendlyHealPriority{};  // known empty Sorting: leave query order alone
    for (size_t tier = 0; tier < rules.size(); ++tier) {
        const auto& rule = rules[tier];
        switch (rule.method) {
        case aoc::abilities::TargetSortingMethod::None:
            return FriendlyHealPriority{tier, 0};
        case aoc::abilities::TargetSortingMethod::Distance:
            return FriendlyHealPriority{tier, -static_cast<double>(distance(source, target))};
        case aoc::abilities::TargetSortingMethod::Score:
            if (rule.filter.empty() || aoc::stats::evaluate(rule.filter, context) != 0) {
                const auto score = rule.score.empty() ? 0 : integer_score(aoc::stats::evaluate(rule.score, context));
                return FriendlyHealPriority{tier, static_cast<double>(score)};
            }
            break;
        default:
            throw aoc::stats::ExpressionError("unsupported friendly target sorting method");
        }
    }
    return std::nullopt;
}

}  // namespace aoc::net
