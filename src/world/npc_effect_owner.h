#pragma once
// Whose an effect is when a creature put it on (round 2, stage 2.5;
// docs/creature-ai.md, "A creature's hit applies its effects").
//
// The effect engine knows the one who put an effect on by an owner key
// (`StatusEffect::instigator`, net/effect_engine.h): a connection's key for a
// player. A creature's is "npc:" and its actor guid in hex -- one per
// creature, so a record that stacks per instigator (`bCompareSourceWhenStacking`,
// world/status_effects.cpp compares the strings) stands once per creature,
// as retail's four rabids put four of the same vulnerability on one player
// with four instigator GUIDs (round 2, angle 2; kill-many packets 470-471).
#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::world {

inline constexpr std::string_view kNpcOwnerPrefix = "npc:";

/// A creature's owner key: "npc:" and its actor guid in hex.
inline std::string npc_owner_key(uint64_t actor) {
    char text[32];
    std::snprintf(text, sizeof text, "npc:%llx", static_cast<unsigned long long>(actor));
    return text;
}

/// The creature behind an owner key, or nothing for anyone else's.
inline std::optional<uint64_t> npc_owner_actor(std::string_view owner_key) {
    if (owner_key.size() <= kNpcOwnerPrefix.size() || owner_key.substr(0, kNpcOwnerPrefix.size()) != kNpcOwnerPrefix)
        return std::nullopt;
    uint64_t actor = 0;
    for (const char c : owner_key.substr(kNpcOwnerPrefix.size())) {
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0 || actor > (UINT64_MAX >> 4)) return std::nullopt;
        actor = (actor << 4) | static_cast<uint64_t>(digit);
    }
    return actor ? std::optional<uint64_t>(actor) : std::nullopt;
}

/// The CharacterGuid generated NPCs replicate in CharacterInfo and their
/// Instigator alignment. An effect must name that same identity in its
/// InstigatorGuid and SourceGuid so the client can resolve the creature
/// (docs/wounded-stacking.md). A separate placement hash cannot name it.
inline constexpr std::array<uint32_t, 4> npc_guid_words(uint64_t actor, uint32_t server_id,
                                                       uint32_t randomizer) {
    return {static_cast<uint32_t>(actor), static_cast<uint32_t>(actor >> 32), server_id, randomizer};
}

}  // namespace aoc::world
