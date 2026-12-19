#include "net/npc/attached_character_service.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <utility>

namespace aoc::net {

uint64_t AttachedCharacterService::stand(uint64_t owner) {
    if (carried_.count(owner)) return 0;
    if (const auto existing = attached_.find(owner); existing != attached_.end())
        return existing->second;
    const auto* entry = sink_.placement(owner);
    if (!entry) return 0;
    const auto* def = entry->monster_definition.get();
    if (!def || def->attached_character_class.empty()) return 0;
    // What the log lines below say, taken before the sink stands anything: standing the tree calls back into the server,
    // which may change the very entries these came from.
    const auto owner_id = entry->id;
    const auto tree_class = def->attached_character_class;
    const auto socket = def->attached_character_socket;
    const auto tree_def = sink_.blueprint(tree_class);
    if (!tree_def) {
        spdlog::error("[Population] {} asks for an attached character {} the catalog does not have", owner_id, tree_class);
        return 0;
    }
    auto carried = std::make_shared<aoc::world::MonsterDefinition>(*tree_def);
    carried->attached_character_class.clear();
    carried->attached_character_socket.clear();
    carried->not_targetable = true;
    carried->untouchable = true;
    carried->hides_nameplate = true;
    aoc::world::NpcPlacement placement;
    placement.id = owner_id + ":attached";
    placement.archetype = carried->archetype;
    placement.monster_definition = std::move(carried);
    placement.x_cm = entry->x_cm;
    placement.y_cm = entry->y_cm;
    placement.z_cm = entry->z_cm;
    placement.yaw_deg = entry->yaw_deg;
    placement.region = entry->region;
    placement.level = entry->level;
    placement.elite_rank = entry->elite_rank;
    placement.world_boss_tuned = entry->world_boss_tuned;   // Tumok's totem is his
    placement.behaviour = aoc::world::MobBehaviour::Stationary;
    placement.role = aoc::world::NpcRole::Ambient;
    try {
        const auto stood = sink_.stand(std::move(placement));
        const auto tree = stood.tree;
        attached_.emplace(owner, tree);
        carried_.emplace(tree, owner);
        sink_.set_targetability(tree, /*invulnerable=*/true, /*not_targetable=*/true);
        if (sink_.gate_closed(owner)) {
            sink_.close_gate(tree);
            sink_.set_gated(tree, true);
        }
        spdlog::info("[Population] {} actor={:#x} stands its attached character {} actor={:#x} on {}",
                     owner_id, owner, stood.archetype, tree, socket);
        return tree;
    } catch (const std::exception& error) {
        spdlog::error("[Population] {} could not stand its attached character {}: {}",
                      owner_id, tree_class, error.what());
        return 0;
    }
}

void AttachedCharacterService::detach(uint64_t actor, const char* why) {
    uint64_t tree = 0;
    if (const auto it = attached_.find(actor); it != attached_.end()) {
        tree = it->second;
        attached_.erase(it);
        carried_.erase(tree);
        planted_.erase(tree);
    } else if (const auto it = carried_.find(actor); it != carried_.end()) {
        attached_.erase(it->second);
        planted_.erase(it->first);
        carried_.erase(it);
        return;
    } else {
        return;
    }
    sink_.retire(tree, why);
}

void AttachedCharacterService::deaths(const std::vector<uint64_t>& dead) {
    for (const auto actor : dead) {
        if (attached_.count(actor)) detach(actor, "its owner died");
    }
    for (const auto actor : dead) {
        if (carried_.count(actor)) detach(actor, "the attached character died");
    }
}

void AttachedCharacterService::offer(const std::string& client_key, uint64_t actor,
                                     const std::map<uint64_t, PopulationDelivery>& views, std::set<uint64_t>& sent) {
    uint64_t tree = 0;
    if (carried_.count(actor)) tree = actor;
    else if (const auto it = attached_.find(actor); it != attached_.end()) tree = it->second;
    else return;
    if (sent.count(tree)) return;
    const auto owner_of = carried_.find(tree);
    if (owner_of == carried_.end()) return;
    const auto owner = owner_of->second;
    const auto tree_view = views.find(tree);
    if (tree_view == views.end() || !tree_view->second.opened) return;
    if (const auto planted = planted_.find(tree); planted != planted_.end()) {
        if (!sink_.send_planted(client_key, tree, planted->second.x, planted->second.y, planted->second.z,
                                planted->second.yaw))
            return;
        sent.insert(tree);
        return;
    }
    const auto owner_view = views.find(owner);
    if (owner_view == views.end() || !owner_view->second.opened) return;
    const auto socket = sink_.attachment_socket(owner);
    if (socket.empty()) return;
    if (!sink_.send_attachment(client_key, tree, owner, socket)) return;
    sent.insert(tree);
}

bool AttachedCharacterService::owner_watched(uint64_t actor, const std::map<uint64_t, PopulationDelivery>& views,
                                             const std::string& client_key) const {
    const auto carried = carried_.find(actor);
    if (carried == carried_.end()) return false;
    const auto owner_view = views.find(carried->second);
    return (owner_view != views.end() && owner_view->second.opened) ||
           sink_.hates_viewer(carried->second, client_key);
}

bool AttachedCharacterService::held_back(uint64_t actor) const {
    const auto owner = carried_.find(actor);
    if (owner == carried_.end()) return false;
    return sink_.gate_closed(owner->second) || !sink_.alive(owner->second);
}

void AttachedCharacterService::follow_gate(uint64_t owner, bool open) {
    const auto linked = attached_.find(owner);
    if (linked == attached_.end()) return;
    const auto tree = linked->second;
    if (open) {
        sink_.open_gate(tree);
    } else if (!sink_.gate_closed(tree)) {
        sink_.let_go_everywhere(tree);
        sink_.close_gate(tree);
    }
    sink_.set_gated(tree, !open);
}

void AttachedCharacterService::forget_sent(uint64_t actor, std::set<uint64_t>& sent) const {
    sent.erase(actor);
    if (const auto linked = attached_.find(actor); linked != attached_.end()) sent.erase(linked->second);
}

uint64_t AttachedCharacterService::plant(uint64_t owner_actor, double x, double y, double z, double yaw) {
    const auto it = attached_.find(owner_actor);
    if (it == attached_.end()) return 0;
    const uint64_t tree = it->second;
    if (!sink_.alive(tree)) return 0;
    const auto grounded = sink_.move_attached(tree, x, y, z, yaw);
    planted_[tree] = PlantedPose{grounded[0], grounded[1], grounded[2], yaw};
    sink_.broadcast_detached(tree, grounded[0], grounded[1], grounded[2], yaw);
    sink_.set_targetability(tree, /*invulnerable=*/false, /*not_targetable=*/false);
    spdlog::info("[Population] owner actor={:#x} planted attached character actor={:#x} at ({:.1f}, {:.1f}, {:.1f}) yaw={:.1f}",
                 owner_actor, tree, grounded[0], grounded[1], grounded[2], yaw);
    return tree;
}

bool AttachedCharacterService::pickup(uint64_t owner_actor) {
    const auto it = attached_.find(owner_actor);
    if (it == attached_.end()) return false;
    const uint64_t tree = it->second;
    if (!planted_.erase(tree)) return false;
    if (!sink_.alive(tree)) return false;
    sink_.set_targetability(tree, /*invulnerable=*/true, /*not_targetable=*/true);
    const auto socket = sink_.attachment_socket(owner_actor);
    if (!socket.empty()) sink_.broadcast_reattached(tree, owner_actor, socket);
    spdlog::info("[Population] owner actor={:#x} picked up attached character actor={:#x} onto {}",
                 owner_actor, tree, socket);
    return true;
}

bool AttachedCharacterService::is_planted(uint64_t actor) const {
    if (planted_.count(actor)) return true;
    const auto it = attached_.find(actor);
    return it != attached_.end() && planted_.count(it->second) > 0;
}

bool AttachedCharacterService::is_planted_tree(uint64_t actor) const {
    return planted_.count(actor) > 0;
}

uint64_t AttachedCharacterService::tree_of(uint64_t owner) const {
    const auto it = attached_.find(owner);
    return it == attached_.end() ? 0 : it->second;
}

std::optional<uint64_t> AttachedCharacterService::attached_of(uint64_t owner_actor) const {
    const auto it = attached_.find(owner_actor);
    if (it == attached_.end()) return std::nullopt;
    return it->second;
}

std::optional<uint64_t> AttachedCharacterService::owner_of_attached(uint64_t child_actor) const {
    const auto it = carried_.find(child_actor);
    if (it == carried_.end()) return std::nullopt;
    return it->second;
}

double AttachedCharacterService::health_fraction_of_attached(
    uint64_t owner_actor, const std::function<double(uint64_t)>& read_frac) const {
    if (!read_frac) return 0.0;
    const auto it = attached_.find(owner_actor);
    if (it == attached_.end()) return 0.0;
    const double frac = read_frac(it->second);
    if (!std::isfinite(frac)) return 0.0;
    return std::clamp(frac, 0.0, 1.0);
}

bool AttachedCharacterService::linked(uint64_t actor) const {
    return attached_.count(actor) || carried_.count(actor);
}

}  // namespace aoc::net
