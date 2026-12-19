#include "features/nodes/net/node_relics.h"
#include <chrono>

#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>

namespace aoc::net {

NodeRelics::NodeRelics(world::NodeRelicCatalog catalog, LoadFn load, SaveFn save, UnixSecondsFn unix_seconds)
    : catalog_(std::move(catalog)), load_(std::move(load)), save_(std::move(save)), unix_seconds_(std::move(unix_seconds)) {
    if (!unix_seconds_)
        unix_seconds_ = [] { return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count(); };
    if (static_cast<bool>(load_) != static_cast<bool>(save_))
        throw std::invalid_argument("Relics need both load and save callbacks");
    if (load_) state_ = load_();
    world::validate_node_relic_snapshot(state_);
}

void NodeRelics::set_paired_save(PairedSaveFn paired) {
    std::lock_guard<std::mutex> lock(mu_);
    paired_save_ = std::move(paired);
}

void NodeRelics::set_bounded_save(BoundedSaveFn bounded) {
    std::lock_guard<std::mutex> lock(mu_);
    bounded_save_ = std::move(bounded);
}

void NodeRelics::reload() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!load_) return;
    available_ = false;
    auto loaded = load_();
    world::validate_node_relic_snapshot(loaded);
    state_ = std::move(loaded);
    available_ = true;
}

bool NodeRelics::recover_locked() const {
    if (available_) return true;
    if (!load_) return false;
    try {
        auto loaded = load_();
        world::validate_node_relic_snapshot(loaded);
        state_ = std::move(loaded);
        available_ = true;
    } catch (const std::exception&) { /* try again on the next request */ }
    return available_;
}

bool NodeRelics::available() const {
    std::lock_guard<std::mutex> lock(mu_);
    return recover_locked();
}

world::NodeRelicSnapshot NodeRelics::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return state_;
}

bool NodeRelics::commit_locked(world::NodeRelicSnapshot next, const std::function<void()>& goods,
                              std::string* out_error, const world::NodeRelicDef* limit,
                              const SaveFn& transfer_save) {
    if (out_error) out_error->clear();
    if (!available_) {
        if (out_error) *out_error = "Relic state is unavailable";
        return false;
    }
    try {
        world::validate_node_relic_snapshot(next);
        if (transfer_save) {
            next.revision = transfer_save(next);
        } else if (goods) {
            if (!paired_save_) throw std::logic_error("Relic deposit has no paired save");
            next.revision = paired_save_(next, goods);
        } else if (limit && bounded_save_) {
            next.revision = bounded_save_(next, *limit);
        } else if (save_) {
            next.revision = save_(next);
        } else {
            ++next.revision;  // isolated in-memory use (unit tests)
        }
    } catch (const std::exception& ex) {
        if (out_error) *out_error = ex.what();
        // A stale writer, or a connection lost around COMMIT, needs an
        // authoritative read. Never retry the goods callback automatically.
        if (load_) {
            available_ = false;
            try {
                auto loaded = load_();
                world::validate_node_relic_snapshot(loaded);
                state_ = std::move(loaded);
                available_ = true;
            } catch (const std::exception&) { /* explicit reload can recover */ }
        }
        return false;
    }
    state_ = std::move(next);
    return true;
}

int32_t NodeRelics::stored_count(uint64_t relic_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    return recover_locked() ? stored_count_locked(relic_id) : 0;
}

int32_t NodeRelics::stored_count_locked(uint64_t relic_id) const {
    int32_t count = 0;
    for (const auto& [node_id, state] : state_.nodes) {
        const auto& list = state.relic_instances;
        (void)node_id;
        for (const auto& inst : list) {
            if (static_cast<uint64_t>(inst.relic_record_id) == relic_id) {
                ++count;
            }
        }
    }
    return count;
}

int32_t NodeRelics::instances_available(const std::string& relic_name, int32_t carried_in_world) const {
    const auto* def = catalog_.by_name(relic_name);
    if (!def) return 1;
    if (def->quantity_limit <= 0) return 0;
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return 0;
    const int64_t in_nodes = stored_count_locked(def->relic_id);
    return static_cast<int32_t>(std::max<int64_t>(0, def->quantity_limit -
        (in_nodes + std::max<int32_t>(0, carried_in_world))));
}

