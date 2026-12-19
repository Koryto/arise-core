#include "features/lawless/net/lawless_zones.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <string>
#include <vector>

namespace aoc::lawless {

bool LawlessZones::tick(double dt_seconds) {
    waited_ += dt_seconds;
    if (waited_ < kPassSeconds) return false;
    waited_ = 0;
    pass();
    return true;
}

void LawlessZones::pass() {
    // Nothing is a zone and nothing is owned: no hold can exist (this component makes them) and no effect is ours to take off.
    if (catalog_.size() == 0 && tracked_.empty()) return;
    for (const auto& who : sink_.present()) {
        const LawlessZone* zone = catalog_.find(who.zoi_id);
        settle_hold(who, zone);
        settle_effects(who, zone);
    }
}

void LawlessZones::settle_hold(const ZonePresence& who, const LawlessZone* zone) {
    const bool wanted = zone && !zone->alignments.empty();
    const bool held = sink_.held(who.char_id);
    if (wanted && !held) {
        // A refusal (a Corrupted character) changes and sends nothing, and says nothing here either: it is asked again at the next
        // pass. The dead are not granted: see ZonePresence::dead.
        if (!who.dead) sink_.zone_enter(who.client_key, who.char_id, who.name, sink_.fresh_guid());
    } else if (!wanted && held) {
        sink_.zone_leave(who.client_key, who.char_id, who.name);
    }
}

void LawlessZones::settle_effects(const ZonePresence& who, const LawlessZone* zone) {
    auto at = tracked_.find(who.client_key);
    if (at == tracked_.end()) {
        if (!zone) return;
        at = tracked_.emplace(who.client_key, Tracked{}).first;
    }
    Tracked& mine = at->second;

    const uint64_t now_in = zone ? zone->zoi_id : 0;
    if (mine.zone != now_in) {
        if (zone)
            spdlog::info("[Lawless] {} is in {}{}", who.name, zone->name,
                         mine.zone ? " (from " + zone_name(mine.zone) + ")" : std::string{});
        else
            spdlog::info("[Lawless] {} left {}", who.name, zone_name(mine.zone));
        mine.zone = now_in;
    }

    // Off what is owned and no longer wanted: the difference of the two zones, or all of it outside. A refused removal keeps the
    // entry, so it is asked again at the next pass.
    const std::vector<uint64_t> none;
    const auto& wanted = zone ? zone->unconditional_effects : none;
    for (auto it = mine.owned.begin(); it != mine.owned.end();) {
        if (std::find(wanted.begin(), wanted.end(), *it) != wanted.end() || !sink_.take_off(who.client_key, *it)) {
            ++it;
            continue;
        }
        spdlog::info("[Lawless] effect {:#x} comes off {}", *it, who.name);
        it = mine.owned.erase(it);
    }

    // On what is wanted and not owned. A refusal is asked again at the next pass, said once per effect. The dead get nothing new.
    if (!who.dead) {
        for (const uint64_t effect : wanted) {
            if (mine.owned.count(effect)) continue;
            if (sink_.put_on(who.client_key, effect)) {
                mine.owned.insert(effect);
                spdlog::info("[Lawless] effect {:#x} on {}", effect, who.name);
            } else if (refused_.insert(effect).second) {
                spdlog::warn("[Lawless] effect {:#x} could not be put on {}: refused, asked again at every pass (said once)", effect,
                             who.name);
            }
        }
    }

    if (!zone && mine.owned.empty()) tracked_.erase(at);
}

void LawlessZones::disconnected(const std::string& client_key) {
    tracked_.erase(client_key);
}

uint64_t LawlessZones::zone_of(const std::string& client_key) const {
    const auto found = tracked_.find(client_key);
    return found == tracked_.end() ? 0 : found->second.zone;
}

bool LawlessZones::lawless_at(const std::string& client_key) const {
    return holds(zone_of(client_key));
}

bool LawlessZones::holds(uint64_t zoi_id) const {
    const LawlessZone* zone = catalog_.find(zoi_id);
    return zone && !zone->alignments.empty();
}

size_t LawlessZones::owned() const {
    size_t total = 0;
    for (const auto& [key, mine] : tracked_) total += mine.owned.size();
    return total;
}

std::string LawlessZones::zone_name(uint64_t zoi_id) const {
    const LawlessZone* zone = catalog_.find(zoi_id);
    return zone ? zone->name : fmt::format("{:#x}", zoi_id);
}

}  // namespace aoc::lawless
