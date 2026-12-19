#pragma once
// A character's running cooldowns across a relog. They are stated on the synchronized clock (GameServer::synchronized_seconds,
// ChargedCooldown::window_start/refill_at), so a window that was running when the connection ended is still running when the
// character comes back; `ClientState::init_sequences` clears the table, which made a relog an instant cooldown reset
// (the Unstuck record's 300 s among them). The connection's departure parks its table here, the next login takes it back.
#include <cstdint>
#include <iterator>
#include <map>
#include <string>

#include "abilities/charged_cooldown.h"

namespace aoc::abilities {

class ParkedCooldowns {
public:
    using Table = std::map<uint64_t, ChargedCooldown>;

    /// A table with nothing left to wait for at `now`: no window running, or every charge back on its clock.
    static bool finished(const ChargedCooldown& owed, double now) {
        if (owed.window_start == 0.0 || owed.maximum <= 0) return true;   // a use whose cast never finished opened no window
        int32_t back = 0;
        if (owed.seconds > 0.0f)
            for (double at = owed.refill_at; at <= now && owed.remaining + back < owed.maximum; at += owed.seconds) ++back;
        else if (owed.refill_at <= now)
            back = owed.maximum;
        return owed.remaining + back >= owed.maximum;
    }

    /// Keeps what is still running of `table` for `character`, beside what it already has parked and has not taken: a connection that never got as far
    /// as `take` (a login that dropped before its abilities were sent) parks an empty table, and that must not wipe the windows still waiting.
    /// A window in both is the leaving table's. Every finished entry, here and of other characters, is let go of at `now`.
    void park(const std::string& character, const Table& table, double now) {
        sweep(now);
        auto& waiting = parked_[character];
        for (const auto& [id, owed] : table)
            if (!finished(owed, now)) waiting[id] = owed;
        if (waiting.empty()) parked_.erase(character);
    }

    /// What `character` left running and is still running at `now`; once.
    Table take(const std::string& character, double now) {
        const auto it = parked_.find(character);
        if (it == parked_.end()) return {};
        Table out;
        for (auto& [id, owed] : it->second)
            if (!finished(owed, now)) out.emplace(id, owed);
        parked_.erase(it);
        return out;
    }

    std::size_t size() const { return parked_.size(); }

private:
    void sweep(double now) {
        for (auto it = parked_.begin(); it != parked_.end();) {
            for (auto row = it->second.begin(); row != it->second.end();)
                row = finished(row->second, now) ? it->second.erase(row) : std::next(row);
            it = it->second.empty() ? parked_.erase(it) : std::next(it);
        }
    }

    std::map<std::string, Table> parked_;
};

}  // namespace aoc::abilities