NodeRelics::Limits NodeRelics::compute_limits_locked(
    int64_t node_id, int32_t node_level, bool has_construction_house_slot) const {
    const auto list_it = state_.nodes.find(node_id);
    const bool has_relics = (list_it != state_.nodes.end() && !list_it->second.relic_instances.empty());
    const int32_t bonus_slots = list_it != state_.nodes.end() ? list_it->second.bonus_slots : 0;

    if (node_level < catalog_.defaults().min_node_level && !has_relics && bonus_slots <= 0 &&
        !has_construction_house_slot) {
        return {};
    }

    int64_t max_ess = catalog_.defaults().base_max_node_essence;
    int64_t slots = catalog_.defaults().base_active_relic_slots + static_cast<int64_t>(bonus_slots) +
                    (has_construction_house_slot ? catalog_.defaults().construction_house_bonus_slots : 0);
    int64_t cur_ess = 0;

    if (has_relics) {
        for (const auto& inst : list_it->second.relic_instances) {
            const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(inst.relic_record_id));
            if (!def) continue;
            for (const auto& mod : def->passive_mods) {
                max_ess += mod.node_essence;
                slots += mod.active_relic_slots;
            }
            if (inst.is_relic_active) {
                cur_ess += def->node_essence_cost;
                for (const auto& mod : def->active_mods) {
                    max_ess += mod.node_essence;
                    slots += mod.active_relic_slots;
                }
            }
        }
    }

    Limits out;
    out.current_essence = static_cast<uint8_t>(std::clamp<int64_t>(cur_ess, 0, 255));
    out.max_essence = static_cast<uint8_t>(std::clamp<int64_t>(max_ess, 0, 255));
    out.active_slots = static_cast<uint8_t>(std::clamp<int64_t>(slots, 0, catalog_.defaults().max_active_relic_slots));
    return out;
}

void NodeRelics::fill_summary(
    aoc::protocol::emit::NodeSummary& summary, bool has_construction_house_slot) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) {
        summary.current_node_essence = 0;
        summary.max_node_essence = 0;
        summary.active_relic_slots = 0;
        summary.relic_instances.clear();
        return;
    }
    const auto limits = compute_limits_locked(summary.node, summary.node_level, has_construction_house_slot);
    summary.current_node_essence = limits.current_essence;
    summary.max_node_essence = limits.max_essence;
    summary.active_relic_slots = limits.active_slots;
    if (const auto it = state_.nodes.find(summary.node); it != state_.nodes.end()) {
        summary.relic_instances = it->second.relic_instances;
    } else {
        summary.relic_instances.clear();
    }
}

std::vector<aoc::protocol::emit::NodeSummaryRelicInstance> NodeRelics::relics_for_node(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return {};
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end()) return {};
    return it->second.relic_instances;
}

std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> NodeRelics::give_node_relic(
    int64_t node_id, uint64_t relic_or_item_id, bool force, const std::string& context_info,
    const std::function<void()>& goods, std::string* out_error) {
    return give_node_relic_impl(node_id, relic_or_item_id, force, context_info, goods, out_error, {});
}

std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> NodeRelics::transfer_node_relic(
    int64_t node_id, uint64_t relic_or_item_id, const std::string& context_info,
    const SaveFn& transfer_save, std::string* out_error) {
    if (!transfer_save) {
        if (out_error) *out_error = "Relic transfer has no durable save";
        return std::nullopt;
    }
    return give_node_relic_impl(node_id, relic_or_item_id, true, context_info, {}, out_error, transfer_save);
}

