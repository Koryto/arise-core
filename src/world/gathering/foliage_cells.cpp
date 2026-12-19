// Holds the bodies moved out of foliage_cells.h.
// The header's own file comment explains the thing.
#include "world/gathering/foliage_cells.h"

#include <algorithm>
#include <utility>

namespace aoc::world {

FoliageCellCatalog FoliageCellCatalog::load(const std::filesystem::path& path) {
        FoliageCellCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        // The AuthServerID (handle 1) this catalog's actors open with. 0 is
        // "this connection's own server", the rule every other actor on this
        // wire follows (npc_emitter.cpp:52-54); a live variant that wants a
        // different shard id edits the JSON and restarts, no rebuild
        // (docs/gathering-wire.md "h1").
        catalog.auth_server_id_ = document.value("auth_server_id", 0u);
        // The open/close radius, the same value the monster population uses
        // (config/monsters/populations/world.json:5); a catalog entry
        // overrides it without a rebuild.
        catalog.visibility_radius_cm_ = document.value("visibility_radius_cm", 25000.0);
        const auto cells_it = document.find("cells");
        if (cells_it == document.end() || !cells_it->is_array()) return catalog;
        catalog.cells_.reserve(cells_it->size());
        for (const auto& entry : *cells_it) {
            FoliageCell cell;
            cell.foliage_name = entry.value("foliage_name", std::string{});
            if (cell.foliage_name.empty()) continue;
            cell.foliage_name_number = entry.value("foliage_name_number", 0);
            cell.cell_x = entry.value("cell_x", 0);
            cell.cell_y = entry.value("cell_y", 0);
            const auto loc_it = entry.find("location");
            if (loc_it == entry.end() || !loc_it->is_array() || loc_it->size() != 3) continue;
            cell.x_cm = (*loc_it)[0].get<double>();
            cell.y_cm = (*loc_it)[1].get<double>();
            cell.z_cm = (*loc_it)[2].get<double>();
            if (const auto comps_it = entry.find("components"); comps_it != entry.end() && comps_it->is_array()) {
                cell.components.reserve(comps_it->size());
                for (const auto& c : *comps_it) {
                    FoliageCellComponent comp;
                    comp.uuid_name = c.value("uuid_name", std::string{});
                    if (comp.uuid_name.empty()) continue;
                    comp.uuid_number = c.value("uuid_number", 0);
                    comp.dde_record_name = c.value("dde_record_name", std::string{});
                    comp.static_mesh = c.value("static_mesh", std::string{});
                    if (const auto id_it = c.find("dde_record_id"); id_it != c.end() && id_it->is_string()) {
                        const auto& id = id_it->get_ref<const std::string&>();
                        if (!id.empty()) {
                            try { comp.dde_record_id = std::stoull(id, nullptr, 16); }
                            catch (const std::exception&) { /* skip the field, keep the component */ }
                        }
                    }
                    cell.components.push_back(std::move(comp));
                }
            }
            const size_t idx = catalog.cells_.size();
            catalog.cell_index_[{cell.foliage_name, cell.foliage_name_number}].push_back(idx);
            catalog.cells_.push_back(std::move(cell));
        }
        return catalog;
}

const FoliageCellComponent* FoliageCellCatalog::find_component(const std::string& foliage_name, int32_t foliage_name_number,
                                               const std::string& uuid_name, int32_t uuid_number) const {
        const auto it = cell_index_.find({foliage_name, foliage_name_number});
        if (it == cell_index_.end()) return nullptr;
        for (const size_t idx : it->second) {
            for (const auto& comp : cells_[idx].components)
                if (comp.uuid_name == uuid_name && comp.uuid_number == uuid_number) return &comp;
        }
        return nullptr;
}

FoliageInstancePositionCatalog FoliageInstancePositionCatalog::load(const std::filesystem::path& path) {
        FoliageInstancePositionCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        try { input >> document; } catch (const std::exception&) { return catalog; }
        const auto cells_it = document.find("cells");
        if (cells_it == document.end() || !cells_it->is_array()) return catalog;
        constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();
        for (const auto& cell : *cells_it) {
            const auto foliage_name = cell.value("foliage_name", std::string{});
            if (foliage_name.empty()) continue;
            const int32_t foliage_name_number = cell.value("foliage_name_number", 0);
            const auto comps_it = cell.find("components");
            if (comps_it == cell.end() || !comps_it->is_array()) continue;
            for (const auto& comp : *comps_it) {
                const auto uuid_name = comp.value("uuid_name", std::string{"IntrepidGatherableFISMC"});
                if (uuid_name.empty()) continue;
                const int32_t uuid_number = comp.value("uuid_number", 0);
                const auto pos_it = comp.find("positions");
                if (pos_it == comp.end() || !pos_it->is_array() || pos_it->empty()) continue;
                std::vector<std::array<double, 3>> positions;
                positions.reserve(pos_it->size());
                for (const auto& p : *pos_it) {
                    // A null or malformed entry still keeps its index --
                    // positions are looked up by OriginalInstanceIndex, so
                    // dropping an element would shift every later index. The
                    // exporter writes null for an instance that was harvested
                    // (absent from PerInstanceOIData) at export time; NaN marks
                    // it as unknown so position() falls back.
                    if (!p.is_array() || p.size() != 3 || !p[0].is_number() || !p[1].is_number() || !p[2].is_number()) {
                        positions.push_back({kUnknown, kUnknown, kUnknown});
                        continue;
                    }
                    positions.push_back({p[0].get<double>(), p[1].get<double>(), p[2].get<double>()});
                }
                // The sparse per-instance tag set (`"tags": {"<instance
                // index>": ["NearWater", ...]}`), present only on components
                // that have any -- what "The model stage 2 builds on"
                // (docs/gathering-wire.md) matches a spawner's
                // `weighted_location_tags` against. Parsed tolerantly, the
                // same way `dde_record_id` above is: a component whose
                // `tags` is absent, not an object, or carries one malformed
                // index/entry still keeps its positions.
                std::map<int32_t, std::vector<std::string>> tags;
                if (const auto tags_it = comp.find("tags"); tags_it != comp.end() && tags_it->is_object()) {
                    for (const auto& [index_str, tag_list] : tags_it->items()) {
                        if (!tag_list.is_array()) continue;
                        int32_t index = 0;
                        try { index = std::stoi(index_str); }
                        catch (const std::exception&) { continue; }
                        std::vector<std::string> list;
                        list.reserve(tag_list.size());
                        for (const auto& t : tag_list)
                            if (t.is_string()) list.push_back(t.get<std::string>());
                        if (!list.empty()) tags[index] = std::move(list);
                    }
                }
                const Key key{foliage_name, foliage_name_number, uuid_name, uuid_number};
                catalog.entries_[key] = std::move(positions);
                if (!tags.empty()) catalog.tags_[key] = std::move(tags);
            }
        }
        return catalog;
}

std::optional<std::array<double, 3>> FoliageInstancePositionCatalog::position(const std::string& foliage_name, int32_t foliage_name_number,
                                                   const std::string& uuid_name, int32_t uuid_number,
                                                   int32_t instance_index) const {
        if (instance_index < 0) return std::nullopt;
        const auto* all = positions(foliage_name, foliage_name_number, uuid_name, uuid_number);
        if (!all || static_cast<size_t>(instance_index) >= all->size()) return std::nullopt;
        const auto& at = (*all)[static_cast<size_t>(instance_index)];
        if (std::isnan(at[0])) return std::nullopt;
        return at;
}

const std::vector<std::array<double, 3>>* FoliageInstancePositionCatalog::positions(
    const std::string& foliage_name, int32_t foliage_name_number, const std::string& uuid_name,
    int32_t uuid_number) const {
        const auto it = entries_.find(Key{foliage_name, foliage_name_number, uuid_name, uuid_number});
        return it == entries_.end() ? nullptr : &it->second;
}

bool FoliageInstancePositionCatalog::Key::operator<(const Key& other) const {
            if (foliage_name != other.foliage_name) return foliage_name < other.foliage_name;
            if (foliage_name_number != other.foliage_name_number) return foliage_name_number < other.foliage_name_number;
            if (uuid_name != other.uuid_name) return uuid_name < other.uuid_name;
            return uuid_number < other.uuid_number;
}

bool FoliageComponentState::deplete(uint32_t key, uint8_t states, double respawn_at, std::optional<uint8_t> next) {
        if (depleted(key)) return false;
        const auto existing = items_.find(key);
        const uint32_t rep_id = existing != items_.end() ? existing->second.rep_id : ++next_rep_id_;
        // What stood here may be regrowing, which counts as harvested already.
        if (existing != items_.end() && harvested_state(existing->second.states)) --harvested_;
        items_[key] = ItemState{rep_id, states, ++array_key_, respawn_at, next};
        if (harvested_state(states)) ++harvested_;
        if (respawn_at > 0) next_expiry_ = std::min(next_expiry_, respawn_at);
        return true;
}

bool FoliageComponentState::suppress(uint32_t key) {
        if (items_.count(key)) return false;
        items_[key] = ItemState{++next_rep_id_, kFoliageStateSuppressed, ++array_key_, /*respawn_at=*/0.0, std::nullopt};
        return true;
}

bool FoliageComponentState::restore(uint32_t key) {
        const auto it = items_.find(key);
        if (it == items_.end() || it->second.states != kFoliageStateSuppressed) return false;
        erase_live(it);
        return true;
}

bool FoliageComponentState::deplete_suppressed(uint32_t key, uint8_t states, double respawn_at,
                                               std::optional<uint8_t> next) {
        const auto it = items_.find(key);
        if (it == items_.end() || it->second.states != kFoliageStateSuppressed) return false;
        const uint32_t rep_id = it->second.rep_id;
        it->second = ItemState{rep_id, states, ++array_key_, respawn_at, next};
        if (harvested_state(states)) ++harvested_;
        if (respawn_at > 0) next_expiry_ = std::min(next_expiry_, respawn_at);
        return true;
}

bool FoliageComponentState::refill(uint32_t key) {
        const auto it = items_.find(key);
        if (it == items_.end() || it->second.states == kFoliageStateSuppressed) return false;
        erase_live(it);
        return true;
}

std::optional<uint8_t> FoliageComponentState::states_of(uint32_t key) const {
        const auto it = items_.find(key);
        if (it == items_.end()) return std::nullopt;
        return it->second.states;
}

std::optional<double> FoliageComponentState::respawn_at_of(uint32_t key) const {
        const auto it = items_.find(key);
        if (it == items_.end()) return std::nullopt;
        return it->second.respawn_at;
}

FoliageComponentDeletion FoliageComponentState::erase_live(std::map<uint32_t, ItemState>::iterator it) {
        const FoliageComponentDeletion d{it->second.rep_id, ++array_key_};
        deleted_.push_back(d);
        if (harvested_state(it->second.states)) --harvested_;
        items_.erase(it);
        return d;
}

bool FoliageComponentState::depleted(uint32_t key) const {
        const auto it = items_.find(key);
        return it != items_.end() && (it->second.states & 0x3) == kFoliageStateEmpty;
}

void FoliageComponentState::enter(ItemState& item, uint8_t states, const FoliageStep& step) {
        if (harvested_state(item.states)) --harvested_;
        if (harvested_state(states)) ++harvested_;
        item.states = states;
        item.changed_at = ++array_key_;
        item.respawn_at = step.due;
        item.next = step.next;
}

std::optional<FoliageComponentDelta> FoliageComponentState::fields_since(uint32_t client_key, bool fresh) const {
        FoliageComponentDelta delta;
        delta.array_key = array_key_;
        delta.base_key = client_key;
        for (const auto& [key, state] : items_)
            if (state.changed_at > client_key) delta.items.push_back({key, state.rep_id, state.states});
        if (!fresh && !deleted_.empty()) {
            // `deleted_` is strictly ordered by monotonically increasing `deleted_at = ++array_key_`.
            auto it = std::upper_bound(deleted_.begin(), deleted_.end(), client_key,
                                       [](uint32_t key, const FoliageComponentDeletion& d) {
                                           return key < d.deleted_at;
                                       });
            for (; it != deleted_.end(); ++it) delta.deleted.push_back(*it);
        }
        if (delta.items.empty() && delta.deleted.empty()) return std::nullopt;
        return delta;
}

size_t FoliageComponentState::prune_deletions(uint32_t through_key) {
        size_t removed = 0;
        while (!deleted_.empty() && deleted_.front().deleted_at <= through_key) {
            deleted_.pop_front();
            ++removed;
        }
        return removed;
}

double foliage_cell_distance_cm(const FoliageCell& cell, double player_x_cm, double player_y_cm) {
    const double half = cell.half_extent_cm;
    const double dx = std::max({cell.x_cm - half - player_x_cm, 0.0, player_x_cm - (cell.x_cm + half)});
    const double dy = std::max({cell.y_cm - half - player_y_cm, 0.0, player_y_cm - (cell.y_cm + half)});
    return std::sqrt(dx * dx + dy * dy);
}

}  // namespace aoc::world
