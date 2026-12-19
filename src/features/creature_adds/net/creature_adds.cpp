#include "features/creature_adds/net/creature_adds.h"

#include "world/npc_effect_owner.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc::creature_adds {

namespace {
// "/Game/.../Ooze_Magma_Oozling.Ooze_Magma_Oozling_C" -> "Ooze_Magma_Oozling"
std::string class_name(const std::string& actor) {
    const auto dot = actor.rfind('.');
    std::string name = dot == std::string::npos ? actor : actor.substr(dot + 1);
    if (name.size() > 2 && name.compare(name.size() - 2, 2, "_C") == 0) name.resize(name.size() - 2);
    return name;
}
}  // namespace

void CreatureAdds::landed(const std::string& owner_key, uint64_t target, uint64_t effect_id) {
    if (catalog_.for_effect(effect_id).empty()) return;
    const auto instigator = world::npc_owner_actor(owner_key);
    if (!instigator) return;
    pending_.push_back({*instigator, target, effect_id});
}

void CreatureAdds::apply_direct_effect(uint64_t instigator, uint64_t target, uint64_t effect_id,
                                       Clock::time_point now) {
    if (!instigator || catalog_.for_effect(effect_id).empty()) return;
    stand_all({instigator, target ? target : instigator, effect_id}, now);
}

void CreatureAdds::stand_all(const Pending& pending, Clock::time_point now) {
    const auto instigator = sink_.creature(pending.instigator);
    if (!instigator || !instigator->alive) return;
    const auto target = sink_.creature(pending.target);
    LocationContext context;
    context.instigator = {instigator->at, instigator->yaw_deg};
    context.target = target ? Frame{target->at, target->yaw_deg} : context.instigator;
    context.unit = unit_;
    for (const SpawnRecord* record : catalog_.for_effect(pending.effect)) {
        if (record->actor.empty()) {
            spdlog::warn("[CreatureAdds] {:#x}: {} names no class, nothing stands", pending.instigator, record->name);
            continue;
        }
        const auto parent = std::find_if(adds_.begin(), adds_.end(),
                                         [&](const Add& add) { return add.actor == pending.instigator; });
        const uint64_t root = parent != adds_.end() ? parent->root : pending.instigator;
        const auto held = std::count_if(adds_.begin(), adds_.end(), [&](const Add& add) { return add.root == root; });
        const auto root_view = root == pending.instigator ? instigator : sink_.creature(root);
        if (static_cast<size_t>(held) >= limits_.max_per_chain && !(root_view && root_view->uncapped)) {
            spdlog::info("[CreatureAdds] {:#x}'s chain (root {:#x}) already holds {} adds: {} ({}) is not stood",
                         pending.instigator, root, held, class_name(record->actor), record->name);
            continue;
        }
        const auto point = spawn_point(*record, context);
        if (!point.point) {
            spdlog::warn("[CreatureAdds] {:#x}: {} is skipped: {}", pending.instigator, record->name, point.error);
            continue;
        }
        const int level = std::max(1, record->absolute_level ? record->level_offset : instigator->level + record->level_offset);
        const uint64_t actor = sink_.stand(*record, point.point->at, point.point->yaw_deg, level, pending.instigator);
        if (!actor) continue;
        spdlog::info("[CreatureAdds] {:#x} stands {} ({}) at ({:.0f}, {:.0f}, {:.0f}), level {}", pending.instigator,
                     class_name(record->actor), record->name, point.point->at.x, point.point->at.y, point.point->at.z, level);
        if (record->add_threats || record->copy_threats) sink_.copy_threat(pending.instigator, actor, record->copy_threats);
        adds_.push_back({actor, pending.instigator, root, record->persists_after_instigator, now});
    }
}

bool CreatureAdds::is_tracked(uint64_t actor) const {
    return std::any_of(adds_.begin(), adds_.end(), [actor](const Add& add) { return add.actor == actor; });
}

std::optional<uint64_t> CreatureAdds::instigator_of(uint64_t actor) const {
    const auto it = std::find_if(adds_.begin(), adds_.end(), [actor](const Add& add) { return add.actor == actor; });
    if (it == adds_.end()) return std::nullopt;
    return it->instigator;
}

size_t CreatureAdds::live_of(uint64_t root) const {
    size_t count = 0;
    for (const auto& add : adds_) count += add.root == root ? 1 : 0;
    for (const auto& pending : pending_) {
        const auto parent = std::find_if(adds_.begin(), adds_.end(), [&](const Add& add) { return add.actor == pending.instigator; });
        if ((parent != adds_.end() ? parent->root : pending.instigator) == root)
            count += catalog_.for_effect(pending.effect).size();
    }
    return count;
}

void CreatureAdds::tick(Clock::time_point now) {
    auto pending = std::move(pending_);
    pending_.clear();
    for (const auto& landed : pending) stand_all(landed, now);
    for (auto add = adds_.begin(); add != adds_.end();) {
        const auto self = sink_.creature(add->actor);
        if (!self || !self->alive) {   // gone, or dead: its corpse is the server's (creature_adds.inl)
            add = adds_.erase(add);
            continue;
        }
        const char* why = nullptr;
        if (!add->persists) {
            const auto instigator = sink_.creature(add->instigator);
            if (!instigator || !instigator->alive) why = "its instigator is gone or dead";
            else if (!instigator->fighting) why = "its instigator is out of combat";
        }
        if (!why && !self->fighting && now - add->stood > kIdleAfterStand) why = "it is out of combat";
        if (!why) {
            ++add;
            continue;
        }
        spdlog::info("[CreatureAdds] {:#x} (instigator {:#x}) retired: {}", add->actor, add->instigator, why);
        sink_.retire(add->actor, why);
        add = adds_.erase(add);
    }
}

}  // namespace aoc::creature_adds
