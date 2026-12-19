#pragma once
// A character's effects across a relog: the ones whose record keeps them over a logout (`bPersistsRelog`), parked when
// the character leaves the world and put back on at its next login (docs/persistence.md "Effects across a relog").
//
// Retail keeps them in the character's own data: `FCharacterData::Effects`, an array of `FPersistedEffect` (EffectId,
// EffectGUID, StartTime, Duration, TickTime, CurrentStacks, the instigator's and source's guids, bPvPForceFlag,
// LastTickTime, TickCount, AppliedStatMods; client type layout, :27017),
// and `UAoCStatsComponent::InitNewEffect` takes one back (`bIsFromPersistedEffect`, `PersistedEffect`; SDK
// client type layout). SEEN: the struct and the flag. 244 effect records set the flag: every meal,
// drink, elixir and scroll, the treasure map's kit, the relic shards, the siege shrines (design/effect-records.json).
//
// What comes back is the entry itself, not a fresh application: its record, its stacks, its clock, and the stat
// amounts it held (`moved`) -- retail's `AppliedStatMods` is in the persisted record, and InitNewEffect's copy of it from
// a persisted effect is the one writer of that array found (protocol notes). A meal's buff is
// `GetConsumedItemStat` of the meal eaten, and the meal is gone: evaluated again at login it would read nothing.
//
// Whether the clock runs while the character is offline is not seen anywhere (no retail relog under a buff was
// captured). INFERRED that it runs: the persisted record keeps StartTime and Duration as the live entry has them and no
// logout time beside them (FCharacterData has none either), so the entry ends where it always would have on the
// synchronized clock; the persisted cooldowns are stated the same way (`FPersistedCooldown::DateTimeStart`,
// client type layout), and this server already lets a relog's cooldowns run on
// (abilities/parked_cooldowns.h). `OfflineClock::Paused` keeps the time left at the logout instead
// (AOC_RELOG_EFFECTS=paused, docs/dev-settings.md).
//
// A server restart keeps what is parked: `GameServer::stop` parks every connected character the way a logout does and writes
// all of it to `player.parked_effects` (migration 191, features/effects_persist/storage), and the next start reads it back
// (docs/persistence.md "Effects across a relog"). The clock is steady_clock, which means nothing in another process, so a row
// holds every time as milliseconds from the moment it was written, and the database's own clock says how long the server was
// down: `Runs` takes that away from every time left, `Paused` keeps the time left as it was.
//
// A custom item's buff with no end (the Scroll of Ascension, items/items_tuning.h) is no entry here: `keeps` leaves what has no
// end to whatever puts it on. It is parked as a `CustomXp` marker instead -- the ability and the item it came from -- and
// `GameServer::restore_parked_effects` puts the toggle on again if the character still holds a marked copy of the item.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "world/status_effects.h"

namespace aoc::world {

enum class OfflineClock { Runs, Paused };

class ParkedEffects {
public:
    using Clock = std::chrono::steady_clock;

    /// One parked effect: the entry as the character left it, the connection key it left under (what an entry the character
    /// put on itself carries as its instigator) and when it was parked.
    struct Entry {
        StatusEffect effect;
        std::string leaving_key;
        Clock::time_point parked_at;
    };
    /// A custom item's toggle that stood when the character left (`ConsumedItem`: the ability it was cast from and the item). No
    /// factor: the login takes it from the config's entry then, and only while the character still holds a marked copy
    /// (features/effects_persist/net/held_custom_item.h).
    struct CustomXp {
        uint64_t ability_id = 0, item_id = 0;
        bool operator==(const CustomXp&) const = default;
    };
    /// Everything parked for one character.
    struct Waiting {
        std::vector<Entry> effects;
        std::optional<CustomXp> custom;
    };

    /// Whether `on` waits for the next login: its record keeps it over a logout (`persists_relog`), it has an end and has
    /// not reached it at `now`, nothing has already taken it off (`take_off` dooms an entry by its clock and its reason),
    /// and no skill holds it (a granted passive is granted again by the login's own heartbeat,
    /// `GameServer::sync_granted_passives`). An entry with no end is not kept: it stands as long as what put it on, and
    /// that source puts it on again (INFERRED; the only two of the 244 with no end are `Player_Quest_CrateEquipped_Effect`,
    /// a carried quest crate's, and `Rogue_Passive_Ambusher`, a skill's). Nor is a node's boon or a relic's effect (a
    /// `source_node`, which `MayorNodeBoons` alone gives): that pass owns only what it put on, and it first sees a login
    /// after this has put back, so one parked here would come back with nothing to take it off when the character leaves.
    static bool keeps(const StatusEffect& on, bool persists_relog, Clock::time_point now) {
        if (!persists_relog || on.granted || on.removed || on.removal_completed || on.source_node != 0) return false;
        if (on.removal_reason != RemovalReason::Expired) return false;
        return on.expires.time_since_epoch().count() != 0 && on.expires > now;
    }

