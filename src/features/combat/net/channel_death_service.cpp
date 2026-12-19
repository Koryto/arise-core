#include "features/combat/net/channel_death_service.h"

#include <vector>

namespace aoc::net {

ChannelDeathService::ChannelDeathService(const aoc::abilities::TargetingCatalog& targeting,
                                         IChannelDeathSink& sink)
    : targeting_(targeting), sink_(sink) {}

void ChannelDeathService::start_channel(const std::string& caster_key,
                                        uint64_t ability_id,
                                        int32_t instance,
                                        uint64_t target_actor,
                                        int animation) {
    if (!targeting_.requires_living_target(ability_id) || target_actor == 0) return;
    channels_by_caster_[caster_key] = ActiveChannel{
        caster_key,
        ability_id,
        instance,
        target_actor,
        animation
    };
}

void ChannelDeathService::stop_channel(const std::string& caster_key,
                                       uint64_t ability_id,
                                       int32_t instance) {
    auto it = channels_by_caster_.find(caster_key);
    if (it != channels_by_caster_.end()) {
        if (it->second.ability_id == ability_id && (instance == 0 || it->second.instance == instance)) {
            channels_by_caster_.erase(it);
        }
    }
}

void ChannelDeathService::clear_channels_for_caster(const std::string& caster_key) {
    channels_by_caster_.erase(caster_key);
}

void ChannelDeathService::on_target_died(uint64_t dead_actor) {
    if (dead_actor == 0 || channels_by_caster_.empty()) return;

    std::vector<ActiveChannel> matching;
    for (const auto& [_, channel] : channels_by_caster_) {
        if (channel.target_actor == dead_actor) {
            matching.push_back(channel);
        }
    }

    for (const auto& ch : matching) {
        channels_by_caster_.erase(ch.caster_key);
        sink_.end_channel_on_target_death(ch.caster_key, ch.ability_id, ch.instance,
                                          ch.target_actor, ch.animation);
    }
}

void ChannelDeathService::on_target_invalid(const std::string& caster_key,
                                            uint64_t ability_id,
                                            int32_t instance,
                                            uint64_t target_actor) {
    auto it = channels_by_caster_.find(caster_key);
    if (it != channels_by_caster_.end() && it->second.ability_id == ability_id
        && (instance == 0 || it->second.instance == instance)) {
        if (target_actor != 0 && it->second.target_actor != target_actor) {
            return;
        }
        ActiveChannel ch = it->second;
        channels_by_caster_.erase(it);
        sink_.end_channel_on_target_death(ch.caster_key, ch.ability_id, ch.instance,
                                          ch.target_actor, ch.animation);
    }
}

} // namespace aoc::net
