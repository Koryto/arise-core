// The bodies of features/players/data/death_loss.h.
#include "features/players/data/death_loss.h"

#include "items/equipment_service.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <utility>

namespace aoc::players {

namespace {

// R4: a quarter of a material is destroyed and a quarter goes to the pile (docs/player-death-ashes.md, "Rules").
constexpr uint32_t kMaterialShareDivisor = 4;
constexpr uint32_t kMaxGlintPercent = 100;

// One stack the plan may touch, and what is left of it as the steps go.
struct Entry {
    bool worn = false;
    const items::ItemInstance* item = nullptr;
    DeathItemTraits traits;
    bool glint = false;
    uint32_t left = 0;
};

bool is_glint(const std::vector<items::GlintTier>& tiers, uint64_t item_id) {
    return std::any_of(tiers.begin(), tiers.end(), [item_id](const items::GlintTier& tier) { return tier.item_id == item_id; });
}

// The stacks in the order the bags are read everywhere else: the backpack, then the worn resource bags cell by cell, then the worn gear. The worn resource bags
// themselves and the cargo slot are left out of the gear: a bag cannot go to the pile with its contents, and a crate on the back is cargo (emulator policy).
std::vector<Entry> entries_of(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers, const DeathTraitsOf& traits) {
    std::vector<Entry> out;
    const auto add = [&](bool worn, const items::ItemInstance& item) {
        Entry entry;
        entry.worn = worn;
        entry.item = &item;
        entry.traits = traits(item);
        entry.glint = is_glint(tiers, item.variant.item_id);
        entry.left = item.quantity;
        out.push_back(entry);
    };
    for (const auto& [slot, item] : inventory.backpack) add(false, item);
    for (const auto bag : items::kResourceBagSlots)
        for (const auto& [cell, item] : inventory.resource_bag(bag)) add(false, item);
    for (const auto& [slot, item] : inventory.equipment) {
        if (items::is_resource_bag_slot(slot) || slot == items::EquipSlot::CargoHold) continue;
        add(true, item);
    }
    return out;
}

DeathStack stack_of(const Entry& entry, uint32_t quantity) {
    DeathStack out{entry.worn, *entry.item};
    out.item.quantity = quantity;
    return out;
}

bool is_material(const Entry& entry) {
    return !entry.worn && entry.traits.material && !entry.glint && !entry.traits.quest && !entry.traits.cargo;
}

bool may_drop(const Entry& entry) {
    return entry.left > 0 && !entry.glint && !entry.traits.untradeable && !entry.traits.quest && !entry.traits.cargo;
}

// What R4 calls a material (docs/player-death-ashes.md, the owner 2026-11-01): a Material-filter record named Resource_* that holds no "Certificate". The filter alone also holds the
// commodity certificates (Resource_Reagent_CommodityCertificate_*, 39 records), Crate_*, Relic_*, NOTUSED_*, RETIRED_* and PlayerCommodity_Test, none of which is a crafting material.
bool is_crafting_material(const items::ItemDefinition& definition) {
    return definition.inventory_filter == items::InventoryFilter::Material && definition.name.rfind("Resource_", 0) == 0 &&
           definition.name.find("Certificate") == std::string::npos;
}

// A uniform draw in [0, n) from `dice`; n is at least 1.
size_t below(std::mt19937_64& dice, size_t n) { return static_cast<size_t>(dice() % n); }

// R4. Standard deaths destroy a quarter and pile a quarter per (item, quality) in bag order.
// MaterialDeathLoss::DropAll (General_Unstuck) moves 100% of every material stack into the ash pile (0% destroyed, 0% kept).
void take_materials(std::vector<Entry>& entries, MaterialDeathLoss material_loss, DeathLossPlan& plan) {
    if (material_loss == MaterialDeathLoss::DropAll) {
        for (auto& entry : entries) {
            if (!is_material(entry) || entry.left == 0) continue;
            plan.to_pile.push_back(stack_of(entry, entry.left));
            entry.left = 0;
        }
        return;
    }
    struct Share {
        uint32_t destroy = 0;
        uint32_t pile = 0;
    };
    std::map<std::pair<uint64_t, uint32_t>, Share> shares;
    for (const auto& entry : entries)
        if (is_material(entry)) shares[{entry.item->variant.item_id, world::detail::quality_of(*entry.item)}].destroy += entry.item->quantity;
    for (auto& [key, share] : shares) {
        share.destroy /= kMaterialShareDivisor;
        share.pile = share.destroy;
    }
    for (auto& entry : entries) {
        if (!is_material(entry)) continue;
        auto& share = shares[{entry.item->variant.item_id, world::detail::quality_of(*entry.item)}];
        const uint32_t destroyed = std::min(entry.left, share.destroy);
        share.destroy -= destroyed;
        entry.left -= destroyed;
        const uint32_t piled = std::min(entry.left, share.pile);
        share.pile -= piled;
        entry.left -= piled;
        if (destroyed) plan.destroyed.push_back(stack_of(entry, destroyed));
        if (piled) plan.to_pile.push_back(stack_of(entry, piled));
    }
}

std::vector<items::ItemInstance> split_glint_for_pile(uint64_t amount, const std::vector<items::GlintTier>& glint_tiers,
                                                      uint64_t creation_time, const DeathTraitsOf& traits) {
    std::vector<items::ItemInstance> out;
    if (!amount) return out;
    for (const auto& rolled : items::split_glint(amount, glint_tiers)) {
        items::ItemInstance probe{"", {rolled.item_id, 0}, items::ItemCreationState{rolled.quality, 0.0f, creation_time}, rolled.quantity};
        const uint32_t limit = traits(probe).max_stack;
        if (limit > 0 && rolled.quantity > limit) {
            uint32_t left = rolled.quantity;
            while (left > 0) {
                const uint32_t chunk = std::min(left, limit);
                auto stack = probe;
                stack.quantity = chunk;
                out.push_back(std::move(stack));
                left -= chunk;
            }
        } else {
            out.push_back(std::move(probe));
        }
    }
    return out;
}

// R3. Matches R4 by default: `destroy_pct` % (clamped 0..100) is destroyed and `drop_pct` % (clamped to `100 - destroy_pct`) drops into
// the ash pile split into tier stacks; the rest stays in the bags via `world::plan_glint_payment` (with `plan_glint_payment_exact` as
// the no-change fallback when bags lack room for change, scaled so piled never exceeds what was taken).
void take_glint(const std::vector<Entry>& entries, const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& glint_tiers,
                const DeathTraitsOf& traits, uint32_t glint_destroy_percent, uint32_t glint_drop_percent, DeathLossPlan& plan) {
    const uint64_t held = world::glint_held(inventory, glint_tiers);
    if (!held) return;
    const uint64_t destroy_pct = std::min<uint32_t>(glint_destroy_percent, kMaxGlintPercent);
    const uint64_t drop_pct = std::min<uint32_t>(glint_drop_percent, kMaxGlintPercent - destroy_pct);
    plan.glint_lost = (held / 100) * destroy_pct + ((held % 100) * destroy_pct) / 100;
    plan.glint_piled = (held / 100) * drop_pct + ((held % 100) * drop_pct) / 100;
    const uint64_t total_leaving = plan.glint_lost + plan.glint_piled;
    if (!total_leaving) return;

    uint64_t creation_time = 1;
    for (const auto& entry : entries) {
        if (!entry.worn && entry.glint && entry.left && entry.item->creation && entry.item->creation->creation_time) {
            creation_time = entry.item->creation->creation_time;
            break;
        }
    }

    plan.glint = world::plan_glint_payment(inventory, glint_tiers, total_leaving);
    plan.glint_to_pile = split_glint_for_pile(plan.glint_piled, glint_tiers, creation_time, traits);
    if (plan.glint && !plan.glint->change.empty()) {
        plan.glint_exact = world::plan_glint_payment_exact(inventory, glint_tiers, total_leaving);
        const uint64_t actual_taken = plan.glint_exact ? plan.glint_exact->paid : 0;
        const uint64_t total_pct = destroy_pct + drop_pct;  // > 0 because total_leaving > 0
        plan.glint_exact_piled = std::min(plan.glint_piled,
                                          (actual_taken / total_pct) * drop_pct + ((actual_taken % total_pct) * drop_pct) / total_pct);
        plan.glint_exact_lost = actual_taken - plan.glint_exact_piled;
        plan.glint_exact_to_pile = split_glint_for_pile(plan.glint_exact_piled, glint_tiers, creation_time, traits);
    }
}

// R5. Whole entries, picked uniformly by a partial Fisher-Yates over the qualifying ones, and listed in bag order.
void drop_for_corruption(std::vector<Entry>& entries, const pvp::corruption_rules::ItemDropRange& range, std::mt19937_64& dice, DeathLossPlan& plan) {
    if (!range.max) return;
    const size_t span = static_cast<size_t>(range.max) - range.min + 1;
    const size_t wanted = range.min + (span > 1 ? below(dice, span) : 0);
    std::vector<size_t> candidates;
    for (size_t i = 0; i < entries.size(); ++i)
        if (may_drop(entries[i])) candidates.push_back(i);
    const size_t count = std::min(wanted, candidates.size());
    for (size_t i = 0; i < count; ++i) std::swap(candidates[i], candidates[i + below(dice, candidates.size() - i)]);
    candidates.resize(count);
    std::sort(candidates.begin(), candidates.end());
    for (const auto i : candidates) {
        plan.to_pile.push_back(stack_of(entries[i], entries[i].left));
        entries[i].left = 0;
    }
}

}  // namespace

DeathItemTraits death_item_traits(const items::ItemDefinitionCatalog& definitions, const items::ItemInstance& item) {
    DeathItemTraits out;
    const auto found = definitions.all().find(item.variant.item_id);
    if (found != definitions.all().end()) {
        const auto& definition = found->second;
        out.material = is_crafting_material(definition);
        out.untradeable = definition.untradeable;
        out.quest = definition.quest_item;
        out.max_stack = definition.max_stack_size;
    }
    out.cargo = items::is_crate(definitions, item);
    return out;
}

DeathLossPlan plan_death_loss(const items::InventorySnapshot& inventory, const pvp::corruption_rules::ItemDropRange& corrupted_drop,
                              const std::vector<items::GlintTier>& glint_tiers, const DeathTraitsOf& traits, std::mt19937_64& dice,
                              uint32_t glint_destroy_percent, uint32_t glint_drop_percent, MaterialDeathLoss material_loss) {
    DeathLossPlan plan;
    auto entries = entries_of(inventory, glint_tiers, traits);
    take_materials(entries, material_loss, plan);
    take_glint(entries, inventory, glint_tiers, traits, glint_destroy_percent, glint_drop_percent, plan);
    drop_for_corruption(entries, corrupted_drop, dice, plan);
    return plan;
}

}  // namespace aoc::players
