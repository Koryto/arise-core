#pragma once
// Game-theory anti-laundering rules for Corrupted death drops, hostile-only Corruption death cleansing,
// and clean-play Blight redemption (config/balance.json "corruption"). Pure header-only rules with O(1)
// lookup structures so combat, loot-pile, party/guild leave, and death paths stay fast and unit-testable.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::pvp {

using GroupGuid = std::array<uint32_t, 4>;

/// Who killed (or dealt qualifying hostile damage to) a player, evaluated at the moment of death.
struct CorruptedKillCredit {
    std::string killer_char_id;
    std::string killer_account_id;
    uint32_t killer_level = 0;
    std::optional<GroupGuid> killer_party_guid;
    bool same_account = false;
    bool same_party = false;
    bool same_guild = false;
    bool friends_with_victim = false;
    bool recent_ex_ally = false;
    double at_seconds = 0.0;
};

/// Returns true only when `credit` represents an unrelated hostile player kill within `max_level_gap`,
/// preventing staged PvE/fall/suicide/same-account/party/guild/friends/ex-ally Corruption cleansing.
inline bool qualifies_for_hostile_death_cleanse(const CorruptedKillCredit* credit, uint32_t victim_level,
                                                uint32_t max_level_gap) {
    if (!credit || credit->killer_char_id.empty()) return false;
    if (credit->same_account || credit->same_party || credit->same_guild || credit->friends_with_victim ||
        credit->recent_ex_ally)
        return false;
    if (max_level_gap > 0) {
        const uint32_t lo = (std::min)(credit->killer_level, victim_level);
        const uint32_t hi = (std::max)(credit->killer_level, victim_level);
        if (hi - lo > max_level_gap) return false;
    }
    return true;
}

/// Metadata attached in memory to an `owner_corrupted` player ash pile so friends, alts, guildmates,
/// and recent ex-allies cannot launder dropped gear back to the owner, and real bounty hunters get a
/// brief exclusive claim window.
struct CorruptedPileMeta {
    std::string owner_account_id;
    std::optional<GroupGuid> owner_guild_guid;
    std::optional<GroupGuid> owner_party_guid;
    std::string killer_char_id;
    std::optional<GroupGuid> killer_party_guid;
    double created_at_seconds = 0.0;
};

enum class CorruptedPileVerdict : uint8_t {
    Allowed,
    BlockedOwnerOrAlly,
    BlockedKillerPriority,
};

struct CorruptedPileLooter {
    std::string char_id;
    std::string account_id;
    std::optional<GroupGuid> guild_guid;
    std::optional<GroupGuid> party_guid;
    bool same_party_as_owner = false;
    bool same_guild_as_owner = false;
    bool friends_with_owner = false;
    bool recent_ex_ally_of_owner = false;
    bool same_party_as_killer = false;
};

/// Evaluates whether `looter` may open/take from a Corrupted player's ash pile.
inline CorruptedPileVerdict evaluate_corrupted_pile_loot(const std::string& owner_char_id,
                                                         const CorruptedPileMeta& meta,
                                                         const CorruptedPileLooter& looter, double now_seconds,
                                                         bool ally_loot_block_enabled,
                                                         double killer_priority_seconds) {
    if (!ally_loot_block_enabled) return CorruptedPileVerdict::Allowed;
    if (looter.char_id == owner_char_id) return CorruptedPileVerdict::BlockedOwnerOrAlly;
    if (!meta.owner_account_id.empty() && looter.account_id == meta.owner_account_id)
        return CorruptedPileVerdict::BlockedOwnerOrAlly;
    if (looter.same_party_as_owner || looter.same_guild_as_owner || looter.friends_with_owner ||
        looter.recent_ex_ally_of_owner)
        return CorruptedPileVerdict::BlockedOwnerOrAlly;
    if (meta.owner_guild_guid && looter.guild_guid && *meta.owner_guild_guid == *looter.guild_guid)
        return CorruptedPileVerdict::BlockedOwnerOrAlly;
    if (meta.owner_party_guid && looter.party_guid && *meta.owner_party_guid == *looter.party_guid)
        return CorruptedPileVerdict::BlockedOwnerOrAlly;
    if (!meta.killer_char_id.empty() && killer_priority_seconds > 0.0 &&
        (now_seconds - meta.created_at_seconds) < killer_priority_seconds) {
        const bool is_killer = looter.char_id == meta.killer_char_id;
        const bool in_killer_party =
            looter.same_party_as_killer ||
            (meta.killer_party_guid && looter.party_guid && *meta.killer_party_guid == *looter.party_guid);
        if (!is_killer && !in_killer_party) return CorruptedPileVerdict::BlockedKillerPriority;
    }
    return CorruptedPileVerdict::Allowed;
}

