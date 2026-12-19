#pragma once

#include "abilities/redirect_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::combat { struct NativeHitEvent; }

namespace aoc::abilities {

struct RedirectTransferInfo {
    std::string recipient_key;
    std::string recipient_character;
    std::string recipient_name;
    int32_t amount{0};
    std::string redirect_name;
    double ratio{0.0};
    /// False for a recipient under `!god`: the share still comes off the struck player and is dropped before it lands.
    bool lands{true};
};

struct DamageRedirectCalculation {
    int32_t remaining_damage{0};
    std::vector<RedirectTransferInfo> transfers;
    /// Native original-target stat mods retain this fraction. The selected protector is priced independently.
    float retained_ratio{1.0f};
};

enum class RedirectCalculationMode { Legacy, Native };

/// A blow on a player once each redirect on them has taken its share (`GameServer::process_damage_redirects`).
struct RedirectedBlow {
    /// What is left of the blow for the struck player (`redirected_rest`).
    double amount{0.0};
    /// The struck player's health once the shares landed: a protector standing in their own Aegis takes their own share
    /// first, as a hit of its own, and the rest is judged by what that left.
    float health{0.0f};
    /// Additional native FHitTargetInst entries appended to the original hit, including repeated shares to one
    /// protector. Only admitted shares count; the original recipient is counted by ApplyingHitGroups.
    /// Native protocol-ref appends them before OwnerHits (docs/tank-fixes.md).
    std::size_t redirect_entries{0};
    /// Original stat mods, including Guard's requested Stamina, are scaled by this native remainder.
    float retained_ratio{1.0f};
    /// Measured appended redirect entries, separate from the original recipient.
    std::shared_ptr<aoc::combat::NativeHitEvent> receipt;
};

/// What a blow of `amount` leaves its struck player once the redirects took theirs: the shares are whole points of
/// the rounded blow (`calculate_damage_redirects` leaves `remaining_damage` of it), so a fractional blow keeps its
/// fraction and a whole one is what remains.
inline double redirected_rest(double amount, int32_t remaining_damage) {
    return std::max(0.0, amount - (static_cast<double>(std::lround(amount)) - remaining_damage));
}

struct RedirectCombatantState {
    std::string key;
    std::string char_id;
    std::string name;
    bool dead{false};
    std::optional<std::array<double, 3>> position;
    bool has_protect_extended{false};
    bool invulnerable{false};  // `!god on`
};

struct StandingRedirectEffect {
    uint64_t effect_record{0};
    std::string effect_name;
    std::string instigator_key;
};

/// Pure calculation of damage redirects.
///
/// Evaluates incoming damage against standing effects on the target.
/// Protect redirects 30% to its instigator; Aegis redirects 20%.
/// Their standing effects own range and grace-period timing (docs/tank-fixes.md).
/// Native mode follows protocol-ref: only the largest eligible ratio wins, first on a tie.
/// Native protocol-ref also excludes the original recipient's actor. Legacy mode keeps the
/// other redirect records (any but Protect and Aegis; `GameServer::process_damage_redirects`).
/// DelayPain's redirect ratio is strictly 0.0 (inert).
/// Hits tagged with is_redirect do not trigger redirect (prevents infinite loops / re-redirecting).
/// If a recipient is dead or missing, their redirect portion stays with the target.
/// A recipient under `!god` still takes their portion off the target; it does not land on them (`lands`), as no blow
/// on them does (`land_npc_attack`).
inline DamageRedirectCalculation calculate_damage_redirects(
    int32_t incoming_damage,
    bool is_redirect,
    const std::optional<std::array<double, 3>>& target_pos,
    const std::vector<StandingRedirectEffect>& effects,
    const RedirectCatalog& catalog,
    const std::function<std::optional<RedirectCombatantState>(const std::string& key)>& recipient_state,
    RedirectCalculationMode mode = RedirectCalculationMode::Legacy,
    std::string_view target_character = {}) {
    (void)target_pos;

    if (is_redirect || incoming_damage <= 0) {
        return {incoming_damage, {}};
    }

    DamageRedirectCalculation out;
    out.remaining_damage = incoming_damage;
    const bool native = mode == RedirectCalculationMode::Native;
    float largest_ratio = 0.0f;

    for (const auto& eff : effects) {
        const auto* rec = catalog.find_for_effect(eff.effect_record);
        if (!rec && !eff.effect_name.empty()) {
            rec = catalog.find_for_effect_name(eff.effect_name);
        }
        if (!rec || rec->ratio <= 0.0) {
            continue;
        }

        if (eff.instigator_key.empty()) {
            continue;
        }

        const auto recipient = recipient_state(eff.instigator_key);
        if (!recipient || recipient->dead) {
            // Recipient is dead or missing: redirect does not fire, ally takes the damage
            continue;
        }
        if (native && !target_character.empty() && recipient->char_id == target_character) continue;

        // Neither raw FRedirectRecord trigger reads distance. Protect's own
        // tick/break chain and Aegis's overlap lifecycle remove the carrier.
        // A second cutoff here bypassed Protect's return-to-range grace.

        const float ratio = native ? std::clamp(rec->ratio, 0.0f, 1.0f) : rec->ratio;
        if (native && !(ratio > largest_ratio)) continue;
        const int32_t redirected = static_cast<int32_t>(std::lround(incoming_damage * ratio));
        if (!native && redirected <= 0) {
            continue;
        }

        RedirectTransferInfo transfer;
        transfer.recipient_key = recipient->key;
        transfer.recipient_character = recipient->char_id;
        transfer.recipient_name = recipient->name;
        transfer.amount = redirected;
        transfer.redirect_name = rec->name;
        transfer.ratio = ratio;
        transfer.lands = !recipient->invulnerable;
        if (native) {
            largest_ratio = ratio;
            out.transfers.clear();
            out.retained_ratio = 1.0f - ratio;
            out.remaining_damage = std::max(0, incoming_damage - redirected);
        }
        out.transfers.push_back(transfer);

        if (!native) out.remaining_damage = std::max(0, out.remaining_damage - redirected);
    }

    return out;
}

}  // namespace aoc::abilities
