#pragma once
// One group loot roll: Need / Greed / Pass over one item of a party's kill (docs/mob-drops.md, "Party loot"; the wire is
// protocol/emit/group_loot_roll_codec.h, the server's half mob_loot.inl). Pure; test_group_loot_roll.
//
// SEEN (Lance Feb 7, Waterlogged Liffy and Everlasting Sower, both parties of two): an item whose rarity the party's
// FLootAllocationMethods give NeedGreed is offered to the party with a 30 s Lifetime; each member's choice is called out to the
// party as it is made, with a number for Need and Greed; when the last member has chosen, the winner is called out and the
// item is permissioned to the winner alone. Liffy: Need 14 beat Greed 14. Sower: Greed 78 beat Greed 11.
//
// INFERRED (no capture shows it): the number is 1..100 (all four seen fall in it); Need beats any Greed and a higher number
// beats a lower; a tie goes to whoever chose first; a member who has not chosen when the Lifetime ends passes; when everyone
// passed, the item is free to every eligible member (the client's own text for that case, "Everyone passed on item {0}", is
// SEEN in its 129 handler; what happens to the item after is not).
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// ELootRollType.
enum class LootRoll : uint8_t { Need = 0, Greed = 1, Pass = 2 };

/// ELootAllocationMethod: what an item of a rarity is given by.
enum class LootAllocation : uint8_t { Default = 0, RollPass = 1, NeedGreed = 2, MasterLooter = 3 };

/// The method for an item of `rarity` (0 Common .. 6) under a party's per-rarity methods (FLootAllocationMethods
/// RarityAllocationMethods, 3 bits each on the wire). A value past MasterLooter, or a rarity past the table, is Default.
template <class Methods>
LootAllocation allocation_for(const Methods& rarity_method, uint8_t rarity) {
    if (rarity >= rarity_method.size()) return LootAllocation::Default;
    const auto method = rarity_method[rarity];
    return method <= static_cast<uint8_t>(LootAllocation::MasterLooter) ? static_cast<LootAllocation>(method) : LootAllocation::Default;
}

/// Whether the method rolls (RollPass, NeedGreed).
inline bool allocation_rolls(LootAllocation method) {
    return method == LootAllocation::RollPass || method == LootAllocation::NeedGreed;
}

class GroupLootRoll {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int32_t kLowest = 1, kHighest = 100;   // INFERRED, see above
    static constexpr float kLifetimeSeconds = 30.0f;          // SEEN, the 250's Lifetime
    static constexpr std::chrono::seconds kLifetime{30};      // the same, on the server's clock

    struct Choice {
        std::string character_id;
        LootRoll roll = LootRoll::Pass;
        int32_t value = 0;   // 0 for Pass
    };

    GroupLootRoll() = default;
    /// `eligible`: the character ids who may roll, each once.
    GroupLootRoll(std::vector<std::string> eligible, Clock::time_point started)
        : eligible_(std::move(eligible)), started_(started) {}

    const std::vector<std::string>& eligible() const { return eligible_; }
    const std::vector<Choice>& choices() const { return choices_; }
    Clock::time_point started() const { return started_; }
    Clock::time_point ends() const {
        return started_ + kLifetime;
    }

    bool may_roll(const std::string& character_id) const {
        for (const auto& id : eligible_)
            if (id == character_id) return !chose(character_id);
        return false;
    }
    bool chose(const std::string& character_id) const {
        for (const auto& choice : choices_)
            if (choice.character_id == character_id) return true;
        return false;
    }
    /// Records a choice: `value` is the server's draw (kLowest..kHighest), held to that range; Pass keeps 0. Nullopt when the
    /// character may not roll (not eligible, or chose already).
    std::optional<Choice> choose(const std::string& character_id, LootRoll roll, int32_t value) {
        if (!may_roll(character_id)) return std::nullopt;
        Choice choice{character_id, roll, roll == LootRoll::Pass ? 0 : std::clamp(value, kLowest, kHighest)};
        choices_.push_back(choice);
        return choice;
    }
    /// Every eligible member chose.
    bool complete() const {
        for (const auto& id : eligible_)
            if (!chose(id)) return false;
        return true;
    }
    /// The roll is over: complete, or its Lifetime ran out.
    bool over(Clock::time_point now) const { return complete() || now >= ends(); }
    /// Those who had not chosen when it ended: they pass (INFERRED). In eligible order.
    std::vector<std::string> silent() const {
        std::vector<std::string> out;
        for (const auto& id : eligible_)
            if (!chose(id)) out.push_back(id);
        return out;
    }
    /// The winner: the highest Need, else the highest Greed, a tie to whoever chose first. Nullopt when nobody chose Need or Greed.
    std::optional<Choice> winner() const {
        std::optional<Choice> best;
        for (const auto& choice : choices_) {
            if (choice.roll == LootRoll::Pass) continue;
            if (!best || beats(choice, *best)) best = choice;
        }
        return best;
    }

private:
    static bool beats(const Choice& a, const Choice& b) {
        if (a.roll != b.roll) return a.roll == LootRoll::Need;   // Need over Greed
        return a.value > b.value;                                  // equal: the earlier stays
    }

