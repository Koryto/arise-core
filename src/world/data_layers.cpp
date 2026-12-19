// Out-of-line bodies for world/data_layers.h -- see that header for what the
// data layers are and where the file comes from.
#include "world/data_layers.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <fstream>
#include <set>
#include <stdexcept>

namespace aoc::world {

namespace {

DataLayerState parse_state(const std::string& name) {
    if (name == "Unloaded") return DataLayerState::Unloaded;
    if (name == "Loaded") return DataLayerState::Loaded;
    if (name == "Activated") return DataLayerState::Activated;
    throw std::runtime_error("unknown data layer state \"" + name + "\"");
}

// The wire writes the name as an ANSI FString (BunchWriter::write_fstring_ansi),
// which has no form for anything past 7-bit ASCII.
bool printable_ascii(const std::string& text) {
    for (const unsigned char c : text)
        if (c < 0x20 || c > 0x7e) return false;
    return !text.empty();
}

}  // namespace

DataLayerSet DataLayerSet::from_json(const nlohmann::json& doc) {
    if (doc.at("schema_version").get<int>() != 1) throw std::runtime_error("unsupported data layer schema");
    const auto& entries = doc.at("layers");
    if (!entries.is_array() || entries.empty() || entries.size() > kLimit)
        throw std::runtime_error("layers must hold 1.." + std::to_string(kLimit) + " entries");
    DataLayerSet out;
    std::set<std::string> seen;
    for (const auto& entry : entries) {
        DataLayer layer;
        layer.instance = entry.at("instance").get<std::string>();
        if (!printable_ascii(layer.instance) || !seen.insert(layer.instance).second)
            throw std::runtime_error("empty, non-ASCII or duplicate data layer instance \"" + layer.instance + "\"");
        layer.asset = entry.value("asset", layer.instance);
        layer.state = parse_state(entry.at("state").get<std::string>());
        out.layers_.push_back(std::move(layer));
    }
    return out;
}

DataLayerSet DataLayerSet::load(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path.string());
    try {
        return from_json(nlohmann::json::parse(in));
    } catch (const std::exception& error) {
        throw std::runtime_error(path.string() + ": " + error.what());
    }
}

std::optional<DataLayerSet> DataLayerSet::load_for_startup(const std::filesystem::path& path) {
    try {
        auto set = load(path);
        spdlog::info("[DataLayers] {} of {} layers activated ({}), {} loaded ({}); source {}",
                     set.instances(DataLayerState::Activated).size(), set.layers_.size(),
                     set.assets(DataLayerState::Activated), set.instances(DataLayerState::Loaded).size(),
                     set.assets(DataLayerState::Loaded), path.string());
        return set;
    } catch (const std::exception& error) {
        spdlog::error("[DataLayers] Configuration rejected (startup aborted): {}", error.what());
        return std::nullopt;
    }
}

std::vector<std::string> DataLayerSet::instances(DataLayerState state) const {
    std::vector<std::string> out;
    for (const auto& layer : layers_)
        if (layer.state == state) out.push_back(layer.instance);
    return out;
}

std::string DataLayerSet::assets(DataLayerState state) const {
    std::string out;
    for (const auto& layer : layers_) {
        if (layer.state != state) continue;
        if (!out.empty()) out += ", ";
        out += layer.asset;
    }
    return out;
}

}  // namespace aoc::world
