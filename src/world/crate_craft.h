#pragma once
// What a 943 ServerStartCraft for a commodity crate takes and makes, wherever the station stands (docs/harbours.md 8.2, docs/trading.md "Packing"): a pure
// decision over a recipe, the request and the player's inventory, the sibling of world/station_craft.h's starter crate, so tests hold it without a server.
//
// A crate recipe (Recipe_Crate_<X>Commodity_<REG>_<Node>_T1_*, a harbour's or a node's) takes one of its certificate (GeneralResources) and 12 ore, 12 plants
// and 5 animals of the node's region (three TagResources entries, each named by the recipe's two tags: harvesting type and the biome tag, "Anvils",
// "TurquoiseSea"...; the Trading Post's smugglers' recipe names the harvesting type alone: any region's commodity counts). It makes the crate straight onto
// the back (slot 53), at the quality world/crate_quality.h gives the certificate's and each tag entry's bands (the starter crate's, station_craft.h), stamped with
// the station's node -- the origin its sale is priced from.
//
// The Glint fee of a harbour's and a Market or Node crate is not planned here: world/glint_fee.h pays it (`plan_glint_payment`, retail's rule with change,
// GlintPayment in world/glint_fee.h) wherever the crate is packed, a node's plot station (StationCraft::finish_crate) or a harbour's (GameServer::
// settle_harbour_craft); its refusal reads `glint_held` there too.
#include "items/inventory.h"
#include "protocol/emit/crafting_codec.h"
#include "world/crate_quality.h"
#include "world/crate_recipe.h"
#include "world/station_craft.h"

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace aoc::world {

struct CrateCraftPlan {
    /// In retail's order of Removes: the tag resources as the 943 names
    /// them, then the certificate (station_craft.h).
    std::vector<StationCraftTake> takes;
    uint32_t crate_quality = 1;
    uint64_t origin_node = 0;
    const CrateRecipe* recipe = nullptr;
    /// With the materials not required: what the 943 named and was not
    /// taken, and why, for the log.
    std::vector<std::string> skipped;
};

using CrateCraftOutcome = std::variant<CrateCraftPlan, StationCraftRefusal>;

/// What `craft` (a 943 for `recipe`) takes from `inventory` and makes, the crate's origin `origin_node`. A refusal says why for the log and what to tell the player.
inline CrateCraftOutcome plan_crate_craft(const CrateRecipe& recipe, uint64_t origin_node, const protocol::emit::StartCraft& craft,
                                          const items::InventorySnapshot& inventory, bool requires_materials,
                                          const RarityOf& rarity_of, const NameOf& name_of) {
    if (inventory.equipment.contains(items::EquipSlot::CargoHold))
        return StationCraftRefusal{"Only one crate may be carried.", "a crate is on the back already"};

    auto taken = detail::plan_crate_takes({recipe.certificate, recipe.certificate_name, 1, recipe.tag_costs}, craft,
                                          inventory, requires_materials, rarity_of, name_of);
    if (const auto* refusal = std::get_if<StationCraftRefusal>(&taken)) return *refusal;
    auto& done = std::get<detail::CrateTakes>(taken);
    CrateCraftPlan plan;
    plan.recipe = &recipe;
    plan.takes = std::move(done.takes);
    plan.skipped = std::move(done.skipped);
    plan.crate_quality = done.crate_quality;
    // Packed here: the crate's origin is the station's node, which its sale is priced from (GetSourceNode).
    plan.origin_node = origin_node;
    return plan;
}

}  // namespace aoc::world
