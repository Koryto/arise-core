#include "features/pvp/net/pvp_hostility.h"

namespace aoc::pvp {

bool PvpHostility::record_targeted_attack(const std::string& victim, const std::string& attacker,
    std::chrono::steady_clock::time_point now, std::chrono::milliseconds window) {
    if (victim.empty() || attacker.empty() || victim == attacker
        || window <= std::chrono::milliseconds::zero()) return false;

    prune_expired(now);
    auto& attackers = entries_[victim];
    const auto [entry, inserted] = attackers.try_emplace(attacker, now + window);
    if (inserted) ++pair_count_;
    else entry->second = now + window;
    return true;
}

bool PvpHostility::can_retaliate(const std::string& defender, const std::string& attacker,
    std::chrono::steady_clock::time_point now) const noexcept {
    const auto victim = entries_.find(defender);
    if (victim == entries_.end()) return false;
    const auto source = victim->second.find(attacker);
    return source != victim->second.end() && now < source->second;
}

bool PvpHostility::has_personal_hostility(const std::string& first, const std::string& second,
    std::chrono::steady_clock::time_point now) const noexcept {
    return can_retaliate(first, second, now) || can_retaliate(second, first, now);
}

void PvpHostility::clear_character(const std::string& character) noexcept {
    for (auto victim = entries_.begin(); victim != entries_.end();) {
        if (victim->first == character) {
            pair_count_ -= victim->second.size();
            victim = entries_.erase(victim);
            continue;
        }
        pair_count_ -= victim->second.erase(character);
        if (victim->second.empty()) victim = entries_.erase(victim);
        else ++victim;
    }
}

void PvpHostility::clear_direction(const std::string& victim, const std::string& attacker) noexcept {
    const auto entry = entries_.find(victim);
    if (entry == entries_.end()) return;
    pair_count_ -= entry->second.erase(attacker);
    if (entry->second.empty()) entries_.erase(entry);
}

void PvpHostility::clear_pair(const std::string& first, const std::string& second) noexcept {
    clear_direction(first, second);
    clear_direction(second, first);
}

void PvpHostility::prune_expired(std::chrono::steady_clock::time_point now) noexcept {
    for (auto victim = entries_.begin(); victim != entries_.end();) {
        for (auto source = victim->second.begin(); source != victim->second.end();) {
            if (source->second <= now) {
                source = victim->second.erase(source);
                --pair_count_;
            } else ++source;
        }
        if (victim->second.empty()) victim = entries_.erase(victim);
        else ++victim;
    }
}

}  // namespace aoc::pvp
