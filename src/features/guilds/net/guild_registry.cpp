#include "features/guilds/net/guild_registry.h"

#include <algorithm>
#include <cctype>

namespace aoc::guilds {

void GuildRegistry::load(GuildSnapshot snapshot) {
    guilds_.clear();
    by_member_.clear();
    by_name_.clear();
    cooldowns_ = std::move(snapshot.cooldowns);
    for (auto& guild : snapshot.guilds) add(std::move(guild));
    ++revision_;
}

void GuildRegistry::add(GuildRecord guild) {
    by_name_[fold(guild.name)] = guild.guid;
    for (const auto& member : guild.members) by_member_[member.character_id] = guild.guid;
    const auto guid = guild.guid;
    guilds_[guid] = std::move(guild);
    ++revision_;
}

bool GuildRegistry::replace(GuildRecord guild) {
    const auto it = guilds_.find(guild.guid);
    if (it == guilds_.end()) return false;
    for (const auto& member : it->second.members) by_member_.erase(member.character_id);
    for (const auto& member : guild.members) by_member_[member.character_id] = guild.guid;
    it->second = std::move(guild);
    ++revision_;
    return true;
}

bool GuildRegistry::remove(const Guid& guid) {
    const auto it = guilds_.find(guid);
    if (it == guilds_.end()) return false;
    by_name_.erase(fold(it->second.name));
    for (const auto& member : it->second.members) by_member_.erase(member.character_id);
    guilds_.erase(it);
    ++revision_;
    return true;
}

const GuildRecord* GuildRegistry::guild_of(const std::string& character_id) const {
    const auto member = by_member_.find(character_id);
    return member == by_member_.end() ? nullptr : find(member->second);
}

const GuildRecord* GuildRegistry::find(const Guid& guid) const {
    const auto it = guilds_.find(guid);
    return it == guilds_.end() ? nullptr : &it->second;
}

GuildRecord* GuildRegistry::edit(const Guid& guid) {
    const auto it = guilds_.find(guid);
    if (it == guilds_.end()) return nullptr;
    ++revision_;
    return &it->second;
}

bool GuildRegistry::name_taken(const std::string& name) const { return by_name_.count(fold(name)) != 0; }

std::optional<int64_t> GuildRegistry::cooldown_until(const std::string& character_id) const {
    const auto it = cooldowns_.find(character_id);
    if (it == cooldowns_.end()) return std::nullopt;
    return it->second;
}

}  // namespace aoc::guilds
