#pragma once
// Who a player-killed creature pays: the damage each character put on it, kept per creature, and the rule that reads it.
// A kill paid only to the last blow let a 5 % hitter take the loot and the experience of what a 95 % dealer killed
// (docs/anticheat.md, #63); retail's own rule is not recorded, so this is ours. Under `kill_credit.exclusive_tag`
// (default on, #1514), damage is aggregated by tag unit (party/raid or solo) and only the single highest-damage unit
// (tie -> lower unit id) and its eligible nearby party share the kill, preventing ungrouped attackers from leeching XP.
// With `exclusive_tag` off, the legacy `credited` rule pays every character with at least `share` of the creature's
// health plus the top damager. The creature's loot owner is the winning unit's lead (or round-robin turn).
//
// The ledger is reset by a hit on a creature that was at full health: a respawn, a reroll, a gate reset and a leash
// heal all end with the creature full, so one rule covers them without a hook on each.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::combat {

class DamageLedger {
public:
    /// `character` dealt `damage` to `actor`; `npc_was_full` is whether the creature stood at full health before this hit.
    void add(uint64_t actor, const std::string& character, double damage, bool npc_was_full) {
        if (damage <= 0 || character.empty()) return;
        // ponytail: a creature hit and then left alone keeps its row until the next hit on it at full health or its corpse
        // retires; the cap bounds the worst case (a mass pull of never-killed creatures) rather than tracking each leash.
        if (rows_.size() >= kMaxRows && !rows_.count(actor)) rows_.clear();
        auto& row = rows_[actor];
        if (npc_was_full) row.clear();
        row[character] += damage;
    }

    /// The characters `actor`'s kill pays, the top damager first, then the others by damage (a tie to the lower id). Empty
    /// when nobody was recorded.
    std::vector<std::string> credited(uint64_t actor, double max_health, double share) const {
        std::vector<std::string> out;
        const auto it = rows_.find(actor);
        if (it == rows_.end() || it->second.empty()) return out;
        const auto sorted = ranked(it->second);
        out.push_back(sorted.front().first);   // the top, always
        for (std::size_t i = 1; i < sorted.size(); ++i)
            if (sorted[i].second >= share * max_health) out.push_back(sorted[i].first);
        return out;
    }

    /// Exclusive tag credit (#1514): aggregates `actor`'s damage by tag unit (`unit_of(character)`; empty means solo),
    /// picks the single winning unit with the highest total damage (tie -> lower unit id), and returns that unit's top
    /// damager plus any same-unit contributor with at least `share` of `max_health` (ordered by individual damage
    /// descending, tie -> lower character id). Empty when nobody was recorded.
    template <class UnitOf>
    std::vector<std::string> exclusive_credited(uint64_t actor, double max_health, double share, UnitOf&& unit_of) const {
        const auto it = rows_.find(actor);
        if (it == rows_.end() || it->second.empty()) return {};
        const auto units = ranked_units(it->second, std::forward<UnitOf>(unit_of));
        const auto& winner = units.front().members;
        std::vector<std::string> out;
        out.push_back(winner.front().first);
        for (std::size_t i = 1; i < winner.size(); ++i)
            if (winner[i].second >= share * max_health) out.push_back(winner[i].first);
        return out;
    }

    /// The one character to pay when none of `credited`'s can be paid (dead or offline at the kill): the top damager for whom `payable(character)` holds.
    /// Empty when a character who cannot be paid holds `share` of the creature's health or more -- that share is theirs and the last blow must not take it
    /// (#63); a top damager under the share is only the fallback slot, so a dead one does not leave the living attackers with nothing.
    template <class Payable>
    std::vector<std::string> payable_fallback(uint64_t actor, double max_health, double share, Payable&& payable) const {
        const auto it = rows_.find(actor);
        if (it == rows_.end()) return {};
        for (const auto& [character, damage] : ranked(it->second)) {
            if (payable(character)) return {character};
            if (damage >= share * max_health) return {};
        }
        return {};
    }

    /// Exclusive-tag counterpart to `payable_fallback` (#572, #1514): walks tag units ranked by aggregated damage and
    /// returns the payable contributors of the highest-ranked unit with at least one payable contributor (top payable
    /// contributor plus any same-unit payable contributor at or above `share` of `max_health`). Stops and returns empty
    /// when an unpayable unit holds `share` of `max_health` or more (#63).
    template <class UnitOf, class Payable>
    std::vector<std::string> exclusive_payable_fallback(uint64_t actor, double max_health, double share,
                                                        UnitOf&& unit_of, Payable&& payable) const {
        const auto it = rows_.find(actor);
        if (it == rows_.end()) return {};
        for (const auto& unit : ranked_units(it->second, std::forward<UnitOf>(unit_of))) {
            std::vector<std::string> live;
            for (const auto& [character, damage] : unit.members) {
                if (!payable(character)) continue;
                if (live.empty() || damage >= share * max_health) live.push_back(character);
            }
            if (!live.empty()) return live;
            if (unit.total_damage >= share * max_health) return {};
        }
        return {};
    }

