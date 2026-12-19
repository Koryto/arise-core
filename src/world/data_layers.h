#pragma once
// ============================================================================
//  world/data_layers.h
//
//  The world's runtime data layers, and the state the server holds each in.
//
//  Verra_World_Master's World Partition puts part of its content into data
//  layers -- Riverlands, Desert_Biome, the sky asset, four map quadrants --
//  and a client streams a layer's cells only once the server has told it the
//  layer is active. It learns that from one level actor, `WorldDataLayers`,
//  and from nothing else: the client initialises none of the states itself.
//  Without the actor every layer stays unloaded (docs/world-data-layers.md,
//  read out of a running client). Which content that withholds is not known:
//  no World Partition runtime cell of this world carries a data layer.
//
//  The layers are `config/world/data_layers.json`, read off the running
//  client (design generator). Each holds its own
//  `InitialRuntimeState`, and retail's server keeps every layer in that
//  state: it replicates exactly the three Activated ones, and no capture
//  shows a layer change (fixtures/reference trace pkts 478-480, their resend
//  at 1618-1619, and 848). The open itself is
//  net/emitters/world_data_layers_emitter.h.
// ============================================================================
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// `EDataLayerRuntimeState` (client type layout).
enum class DataLayerState : uint8_t { Unloaded = 0, Loaded = 1, Activated = 2 };

struct DataLayer {
    /// The `UDataLayerInstance`'s object name under WorldDataLayers,
    /// `DataLayer_<guid>`: the FName the wire carries.
    std::string instance;
    /// Its `UDataLayerAsset`'s name, `Riverlands`: what the log says.
    std::string asset;
    DataLayerState state = DataLayerState::Unloaded;
};

class DataLayerSet {
public:
    /// A guard against a file that is not what it claims, not a limit the
    /// game sets: the client has seven data layers.
    static constexpr size_t kLimit = 64;

    /// Throws std::runtime_error on anything but schema 1 with 1..kLimit
    /// layers, each a unique non-empty ASCII instance name and one of the
    /// three states by name.
    static DataLayerSet from_json(const nlohmann::json& doc);
    /// `from_json` over the file at `path`; the path is in the error.
    static DataLayerSet load(const std::filesystem::path& path);
    /// `load` for server startup, logged: the layers each state holds on
    /// success; the reason on failure, when nothing is returned and the
    /// server does not start.
    static std::optional<DataLayerSet> load_for_startup(const std::filesystem::path& path);

    const std::vector<DataLayer>& layers() const { return layers_; }
    bool empty() const { return layers_.empty(); }
    /// The instance names of the layers in `state`, in file order: the order
    /// the open puts them on the wire.
    std::vector<std::string> instances(DataLayerState state) const;
    /// The asset names of the layers in `state`, comma separated, for the log.
    std::string assets(DataLayerState state) const;

private:
    std::vector<DataLayer> layers_;
};

}  // namespace aoc::world
