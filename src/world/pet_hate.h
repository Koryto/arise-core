#pragma once
// The Summoner's pet on a creature's hate map (world/npc_aggro.h).
//
// The hate map, the contender list and a creature's swing all name whom
// they mean by a string key, and until now every key was a connection's:
// a pet's blows and its Taunt were blamed on its owner, so a goblin the
// Guardian hit or taunted turned on the Summoner (Summoner pass round 24).
// The pet gets a key of its own, made from its owner's, so a creature can
// hate it, chase it and swing at it like anyone else; whatever has to reach
// a connection for it (the creature open on it, the swing shown, the pet's
// pools sent) goes to the owner's.
#include <optional>
#include <string>
#include <string_view>

namespace aoc::world {

inline constexpr std::string_view kPetHatePrefix = "pet:";

/// The `ThreatBase` term a hit binds in its `input_terms`
/// (design/effect-records.json): `Summoner_Pet_Guardian_Taunt_Hit` binds it
/// to `40 * GetStat(GetInstigator(), PhysicalPower)` and deals no damage, so
/// it is the only hate a Taunt that only Demoralizes puts on.
inline constexpr unsigned long long kThreatBaseTerm = 0x5429e3ef83680000ULL;

/// The hate-map key of `owner_key`'s pet.
inline std::string pet_hate_key(const std::string& owner_key) {
    return std::string(kPetHatePrefix) + owner_key;
}

/// Whose pet a hate-map key names, or nothing for a key that is a
/// connection's own.
inline std::optional<std::string> pet_hate_owner(std::string_view key) {
    if (key.size() <= kPetHatePrefix.size() || key.substr(0, kPetHatePrefix.size()) != kPetHatePrefix)
        return std::nullopt;
    return std::string(key.substr(kPetHatePrefix.size()));
}

/// A summoned mount under a key of its own, made the same way from its
/// owner's (docs/mounts.md, "Health"): what a creature's area blow or zone
/// strikes besides its rider. Whatever has to reach a connection for it goes
/// to the owner's, as for the pet.
inline constexpr std::string_view kMountHatePrefix = "mount:";

inline std::string mount_hate_key(const std::string& owner_key) {
    return std::string(kMountHatePrefix) + owner_key;
}

/// Whose mount a hate-map key names, or nothing for any other key.
inline std::optional<std::string> mount_hate_owner(std::string_view key) {
    if (key.size() <= kMountHatePrefix.size() || key.substr(0, kMountHatePrefix.size()) != kMountHatePrefix)
        return std::nullopt;
    return std::string(key.substr(kMountHatePrefix.size()));
}

/// The connection a hate-map key is shown through: the owner's for a pet or
/// a mount, the key itself otherwise.
inline std::string hate_connection(std::string_view key) {
    if (auto owner = pet_hate_owner(key)) return *owner;
    if (auto owner = mount_hate_owner(key)) return *owner;
    return std::string(key);
}

/// What a blow on the pet leaves of it while it guards: the Guardian's
/// Guard_Effect_v2 moves `Mitigation` by `mitigation` (0.6), the share of
/// the blow it keeps off. Nothing changes for a mitigation outside (0, 1).
inline double guarded_blow(double amount, double mitigation) {
    if (!(mitigation > 0.0) || !(mitigation < 1.0)) return amount;
    return amount * (1.0 - mitigation);
}

}  // namespace aoc::world
