#pragma once
// A 78 (ServerInteractWithInteractableComponent) on a plot station's
// InteractableComponent (docs/plot-actors.md, "Interacting with a station"):
// the station answers with its window (192). Its parameter is an
// ACraftingStationBase*, which a processing station is too; no capture shows
// retail's reply to one, so that half is a probe.
//
// GameServer's only part is the sink: the send through the pawn's controller.
#include "net/connection/client_state.h"
#include "features/plots/net/plot_actors.h"
#include "protocol/emit/bunch_writer.h"

#include <string>
#include <vector>

namespace aoc::net {

class IStationInteractionSink {
public:
    virtual ~IStationInteractionSink() = default;
    /// One controller RPC (`field`) to the connection; false: not sent.
    virtual bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// The connection's processing jobs at `station`, a processing one (ProcessingJobs::states).
    virtual std::vector<aoc::protocol::emit::CraftItemState> processing_jobs(const std::string& client_key,
                                                                              const PlotActors::Station& station) = 0;
    /// The tax the window shows for the station: its node's entry for the station class's tag
    /// (NodeTaxes::station_tax), the one a craft there is charged at.
    virtual aoc::protocol::emit::RuntimeTaxDetails station_tax(const PlotActors::Station& station) = 0;
    virtual aoc::protocol::emit::RuntimeTaxDetails station_tax(const std::string& client_key,
                                                               const PlotActors::Station& station) {
        (void)client_key;
        return station_tax(station);
    }
    /// A processing station's window (192) went out: GameServer lists the station's node's warehouse for the connection, as retail's
    /// station F does (Claim to Warehouse, processing_warehouse.inl). Nothing by default.
    virtual void processing_station_opened(ClientState& /*cs*/, const std::string& /*client_key*/, const PlotActors::Station& /*station*/) {}
};

class StationInteraction {
public:
    StationInteraction(const PlotActors& actors, IStationInteractionSink& sink) : actors_(actors), sink_(sink) {}

    /// How near (3D, cm) the pawn must be to a station to open it; 0 (the default) checks nothing. GameServer sets it from
    /// AOC_ANTICHEAT_TUNING reach.interact_cm.
    void set_reach_cm(double cm) { reach_cm_ = cm; }

    /// False: the 78 names no plot station, the next owner's turn.
    bool interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const uint8_t* data,
                  size_t data_len, size_t pos, uint64_t payload_bits);

private:
    const PlotActors& actors_;
    IStationInteractionSink& sink_;
    double reach_cm_ = 0;
};

}  // namespace aoc::net
