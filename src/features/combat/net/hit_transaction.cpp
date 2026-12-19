#include "features/combat/net/hit_transaction.h"

#include "protocol/emit/hit_confirmation_codec.h"

#include <cmath>
#include <utility>

namespace aoc::net {
namespace {
namespace emit = aoc::protocol::emit;

bool miss(const combat::NativeHitTarget& target) { return target.flags & emit::kHitMiss; }

bool known_requested(const PreparedHitTarget& target, bool redirect) {
    const auto& row = target.requested;
    if (static_cast<bool>(row.flags & emit::kHitRedirect) != redirect
        || row.stat_mods.size() > emit::HitConfirmationCodec::kMaxStatMods)
        return false;
    for (const auto& [stat, value] : row.stat_mods)
        if (!std::isfinite(value)) return false;
    if (miss(row) && !row.stat_mods.empty()) return false;
    if (target.payload) {
        if (target.payload->actor != row.actor) return false;
        // Native Redirect32 skips FEffectApplicationInst/FDispelInst at
        //146116CD3..6CDF. A Miss also has no prepared nonstat application.
        if ((redirect || miss(row))
            && (!target.payload->applications.empty() || !target.payload->removals.empty()))
            return false;
    }
    return true;
}
} // namespace

std::optional<combat::NativeHitEvent> HitTransaction::apply(
    const combat::NativeHitEvent& admitted, IHitTransactionSink& sink) {
    if (admitted.targets.empty()
        || admitted.targets.size() > emit::HitConfirmationCodec::kMaxTargets)
        return std::nullopt;
    for (const auto& row : admitted.targets)
        if ((row.flags & emit::kHitRedirect) || (miss(row) && !row.stat_mods.empty()))
            return std::nullopt;
    if (!sink.freeze_source(admitted)) return std::nullopt;

    std::vector<PreparedHitTarget> originals;
    originals.reserve(admitted.targets.size());
    for (size_t index = 0; index < admitted.targets.size(); ++index) {
        const auto& input = admitted.targets[index];
        auto prepared = miss(input)
            ? std::optional(PreparedHitTarget{input, {}, index})
            : sink.prepare_original(index, admitted);
        if (!prepared || prepared->requested.actor != input.actor
            || prepared->requested.valid != input.valid || !known_requested(*prepared, false))
            return std::nullopt;
        prepared->original_index = index;
        prepared->requested.effective_stat_mods.clear();
        prepared->requested.view.reset();
        originals.push_back(std::move(*prepared));
    }

    // Complete ALL original prices/payloads before choosing any protector.
    // No commit callback is reachable until every redirect price is known.
    std::vector<PreparedHitRedirects> redirects;
    redirects.reserve(originals.size());
    for (size_t index = 0; index < originals.size(); ++index) {
        auto selected = miss(originals[index].requested) || !originals[index].requested.valid
            ? std::optional(PreparedHitRedirects{})
            : sink.prepare_redirects(index, originals);
        if (!selected || !std::isfinite(selected->retained_ratio)
            || selected->retained_ratio < 0 || selected->retained_ratio > 1
            || selected->shares.size() > 1)
            return std::nullopt;
        for (auto& share : selected->shares) {
            if (!share.requested.valid || !share.requested.actor
                || share.requested.actor == originals[index].requested.actor
                || !known_requested(share, true))
                return std::nullopt;
            share.original_index = index;
            share.requested.effective_stat_mods.clear();
            share.requested.view.reset();
        }
        redirects.push_back(std::move(*selected));
    }

    std::vector<PreparedHitTarget> rows;
    rows.reserve(originals.size() * 2);
    for (size_t index = 0; index < originals.size(); ++index) {
        // Native scales each final float Value, including Guard Stamina,
        // after independent redirect pricing. Ratio zero removes this
        // original; its already prepared share still appends below.
        if (redirects[index].retained_ratio == 0) continue;
        auto original = std::move(originals[index]);
        for (auto& [stat, value] : original.requested.stat_mods)
            value *= redirects[index].retained_ratio;
        rows.push_back(std::move(original));
    }
    for (auto& selected : redirects)
        for (auto& share : selected.shares) rows.push_back(std::move(share));
    if (rows.empty() || rows.size() > emit::HitConfirmationCodec::kMaxTargets)
        return std::nullopt;

    combat::NativeHitEvent result;
    result.instigator_actor = admitted.instigator_actor;
    result.source_actor = admitted.source_actor;
    result.targets.reserve(rows.size());
    std::vector<PreparedHitTarget> accepted;
    accepted.reserve(rows.size());
    for (auto& prepared : rows) {
        if (!sink.admit_application(prepared)) continue;
        auto row = prepared.requested;
        // Spawn/FireProjectiles is a per-target phase even for an accepted
        // Miss/null row. The sink skips their stat/nonstat application.
        auto committed = sink.commit(prepared);
        row.flags = static_cast<uint8_t>(row.flags | committed.flags);
        row.effective_stat_mods = std::move(committed.effective_stat_mods);
        result.targets.push_back(std::move(row));
        accepted.push_back(std::move(prepared));
    }
    for (auto& row : result.targets)
        if (row.valid) row.view = sink.live_view(row.actor);

    sink.owner_hits(result);
    sink.hit_reactions(result);
    sink.dispatch_recursive_hits(accepted, result);
    return result;
}

} // namespace aoc::net