std::optional<aoc::protocol::emit::NodeSummaryRelicInstance> NodeRelics::give_node_relic_impl(
    int64_t node_id, uint64_t relic_or_item_id, bool force, const std::string& context_info,
    const std::function<void()>& goods, std::string* out_error, const SaveFn& transfer_save) {
    if (out_error) out_error->clear();
    const auto* def = catalog_.by_relic_id(relic_or_item_id);
    if (!def) def = catalog_.by_item_id(relic_or_item_id);
    if (!def || !node_id) {
        if (out_error) *out_error = "Unknown relic or node";
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return std::nullopt;
    }
    if (!force && def->quantity_limit > 0 && stored_count_locked(def->relic_id) >= def->quantity_limit) {
        if (out_error) *out_error = "Relic quantity limit reached";
        return std::nullopt;
    }

    if (state_.next_guid_seq > std::numeric_limits<uint32_t>::max()) {
        if (out_error) *out_error = "Relic GUID allocator is exhausted";
        return std::nullopt;
    }
    auto next = state_;
    const auto seq = static_cast<uint32_t>(next.next_guid_seq++);
    aoc::protocol::emit::NodeSummaryRelicInstance inst;
    inst.relic_record_id = static_cast<int64_t>(def->relic_id);
    inst.relic_guid_a = static_cast<uint32_t>((def->relic_id >> 32) & 0xFFFFFFFFULL);
    inst.relic_guid_b = static_cast<uint32_t>(def->relic_id & 0xFFFFFFFFULL);
    inst.relic_guid_c = static_cast<uint32_t>(static_cast<uint64_t>(node_id) & 0xFFFFFFFFULL);
    inst.relic_guid_d = seq;
    inst.node_id = node_id;
    inst.is_relic_active = false;
    inst.slot_occupied = 0xFF;
    inst.spawn_relic_guid_a = inst.relic_guid_a;
    inst.spawn_relic_guid_b = inst.relic_guid_b;
    inst.spawn_relic_guid_c = inst.relic_guid_c;
    inst.spawn_relic_guid_d = inst.relic_guid_d;
    inst.spawn_relic_item_record_guid = static_cast<int64_t>(def->item_id);
    inst.context_information = context_info;

    next.nodes[node_id].relic_instances.push_back(inst);
    if (!commit_locked(std::move(next), goods, out_error, force || goods ? nullptr : def, transfer_save)) return std::nullopt;
    return inst;
}

bool NodeRelics::take_node_relic_action(
    int64_t node_id,
    uint32_t guid_a,
    uint32_t guid_b,
    uint32_t guid_c,
    uint32_t guid_d,
    uint8_t slot,
    int32_t node_level,
    bool has_construction_house_slot,
    std::string* out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    return take_action_locked(node_id, guid_a, guid_b, guid_c, guid_d, slot, node_level,
                              has_construction_house_slot, out_error);
}