/// Applies the anti-laundering durability sink on equipment dropped by a Corrupted death.
/// Real bounty hunters still win a valuable piece of gear; 2nd-account launderers eat the repair copper sink.
inline float durability_after_corrupted_drop(float current_durability, float max_durability, double loss_fraction) {
    if (!(max_durability > 0.0f) || !(current_durability > 0.0f) || !std::isfinite(loss_fraction) ||
        !(loss_fraction > 0.0))
        return current_durability;
    const double clamped = std::clamp(loss_fraction, 0.0, 1.0);
    const float loss = static_cast<float>(std::floor(static_cast<double>(max_durability) * clamped + 0.5));
    return current_durability > loss ? current_durability - loss : 0.0f;
}

/// Server-only custom_data tag key (mirrors aoc::items::kCorruptedDropOwnerAccountData = 250) carried on
/// items dropped from a Corrupted ash pile so they cannot be laundered back to their original account via
/// Trade, Guild Storage, Mail, or Marketplace while remaining freely usable/tradeable by real bounty hunters.
inline constexpr uint8_t kCorruptedDropOwnerAccountTag = 250;

/// Sanitizes an account identifier for `custom_data_text` (never holds ';' or '=').
inline std::string sanitize_corrupted_drop_owner_tag(std::string_view account_id) {
    std::string out;
    out.reserve(account_id.size());
    for (const char c : account_id) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 0x21 && u < 0x7f && c != ';' && c != '=') out.push_back(c);
    }
    return out;
}

/// Stamps `owner_account_id` onto an item's `custom_data` list (deduplicated) so it cannot be returned to
/// that account. No-op for an empty or unsanitizable account id.
inline void stamp_corrupted_drop_owner(std::vector<std::pair<uint8_t, std::string>>& custom_data,
                                       std::string_view owner_account_id) {
    const std::string tag = sanitize_corrupted_drop_owner_tag(owner_account_id);
    if (tag.empty()) return;
    for (const auto& [type, value] : custom_data)
        if (type == kCorruptedDropOwnerAccountTag && value == tag) return;
    custom_data.emplace_back(kCorruptedDropOwnerAccountTag, tag);
}

/// Returns true when `custom_data` marks the item as dropped by `receiver_account_id` while Corrupted.
inline bool corrupted_drop_return_blocked(const std::vector<std::pair<uint8_t, std::string>>& custom_data,
                                          std::string_view receiver_account_id, bool return_block_enabled) {
    if (!return_block_enabled || receiver_account_id.empty()) return false;
    const std::string tag = sanitize_corrupted_drop_owner_tag(receiver_account_id);
    if (tag.empty()) return false;
    for (const auto& [type, value] : custom_data)
        if (type == kCorruptedDropOwnerAccountTag && value == tag) return true;
    return false;
}

/// Tracks recent party and guild departures so dropping party/guild right before staging a Corrupted
/// execution still counts as an ally for `ex_ally_grace_seconds`.
class RecentAllyTracker {
public:
    void note_left_guild(const std::string& char_id, const GroupGuid& guild_guid, double now_seconds) {
        if (char_id.empty()) return;
        auto& list = left_guild_[char_id];
        for (auto& d : list) {
            if (d.guid == guild_guid) {
                d.at_seconds = now_seconds;
                return;
            }
        }
        if (list.size() >= 16) list.erase(list.begin());
        list.push_back({guild_guid, now_seconds});
    }

