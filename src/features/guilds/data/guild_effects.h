// The guild buffs a member wears, worked out from what the guild owns (no server, no engine: GameServer::sync_guild_effects puts them on).
//
// A skill node flagged GuildEffect names one GrantedEffect for every rank (design/guilds.json; all 14 such nodes do), and that record is an
// infinite StackInPlace effect whose global stack limit is at least the node's rank count (design/effect-records.json, e.g. GUILD_Effect_
// Player_Small_MaxHealth_MaxMana: 3 ranks, limit 3). Owning rank N of the node is N stacks of its effect. The client keeps the effects per player
// (UIntrepidGuildComponent, RemoveGuildEffects in logic/native/modules/GameSystemsPlugin.txt), so every member wears them wherever they
// stand -- there is no range or node scope in the records. A GuildCapacity rank (GUILD_Effect_GuildSize15) adds to the member cap instead and
// is not worn.
#pragma once

#include "features/guilds/data/guild_catalog.h"
#include "features/guilds/data/guild_records.h"

#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace aoc::guilds {

/// effect record guid -> stacks: what a member of a guild owning `skill_ranks` wears. Ranks this catalog does not know, and ranks that carry no
/// GuildEffect, add nothing.
inline std::map<uint64_t, int> guild_effects_owned(const GuildCatalog& catalog, const std::vector<uint64_t>& skill_ranks) {
    std::map<uint64_t, int> out;
    for (const auto rank_id : skill_ranks) {
        const auto ref = catalog.find_rank(rank_id);
        if (!ref || !ref->rank->has_effect || ref->rank->granted_effect == 0) continue;
        ++out[ref->rank->granted_effect];
    }
    return out;
}

/// What a member of `guild` should wear: guild_effects_owned, less the effects `holdable` refuses (EffectEngine::stands_as_passive -- a record
/// the server does not know, or one that is not infinite, is never put on, so it is never asked for). No guild, or no catalog: nothing.
inline std::map<uint64_t, int> guild_effects_wanted(const GuildCatalog* catalog, const GuildRecord* guild,
                                                    const std::function<bool(uint64_t)>& holdable) {
    std::map<uint64_t, int> out;
    if (!catalog || !guild) return out;
    for (const auto& [effect, stacks] : guild_effects_owned(*catalog, guild->skill_ranks))
        if (holdable(effect)) out[effect] = stacks;
    return out;
}

/// Moves a member from `standing` to `wanted` (both effect -> stacks) and returns what stands afterwards. An effect whose count changed is
/// granted again at the new count, which sets the standing entry's count in place (EffectEngine::put_on); taking it off first would leave
/// the doomed entry's mods on the sheet beside the new one's until the next expiry pass. An effect no longer wanted is revoked.
/// `grant(effect, stacks)` says whether the effect stands at that count afterwards. A new one that did not take is left out and a regrant
/// that did not take keeps its old count, so the next sync tries again and a later leave still revokes what stands.
/// Nothing moves on a corpse (settle_passives' rule, granted_passives.h): `standing` comes back as it is and the first pass after the revive
/// finds the difference.
inline std::map<uint64_t, int> settle_guild_effects(bool dead, const std::map<uint64_t, int>& wanted, const std::map<uint64_t, int>& standing,
                                                    const std::function<bool(uint64_t, int)>& grant,
                                                    const std::function<void(uint64_t)>& revoke) {
    if (dead) return standing;
    std::map<uint64_t, int> now;
    for (const auto& [effect, stacks] : standing) {
        const auto want = wanted.find(effect);
        if (want == wanted.end()) {
            revoke(effect);
            continue;
        }
        now[effect] = want->second == stacks || grant(effect, want->second) ? want->second : stacks;
    }
    for (const auto& [effect, stacks] : wanted) {
        if (now.count(effect)) continue;
        if (grant(effect, stacks)) now[effect] = stacks;
    }
    return now;
}

}  // namespace aoc::guilds