    /// What of `standing` waits for `character`'s next login, beside what it already has parked and has not taken: a
    /// connection that never got as far as `take` (a login that dropped before its effects went back on) leaves with
    /// none of them standing, and that must not lose them. An entry of a record parked again replaces the older one.
    /// `leaving_key` is the connection's owner key, which an entry the character put on itself carries as its instigator.
    void park(const std::string& character, const std::string& leaving_key, const std::vector<StatusEffect>& standing,
              const std::function<bool(uint64_t record)>& persists_relog, Clock::time_point now) {
        sweep(now);
        auto& waiting = parked_[character].effects;
        for (const auto& on : standing) {
            if (!keeps(on, persists_relog && persists_relog(on.record), now)) continue;
            std::erase_if(waiting, [&](const Entry& held) { return held.effect.record == on.record; });
            waiting.push_back(Entry{on, leaving_key, now});
        }
        drop_if_empty(character);
    }

    /// Parks `custom` for `character`: a toggle with no end stood when it left.
    void park_custom(const std::string& character, const CustomXp& custom) { parked_[character].custom = custom; }

    /// The toggle `character` left, once.
    std::optional<CustomXp> take_custom(const std::string& character) {
        const auto it = parked_.find(character);
        if (it == parked_.end()) return std::nullopt;
        auto out = std::exchange(it->second.custom, std::nullopt);
        drop_if_empty(character);
        return out;
    }

    /// Whether `character` has anything parked.
    bool waiting(const std::string& character) const { return parked_.count(character) != 0; }

    /// What `character` left and still stands at `now`, for the connection `owner_key`; once. Each entry comes back as
    /// it was -- record, stacks, stat amounts, clock -- with no entry id (the holder gives it a new one), its own
    /// instigator moved to `owner_key` where the character had put it on itself, and nothing of a zone that held it.
    /// `Runs`: the clock ran while the character was away, and what ran out is dropped. `Paused`: every time on the entry
    /// moves on by the time it was parked, so it has what it had left at the logout.
    std::vector<StatusEffect> take(const std::string& character, const std::string& owner_key, Clock::time_point now) {
        std::vector<StatusEffect> out;
        const auto it = parked_.find(character);
        if (it == parked_.end()) return out;
        for (const auto& held : it->second.effects) {
            auto entry = as_at(held, now);
            if (!(entry.expires > now)) continue;
            entry.item = 0;
            entry.source_zone = 0;
            if (entry.instigator == held.leaving_key) entry.instigator = owner_key;
            out.push_back(std::move(entry));
        }
        it->second.effects.clear();
        drop_if_empty(character);
        return out;
    }

    /// `held` as it stands at `now`: `Runs` as it is; `Paused`, every time moved on by the time it has been parked, so it has
    /// what it had left at the logout.
    StatusEffect as_at(const Entry& held, Clock::time_point now) const {
        auto entry = held.effect;
        if (clock_ == OfflineClock::Paused && now > held.parked_at) {
            const auto away = now - held.parked_at;
            entry.applied += away;
            entry.expires += away;
            if (entry.next_tick.time_since_epoch().count()) entry.next_tick += away;
            if (entry.last_tick.time_since_epoch().count()) entry.last_tick += away;
            if (entry.progress_since) *entry.progress_since += away;
        }
        return entry;
    }

    /// Everything parked, for the stop's write (features/effects_persist/storage/parked_effects_json.h); what has run out at
    /// `now` is let go of first.
    const std::map<std::string, Waiting>& all(Clock::time_point now) {
        sweep(now);
        return parked_;
    }

    /// Sets `character`'s parked state outright: the start's read of what the last stop wrote.
    void put(const std::string& character, Waiting waiting) {
        parked_[character] = std::move(waiting);
        drop_if_empty(character);
    }

    /// Drops whatever `character` has parked: a test bot's next login under the same name starts clean.
    void forget(const std::string& character) { parked_.erase(character); }

    void set_offline_clock(OfflineClock clock) { clock_ = clock; }
    OfflineClock offline_clock() const { return clock_; }
    std::size_t size() const { return parked_.size(); }

private:
    void drop_if_empty(const std::string& character) {
        const auto it = parked_.find(character);
        if (it != parked_.end() && it->second.effects.empty() && !it->second.custom) parked_.erase(it);
    }

    // Every entry whose clock has run out at `now`, let go of. Nothing runs out while parked on a paused clock.
    void sweep(Clock::time_point now) {
        if (clock_ == OfflineClock::Paused) return;
        for (auto it = parked_.begin(); it != parked_.end();) {
            std::erase_if(it->second.effects, [&](const Entry& held) { return !(held.effect.expires > now); });
            it = it->second.effects.empty() && !it->second.custom ? parked_.erase(it) : std::next(it);
        }
    }

    OfflineClock clock_ = OfflineClock::Runs;
    std::map<std::string, Waiting> parked_;
};

}  // namespace aoc::world