    void note_left_party(const std::string& char_id, const std::vector<std::string>& remaining_members,
                         double now_seconds) {
        if (char_id.empty()) return;
        for (const auto& other : remaining_members) {
            if (other.empty() || other == char_id) continue;
            party_pairs_[ordered_pair(char_id, other)] = now_seconds;
        }
    }

    void note_unfriended(const std::string& a, const std::string& b, double now_seconds) {
        if (a.empty() || b.empty() || a == b) return;
        party_pairs_[ordered_pair(a, b)] = now_seconds;
    }

    bool were_recent_allies(const std::string& a, const std::string& b, const std::optional<GroupGuid>& guild_a,
                            const std::optional<GroupGuid>& guild_b, double now_seconds, double grace_seconds) const {
        if (!(grace_seconds > 0.0) || a.empty() || b.empty() || a == b) return false;
        const auto fresh = [&](double at) { return at > 0.0 && now_seconds >= at && (now_seconds - at) < grace_seconds; };
        if (const auto pit = party_pairs_.find(ordered_pair(a, b)); pit != party_pairs_.end() && fresh(pit->second))
            return true;
        const auto ga = left_guild_.find(a);
        const auto gb = left_guild_.find(b);
        if (ga != left_guild_.end() && guild_b) {
            for (const auto& da : ga->second)
                if (fresh(da.at_seconds) && da.guid == *guild_b) return true;
        }
        if (gb != left_guild_.end() && guild_a) {
            for (const auto& db : gb->second)
                if (fresh(db.at_seconds) && db.guid == *guild_a) return true;
        }
        if (ga != left_guild_.end() && gb != left_guild_.end()) {
            for (const auto& da : ga->second) {
                if (!fresh(da.at_seconds)) continue;
                for (const auto& db : gb->second)
                    if (fresh(db.at_seconds) && da.guid == db.guid) return true;
            }
        }
        return false;
    }

    void prune(double now_seconds, double grace_seconds) {
        const auto stale = [&](double at) { return !(grace_seconds > 0.0) || now_seconds < at || (now_seconds - at) >= grace_seconds; };
        for (auto it = left_guild_.begin(); it != left_guild_.end();) {
            auto& list = it->second;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const GuildDeparture& d) { return stale(d.at_seconds); }),
                       list.end());
            it = list.empty() ? left_guild_.erase(it) : std::next(it);
        }
        for (auto it = party_pairs_.begin(); it != party_pairs_.end();)
            it = stale(it->second) ? party_pairs_.erase(it) : std::next(it);
    }

private:
    struct GuildDeparture {
        GroupGuid guid{};
        double at_seconds = 0.0;
    };
    static std::pair<std::string, std::string> ordered_pair(const std::string& a, const std::string& b) {
        return a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    }
    std::map<std::string, std::vector<GuildDeparture>> left_guild_;
    std::map<std::pair<std::string, std::string>, double> party_pairs_;
};

/// Per-victim recent hostile player damage ledger so a Corrupted player who jumps off a cliff or dies
/// to a mob while being hunted by a bounty hunter still credits the hostile hunter.
class HostileAssistTracker {
public:
    struct Entry {
        std::string attacker_char_id;
        std::string attacker_account_id;
        uint32_t attacker_level = 0;
        double damage = 0.0;
        double last_hit_seconds = 0.0;
    };

    void record_damage(const std::string& victim_char_id, const std::string& attacker_char_id,
                       const std::string& attacker_account_id, uint32_t attacker_level, double damage,
                       double now_seconds, double window_seconds) {
        if (victim_char_id.empty() || attacker_char_id.empty() || victim_char_id == attacker_char_id ||
            !(damage > 0.0) || !(window_seconds > 0.0))
            return;
        auto& list = by_victim_[victim_char_id];
        prune_list(list, now_seconds, window_seconds);
        for (auto& e : list) {
            if (e.attacker_char_id == attacker_char_id) {
                e.damage += damage;
                e.attacker_level = attacker_level;
                if (!attacker_account_id.empty()) e.attacker_account_id = attacker_account_id;
                e.last_hit_seconds = now_seconds;
                return;
            }
        }
        if (list.size() >= 16) list.erase(list.begin());
        list.push_back({attacker_char_id, attacker_account_id, attacker_level, damage, now_seconds});
    }

