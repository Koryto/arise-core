#pragma once
// Floating damage confirmation and floating-text helpers emitted when a character takes fall damage.
// Kept beside FallTracker so unit tests can exercise it without a full server instance.
//
// Two wire messages can be emitted for a fall:
// 1. A HitConfirmation (`fall_hit`) using the GameStatProfile native damage hit record ("Nuke" / "Nuke_Dmg")
//    so the client's AbilitySubsystem OnHit floating text manager renders the damage number immediately.
// 2. A rate-limited ClientDisplayFloatingTextWidget (`fall_number` + `fall_floating_text`) over the pawn's
//    FloatingText component (throttled to at most once per 0.1 s).
#include "protocol/emit/floating_text_codec.h"
#include "protocol/emit/hit_confirmation_codec.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::players {

// Minimum interval between consecutive fall floating-text widgets, in seconds.
inline constexpr float kFallNumberCooldownSeconds = 0.1f;

// Truncates `value` toward zero like x86 cvttss2si: 31.9 -> 31, and out-of-range floats return INT32_MIN
// rather than invoking C++ undefined behavior.
int32_t truncate_like_cvttss2si(float value);

// Returns the truncated damage string if the cooldown has elapsed (updating `last` to `now`), or std::nullopt.
std::optional<std::string> fall_number(double price, std::chrono::steady_clock::time_point now,
                                       std::optional<std::chrono::steady_clock::time_point>& last);

// Builds ClientDisplayFloatingTextWidget parameters for a fall's number over `component` (pawn FloatingText):
// TextType Health, bDamage set, DamageSource and ImpactLocation zero, bCrit and bWeaponCombo false.
aoc::protocol::emit::FloatingText fall_floating_text(const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                                                     const std::string& number);

// GameStatProfile source record and its native damage hit / stat-mod IDs ("Nuke" / "Nuke_Dmg").
inline constexpr uint64_t kGameStatProfileType = 0x6a9c0102f8f941c0ULL;
inline constexpr uint64_t kGameStatProfileRecord = 0x636a8ad25678ULL;
inline constexpr uint64_t kNativeDamageHit = 0x5429e3b816410000ULL;
inline constexpr uint64_t kNativeDamageStatMod = 0x5429e3b8166a0001ULL;

// Builds the HitInstance confirmation for a fall of `price` that removed `lost` health from `pawn` at `at`.
// Prediction flags are (0, 0) so no client skips rendering the server-authored impact.
aoc::protocol::emit::HitInstance fall_hit(uint64_t instance, const aoc::protocol::emit::FIntrepidNetworkGUID& pawn,
                                          const std::array<double, 3>& at, double price, float lost, bool lethal,
                                          bool pvp_force);

}  // namespace aoc::players
