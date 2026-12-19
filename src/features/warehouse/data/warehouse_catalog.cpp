#include "features/warehouse/data/warehouse_catalog.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace aoc::world {

namespace {
using Json = nlohmann::json;

uint64_t id(const Json& text) { return std::stoull(text.get<std::string>(), nullptr, 16); }
uint64_t id_or_zero(const Json& text) { return text.is_null() ? 0 : id(text); }

WarehouseGate gate(const Json& j) {
    WarehouseGate g;
    g.never = j.at("never").get<bool>();
    g.min_level = j.at("min_level").get<uint8_t>();
    g.min_rank = j.at("min_rank").get<uint8_t>();
    g.citizen = j.at("citizen").get<bool>();
    return g;
}

std::vector<WarehouseCost> costs(const Json& j) {
    std::vector<WarehouseCost> out;
    for (const auto& c : j) out.push_back({id(c.at("currency")), c.at("value").get<int64_t>()});
    return out;
}
}  // namespace

WarehouseCatalog WarehouseCatalog::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

WarehouseCatalog WarehouseCatalog::from_json(const std::string& text) {
    const auto doc = Json::parse(text);
    if (doc.at("schema").get<std::string>() != "warehouses/1") throw std::runtime_error("warehouses: unknown schema");
    WarehouseCatalog catalog;
    for (const auto& e : doc.at("item_chunks")) {
        WarehouseChunkRecord r;
        r.id = id(e.at("id"));
        r.name = e.at("name").get<std::string>();
        r.slots = e.at("slots").get<uint32_t>();
        r.gate = gate(e);
        r.costs = costs(e.at("costs"));
        catalog.chunks_[r.id] = std::move(r);
    }
    for (const auto& e : doc.at("material_tabs")) {
        WarehouseTabRecord r;
        r.id = id(e.at("id"));
        r.name = e.at("name").get<std::string>();
        r.crates = e.at("crates").get<bool>();
        r.member = e.at("member").get<bool>();
        r.gate = gate(e);
        r.costs = costs(e.at("costs"));
        catalog.tabs_[r.id] = std::move(r);
    }
    for (const auto& e : doc.at("storage_defs")) {
        WarehouseStorageDef r;
        r.id = id(e.at("id"));
        r.name = e.at("name").get<std::string>();
        r.columns = e.at("columns").get<uint32_t>();
        r.rows = e.at("rows").get<uint32_t>();
        for (const auto& t : e.at("tabs")) r.tabs.push_back(id(t));
        catalog.storage_defs_[r.id] = std::move(r);
    }
    if (doc.contains("specialized_tabs"))  // older files have none: every tab keeps its base shape
        for (const auto& e : doc.at("specialized_tabs")) {
            WarehouseSpecializedTab r;
            r.id = id(e.at("id"));
            r.name = e.at("name").get<std::string>();
            r.override_item = id(e.at("override"));
            catalog.specialized_tabs_[r.id] = std::move(r);
        }
    for (const auto& e : doc.at("item_chunk_defs")) {
        std::vector<uint64_t> chunks;
        for (const auto& c : e.at("chunks")) chunks.push_back(id(c));
        catalog.chunk_defs_[id(e.at("id"))] = std::move(chunks);
    }
    for (const auto& e : doc.at("nodes")) {
        WarehouseNodeRecord r;
        r.id = id(e.at("id"));
        r.name = e.at("name").get<std::string>();
        r.resource_def = id_or_zero(e.at("resource_def"));
        r.crate_def = id_or_zero(e.at("crate_def"));
        r.item_chunks_def = id_or_zero(e.at("item_chunks_def"));
        catalog.nodes_[r.id] = std::move(r);
    }
    return catalog;
}

const WarehouseNodeRecord* WarehouseCatalog::node(uint64_t id) const {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
}
const WarehouseTabRecord* WarehouseCatalog::tab(uint64_t id) const {
    const auto it = tabs_.find(id);
    return it == tabs_.end() ? nullptr : &it->second;
}
const WarehouseChunkRecord* WarehouseCatalog::chunk(uint64_t id) const {
    const auto it = chunks_.find(id);
    return it == chunks_.end() ? nullptr : &it->second;
}
const WarehouseStorageDef* WarehouseCatalog::storage_def(uint64_t id) const {
    const auto it = storage_defs_.find(id);
    return it == storage_defs_.end() ? nullptr : &it->second;
}

const WarehouseSpecializedTab* WarehouseCatalog::specialized_tab(uint64_t id) const {
    const auto it = specialized_tabs_.find(id);
    return it == specialized_tabs_.end() || it->second.columns == 0 ? nullptr : &it->second;
}

void WarehouseCatalog::resolve_specialized_tabs(const aoc::items::ItemDefinitionCatalog& items) {
    for (auto it = specialized_tabs_.begin(); it != specialized_tabs_.end();) {
        auto& tab = it->second;
        const auto item = items.all().find(tab.override_item);
        const auto* bag = item == items.all().end() ? nullptr : (item->second.resource_bag ? &*item->second.resource_bag : nullptr);
        if (!bag || bag->custom || bag->capacity() == 0) {
            spdlog::warn("[Warehouse] Specialized tab {} ({:#x}): override item {:#x} is missing or has no plain resource bag; dropped", tab.name, tab.id, tab.override_item);
            it = specialized_tabs_.erase(it);
            continue;
        }
        tab.columns = static_cast<uint32_t>(bag->width);
        tab.rows = static_cast<uint32_t>(bag->height);
        std::vector<aoc::items::StatValue> stats;
        for (const auto& [stat, unused] : item->second.stats)
            if (const auto value = items.stat_value(item->first, stat, item->second.default_quality)) stats.push_back({stat, *value});
        tab.modifiers = aoc::items::stack_modifiers(stats);
        ++it;
    }
}

std::vector<const WarehouseChunkRecord*> WarehouseCatalog::chunks_of(uint64_t item_chunks_def) const {
    std::vector<const WarehouseChunkRecord*> out;
    const auto it = chunk_defs_.find(item_chunks_def);
    if (it == chunk_defs_.end()) return out;
    for (const auto chunk_id : it->second)
        if (const auto* c = chunk(chunk_id)) out.push_back(c);
    return out;
}

bool WarehouseCatalog::available(const WarehouseGate& gate, const WarehouseViewer& viewer) {
    if (gate.never) return false;
    if (viewer.node_level < gate.min_level) return false;
    if (gate.min_rank > viewer.effective_rank()) return false;
    if (gate.citizen && !viewer.citizen) return false;
    return true;
}

}  // namespace aoc::world
