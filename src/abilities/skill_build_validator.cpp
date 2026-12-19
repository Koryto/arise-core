#include "abilities/skill_build_validator.h"
#include "abilities/skill_purchase_rules.h"
#include <algorithm>
#include <set>
#include <tuple>

namespace aoc::abilities {
namespace {
bool contains(const std::vector<HeldRank>& held, const HeldRank& rank) {
    return std::any_of(held.begin(), held.end(), [&](const auto& h) {
        return h.tree == rank.tree && h.rank == rank.rank;
    });
}
}
bool SkillBuildValidator::purchased(const HeldRank& held) const {
    const auto* node = catalog_.node_of_rank(held.tree, held.rank);
    return held.purchased && node && !node->auto_granted;
}
std::map<uint64_t, int64_t> SkillBuildValidator::costs(const HeldRank& held) const {
    std::map<uint64_t, int64_t> out;
    if (!purchased(held)) return out;
    const auto* node = catalog_.node_of_rank(held.tree, held.rank);
    const SkillRank* rank = nullptr;
    for (const auto& r : node->ranks) if (r.id == held.rank) rank = &r;
    for (const auto& choice : node->choices)
        for (const auto& r : choice.ranks) if (r.id == held.rank) rank = &r;
    if (rank) for (const auto& cost : rank->cost_points) out[cost.type] += cost.quantity;
    return out;
}
std::string SkillBuildValidator::retention_refusal(const std::vector<HeldRank>& held, const HeldRank& rank) const {
    if (!purchased(rank)) return {}; // Unknown data and grants are never destructively repaired.
    const auto* tree = catalog_.find_by_id(rank.tree);
    const auto* node = catalog_.node_of_rank(rank.tree, rank.rank);
    if (node->unresolved_prerequisites) return {}; // Insufficient evidence: keep, do not guess.
    if (!node->prerequisites.empty() && skill_rules::has_root(*tree))
        if (auto refusal = skill_rules::links_refusal(*tree, *node, held); !refusal.empty()) return refusal;
    // Emulator policy: actual exported paid costs in this tree strictly below
    // this node's tier (`spent_below_tier`), excluding this rank and auto-grants,
    // must fund PointRequirement so same-/higher-tier ranks cannot prop each
    // other up after a refund or in a stored build (#1847).
    if (node->point_requirement > 0) {
        const int64_t spent = skill_rules::spent_below_tier(catalog_, rank.tree, rank.rank, node->point_requirement, held);
        if (spent < node->point_requirement) {
            // Some exported Stage nodes cannot reach their threshold under this
            // policy even with every other lower-tier paid rank held (Mage_Blizzard,
            // Ranger_CallOfTheWild in design/skill-trees.json). Their counting rule
            // is unknown: do not lock refunds or propose deletion.
            int64_t maximum = 0;
            std::set<uint64_t> counted;
            const auto count = [&](const std::vector<SkillRank>& ranks) {
                for (const auto& r : ranks) {
                    if (r.id == rank.rank || !counted.insert(r.id).second) continue;
                    for (const auto& [type, quantity] : costs({rank.tree, r.id})) {
                        (void)type;
                        maximum += quantity;
                    }
                }
            };
            for (const auto& n : tree->nodes) {
                if (n.point_requirement >= node->point_requirement) continue;
                count(n.ranks);
                for (const auto& choice : n.choices) count(choice.ranks);
            }
            if (maximum >= node->point_requirement)
                return "needs " + std::to_string(node->point_requirement) + " spent points in this tree";
        }
    }
    return {};
}
std::vector<RefundedRank> SkillBuildValidator::invalidated(const std::vector<HeldRank>& before,
                                                           std::vector<HeldRank> after) const {
    std::set<uint64_t> refunded_trees;
    for (const auto& h : before)
        if (!contains(after, h) && purchased(h)) refunded_trees.insert(h.tree);
    // What the refund invalidates: a rank valid before it and not after. One that was not valid before
    // (purchases do not price PointRequirement: a Summoner buys Summoner_Vessel_Choice2's free vessel
    // without the 4 paid points it needs) is left alone; repair still lists it. One taken out can leave
    // another without what it needs (a chain of ranks), so this runs to a fixed point.
    std::vector<RefundedRank> out;
    for (bool changed = true; changed;) {
        changed = false;
        for (auto at = after.begin(); at != after.end(); ++at) {
            if (!refunded_trees.contains(at->tree)) continue;
            auto reason = retention_refusal(after, *at);
            if (reason.empty() || !retention_refusal(before, *at).empty()) continue;
            out.push_back({*at, std::move(reason), costs(*at)});
            after.erase(at);
            changed = true;
            break;
        }
    }
    return out;
}
SkillRepairPlan SkillBuildValidator::repair(const std::vector<HeldRank>& held) const {
    SkillRepairPlan plan;
    plan.kept = held;
    // Stable order independent of storage/query order. Remove only one orphan
    // before recomputing; deterministic fixed point handles cascading refunds.
    std::sort(plan.kept.begin(), plan.kept.end(), [](const auto& a, const auto& b) {
        return std::tie(a.tree, a.rank, a.purchased) < std::tie(b.tree, b.rank, b.purchased);
    });
    plan.kept.erase(std::unique(plan.kept.begin(), plan.kept.end(), [](const auto& a, const auto& b) {
        return a.tree == b.tree && a.rank == b.rank;
    }), plan.kept.end());
    while (true) {
        bool changed = false;
        for (auto at = plan.kept.begin(); at != plan.kept.end(); ++at) {
            const auto reason = retention_refusal(plan.kept, *at);
            if (reason.empty()) continue;
            const auto points = costs(*at);
            for (const auto& [type, quantity] : points) plan.points[type] += quantity;
            plan.refunds.push_back({*at, reason, points});
            plan.kept.erase(at);
            changed = true;
            break;
        }
        if (!changed) return plan;
    }
}
} // namespace aoc::abilities
