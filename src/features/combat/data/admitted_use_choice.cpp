#include "features/combat/data/admitted_use_choice.h"
#include "abilities/use_receipt.h"

#include <utility>

namespace aoc::abilities {

bool freeze_use_choice(std::optional<PendingUseChoice>& pending, uint64_t ability, int32_t instance,
    const MontageChoiceResult& choice, std::optional<AdmittedUnitRecipient> recipient) {
    if (choice.refused || (choice.known && !choice.choice)) return false;
    // Every newly accepted use replaces the pre-receipt slot, including a
    // different class with no reviewed choice. Its older receipts stay intact.
    pending.reset();
    if (!choice.choice && !recipient) return true;
    AdmittedUseChoice frozen;
    if (choice.choice) frozen.montage = *choice.choice;
    frozen.recipient = recipient;
    pending = PendingUseChoice{ability, instance, std::move(frozen)};
    return true;
}

std::optional<AdmittedUseChoice> take_use_choice(std::optional<PendingUseChoice>& pending,
    uint64_t ability, int32_t instance) {
    if (!pending || pending->ability != ability || pending->instance != instance) return std::nullopt;
    auto choice = std::move(pending->choice);
    pending.reset();
    return choice;
}

const AdmittedUseChoice* receipt_use_choice(const std::vector<UseReceipt>& receipts,
    uint64_t ability, int32_t instance) {
    for (auto entry = receipts.rbegin(); entry != receipts.rend(); ++entry)
        if (entry->ability == ability && entry->instance == instance)
            return entry->admitted_choice ? &*entry->admitted_choice : nullptr;
    return nullptr;
}

const AdmittedUseChoice* admitted_use_choice(const std::optional<PendingUseChoice>& pending,
    const std::vector<UseReceipt>& receipts, uint64_t ability, int32_t instance) {
    if (pending && pending->ability == ability && pending->instance == instance) return &pending->choice;
    return receipt_use_choice(receipts, ability, instance);
}

const MontageChoice* instant_montage(const AdmittedUseChoice* choice) {
    return choice && choice->montage && choice->montage->animation_paths.empty() ? &*choice->montage : nullptr;
}

bool admitted_recipient_live(const AdmittedUnitRecipient& recipient, bool alive,
    std::optional<uint64_t> current_pet_generation) {
    return recipient.actor != 0 && alive && (!recipient.pet_generation || *recipient.pet_generation != 0)
        && (!current_pet_generation || *current_pet_generation != 0)
        && recipient.pet_generation == current_pet_generation;
}

std::optional<AdmittedHitTarget> admitted_hit_target(const AdmittedUseChoice* choice,
    uint64_t self_actor, bool unit) {
    if (!choice || (unit && !choice->recipient)) return std::nullopt;
    return AdmittedHitTarget{unit ? choice->recipient->actor : self_actor,
        unit ? choice->recipient->pet_generation : std::nullopt, instant_montage(choice) != nullptr};
}

}  // namespace aoc::abilities