bool NodeRelics::take_action_locked(int64_t node_id, uint32_t guid_a, uint32_t guid_b,
    uint32_t guid_c, uint32_t guid_d, uint8_t slot, int32_t node_level,
    bool has_construction_house_slot, std::string* out_error) {
    if (out_error) out_error->clear();
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return false;
    }
    auto next = state_;
    auto it = next.nodes.find(node_id);
    if (it == next.nodes.end() || it->second.relic_instances.empty()) {
        if (out_error) *out_error = "Node has no stored relics";
        return false;
    }
    auto& list = it->second.relic_instances;
    if (guid_a == 0 && guid_b == 0 && guid_c == 0 && guid_d == 0) {
        if (out_error) *out_error = "Relic GUID is required";
        return false;
    }
    size_t target_idx = list.size();
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].relic_guid_a == guid_a && list[i].relic_guid_b == guid_b &&
            list[i].relic_guid_c == guid_c && list[i].relic_guid_d == guid_d) {
            target_idx = i;
            break;
        }
    }
    if (target_idx >= list.size()) {
        if (out_error) *out_error = "Relic instance not found on node";
        return false;
    }

    const auto limits = compute_limits_locked(node_id, node_level, has_construction_house_slot);
    auto& target = list[target_idx];

    // UReliquaryMenu::HandleDeactivateRelicConfirmed (CL439850,
    // protocol-ref) sends this instance's GUID and Slot255
    // (docs/node-relic-wire.md, "Slot requests").
    if (slot == 0xFF) {
        // Repeated inactive requests are idempotent, including the deadline.
        if (!target.is_relic_active) return true;
        const int64_t now = unix_seconds_();
        const int64_t cooldown = catalog_.defaults().reactivation_cooldown_s;
        if (now < 0 || now > std::numeric_limits<int64_t>::max() - cooldown) {
            if (out_error) *out_error = "Relic cooldown clock is out of range";
            return false;
        }
        target.is_relic_active = false;
        target.slot_occupied = 0xFF;
        target.activation_cooldown_timestamp = now + cooldown;
        return commit_locked(std::move(next), {}, out_error);
    }
    if (slot >= limits.active_slots) {
        if (out_error) *out_error = "Relic slot is out of range";
        return false;
    }
    // A repeated assignment leaves that assignment standing. Deactivation
    // has its own explicit request; it is not a toggle of the selected slot.
    if (target.is_relic_active && target.slot_occupied == slot) return true;

    // CL439850 protocol-ref compares this field with UTC Unix seconds.
    // URelicSlot setup protocol-ref asks only for an INACTIVE
    // instance: this gates reactivation, never explicit deactivation or an
    // already-active instance's move. See docs/node-relic-wire.md.
    const int64_t now = unix_seconds_();
    const int64_t cooldown = catalog_.defaults().reactivation_cooldown_s;
    if (now < 0 || now > std::numeric_limits<int64_t>::max() - cooldown) {
        if (out_error) *out_error = "Relic cooldown clock is out of range";
        return false;
    }
    if (!target.is_relic_active && target.activation_cooldown_timestamp > now) {
        if (out_error) *out_error = "Relic is still cooling down before reactivation";
        return false;
    }

    const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(target.relic_record_id));
    const int32_t cost = def ? static_cast<int32_t>(def->node_essence_cost) : 0;

    int64_t essence_without_target_or_occupant = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (i == target_idx || !list[i].is_relic_active || list[i].slot_occupied == slot) continue;
        if (const auto* other_def = catalog_.by_relic_id(static_cast<uint64_t>(list[i].relic_record_id))) {
            essence_without_target_or_occupant += static_cast<int32_t>(other_def->node_essence_cost);
        }
    }

    if (essence_without_target_or_occupant + cost > static_cast<int32_t>(limits.max_essence)) {
        if (out_error) *out_error = "Insufficient Node Essence";
        return false;
    }

    for (size_t i = 0; i < list.size(); ++i) {
        if (i != target_idx && list[i].is_relic_active && list[i].slot_occupied == slot) {
            list[i].is_relic_active = false;
            list[i].slot_occupied = 0xFF;
            list[i].activation_cooldown_timestamp = now + cooldown;
        }
    }

    target.is_relic_active = true;
    target.slot_occupied = slot;
    return commit_locked(std::move(next), {}, out_error);
}

bool NodeRelics::set_relic_slot_by_index(
    int64_t node_id,
    size_t relic_index,
    uint8_t slot,
    int32_t node_level,
    bool has_construction_house_slot,
    std::string* out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return false;
    }
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end() || relic_index >= it->second.relic_instances.size()) {
        if (out_error) *out_error = "Relic index out of range";
        return false;
    }
    const auto& r = it->second.relic_instances[relic_index];
    return take_action_locked(node_id, r.relic_guid_a, r.relic_guid_b, r.relic_guid_c, r.relic_guid_d,
                              slot, node_level, has_construction_house_slot, out_error);
}

bool NodeRelics::add_active_relic_slots(int64_t node_id, int32_t amount, std::string* out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return false;
    }
    if (!node_id) {
        if (out_error) *out_error = "Unknown node";
        return false;
    }
    auto next = state_;
    auto& bonus = next.nodes[node_id].bonus_slots;
    bonus = static_cast<int32_t>(std::clamp<int64_t>(static_cast<int64_t>(bonus) + amount,
                                                   0, std::numeric_limits<int32_t>::max()));
    return commit_locked(std::move(next), {}, out_error);
}

int32_t NodeRelics::bonus_active_relic_slots(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return 0;
    const auto it = state_.nodes.find(node_id);
    return it == state_.nodes.end() ? 0 : it->second.bonus_slots;
}

size_t NodeRelics::remove_all_relics(int64_t node_id, std::string* out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (out_error) out_error->clear();
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return 0;
    }
    auto next = state_;
    const auto it = next.nodes.find(node_id);
    if (it == next.nodes.end()) return 0;
    const size_t removed = it->second.relic_instances.size();
    it->second.relic_instances.clear();
    if (!commit_locked(std::move(next), {}, out_error)) return 0;
    return removed;
}

