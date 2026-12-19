#pragma once
// The guild schema (migration 38, docs/persistence.md "Guilds"): guilds, their ranks and members, and a character's cooldown. Domain
// objects in (features/guilds/data/guild_records.h), one transaction per write. Every read and write is a call of a guild.* function (migration 160);
// no statement here names a guild table. `create`, `disband`, `save_membership` and `set_cooldown` are `static` and take the
// caller's open transaction: a guild's creation commits with the scroll it consumes (PostgresInventoryRepository::with_companion), a disband
// and a leave with the cooldown they store.
#include "features/guilds/data/guild_records.h"
#include "storage/postgres/connection.h"

#include <string>

namespace aoc::storage::pg {

class GuildStore {
public:
    explicit GuildStore(Database& database) : database_(database) {}

    /// Every guild with its ranks and members (the member's name, class and level from player.characters), and every cooldown. Read once at
    /// start-up into the GuildRegistry.
    aoc::guilds::GuildSnapshot load_all();

    /// The guild, its ranks and its members, on a transaction the caller already opened. Throws DatabaseError: 23505 on a name that exists
    /// ignoring case (`guilds_name_lower`) or a character that is already a member (`members_pkey`), 23503 on a character that does not exist.
    static void create(Session& session, const aoc::guilds::GuildRecord& guild);

    /// Deletes the guild on a transaction the caller already opened; its ranks and members go with it (cascade). False when there was none. A disband
    /// stores the disbander's cooldown with it (set_cooldown), as a leave does.
    static bool disband(Session& session, const aoc::guilds::Guid& guid);

    /// Writes who is in the guild and which ranks it has, on a transaction the caller already opened: `guilds.leader`, then the guild's rank and
    /// member rows are deleted and written again from the record (a join, a leave, a kick, a rank change are all this one call). Progress, skill ranks
    /// and the guild's other columns are not touched. Throws DatabaseError: 23505 on a character that is a member of another guild (`members_pkey`),
    /// 23503 on a character that does not exist; the caller's rollback leaves the rows as they were.
    static void save_membership(Session& session, const aoc::guilds::GuildRecord& guild);

    /// Sets (or replaces) a character's cooldown, unix seconds, on a transaction the caller already opened (a leave stores it with the membership).
    static void set_cooldown(Session& session, const std::string& character_id, int64_t until);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
