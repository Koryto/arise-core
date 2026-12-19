#include "features/nodes/net/node_levels.h"

#include "protocol/emit/character_guid_codec.h"
#include "world/name_match.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace aoc::net::world_state {

NodeLevels::NodeLevels(const aoc::world::CityNodeCatalog& catalog, const std::string& map_name,
                       std::map<int64_t, uint8_t> levels, std::map<int64_t, aoc::world::NodeMayor> mayors,
                       std::map<int64_t, uint32_t> citizens, std::map<int64_t, int64_t> experience,
                       VehicleDeployRadii radii, std::map<int64_t, aoc::world::VassalLink> vassals)
    : catalog_(catalog), keys_(catalog.keys_on_map(map_name)), levels_(std::move(levels)),
      mayors_(std::move(mayors)), citizens_(std::move(citizens)), experience_(std::move(experience)),
      radii_(std::move(radii)), vassals_(std::move(vassals)) {
    // Same order `NodeTableCodec::wilderness_defaults` hands out
    // ReplicationIDs in (1..n, file order) -- read back from the codec
    // itself rather than a second "1..n" loop, so the two can never drift.
    for (const auto& item : aoc::protocol::emit::NodeTableCodec::wilderness_defaults(keys_))
        replication_id_[item.key] = item.replication_id;
}

uint8_t NodeLevels::level(int64_t guid) const {
    const auto it = levels_.find(guid);
    return it == levels_.end() ? 0 : it->second;
}

int64_t NodeLevels::experience(int64_t guid) const {
    const auto it = experience_.find(guid);
    return it == experience_.end() ? 0 : it->second;
}

uint8_t NodeLevels::set_experience(int64_t guid, int64_t xp) {
    const auto before = percent(guid);
    experience_[guid] = xp;
    return before;
}

uint8_t NodeLevels::percent(int64_t guid) const {
    return aoc::world::NodeExperience::percent(level(guid), experience(guid));
}

int NodeLevels::nodes_at_or_above(uint8_t level) const {
    return static_cast<int>(std::count_if(levels_.begin(), levels_.end(),
                                          [level](const auto& entry) { return entry.second >= level; }));
}

int NodeLevels::settlements_at_or_above(uint8_t level) const {
    return static_cast<int>(std::count_if(keys_.begin(), keys_.end(), [&](int64_t key) {
        const auto* record = catalog_.record(key);
        return record && record->settlement() && this->level(key) >= level;
    }));
}

std::vector<NodeFieldRecord> NodeLevels::percent_records(int64_t guid, NodeFieldKeys& keys) const {
    namespace emit = aoc::protocol::emit;
    if (level(guid) < 1 || keys.percent == 0) return {};
    const uint32_t base = keys.percent;
    std::vector<NodeFieldRecord> records;
    records.push_back({emit::NodeTableCodec::kPercentFieldIndex,
        emit::NodeTableCodec::percent_delta({{replication_id_of(guid), percent(guid), static_cast<uint8_t>(alias_of(guid))}},
                                            base + 1, static_cast<int32_t>(base))});
    keys.percent = base + 1;
    return records;
}

uint32_t NodeLevels::citizens(int64_t guid) const {
    const auto it = citizens_.find(guid);
    return it == citizens_.end() ? 0 : it->second;
}

void NodeLevels::set_citizens(int64_t guid, uint32_t count) {
    if (count) citizens_[guid] = count;
    else citizens_.erase(guid);
}

uint8_t NodeLevels::citizens_on_wire(int64_t guid) const {
    return static_cast<uint8_t>(std::min<uint32_t>(citizens(guid), 255));
}

std::vector<NodeFieldRecord> NodeLevels::citizens_records(int64_t guid, NodeFieldKeys& keys) const {
    namespace emit = aoc::protocol::emit;
    if (level(guid) < 3 || keys.citizens == 0) return {};
    const uint32_t base = keys.citizens;
    std::vector<NodeFieldRecord> records;
    records.push_back({emit::NodeTableCodec::kCitizensFieldIndex,
        emit::NodeTableCodec::citizens_delta({{replication_id_of(guid), citizens_on_wire(guid), alias_of(guid)}},
                                             base + 1, static_cast<int32_t>(base))});
    keys.citizens = base + 1;
    return records;
}

