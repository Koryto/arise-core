// The bodies of world/station_craft.h's `detail::plan_crate_takes`: the certificate and tag-cost half of a commodity crate's 943, shared by the starter
// crate (plan_station_craft) and the node and harbour crates (plan_crate_craft, world/crate_craft.h). Moved here from the two planners' bodies, which were
// the same code token for token (#1721); nothing in it changed.
#include "world/station_craft.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world::detail {

CrateTakesOutcome plan_crate_takes(const CrateTakesSpec& spec, const protocol::emit::StartCraft& craft,
                                   const items::InventorySnapshot& inventory, bool requires_materials,
                                   const RarityOf& rarity_of, const NameOf& name_of) {
    // The certificate: exactly one, not from the warehouse.
    uint32_t certificates = 0;
    for (const auto& selection : craft.general)
        for (const auto& cost : selection.costs) certificates += cost.count > 0 ? static_cast<uint32_t>(cost.count) : 0;
    if (craft.general.size() != 1 || craft.general[0].item != spec.certificate ||
        craft.general[0].costs.size() != 1 || certificates != spec.certificate_count ||
        craft.general[0].costs[0].from_warehouse)
        return StationCraftRefusal{"The recipe takes one " + spec.certificate_name + ".",
                                   "the 943's general resources are not one " + spec.certificate_name +
                                       " from the backpack"};
    std::map<std::string, uint32_t> left;
    const auto certificate = take(inventory, spec.certificate, craft.general[0].costs[0].rarity, 1, rarity_of, left, true);
    if (!certificate)
        return StationCraftRefusal{"You do not carry that " + spec.certificate_name + ".",
                                   "no " + spec.certificate_name + " of rarity " +
                                       std::to_string(craft.general[0].costs[0].rarity) + " is held"};

    CrateTakes plan;
    std::vector<EntryBand> bands{band_of_takes(*certificate, rarity_of)};
    std::map<const TradeCommodityCategory*, uint32_t> filled;
    const auto& categories = spec.categories;
    for (const auto& entry : craft.tags) {
        const auto* category = category_tagged_in(categories, entry.tags);
        if (!category || filled.contains(category) || entry.tags != category->tags) {
            if (requires_materials)
                return StationCraftRefusal{"The recipe does not take these materials.",
                                           "a 943 tag entry names tags this recipe has not, or twice"};
            plan.skipped.push_back("a tag entry the recipe has not");
            continue;
        }
        std::vector<StationCraftTake> taken;
        uint32_t named = 0;
        for (const auto& resource : entry.resources) {
            for (const auto& cost : resource.costs) {
                const auto name = name_of(resource.item);
                if (cost.count <= 0) continue;
                named += static_cast<uint32_t>(cost.count);
                std::string skip;
                if (!category->takes(resource.item))
                    skip = name + " does not count as " + tag_cost_word(*category) + " here.";
                else if (cost.from_warehouse)
                    skip = "Materials from the warehouse are not taken here.";
                if (skip.empty()) {
                    const auto part = take(inventory, resource.item, cost.rarity, static_cast<uint32_t>(cost.count),
                                           rarity_of, left, false);
                    if (part) {
                        taken.insert(taken.end(), part->begin(), part->end());
                        continue;
                    }
                    skip = "You do not carry " + std::to_string(cost.count) + " " + name + ".";
                }
                if (requires_materials)
                    return StationCraftRefusal{skip, "the 943's " + tag_cost_word(*category) + ": " + skip};
                plan.skipped.push_back(skip);
            }
        }
        if (named != category->count) {
            if (requires_materials)
                return StationCraftRefusal{"The recipe takes " + std::to_string(category->count) + " " +
                                               tag_cost_word(*category) + ".",
                                           "the 943 names " + std::to_string(named) + " " + tag_cost_word(*category)};
            plan.skipped.push_back(std::to_string(named) + " " + tag_cost_word(*category) + " named, the recipe's " +
                                   std::to_string(category->count));
        }
        filled[category] = named;
        bands.push_back(band_of_takes(taken, rarity_of));
        plan.takes.insert(plan.takes.end(), taken.begin(), taken.end());
    }
    if (requires_materials && filled.size() != categories.size()) {
        std::string all;
        for (size_t i = 0; i < categories.size(); ++i)
            all += (i ? (i + 1 == categories.size() ? " and " : ", ") : "") + std::to_string(categories[i].count) +
                   " " + tag_cost_word(categories[i]);
        return StationCraftRefusal{"The recipe takes " + all + ".",
                                   "the 943 names " + std::to_string(filled.size()) + " of the recipe's " +
                                       std::to_string(categories.size()) + " tag costs"};
    }
    // The certificate last, as retail removes it.
    plan.takes.insert(plan.takes.end(), certificate->begin(), certificate->end());
    plan.certificate_id = certificate->front().instance_id;
    // An entry with nothing taken (the materials not required) has no band and counts for nothing.
    const auto quality = crate_quality(bands);
    // Only the materials-not-required mode can take so many items that the bands pass 64 bits (world/crate_quality.cpp): refused, not given a wrapped quality.
    if (!quality)
        return StationCraftRefusal{"The materials could not be weighed.",
                                   "the stacks taken are too many to weigh: the quality's arithmetic passes 64 bits"};
    plan.crate_quality = *quality;
    return plan;
}

}  // namespace aoc::world::detail