    /// Returns the highest-damage recent attacker that dealt at least `min_damage_ratio * victim_max_health`
    /// within `window_seconds` and passes `is_unrelated(entry)`.
    template <typename Predicate>
    std::optional<Entry> top_unrelated_assist(const std::string& victim_char_id, double victim_max_health,
                                              double now_seconds, double window_seconds, double min_damage_ratio,
                                              Predicate&& is_unrelated) const {
        const auto it = by_victim_.find(victim_char_id);
        if (it == by_victim_.end() || !(window_seconds > 0.0)) return std::nullopt;
        const double threshold = (std::max)(0.0, victim_max_health) * std::clamp(min_damage_ratio, 0.0, 1.0);
        const Entry* best = nullptr;
        for (const auto& e : it->second) {
            if (now_seconds < e.last_hit_seconds || (now_seconds - e.last_hit_seconds) > window_seconds) continue;
            if (e.damage < threshold) continue;
            if (!is_unrelated(e)) continue;
            if (!best || e.damage > best->damage) best = &e;
        }
        return best ? std::optional<Entry>(*best) : std::nullopt;
    }

    void clear_victim(const std::string& victim_char_id) { by_victim_.erase(victim_char_id); }

    void prune(double now_seconds, double window_seconds) {
        for (auto it = by_victim_.begin(); it != by_victim_.end();) {
            prune_list(it->second, now_seconds, window_seconds);
            it = it->second.empty() ? by_victim_.erase(it) : std::next(it);
        }
    }

private:
    static void prune_list(std::vector<Entry>& list, double now_seconds, double window_seconds) {
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const Entry& e) {
                                      return now_seconds < e.last_hit_seconds ||
                                             (now_seconds - e.last_hit_seconds) > window_seconds;
                                  }),
                   list.end());
    }
    std::map<std::string, std::vector<Entry>> by_victim_;
};

/// Tracks recent hostile Corruption cleanses per (victim_char_id, killer_account_or_char) pair so an
/// unrelated accomplice cannot repeatedly cleanse the same Corrupted character back-to-back.
class CleanseCooldownTracker {
public:
    static std::string killer_key(const std::string& killer_account_id, const std::string& killer_char_id) {
        return !killer_account_id.empty() ? ("acct:" + killer_account_id) : ("char:" + killer_char_id);
    }

    bool on_cooldown(const std::string& victim_char_id, const std::string& killer_account_id,
                     const std::string& killer_char_id, double now_seconds, double cooldown_seconds) const {
        if (!(cooldown_seconds > 0.0) || victim_char_id.empty() ||
            (killer_account_id.empty() && killer_char_id.empty()))
            return false;
        const auto it = last_cleanse_.find({victim_char_id, killer_key(killer_account_id, killer_char_id)});
        if (it == last_cleanse_.end()) return false;
        return now_seconds >= it->second && (now_seconds - it->second) < cooldown_seconds;
    }

    void record(const std::string& victim_char_id, const std::string& killer_account_id,
                const std::string& killer_char_id, double now_seconds) {
        if (victim_char_id.empty() || (killer_account_id.empty() && killer_char_id.empty())) return;
        last_cleanse_[{victim_char_id, killer_key(killer_account_id, killer_char_id)}] = now_seconds;
    }

    void prune(double now_seconds, double cooldown_seconds) {
        for (auto it = last_cleanse_.begin(); it != last_cleanse_.end();) {
            const bool stale = !(cooldown_seconds > 0.0) || now_seconds < it->second ||
                               (now_seconds - it->second) >= cooldown_seconds;
            it = stale ? last_cleanse_.erase(it) : std::next(it);
        }
    }

private:
    std::map<std::pair<std::string, std::string>, double> last_cleanse_;
};

}  // namespace aoc::pvp