uint8_t NodeLevels::set(int64_t guid, uint8_t new_level) {
    auto& slot = levels_[guid];
    const auto old = slot;
    slot = new_level;
    return old;
}

void NodeLevels::set_mayor(int64_t guid, std::optional<aoc::world::NodeMayor> mayor) {
    if (mayor) mayors_[guid] = std::move(*mayor);
    else mayors_.erase(guid);
}

aoc::protocol::emit::NodeSummary NodeLevels::summary(
        int64_t node,
        const std::function<std::vector<aoc::protocol::emit::NodeSummaryPlot>(int64_t, uint8_t)>& overview) const {
    aoc::protocol::emit::NodeSummary out;
    out.node = node;
    const bool known = std::find(keys_.begin(), keys_.end(), node) != keys_.end();
    if (known) {
        out.layout = catalog_.layout(node);
        out.node_level = level(node);
        out.culture = 0;
        out.time_until_next_maintenance = 0;
        out.next_mayor_message_edit_time = 60;
        if (overview) out.plots = overview(node, static_cast<uint8_t>(out.node_level));
    } else {
        out.layout = 0;
        out.node_level = 0;
        out.culture = 9;
        out.time_until_next_maintenance = 0;
        out.next_mayor_message_edit_time = INT64_MAX;
    }
    return out;
}

std::optional<uint8_t> NodeLevels::level_named(const std::string& text) {
    const auto needle = aoc::world::fold_name(text);
    for (uint8_t level = 0; level <= 6; ++level)
        if (aoc::world::fold_name(level_name(level)) == needle) return level;
    return std::nullopt;
}

std::vector<NodeFieldRecord> NodeLevels::initial_records(NodeFieldKeys& keys) const {
    namespace emit = aoc::protocol::emit;
    auto items = emit::NodeTableCodec::wilderness_defaults(keys_);
    for (auto& item : items) {
        item.current_level = level(item.key);
        apply_mayor(item);
        apply_deploy_radius(item);
        apply_parent(item);
    }

    std::vector<NodeFieldRecord> records;
    records.push_back({emit::NodeTableCodec::kFieldIndex, emit::NodeTableCodec::delta(items, 1, 0)});
    keys.table = 1;

    // The percent is the node's progress toward its next level from the
    // experience it holds (NodeExperience::percent). The citizen count is
    // the real one, cached (protocol notes, "Presence follows
    // CurrentLevel": 4 to 193 citizens a node).
    std::vector<emit::NodePercentEntry> percent_items;
    std::vector<emit::NodeCitizensEntry> citizens_items;
    for (const auto& item : items) {
        const auto alias = alias_of(item.key);
        if (item.current_level >= 1)
            percent_items.push_back({item.replication_id, percent(item.key), static_cast<uint8_t>(alias)});
        if (item.current_level >= 3)
            citizens_items.push_back({item.replication_id, citizens_on_wire(item.key), alias});
    }
    if (!percent_items.empty()) {
        records.push_back({emit::NodeTableCodec::kPercentFieldIndex,
            emit::NodeTableCodec::percent_delta(percent_items, 1, 0)});
        keys.percent = 1;
    } else {
        keys.percent = 0;
    }
    if (!citizens_items.empty()) {
        records.push_back({emit::NodeTableCodec::kCitizensFieldIndex,
            emit::NodeTableCodec::citizens_delta(citizens_items, 1, 0)});
        keys.citizens = 1;
    } else {
        keys.citizens = 0;
    }
    return records;
}

