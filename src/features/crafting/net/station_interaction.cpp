#include "features/crafting/net/station_interaction.h"

#include "features/crafting/wire/crafting_station_codec.h"
#include "protocol/emit/home_attunement_codec.h"

#include "features/anticheat/data/rules.h"
#include "features/anticheat/data/suspect.h"

#include <spdlog/spdlog.h>

namespace aoc::net {

bool StationInteraction::interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                  const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto request = emit::HomeAttunementCodec::read_interact(data, data_len, pos, payload_bits);
    const auto station = request ? actors_.station_for_ic(request->interactable) : std::nullopt;
    if (!station) return false;
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("opens {} from beyond {:.0f} cm", station->class_path, reach_cm_));
        return true;
    }
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::CraftingStationCodec::kOpenUiField,
                                   emit::CraftingStationCodec::open_ui(
                                       station->actor, sink_.station_tax(client_key, *station),
                                       station->processing ? sink_.processing_jobs(client_key, *station)
                                                           : std::vector<emit::CraftItemState>{})))
        spdlog::warn("[PlotActors] crafting window for {} to {} could not be sent", station->class_path, client_key);
    else {
        spdlog::info("[PlotActors] {} opens {} ({:#x})", client_key, station->class_path, station->actor.ObjectId);
        // Retail's processing station F lists the node's warehouse after its 192 (ranger pkt101, then pkt110): the claim dialog's
        // Warehouse button needs it.
        if (station->processing) sink_.processing_station_opened(cs, client_key, *station);
    }
    return true;
}

}  // namespace aoc::net