size_t NodeRelics::remove_relic_type(int64_t node_id, uint64_t relic_or_item_id, std::string* out_error) {
    const auto* def = catalog_.by_relic_id(relic_or_item_id);
    if (!def) def = catalog_.by_item_id(relic_or_item_id);
    const uint64_t target_relic_id = def ? def->relic_id : relic_or_item_id;
    std::lock_guard<std::mutex> lock(mu_);
    if (out_error) out_error->clear();
    if (!recover_locked()) {
        if (out_error) *out_error = "Relic state is unavailable";
        return 0;
    }
    auto next = state_;
    const auto it = next.nodes.find(node_id);
    if (it == next.nodes.end()) return 0;
    auto& list = it->second.relic_instances;
    const size_t before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& inst) {
        return static_cast<uint64_t>(inst.relic_record_id) == target_relic_id;
    }), list.end());
    const auto removed = before - list.size();
    if (!commit_locked(std::move(next), {}, out_error)) return 0;
    return removed;
}

std::vector<world::NodeBoonEffect> NodeRelics::zoi_effects(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return {};
    std::vector<world::NodeBoonEffect> out;
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end()) return out;
    for (const auto& inst : it->second.relic_instances) {
        const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(inst.relic_record_id));
        if (!def) continue;
        for (const auto& mod : def->passive_mods) {
            out.insert(out.end(), mod.effects.begin(), mod.effects.end());
        }
        if (inst.is_relic_active) {
            for (const auto& mod : def->active_mods) {
                out.insert(out.end(), mod.effects.begin(), mod.effects.end());
            }
        }
    }
    return out;
}

std::vector<int64_t> NodeRelics::active_modifications(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return {};
    std::vector<int64_t> out;
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end()) return out;
    auto add_unique = [&](uint64_t mod_id) {
        if (mod_id == 0) return;
        const int64_t signed_id = static_cast<int64_t>(mod_id);
        if (std::find(out.begin(), out.end(), signed_id) == out.end()) {
            out.push_back(signed_id);
        }
    };
    for (const auto& inst : it->second.relic_instances) {
        const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(inst.relic_record_id));
        if (!def) continue;
        for (const auto& mod : def->passive_mods) add_unique(mod.mod);
        if (inst.is_relic_active) {
            for (const auto& mod : def->active_mods) add_unique(mod.mod);
        }
    }
    return out;
}

double NodeRelics::maintenance_cost_reduction(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return 0.0;
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end()) return 0.0;
    std::set<uint64_t> seen;
    double total = 0.0;
    const auto add = [&](const aoc::world::NodeRelicMod& mod) {
        if (mod.mod != 0 && seen.insert(mod.mod).second) total += mod.maintenance_cost_reduction;
    };
    for (const auto& inst : it->second.relic_instances) {
        const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(inst.relic_record_id));
        if (!def) continue;
        for (const auto& mod : def->passive_mods) add(mod);
        if (inst.is_relic_active)
            for (const auto& mod : def->active_mods) add(mod);
    }
    return std::clamp(total, 0.0, 1.0);
}

std::vector<int64_t> NodeRelics::crafting_recipe_sets(int64_t node_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!recover_locked()) return {};
    std::vector<int64_t> out;
    const auto it = state_.nodes.find(node_id);
    if (it == state_.nodes.end()) return out;
    auto add_unique = [&](uint64_t set_id) {
        if (set_id == 0) return;
        const int64_t signed_id = static_cast<int64_t>(set_id);
        if (std::find(out.begin(), out.end(), signed_id) == out.end()) {
            out.push_back(signed_id);
        }
    };
    for (const auto& inst : it->second.relic_instances) {
        const auto* def = catalog_.by_relic_id(static_cast<uint64_t>(inst.relic_record_id));
        if (!def) continue;
        for (const auto& mod : def->passive_mods) {
            for (uint64_t set_id : mod.crafting_recipe_sets) add_unique(set_id);
        }
        if (inst.is_relic_active) {
            for (const auto& mod : def->active_mods) {
                for (uint64_t set_id : mod.crafting_recipe_sets) add_unique(set_id);
            }
        }
    }
    return out;
}

}  // namespace aoc::net

