#include "world/nav_towns.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace aoc::world {

namespace {

bool parse_i64(const std::string& s, int64_t& out) {
    if (s.empty()) return false;
    try {
        size_t pos = 0;
        const unsigned long long v = std::stoull(s, &pos, 0);
        if (pos != s.size()) return false;
        out = static_cast<int64_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

std::map<int64_t, std::string> nav_town_plot_keys(
    int64_t node_guid, const std::vector<protocol::emit::NodeLayoutItem>& items) {
    std::map<int64_t, std::vector<int64_t>> sets_by_plot;
    for (const auto& item : items) {
        if (item.owner == 0 || item.owner == node_guid) continue;
        sets_by_plot[item.owner].push_back(item.asset_set);
    }
    std::map<int64_t, std::string> out;
    for (auto& [plot, sets] : sets_by_plot) {
        std::sort(sets.begin(), sets.end());
        std::ostringstream key;
        for (size_t i = 0; i < sets.size(); ++i) {
            if (i) key << ',';
            key << sets[i];
        }
        out.emplace(plot, key.str());
    }
    return out;
}

NavTowns NavTowns::load(const std::filesystem::path& dir) {
    NavTowns out;
    std::error_code ec;
    const auto index_path = dir / "index.json";
    if (!std::filesystem::is_regular_file(index_path, ec)) return out;
    std::ifstream in(index_path);
    if (!in) {
        out.problem_ = "cannot open " + index_path.string();
        return out;
    }
    const auto doc = nlohmann::json::parse(in, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        out.problem_ = index_path.string() + ": invalid JSON";
        return out;
    }
    const auto fmt = doc.value("format", std::string());
    if (fmt != kFormat) {
        out.problem_ = "index.json format is " + (fmt.empty() ? std::string("unstamped") : fmt) + ", not " + kFormat;
        return out;
    }
    if (!doc.contains("towns") || !doc["towns"].is_array()) {
        out.problem_ = "index.json has no towns array";
        return out;
    }
    out.dir_ = dir;
    for (const auto& entry : doc["towns"]) {
        if (!entry.is_object()) continue;
        int64_t guid = 0;
        if (entry.contains("node_guid")) {
            if (entry["node_guid"].is_number_integer()) guid = entry["node_guid"].get<int64_t>();
            else if (entry["node_guid"].is_string()) parse_i64(entry["node_guid"].get<std::string>(), guid);
        }
        if (guid == 0) continue;
        Town town;
        town.name = entry.value("name", std::to_string(guid));
        if (entry.contains("stages") && entry["stages"].is_object()) {
            for (const auto& [lvl_str, sdoc] : entry["stages"].items()) {
                int lvl = -1;
                try { lvl = std::stoi(lvl_str); } catch (...) { continue; }
                if (lvl < 0 || lvl > 255 || !sdoc.is_object()) continue;
                Stage stage;
                if (sdoc.contains("files") && sdoc["files"].is_array()) {
                    for (const auto& f : sdoc["files"])
                        if (f.is_string() && !f.get<std::string>().empty())
                            stage.files.push_back(f.get<std::string>());
                }
                if (sdoc.contains("plots") && sdoc["plots"].is_object()) {
                    for (const auto& [pstr, kval] : sdoc["plots"].items()) {
                        int64_t pguid = 0;
                        if (parse_i64(pstr, pguid) && kval.is_string())
                            stage.plot_keys[pguid] = kval.get<std::string>();
                    }
                }
                town.stages[static_cast<uint8_t>(lvl)] = std::move(stage);
            }
        }
        if (entry.contains("plot_patches") && entry["plot_patches"].is_object()) {
            for (const auto& [pstr, pmap] : entry["plot_patches"].items()) {
                int64_t pguid = 0;
                if (!parse_i64(pstr, pguid) || !pmap.is_object()) continue;
                auto& dst = town.plot_patches[pguid];
                for (const auto& [k, fval] : pmap.items())
                    if (fval.is_string()) dst[k] = fval.get<std::string>();
            }
        }
        out.towns_.emplace(guid, std::move(town));
    }
    return out;
}

NavTowns::Choice NavTowns::choose(int64_t node_guid, uint8_t level,
                                  const std::vector<protocol::emit::NodeLayoutItem>& items) const {
    Choice out;
    const auto it = towns_.find(node_guid);
    if (it == towns_.end()) return out;
    const auto& town = it->second;
    out.town_name = town.name;
    const auto st = town.stages.find(level);
    if (st == town.stages.end()) return out;
    std::error_code ec;
    for (const auto& rel : st->second.files) {
        const auto p = dir_ / rel;
        if (std::filesystem::is_regular_file(p, ec)) out.files.push_back(p);
    }
    const auto current_plots = nav_town_plot_keys(node_guid, items);
    for (const auto& [plot_guid, cur_key] : current_plots) {
        const auto def_it = st->second.plot_keys.find(plot_guid);
        if (def_it != st->second.plot_keys.end() && def_it->second == cur_key) continue;
        const auto pit = town.plot_patches.find(plot_guid);
        if (pit != town.plot_patches.end()) {
            if (const auto kit = pit->second.find(cur_key); kit != pit->second.end()) {
                if (!kit->second.empty()) {
                    const auto p = dir_ / kit->second;
                    if (std::filesystem::is_regular_file(p, ec)) {
                        out.files.push_back(p);
                        ++out.plot_patches;
                    }
                }
                continue;
            }
        }
        out.missing_plot_states.push_back(std::to_string(plot_guid) + ":" + cur_key);
    }
    return out;
}

}  // namespace aoc::world
