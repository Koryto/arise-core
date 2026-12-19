#pragma once
// The choice and unit a paid use was admitted with. Later effect changes or
// active selections do not turn that same use into a different montage.
#include "features/combat/data/montage_choice_catalog.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::abilities {

struct UseReceipt;

struct AdmittedUnitRecipient {
    uint64_t actor = 0;
    std::optional<uint64_t> pet_generation;
};

struct AdmittedUseChoice {
    std::optional<MontageChoice> montage;
    std::optional<AdmittedUnitRecipient> recipient;
};

// begin_animation needs the admitted choice before remember_use builds the
// receipt. Only an accepted press changes this slot; a refused press does not.
struct PendingUseChoice {
    uint64_t ability = 0;
    int32_t instance = 0;
    AdmittedUseChoice choice;
};

// Copied into a queued landing so receipt pruning cannot change its target,
// pet lifetime or instant-variant range policy.
struct AdmittedHitTarget {
    uint64_t actor = 0;
    std::optional<uint64_t> pet_generation;
    bool instant = false;
};

bool freeze_use_choice(std::optional<PendingUseChoice>& pending, uint64_t ability, int32_t instance,
    const MontageChoiceResult& choice, std::optional<AdmittedUnitRecipient> recipient);
std::optional<AdmittedUseChoice> take_use_choice(std::optional<PendingUseChoice>& pending,
    uint64_t ability, int32_t instance);
const AdmittedUseChoice* receipt_use_choice(const std::vector<UseReceipt>& receipts,
    uint64_t ability, int32_t instance);
const AdmittedUseChoice* admitted_use_choice(const std::optional<PendingUseChoice>& pending,
    const std::vector<UseReceipt>& receipts, uint64_t ability, int32_t instance);
const MontageChoice* instant_montage(const AdmittedUseChoice* choice);
bool admitted_recipient_live(const AdmittedUnitRecipient& recipient, bool alive,
    std::optional<uint64_t> current_pet_generation);
std::optional<AdmittedHitTarget> admitted_hit_target(const AdmittedUseChoice* choice,
    uint64_t self_actor, bool unit);

}  // namespace aoc::abilities
