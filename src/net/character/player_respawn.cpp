// Holds the bodies moved out of player_respawn.h.
// The header's own file comment explains the thing.
#include "net/character/player_respawn.h"

#include <algorithm>

namespace aoc::net {

std::vector<const world::Emberspring*> closest_legal_respawns(
        const world::EmberspringSet& shrines, const CharacterPosition& where,
        const std::vector<uint64_t>& attuned, size_t cap) {
    std::vector<std::pair<double, const world::Emberspring*>> ranked;
    ranked.reserve(shrines.shrines.size());
    for (const auto& shrine : shrines.shrines)
        if (std::find(attuned.begin(), attuned.end(), shrine.attune_record) != attuned.end())
            ranked.push_back({ground_distance_cm(shrine, where), &shrine});
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const world::Emberspring*> out;
    for (size_t i = 0; i < ranked.size() && i < cap; ++i) out.push_back(ranked[i].second);
    return out;
}

protocol::emit::RespawnChoicesCodec::Choices respawn_choices(
        const std::vector<const world::Emberspring*>& closest, uint64_t home,
        bool previous_choice_invalid) {
    protocol::emit::RespawnChoicesCodec::Choices out;
    for (const auto* shrine : closest) out.closest.push_back(shrine->respawn_record);
    out.home = home;
    out.previous_choice_invalid = previous_choice_invalid;
    return out;
}

ServerRespawnPick server_respawn_pick(const world::EmberspringSet& shrines, const CharacterPosition* body,
                                      const std::vector<uint64_t>& attuned, uint64_t home_attune_record) {
    if (body)
        if (const auto closest = closest_legal_respawns(shrines, *body, attuned); !closest.empty())
            return {closest.front(), false};
    if (home_attune_record)
        if (const auto* home = shrines.by_attune_record(home_attune_record)) return {home, true};
    return {};
}

double home_respawn_cooldown_left(double used_at, double now) {
    if (used_at <= 0) return 0;
    const auto left = used_at + kHomeRespawnCooldownSeconds - now;
    if (left <= 0) return 0;
    return left > kHomeRespawnCooldownSeconds ? kHomeRespawnCooldownSeconds : left;
}

bool is_home_respawn(const protocol::emit::RespawnChoicesCodec::Choices& offered, uint64_t choice) {
    if (!choice || choice != offered.home) return false;
    return std::find(offered.closest.begin(), offered.closest.end(), choice) == offered.closest.end();
}

const char* PlayerRespawn::describe(Verdict verdict) {
        switch (verdict) {
        case Verdict::Take: return "one of the choices offered";
        case Verdict::NotDead: return "from a living player";
        case Verdict::UnderWay: return "while the respawn it chose is already on its way";
        case Verdict::NothingOffered: return "with nothing offered for this death";
        case Verdict::NotOffered: return "not one of the choices offered";
        }
        return "?";
}

PlayerRespawn::Verdict PlayerRespawn::judge(bool dead, Clock::time_point died_at, uint64_t choice, Clock::time_point now) const {
        if (!dead) return Verdict::NotDead;
        if (under_way(died_at, now)) return Verdict::UnderWay;
        const auto* choices = offer(died_at);
        if (!choices) return Verdict::NothingOffered;
        // A corrupted player's offer is its point alone: an Emberspring or the home is not among the choices (protocol-ref).
        if (const auto* point = corruption(died_at))
            return choice && choice == point->respawn_record ? Verdict::Take : Verdict::NotOffered;
        return choices->offers(choice) ? Verdict::Take : Verdict::NotOffered;
}

uint64_t PlayerRespawn::announced(Clock::time_point died_at) const {
        const auto* choices = offer(died_at);
        if (!choices) return 0;
        if (const auto* point = corruption(died_at)) return point->respawn_record;
        return choices->closest.empty() ? choices->home : choices->closest.front();
}

std::optional<PlayerRespawn::Chosen> PlayerRespawn::stand_up(bool dead, Clock::time_point died_at, bool placed) {
        if (!chosen_) return std::nullopt;
        if (!dead || chosen_->died_at != died_at) {
            chosen_.reset();
            return std::nullopt;
        }
        if (!placed) return std::nullopt;
        auto out = std::move(*chosen_);
        chosen_.reset();
        return out;
}

}  // namespace aoc::net
