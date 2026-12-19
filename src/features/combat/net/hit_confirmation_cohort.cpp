#include "features/combat/net/hit_confirmation_cohort.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace aoc::net {
namespace {
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::HitInstance;

bool same_guid(const FIntrepidNetworkGUID& a, const FIntrepidNetworkGUID& b) {
    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
}

bool same_records(const HitInstance& a, const HitInstance& b) {
    return a.source_type == b.source_type && a.source_record == b.source_record
        && a.hit_record == b.hit_record && a.pvp_force == b.pvp_force;
}

bool same_viewer_header(const HitInstance& a, const HitInstance& b) {
    return same_records(a, b) && same_guid(a.instigator, b.instigator)
        && same_guid(a.source, b.source) && a.unnamed_first == b.unnamed_first
        && a.unnamed_second == b.unnamed_second;
}
} // namespace

void HitConfirmationCohort::add_original(const std::string& viewer, HitInstance hit) {
    add(viewer, std::move(hit), false);
}

void HitConfirmationCohort::append_redirect(const std::string& viewer, HitInstance hit) {
    add(viewer, std::move(hit), true);
}

void HitConfirmationCohort::add(const std::string& viewer, HitInstance hit, bool redirect) {
    namespace emit = aoc::protocol::emit;
    if (taken_) throw std::logic_error("hit confirmation cohort already consumed");
    if (viewer.empty()) throw std::invalid_argument("hit confirmation viewer is empty");
    if (hit.instance && hit.instance != instance_)
        throw std::invalid_argument("hit confirmation belongs to another cohort");
    if (!hit.additional_targets.empty())
        throw std::invalid_argument("hit confirmation cohort accepts one admitted target at a time");
    if (static_cast<bool>(hit.target.flags & emit::kHitRedirect) != redirect)
        throw std::invalid_argument("hit confirmation target has the wrong redirect classification");
    if (hit.target.stat_mods.size() > emit::HitConfirmationCodec::kMaxStatMods
        || hit.target.hit_mods.size() > emit::HitConfirmationCodec::kMaxHitMods)
        throw std::invalid_argument("hit confirmation target exceeds native modifier limits");
    if (common_header_ && !same_records(*common_header_, hit))
        throw std::invalid_argument("hit confirmation cohort records changed");

    auto found = std::find_if(viewers_.begin(), viewers_.end(),
        [&](const auto& entry) { return entry.key == viewer; });
    if (found != viewers_.end()) {
        if (!same_viewer_header(found->header, hit))
            throw std::invalid_argument("hit confirmation viewer header changed");
        if (found->originals.size() + found->redirects.size() >= emit::HitConfirmationCodec::kMaxTargets)
            throw std::invalid_argument("hit confirmation cohort exceeds native target limit");
    }
    hit.instance = instance_;
    if (!common_header_) {
        common_header_ = hit;
        common_header_->target = {};
    }
    if (found == viewers_.end()) {
        auto header = hit;
        header.target = {};
        viewers_.push_back({viewer, std::move(header), {}, {}});
        found = std::prev(viewers_.end());
    }
    auto& targets = redirect ? found->redirects : found->originals;
    targets.push_back(std::move(hit.target));
}

std::vector<HitConfirmationDelivery> HitConfirmationCohort::take() {
    if (taken_) throw std::logic_error("hit confirmation cohort already consumed");
    std::vector<HitConfirmationDelivery> out;
    out.reserve(viewers_.size());
    for (auto& viewer : viewers_) {
        auto hit = std::move(viewer.header);
        // Null primitive references are valid codec input, so presence is
        // tracked independently of the first target's component.
        bool first = true;
        const auto append_targets = [&](auto& targets) {
            for (auto& target : targets) {
                if (first) {
                    hit.target = std::move(target);
                    first = false;
                } else {
                    hit.additional_targets.push_back(std::move(target));
                }
            }
        };
        append_targets(viewer.originals);
        append_targets(viewer.redirects);
        out.push_back({std::move(viewer.key), std::move(hit)});
    }
    viewers_.clear();
    common_header_.reset();
    taken_ = true;
    return out;
}

} // namespace aoc::net
