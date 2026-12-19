// Loads node caravan turn-in rules at runtime from design/city-nodes.json
// (synced from CacheDB.dbc table 57 by design generator).
#include "features/caravans/data/node_turn_in.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <climits>
#include <unistd.h>
#endif

namespace aoc::net {
namespace {

std::filesystem::path executable_dir() {
#ifdef _WIN32
    char buffer[MAX_PATH]{};
    if (::GetModuleFileNameA(nullptr, buffer, MAX_PATH) == 0) return {};
#else
    char buffer[PATH_MAX]{};
    const auto length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) return {};
    buffer[length] = '\0';
#endif
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path find_city_nodes_json() {
    std::error_code ec;
    const auto search_up = [&](std::filesystem::path dir) -> std::filesystem::path {
        for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
            const auto candidate = dir / "design" / "city-nodes.json";
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
            const auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
        return {};
    };
    if (auto found = search_up(std::filesystem::current_path(ec)); !found.empty()) return found;
    if (auto found = search_up(executable_dir()); !found.empty()) return found;
    return std::filesystem::path("design") / "city-nodes.json";
}

struct TurnInTable {
    std::vector<std::string> names;
    std::vector<NodeTurnIn> rows;
};

std::mutex g_mutex;
bool g_loaded = false;
TurnInTable g_table;

TurnInTable parse_city_nodes(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path.string());
    nlohmann::json doc;
    in >> doc;
    TurnInTable table;
    const auto& records = doc.at("records");
    table.names.reserve(records.size());
    table.rows.reserve(records.size());
    for (const auto& record : records) {
        if (!record.contains("caravan_turn_in_radius_cm")) continue;
        const auto guid = std::stoull(record.at("guid").get<std::string>(), nullptr, 0);
        table.names.push_back(record.value("name", std::string{}));
        NodeTurnIn row;
        row.record = guid;
        row.name = table.names.back().c_str();
        row.radius_cm = record.at("caravan_turn_in_radius_cm").get<float>();
        row.takes_caravans = record.value("takes_caravans", false);
        row.takes_boats = record.value("takes_boats", false);
        row.minimum_level = static_cast<uint8_t>(record.value("minimum_level_to_turn_in_caravan", 0));
        table.rows.push_back(row);
    }
    for (size_t i = 0; i < table.rows.size(); ++i) table.rows[i].name = table.names[i].c_str();
    return table;
}

const TurnInTable& ensure_loaded() {
    std::lock_guard lock(g_mutex);
    if (!g_loaded) {
        const auto path = find_city_nodes_json();
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) g_table = parse_city_nodes(path);
        g_loaded = true;
    }
    return g_table;
}

}  // namespace

void load_node_turn_in(const std::filesystem::path& city_nodes_path) {
    auto parsed = parse_city_nodes(city_nodes_path);
    std::lock_guard lock(g_mutex);
    g_table = std::move(parsed);
    g_loaded = true;
}

const NodeTurnIn* node_turn_in_begin() {
    const auto& table = ensure_loaded();
    return table.rows.empty() ? nullptr : table.rows.data();
}

size_t node_turn_in_count() { return ensure_loaded().rows.size(); }

const NodeTurnIn* find_node_turn_in(uint64_t record) {
    const auto& table = ensure_loaded();
    for (const auto& row : table.rows)
        if (row.record == record) return &row;
    return nullptr;
}

}  // namespace aoc::net