    std::vector<std::string> eligible_;
    std::vector<Choice> choices_;
    Clock::time_point started_{};
};

/// A party's corpse as its rules need it (mob_loot.inl builds it from a MobCorpse).
struct PartyCorpseView {
    std::string owner;                 // the loot's owner: the party's round-robin turn (or its master looter), corpse.killer_id
    std::vector<std::string> party;    // the members credited with the kill, the owner among them
    bool free_for_all = false;         // EDefaultLootAllocationMethod FreeForAll
    bool public_loot = false;          // the 60 s switch: anyone's
    /// The owner's party as it stands now, when its loot is free-for-all now (mob_loot.inl, killer_party_free_for_all): who may
    /// open the corpse as before the party roll though not credited with the kill (dead at it, or past the party radius).
    /// Empty under round robin.
    std::vector<std::string> free_for_all_party;
    bool member(const std::string& character_id) const {
        for (const auto& id : party)
            if (id == character_id) return true;
        return false;
    }
    /// A credited member, or a member of the owner's free-for-all party: whom what free-for-all (or an all-pass) leaves to any
    /// member is for.
    bool shares(const std::string& character_id) const {
        if (member(character_id)) return true;
        for (const auto& id : free_for_all_party)
            if (id == character_id) return true;
        return false;
    }
};
/// One slot of it.
struct PartySlotView {
    bool quest_only = false;           // a story-quest drop: the owner's while the corpse lies (as solo)
    bool glint = false;                // glint is never rolled (SEEN: Liffy's glint went whole to the round-robin owner)
    LootAllocation method = LootAllocation::Default;
    std::string winner;                // a decided roll's winner
    bool roll_done = false;            // decided: won, or everyone passed
    bool roll_pending = false;         // a roll runs on it now
    bool rolls() const { return !glint && !quest_only && allocation_rolls(method); }
};

/// Whom the loot window (224, 237) permissions the slot to: empty for nobody (bCheckItemLootPermission 0, anyone it is shown
/// to may click it). SEEN in Liffy's 224 and 237: the glint the round-robin owner's, the NeedGreed hide nobody's until it was
/// won, then the winner's. INFERRED: a Common (Default) item the owner's like the glint under round robin, nobody's under
/// free-for-all or once public; an item everyone passed on nobody's.
inline std::string party_slot_permission(const PartyCorpseView& corpse, const PartySlotView& slot) {
    if (slot.quest_only) return corpse.owner;
    if (!slot.winner.empty()) return slot.winner;
    if (slot.rolls() || slot.roll_done) return {};
    if (corpse.public_loot || corpse.free_for_all) return {};
    return corpse.owner;
}

/// Whether `character_id` may take the slot now (the server's check behind the window's permission). A roll's item is nobody's
/// while it is undecided -- the client asks for a roll on it instead (944) -- unless the corpse went public with no roll begun.
/// What free-for-all or an all-pass leaves to any member is also for a member of the owner's free-for-all party who was not
/// credited with the kill (`free_for_all_party`): such a member could take every item but a quest drop before the party roll.
inline bool party_slot_takeable(const PartyCorpseView& corpse, const PartySlotView& slot, const std::string& character_id) {
    if (character_id.empty()) return false;
    if (slot.quest_only) return character_id == corpse.owner;
    if (!slot.winner.empty()) return character_id == slot.winner;
    if (slot.roll_pending) return false;
    if (slot.rolls() && !slot.roll_done) return corpse.public_loot;
    if (corpse.public_loot) return true;
    if (slot.roll_done || corpse.free_for_all) return corpse.shares(character_id);
    return character_id == corpse.owner;
}

/// Whether `character_id` may begin (or join) the roll on the slot (944): a member, an item that rolls, not decided yet.
inline bool party_slot_rollable(const PartyCorpseView& corpse, const PartySlotView& slot, const std::string& character_id) {
    return corpse.member(character_id) && slot.rolls() && !slot.roll_done && slot.winner.empty();
}

/// The permission the loot window shows `viewer`: party_slot_permission's, except that a slot it names nobody for, which
/// `viewer` may neither take nor roll on, is shown as the owner's -- so the window never offers what the take refuses.
/// INFERRED (no capture holds a window opened by anyone but a credited member): who sees such a slot is a member of the
/// owner's free-for-all party not credited with the kill (an item waiting for its roll), or a passer-by at a public corpse
/// whose roll runs. A credited member is shown party_slot_permission's alone: each slot it names nobody for, the member may
/// take or roll on.
inline std::string party_slot_permission_for(const PartyCorpseView& corpse, const PartySlotView& slot, const std::string& viewer) {
    auto who = party_slot_permission(corpse, slot);
    if (who.empty() && !party_slot_takeable(corpse, slot, viewer) && !party_slot_rollable(corpse, slot, viewer)) who = corpse.owner;
    return who;
}

}  // namespace aoc::world
