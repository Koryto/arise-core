#include "features/lawless/net/lawless_zone_sink.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace aoc::lawless {

std::vector<ZonePresence> LawlessZoneSink::present() {
    std::vector<ZonePresence> out;
    for (auto& who : hooks_.characters()) {
        ZonePresence presence;
        presence.zoi_id = hooks_.zoi_at(who.x, who.y, who.z);
        presence.dead = who.dead;
        presence.client_key = std::move(who.client_key);
        presence.char_id = std::move(who.char_id);
        presence.name = std::move(who.name);
        out.push_back(std::move(presence));
    }
    return out;
}

bool LawlessZoneSink::put_on(const std::string& client_key, uint64_t effect) {
    const uint64_t actor = hooks_.actor_of(client_key);
    if (!actor) return false;
    // One that stands counts as put on and is left alone: the engine's own stacking is not asked about (a relog may have kept it).
    if (hooks_.holds(actor, effect)) return true;
    return hooks_.put_on(client_key, actor, effect);
}

bool LawlessZoneSink::take_off(const std::string& client_key, uint64_t effect) {
    const uint64_t actor = hooks_.actor_of(client_key);
    if (!actor) return true;   // the connection is gone: nothing of it stands
    return hooks_.release(client_key, actor, effect) || !hooks_.holds(actor, effect);
}

}  // namespace aoc::lawless