    void erase(uint64_t actor) { rows_.erase(actor); }
    std::size_t size() const { return rows_.size(); }

    static constexpr std::size_t kMaxRows = 20000;

private:
    using Row = std::map<std::string, double>;
    struct Unit {
        std::string id;
        double total_damage = 0.0;
        std::vector<std::pair<std::string, double>> members;
    };
    // The row by damage, the most first, a tie to the lower id.
    static std::vector<std::pair<std::string, double>> ranked(const Row& row) {
        std::vector<std::pair<std::string, double>> sorted(row.begin(), row.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            if (a.second != b.second) return a.second > b.second;
            return a.first < b.first;
        });
        return sorted;
    }
    // Tag units by aggregated damage descending (tie -> lower unit id), each unit's members ranked like `ranked`.
    template <class UnitOf>
    static std::vector<Unit> ranked_units(const Row& row, UnitOf&& unit_of) {
        std::map<std::string, Unit> grouped;
        for (const auto& [character, damage] : row) {
            std::string key = unit_of(character);
            if (key.empty()) key = character;
            auto& unit = grouped[key];
            if (unit.id.empty()) unit.id = key;
            unit.total_damage += damage;
            unit.members.emplace_back(character, damage);
        }
        std::vector<Unit> units;
        units.reserve(grouped.size());
        for (auto& entry : grouped) {
            auto& unit = entry.second;
            std::sort(unit.members.begin(), unit.members.end(), [](const auto& a, const auto& b) {
                if (a.second != b.second) return a.second > b.second;
                return a.first < b.first;
            });
            units.push_back(std::move(unit));
        }
        std::sort(units.begin(), units.end(), [](const Unit& a, const Unit& b) {
            if (a.total_damage != b.total_damage) return a.total_damage > b.total_damage;
            return a.id < b.id;
        });
        return units;
    }

    std::map<uint64_t, std::map<std::string, double>> rows_;
};

/// Whether a party member who dealt no (or too little) damage may be paid a creature's kill: its level must come within `gap` of the creature's.
/// Kill experience grows as the player falls below the creature (abilities/damage_math.h `kill_experience`, `NpcStatCatalog::experience_decay`), so a
/// level-1 friend standing next to a level-10 creature would otherwise be paid a multiple of what the one who killed it earns. A character who
/// earned the credit by damage is exempt: it is paid at its own level whatever its level.
inline bool party_member_fits(int32_t creature_level, uint32_t member_level, int32_t gap) {
    return static_cast<int64_t>(creature_level) <= static_cast<int64_t>(member_level) + gap;
}

/// One payee's share of `base` kill experience across `party_payees` paid members, scaled by retail
/// `PartyExperienceMultCurve` (`party_mult`, 1.0 when ungrouped/solo). Zero when `base <= 0` or `party_mult <= 0`
/// (e.g. 9+ raid size); positive scaled rewards floor at 1 so large parties do not truncate small gray-con kills to 0.
inline int64_t party_experience_share(int64_t base, int64_t party_payees, double party_mult = 1.0) {
    if (base <= 0 || !(party_mult > 0.0) || !std::isfinite(party_mult)) return 0;
    const auto scaled = static_cast<int64_t>(std::floor(static_cast<double>(base) * party_mult));
    if (scaled <= 0) return 1;
    return std::max<int64_t>(1, scaled / std::max<int64_t>(1, party_payees));
}

/// One credited payee's share of a kill's `base` node experience when `payees` credited payees share the kill (#1803,
/// owner decision 2026-12-05): the node earns `loot_party_mult` (retail curve Loot_PartyMult at `payees`,
/// design/stat-curves.json 0x5429e6fafca0031e) x `base` in all, divided as party_experience_share divides kill XP. That
/// node experience follows this curve is inferred (docs/node-growth.md). Solo is `base` itself, whatever the curve says.
inline int64_t party_node_share(int64_t base, int64_t payees, double loot_party_mult) {
    if (payees <= 1) return std::max<int64_t>(0, base);
    return party_experience_share(base, payees, loot_party_mult);
}

}  // namespace aoc::combat
