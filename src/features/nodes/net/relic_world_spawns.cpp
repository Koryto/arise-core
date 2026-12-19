#include "features/nodes/net/relic_world_spawns.h"

#include <algorithm>
#include <cctype>

namespace aoc::net {

namespace {
constexpr bool guid_is_zero(const std::array<uint32_t, 4>& g) {
    return g[0] == 0 && g[1] == 0 && g[2] == 0 && g[3] == 0;
}

std::string_view trim_ascii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool starts_with_icase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}
}  // namespace

std::string RelicWorldSpawns::event_title(std::string_view display_name) {
    const std::string_view trimmed = trim_ascii(display_name);
    if (trimmed.empty()) return "Relic";
    if (starts_with_icase(trimmed, "relic:")) {
        const std::string_view rest = trim_ascii(trimmed.substr(6));
        return rest.empty() ? std::string("Relic") : "Relic: " + std::string(rest);
    }
    return "Relic: " + std::string(trimmed);
}

std::array<uint32_t, 4> RelicWorldSpawns::next_marker_guid(uint64_t relic_id) {
    const uint64_t seq = next_marker_seq_++;
    return {
        0x52454c43u,  // 'RELC' namespace tag so relic markers never collide with commission/event FGuids
        static_cast<uint32_t>(seq >> 32),
        static_cast<uint32_t>(seq & 0xffffffffu),
        static_cast<uint32_t>(relic_id & 0xffffffffu),
    };
}

dynamic_events::GlobalQuestItem RelicWorldSpawns::build_marker_item(const std::array<uint32_t, 4>& instance,
                                                                    double x_cm, double y_cm, double z_cm,
                                                                    uint64_t zoi_id,
                                                                    double start_sync_seconds) const {
    dynamic_events::GlobalQuestItem item;
    item.instance = instance;
    item.record = kMapMarkerQuestRecord;
    item.marker = protocol::emit::QuestCodec::quantize(x_cm, y_cm, z_cm + kMapMarkerLiftCm);
    item.participants = 0;
    item.start = start_sync_seconds;
    item.location = zoi_id;
    item.marker_size = static_cast<float>(std::max<int32_t>(100, rules_.map_marker_radius_cm));
    return item;
}

const PendingRelicSpawn& RelicWorldSpawns::start_rally(PendingRelicSpawn spawn, Clock::time_point now) {
    spawn.id = next_id_++;
    spawn.discovered_at = now;
    const int64_t delay_s = std::max<int64_t>(0, rules_.rally_seconds);
    spawn.spawns_at = now + std::chrono::seconds(delay_s);
    if (guid_is_zero(spawn.marker_guid)) {
        spawn.marker_guid = next_marker_guid(spawn.relic_id);
    }
    pending_.push_back(std::move(spawn));
    return pending_.back();
}

std::vector<PendingRelicSpawn> RelicWorldSpawns::take_due(Clock::time_point now) {
    std::vector<PendingRelicSpawn> due;
    std::vector<PendingRelicSpawn> remaining;
    remaining.reserve(pending_.size());
    for (auto& entry : pending_) {
        if (now >= entry.spawns_at) {
            due.push_back(std::move(entry));
        } else {
            remaining.push_back(std::move(entry));
        }
    }
    pending_ = std::move(remaining);
    return due;
}

size_t RelicWorldSpawns::rush_all(Clock::time_point now) {
    for (auto& entry : pending_) {
        if (entry.spawns_at > now) entry.spawns_at = now;
    }
    return pending_.size();
}

void RelicWorldSpawns::note_ground_crate(GroundRelicCrate crate) {
    if (crate.crate_serial == 0) return;
    if (guid_is_zero(crate.marker_guid)) {
        crate.marker_guid = next_marker_guid(crate.relic_id);
    }
    ground_[crate.crate_serial] = std::move(crate);
}

std::optional<GroundRelicCrate> RelicWorldSpawns::take_ground_by_serial(uint64_t crate_serial) {
    const auto it = ground_.find(crate_serial);
    if (it == ground_.end()) return std::nullopt;
    GroundRelicCrate out = std::move(it->second);
    ground_.erase(it);
    return out;
}

uint64_t RelicWorldSpawns::pending_item_count(uint64_t item_id) const {
    if (item_id == 0) return 0;
    uint64_t total = 0;
    for (const auto& entry : pending_) {
        if (entry.item_id == item_id) ++total;
    }
    return total;
}

std::vector<dynamic_events::GlobalQuestItem> RelicWorldSpawns::global_quest_items() const {
    std::vector<dynamic_events::GlobalQuestItem> out;
    if (!rules_.map_marker) return out;
    out.reserve(pending_.size() + ground_.size());
    for (const auto& entry : pending_) {
        out.push_back(build_marker_item(entry.marker_guid, entry.x_cm, entry.y_cm, entry.z_cm, entry.zoi_id,
                                        entry.start_sync_seconds));
    }
    for (const auto& [serial, crate] : ground_) {
        (void)serial;
        out.push_back(build_marker_item(crate.marker_guid, crate.x_cm, crate.y_cm, crate.z_cm, crate.zoi_id,
                                        crate.start_sync_seconds));
    }
    return out;
}

void RelicWorldSpawns::clear() {
    pending_.clear();
    ground_.clear();
}

}  // namespace aoc::net
