#include "features/combat/net/applying_hit_groups.h"
#include "features/combat/data/native_hit_event.h"
#include "protocol/emit/hit_confirmation_codec.h"

#include <algorithm>
#include <utility>

namespace aoc::net {

void ApplyingHitGroups::add(const std::string& owner, uint64_t ability, uint32_t instance, int firing,
                            int projectile, const aoc::world::ReactionEvent& event, uint64_t target,
                            size_t redirect_entries) {
    auto& pending = owners_[owner][{ability, instance, event.hit_record, firing, projectile}];
    auto& group = pending.hit;
    if (group.targets.empty()) group.event = event;
    const auto [found, inserted] = pending.redirects.try_emplace(target, redirect_entries);
    if (inserted) {
        group.targets.push_back(target);
        group.contacts.push_back(event);
    } else {
        found->second = std::max(found->second, redirect_entries);
        const auto index = static_cast<size_t>(std::find(group.targets.begin(), group.targets.end(), target)
                                               - group.targets.begin());
        if (event.native_hit && (!group.contacts[index].native_hit
            || event.native_hit->targets.size() > group.contacts[index].native_hit->targets.size()))
            group.contacts[index] = event;
    }
    // Native 146115EF7..5F40 appends every Redirect32 share to the same
    // FHitInst. GetNumTargets reads that raw array count; reaction actors
    // exclude Redirect32 (1463E5420). See docs/tank-fixes.md.
    size_t count = group.targets.size();
    for (const auto& [actor, redirects] : pending.redirects) count += redirects;
    group.event.num_targets = static_cast<int>(count);
}

std::vector<ApplyingHitGroup> ApplyingHitGroups::take(const std::string& owner) {
    std::vector<ApplyingHitGroup> out;
    const auto found = owners_.find(owner);
    if (found == owners_.end()) return out;
    for (auto& [key, pending] : found->second) {
        auto& group = pending.hit;
        auto rows = std::make_shared<aoc::combat::NativeHitEvent>();
        std::vector<aoc::combat::NativeHitTarget> redirects;
        bool complete = true;
        bool header_seen = false;
        for (size_t index = 0; index < group.targets.size(); ++index) {
            const auto actor = group.targets[index];
            const auto& contact = group.contacts[index];
            if (!contact.stat_totals_known) { complete = false; break; }
            const auto count = 1 + pending.redirects.at(actor);
            if (contact.native_hit && contact.native_hit->targets.size() == count
                && std::count_if(contact.native_hit->targets.begin(), contact.native_hit->targets.end(),
                    [](const auto& row) { return !(row.flags & aoc::protocol::emit::kHitRedirect); }) == 1
                && std::count_if(contact.native_hit->targets.begin(), contact.native_hit->targets.end(),
                    [actor](const auto& row) {
                        return row.actor == actor && !(row.flags & aoc::protocol::emit::kHitRedirect);
                    }) == 1) {
                if (!header_seen) {
                    rows->instigator_actor = contact.native_hit->instigator_actor;
                    rows->source_actor = contact.native_hit->source_actor;
                    header_seen = true;
                }
                for (const auto& row : contact.native_hit->targets)
                    if (row.flags & aoc::protocol::emit::kHitRedirect) redirects.push_back(row);
                    else rows->targets.push_back(row);
            } else if (count == 1 && actor && contact.hit_flags) {
                aoc::combat::NativeHitTarget row;
                row.actor = actor; row.valid = true; row.flags = *contact.hit_flags;
                row.stat_mods = contact.stat_mods;
                row.effective_stat_mods = contact.effective_stat_mods;
                if (!contact.target_views.empty()) row.view = contact.target_views.front();
                rows->targets.push_back(std::move(row));
            } else {
                complete = false;
                break;
            }
        }
        rows->targets.insert(rows->targets.end(), redirects.begin(), redirects.end());
        // A count of Redirect shares does not provide those shares' stat results.
        group.event.stat_totals_known = complete;
        group.event.native_hit = complete ? std::move(rows) : nullptr;
        out.push_back(std::move(group));
    }
    owners_.erase(found);
    return out;
}

void ApplyingHitGroups::forget(const std::string& owner) {
    owners_.erase(owner);
}

} // namespace aoc::net