std::vector<NodeFieldRecord> NodeLevels::change_records(int64_t guid, uint8_t old_level, uint8_t new_level,
                                                        NodeFieldKeys& keys) const {
    namespace emit = aoc::protocol::emit;
    const uint32_t rep_id = replication_id_of(guid);

    std::vector<NodeFieldRecord> records;

    // idx 26: always, one item, at the new level and the node's current mayor.
    {
        emit::ClientNodeData item;
        item.replication_id = rep_id;
        item.key = guid;
        item.current_level = new_level;
        item.player_commodity_on_bounty = emit::NodeTableCodec::retail_bounty(guid);
        apply_mayor(item);
        apply_deploy_radius(item);
        apply_parent(item);
        const uint32_t base = keys.table;
        records.push_back({emit::NodeTableCodec::kFieldIndex,
            emit::NodeTableCodec::delta({item}, base + 1, static_cast<int32_t>(base))});
        keys.table = base + 1;
    }

    // The percent from the experience held, citizens the cached count, for initial_records' reason.
    append_threshold_change<emit::NodePercentEntry>(
        records, keys.percent, emit::NodeTableCodec::kPercentFieldIndex, rep_id, guid,
        old_level, new_level, /*threshold=*/1,
        [this](int64_t node_guid, uint32_t id) {
            return emit::NodePercentEntry{id, percent(node_guid), static_cast<uint8_t>(alias_of(node_guid))};
        });
    // A node that stays at level 1 or above and changes level reads against the new level's span.
    if (old_level >= 1 && new_level >= 1 && old_level != new_level) {
        auto again = percent_records(guid, keys);
        records.insert(records.end(), std::make_move_iterator(again.begin()), std::make_move_iterator(again.end()));
    }
    append_threshold_change<emit::NodeCitizensEntry>(
        records, keys.citizens, emit::NodeTableCodec::kCitizensFieldIndex, rep_id, guid,
        old_level, new_level, /*threshold=*/3,
        [this](int64_t node_guid, uint32_t id) {
            return emit::NodeCitizensEntry{id, citizens_on_wire(node_guid), alias_of(node_guid)};
        });

    return records;
}

std::vector<NodeFieldRecord> NodeLevels::mayor_records(int64_t guid, NodeFieldKeys& keys) const {
    return item_records(guid, keys);
}

std::vector<NodeFieldRecord> NodeLevels::item_records(int64_t guid, NodeFieldKeys& keys) const {
    namespace emit = aoc::protocol::emit;
    emit::ClientNodeData item;
    item.replication_id = replication_id_of(guid);
    item.key = guid;
    item.current_level = level(guid);
    item.player_commodity_on_bounty = emit::NodeTableCodec::retail_bounty(guid);
    apply_mayor(item);
    apply_deploy_radius(item);
    apply_parent(item);

    std::vector<NodeFieldRecord> records;
    const uint32_t base = keys.table;
    records.push_back({emit::NodeTableCodec::kFieldIndex,
        emit::NodeTableCodec::delta({item}, base + 1, static_cast<int32_t>(base))});
    keys.table = base + 1;
    return records;
}

uint32_t NodeLevels::alias_of(int64_t guid) const {
    const auto alias = catalog_.alias(guid);
    if (alias < 0) throw std::invalid_argument("node " + std::to_string(guid) + " is not in the node catalog");
    return static_cast<uint32_t>(alias);
}

uint32_t NodeLevels::replication_id_of(int64_t guid) const {
    const auto it = replication_id_.find(guid);
    if (it == replication_id_.end())
        throw std::invalid_argument("node " + std::to_string(guid) + " is not a node of this map");
    return it->second;
}

void NodeLevels::apply_mayor(aoc::protocol::emit::ClientNodeData& item) const {
    const auto it = mayors_.find(item.key);
    if (it == mayors_.end()) return;
    const auto words = aoc::protocol::emit::CharacterGuidCodec::parse(it->second.character_id);
    if (!words) return;
    item.mayor_guid_a = (*words)[0];
    item.mayor_guid_b = (*words)[1];
    item.mayor_guid_c = (*words)[2];
    item.mayor_guid_d = (*words)[3];
    item.mayor_name = it->second.name;
}

}  // namespace aoc::net::world_state
