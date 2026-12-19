#include "features/marketplace/data/marketplace_manager.h"

#include "features/plots/data/plot_population_catalog.h"

namespace aoc::marketplace {

std::optional<aoc::world::VendorIcd> marketplace_manager_icd(const aoc::world::StarterNpcIcd& icd) {
    if (!icd.input_with(kMarketplaceWindowPid)) return std::nullopt;
    aoc::world::VendorIcd out;
    out.id = icd.id;
    out.name = icd.name;
    out.interact_radius_cm = icd.radius_cm;
    out.interact_tolerance_cm = icd.tolerance_cm;
    for (const auto& input : icd.inputs)
        out.inputs.push_back({static_cast<uint16_t>(input.zone), input.pid, input.pid_name, aoc::world::VendorAction::Unknown});
    return out;
}

bool lend_manager(aoc::world::PlotPopulationCatalog& catalog) {
    // Both sets are tried even when the first is refused: each refusal is its own warning.
    const bool city = catalog.lend_entry(kCityMarketSet, kTownVendorSet, kManagerEntryKey);
    const bool metropolis = catalog.lend_entry(kMetropolisMarketSet, kTownVendorSet, kManagerEntryKey);
    return city && metropolis;
}

}  // namespace aoc::marketplace
