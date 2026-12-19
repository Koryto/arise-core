#include "features/crafting/data/output_capacity.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <stdexcept>

namespace aoc::world {
namespace {
uint64_t checked_add(uint64_t a,uint64_t b) {
    if(b>std::numeric_limits<uint64_t>::max()-a) throw std::invalid_argument("Output count overflow");
    return a+b;
}
uint64_t checked_multiply(uint64_t a,uint64_t b) {
    if(a && b>std::numeric_limits<uint64_t>::max()/a) throw std::invalid_argument("Output count overflow");
    return a*b;
}
} // namespace

items::EquipmentService::CraftOutput claim_output(uint64_t item,uint32_t quantity,std::optional<uint32_t> quality,
                                                  ClaimPlacement placement) {
    items::EquipmentService::CraftOutput output;
    output.item_id=item; output.quantity=quantity; output.quality=quality;
    output.top_up=placement.top_up; output.equal_stacks=placement.equal_stacks;
    return output;
}

items::EquipmentService::CraftOutput fast_craft_output(uint64_t item,uint32_t quantity,std::optional<uint32_t> quality,
                                                       bool crate,std::optional<items::EquipSlot> tool_slot) {
    items::EquipmentService::CraftOutput made;
    made.item_id=item; made.quantity=quantity; made.quality=quality;
    if(crate) {
        made.equip=items::EquipSlot::CargoHold;
        made.equip_only=true;
    } else {
        made.equip=tool_slot;
        made.top_up=true;
    }
    return made;
}

std::vector<items::EquipmentService::CraftOutput> bound_craft_outputs(
        std::span<const items::EquipmentService::CraftOutput> main,const RecipeDistribution* distribution,
        uint64_t units,std::optional<uint32_t> byproduct_quality,ClaimPlacement byproduct_placement) {
    using Service=items::EquipmentService;
    if(!units) throw std::invalid_argument("An order makes at least one unit");
    if(main.size()>Service::kMaxCapacityOutputs) throw std::invalid_argument("Too many capacity outputs");
    // A processing roll is a uint32 count, including main + byproduct of the same item. Keep
    // that representation checked too, even when the conservative envelope uses separate lines.
    std::map<uint64_t,uint64_t> totals;
    const auto count=[&](uint64_t item,uint64_t quantity) {
        if(!item || !quantity) throw std::invalid_argument("An output makes at least one known item");
        auto& total=totals[item];
        total=checked_add(total,quantity);
        if(total>std::numeric_limits<uint32_t>::max()) throw std::invalid_argument("Output count exceeds a claim roll");
    };
    for(const auto& output:main) count(output.item_id,output.quantity);
    std::vector<Service::CraftOutput> outputs(main.begin(),main.end());
    // roll_recipe_distribution returns immediately for an empty table, even without an algorithm.
    if(!distribution || distribution->entries.empty()) return outputs;
    const auto& table=*distribution;
    constexpr size_t kMaxTableRows=4096;
    if(table.entries.size()>kMaxTableRows || table.weights.size()!=table.entries.size())
        throw std::invalid_argument("Invalid or oversized output distribution");
    if(table.algorithm!="Multinomial") throw std::invalid_argument("Unsupported output distribution algorithm");
    double total_weight=0;
    size_t rows=table.entries.size();
    for(size_t i=0;i<table.entries.size();++i) {
        const double weight=table.weights[i];
        if(!std::isfinite(weight) || weight<0) throw std::invalid_argument("Invalid output distribution weight");
        total_weight+=weight;
        if(!std::isfinite(total_weight)) throw std::invalid_argument("Output distribution weight overflow");
        if(table.entries[i].size()>kMaxTableRows-rows) throw std::invalid_argument("Output distribution work limit exceeded");
        rows+=table.entries[i].size();
    }
    if(!(total_weight>0)) return outputs; // a real no-reward table, not a planning error
    std::map<uint64_t,uint64_t> maxima;
    for(size_t i=0;i<table.entries.size();++i) {
        if(!(table.weights[i]>0)) continue; // unreachable entries contribute neither items nor errors
        std::map<uint64_t,uint64_t> entry;
        for(const auto& item:table.entries[i]) {
            if(!item.item || !item.count) throw std::invalid_argument("Invalid reachable byproduct count");
            entry[item.item]=checked_add(entry[item.item],item.count);
        }
        for(const auto& [item,quantity]:entry) maxima[item]=std::max(maxima[item],quantity);
        if(main.size()+maxima.size()>Service::kMaxCapacityOutputs)
            throw std::invalid_argument("Too many capacity outputs");
    }
    // Sorted record ids give one deterministic order, independent of RNG and of hash iteration.
    for(const auto& [item,maximum]:maxima) {
        const auto quantity=checked_multiply(maximum,units);
        count(item,quantity);
        outputs.push_back(claim_output(item,static_cast<uint32_t>(quantity),byproduct_quality,byproduct_placement));
    }
    return outputs;
}

std::optional<std::string> craft_output_capacity_refusal(const items::EquipmentService& equipment,
        const items::InventorySnapshot& before,const std::string& class_name,
        std::span<const items::EquipmentService::CraftOutput> main,const RecipeDistribution* distribution,
        uint64_t units,std::optional<uint32_t> byproduct_quality,ClaimPlacement byproduct_placement,
        const std::vector<items::InventorySession::Take>& takes) {
    try {
        const auto outputs=bound_craft_outputs(main,distribution,units,byproduct_quality,byproduct_placement);
        return equipment.output_capacity_refusal(before,class_name,outputs,takes);
    } catch(const std::invalid_argument& ex) { return std::string(ex.what()); }
}

} // namespace aoc::world
