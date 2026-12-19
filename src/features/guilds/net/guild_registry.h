#pragma once
// Every guild, in memory (docs/guilds.md "Storage"): loaded once at start-up from the guild schema (GuildStore::load_all) and changed
// only AFTER the transaction that stored the change has committed, never ahead of it. Nothing asks the database per tick, per login or per
// window. Like the other caches it is used under the server's client_mu_ and has no lock of its own (the load runs before the first login).
#include "features/guilds/data/guild_records.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::guilds {

class GuildRegistry {
public:
    /// ASCII fold: the name rules (guild_defaults.h) only admit ASCII letters, and Postgres' lower() agrees on those.
    static std::string fold(const std::string& name) {
        std::string out = name;
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }

    /// Replaces everything with what the database held. A guild whose member list is empty is kept (nothing deletes one on its own).
    void load(GuildSnapshot snapshot);

    /// The guild a character belongs to; null for none.
    const GuildRecord* guild_of(const std::string& character_id) const;
    const GuildRecord* find(const Guid& guid) const;
    /// The guild to change in place: progression (XP, level, points, ranks) is applied here and then stored, by the batched writer or by the
    /// transaction of a skill purchase, which replaces the entry only after it commits. Null for none.
    GuildRecord* edit(const Guid& guid);
    /// Whether a guild already carries this name, ignoring case (the database's own rule: `guilds_name_lower`).
    bool name_taken(const std::string& name) const;
    /// The guild carrying this name, ignoring case; null for none.
    const GuildRecord* named(const std::string& name) const {
        const auto it = by_name_.find(fold(name));
        return it == by_name_.end() ? nullptr : find(it->second);
    }
    /// When the character's cooldown ends (unix seconds); nullopt for none. It may be in the past.
    std::optional<int64_t> cooldown_until(const std::string& character_id) const;
    size_t size() const { return guilds_.size(); }
    /// Monotonically incremented whenever guild records or memberships change (used to gate per-heartbeat guild effect syncs).
    uint64_t revision() const { return revision_; }
    /// Every guild's guid, in guid order.
    std::vector<Guid> guids() const {
        std::vector<Guid> out;
        for (const auto& [guid, guild] : guilds_) out.push_back(guid);
        return out;
    }

    /// After the commit of GuildStore::create.
    void add(GuildRecord guild);
    /// After the commit of GuildStore::save_membership: the stored record takes the entry's place, `by_member_` follows its members (a joiner is
    /// found, a leaver or a kicked member is not). The map node stays, so a pointer from find/edit/guild_of stays valid. False when there was no
    /// such guild (nothing changes). The name does not change here.
    bool replace(GuildRecord guild);
    /// After the commit of GuildStore::disband; false when there was no such guild.
    bool remove(const Guid& guid);
    /// After the commit of GuildStore::set_cooldown.
    void set_cooldown(const std::string& character_id, int64_t until) { cooldowns_[character_id] = until; }

private:
    std::map<Guid, GuildRecord> guilds_;
    std::map<std::string, Guid> by_member_;  // character id -> its guild
    std::map<std::string, Guid> by_name_;    // folded name -> guild
    std::map<std::string, int64_t> cooldowns_;
    uint64_t revision_ = 1;
};

}  // namespace aoc::guilds
