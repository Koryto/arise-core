#include "features/caravans/net/caravan_relic_recovery.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <stdexcept>

namespace aoc::net {

CaravanRelicDelivery recover_relic_delivery(const std::string& character, const CaravanRelicRecoverySteps& steps) {
    CaravanRelicDelivery out;
    // The row first: it is what the crates are laid from and it needs no Reliquary, so a Reliquary that is not there or cannot be read must not hold it (a wreck's crates would wait for it for good).
    try {
        if (!steps.read_vehicles()) throw std::runtime_error("Caravan cargo could not be read");
        if (const auto* fresh = steps.vehicle_crates()) out.store = *fresh;
        out.recovered_vehicles = steps.vehicles();
        out.healed = true;
    } catch (const std::exception& error) {
        out = CaravanRelicDelivery{};
        out.unresolved = true;
        out.why = error.what();
        steps.mark_vehicles_unread();
        return out;
    }
    // The Reliquaries after it, in a try of their own: their memory stays as it was until their next good reload, the database is the truth and a later delivery is a transaction of its own.
    if (!steps.refresh_reliquaries) return out;
    try {
        steps.refresh_reliquaries();
    } catch (const std::exception& error) {
        spdlog::warn("[NodeRelics] caravan cargo recovery for {}: the Reliquaries could not be refreshed, they stay as they were: {}", character, error.what());
    }
    return out;
}

}  // namespace aoc::net
