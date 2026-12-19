#include "features/combat/net/mount_status_effect_view.h"

#include "abilities/effect_record_catalog.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/effect_instance_codec.h"
#include "world/status_effects.h"

#include <algorithm>

namespace aoc::net {
namespace {
bool same_actor(const protocol::emit::FIntrepidNetworkGUID& first,
                const protocol::emit::FIntrepidNetworkGUID& second) {
    return first.ObjectId == second.ObjectId && first.ServerId == second.ServerId
        && first.Randomizer == second.Randomizer;
}

MountStatusEffectView::Stamp stamp_of(const world::StatusEffect& effect) {
    return {effect.record, effect.instigator, effect.applied, effect.expires,
            effect.stacks, effect.pvp_force};
}
}  // namespace

void MountStatusEffectView::bind(const protocol::emit::FIntrepidNetworkGUID& current_actor,
                                 uint64_t current_generation, const std::string& current_owner) {
    if (generation == current_generation && same_actor(actor, current_actor) && owner_key == current_owner) return;
    // A caller may pass this view's own owner_key. Retain it across reset.
    const auto owner = current_owner;
    const auto current = current_actor;
    *this = {};
    actor = current;
    generation = current_generation;
    owner_key = owner;
}

bool MountStatusEffectView::end(uint32_t item, const Send& send) {
    if (!shown.contains(item)) {
        pending_ends.erase(item);
        return true;
    }
    pending_ends.insert(item);
    if (array_key >= 0x7fffffff) return false;
    const auto stats = MountLayout::at(actor, MountLayout::kStats);
    if (!send(protocol::emit::EffectInstanceCodec::effect_ended_at(
            stats.ObjectId, stats.ServerId, stats.Randomizer, array_key + 1, item))) return false;
    ++array_key;
    shown.erase(item);
    pending_ends.erase(item);
    return true;
}

void MountStatusEffectView::sync(const std::vector<world::StatusEffect>& effects,
        std::chrono::steady_clock::time_point now, const abilities::EffectRecordCatalog& records,
        const Entry& make_entry, const Send& send) {
    if (!actor.ObjectId || !generation) return;
    std::map<uint32_t, const world::StatusEffect*> live;
    for (const auto& effect : effects) {
        const auto* record = records.find(effect.name);
        // Same visibility gate as EffectEngine::put_on. Periodic and late
        // observer sync must not publish hidden workers or unknown records.
        if (effect.item && record && record->id == effect.record && !record->hidden() && !effect.removed
            && (!effect.expires.time_since_epoch().count() || effect.expires > now))
            live.emplace(effect.item, &effect);
    }
    std::vector<uint32_t> ended;
    for (const auto& [item, stamp] : shown) {
        const auto found = live.find(item);
        if (pending_ends.contains(item) || found == live.end() || stamp != stamp_of(*found->second))
            ended.push_back(item);
    }
    for (const auto item : ended) end(item, send);
    const auto stats = MountLayout::at(actor, MountLayout::kStats);
    for (const auto& [item, effect] : live) {
        if (shown.contains(item) || pending_ends.contains(item) || array_key >= 0x7fffffff) continue;
        // The entry preserves the original start time. Late observers need
        // its full lifetime, not the time remaining when their view opens.
        const double seconds = effect->expires.time_since_epoch().count()
            ? std::max(0.0, std::chrono::duration<double>(effect->expires - effect->applied).count()) : 0;
        auto entry = make_entry(*effect, seconds);
        entry.instance_id = item;
        if (!send(protocol::emit::EffectInstanceCodec::current_effect_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, array_key + 1, item, entry))) continue;
        ++array_key;
        shown[item] = stamp_of(*effect);
    }
}

}  // namespace aoc::net
