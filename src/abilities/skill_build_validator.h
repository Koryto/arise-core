#pragma once
#include "abilities/skill_tree_catalog.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::abilities {
struct HeldRank {
    uint64_t tree = 0;
    uint64_t rank = 0;
    // Grant providers must set false; grants can satisfy links but never spend points.
    bool purchased = true;
};
struct RefundedRank {
    HeldRank held;
    std::string reason;
    std::map<uint64_t, int64_t> points;
};
struct SkillRepairPlan {
    std::vector<HeldRank> kept;
    std::vector<RefundedRank> refunds;
    std::map<uint64_t, int64_t> points;
};
// Approved emulator hardening, NOT a recovered retail refund failure RPC.
// Planning is read-only. A login may log this plan but must not apply it before
// operator approval; no live repair switch is exposed by this change.
class SkillBuildValidator {
public:
    explicit SkillBuildValidator(const SkillTreeCatalog& catalog) : catalog_(catalog) {}
    bool purchased(const HeldRank& held) const;
    std::string retention_refusal(const std::vector<HeldRank>& held, const HeldRank& rank) const;
    /// The paid ranks `after` keeps that the refunds from `before` leave without what they need (a prerequisite,
    /// PointRequirement), each with why and the points it returns, in the order they fall. They go with the
    /// refund: the respec stands and no orphan is kept (docs/skill-refund-hardening.md, #153).
    std::vector<RefundedRank> invalidated(const std::vector<HeldRank>& before, std::vector<HeldRank> after) const;
    SkillRepairPlan repair(const std::vector<HeldRank>& held) const;
private:
    const SkillTreeCatalog& catalog_;
    std::map<uint64_t, int64_t> costs(const HeldRank& held) const;
};
} // namespace aoc::abilities
