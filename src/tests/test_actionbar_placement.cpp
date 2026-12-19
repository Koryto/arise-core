// Where a slot goes on the action bar (net/character/actionbar_placement.h): the free-slot walk an automatic skill's place asks, and the Drop Crate
// button's place. Held to two bars retail's captures hold:
//   * Kal Torhum's, as the server sent it 36 minutes after his Market pack (reference trace, docs/caravans.md:1813,
//     ClientReceiveActionbarSlotPayload pkt504, 6411 ms, 62 slots): bank 2 holds slots 0-10 and no Drop Crate. His pack put
//     the button on bank 2 slot 11 (design generator:38 and :43; the 513 bits are
//     held by test_actionbar_codec). That is the bar 36 minutes AFTER the pack, from the same character (the bag 598236 of the pack's Removes): it is NOT
//     the bar at the moment of the pack, which is NOT IN THE SOURCES, so the case below says "fits", it does not prove.
//   * Joeva's login bar (design generator:67, pkt1694, 73 slots): bank 2 holds
//     slots 0-11, the button at slot 1.
// Everything else is built by hand and says so (ASSUMED): the walk's edges, a bank 2 with a hole, a full bank 2, a button in another bank.
// The bracket a crate's Add goes through (bracket_with_drop_crate_button) is driven with recording callables: its order is the captured one (the node pack's pkt1122-1124, the pickup's pkt167-168), what it
// does when a send or the Add fails is ASSUMED where it says so.
// That GameServer::hotbar_slot_for asks the walk, and which sites call the bracket, are pinned in test_atomic_call_sites.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/character/actionbar_placement.h"
#include "world/dropped_crates.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using aoc::net::bracket_with_drop_crate_button;
using aoc::net::drop_crate_bar_is_full;
using aoc::net::drop_crate_bar_slot;
using aoc::net::free_bar_slot;
using aoc::net::kActionbarUseAbility;
using aoc::net::kActionbarUseSkill;
using aoc::net::kDropCrateBank;
using aoc::net::kDropCrateLastSlot;
using aoc::protocol::emit::ActionbarCodec;
using aoc::protocol::emit::ActionbarSlot;
using aoc::world::kDropCrateAbility;

namespace {

using Bar = std::vector<ActionbarSlot>;

ActionbarSlot held_at(int32_t bank, int32_t slot, uint8_t use_type) {
    ActionbarSlot held;
    held.bank = bank;
    held.slot = slot;
    held.use_type = use_type;
    return held;
}

/// A skill dragged out of the tree: the ability it grants and its rank.
ActionbarSlot skill(int32_t bank, int32_t slot, uint64_t ability, uint64_t rank) {
    auto held = held_at(bank, slot, kActionbarUseSkill);
    held.ability_id = ability;
    held.skill_rank_id = rank;
    return held;
}

/// EActionbarUseType::Item (actionbar_codec.h: 3 item).
ActionbarSlot item(int32_t bank, int32_t slot, uint64_t record) {
    auto held = held_at(bank, slot, 3);
    held.item_record_id = record;
    return held;
}

ActionbarSlot ability(int32_t bank, int32_t slot, uint64_t id) {
    auto held = held_at(bank, slot, kActionbarUseAbility);
    held.ability_id = id;
    return held;
}

/// Slots 0 up to `count` of a bank, all held by one stand-in skill: the cases that read occupancy only.
void fill(Bar& bar, int32_t bank, int32_t count) {
    for (int32_t slot = 0; slot < count; ++slot) bar.push_back(skill(bank, slot, 0x5429e4a85547914bULL, 0x5429e4a86a24a481ULL));
}

/// Kal Torhum's bank 2 (pkt504): slots 0-10, slot 11 free.
void kal_torhum_bank_2(Bar& bar) {
    bar.push_back(skill(2, 0, 0x5429e5a7ec910000ULL, 0x5429e5f1b0810003ULL));
    bar.push_back(item(2, 1, 0x5429e6ccfc240140ULL));
    bar.push_back(item(2, 2, 0x5429e866a35300daULL));
    bar.push_back(skill(2, 3, 0x5429e4ba932006faULL, 0x5429e4babcd43cb3ULL));
    bar.push_back(item(2, 4, 0x5429e866a33400d5ULL));
    bar.push_back(item(2, 5, 0x5429e866a33400d5ULL));
    bar.push_back(skill(2, 6, 0x5429e4db7a9a0195ULL, 0x5429e4db8fc13baaULL));
    bar.push_back(item(2, 7, 0x5429e6ccfc240140ULL));
    bar.push_back(item(2, 8, 0x5429e53bbaea03dbULL));
    bar.push_back(skill(2, 9, 0x6308dfac567aULL, 0x630f2f095678ULL));
    bar.push_back(skill(2, 10, 0x5429e49dc1f3136bULL, 0x5429e4ae9f150000ULL));
}

/// Kal Torhum's bar as pkt504 holds it, less banks 4 and 18 (the rule reads bank 2 and the ability only): banks 0 and 1 are held in full (ASSUMED: the sources
/// show no slot of pkt504's banks 0 and 1; they are stand-ins, their ids left out, so that a rule that read them would be caught), bank 2 as the capture has it.
Bar kal_torhum_bar() {
    Bar bar;
    fill(bar, 0, 12);
    fill(bar, 1, 12);
    kal_torhum_bank_2(bar);
    return bar;
}

/// Joeva's bank 2 (pkt1694), slots 0-11 with General_DropCrate at slot 1; `with_button` false leaves slot 1 out.
Bar joeva_bank_2(bool with_button) {
    Bar bar;
    bar.push_back(skill(2, 0, 0x5429e59de3390000ULL, 0x5429e59dde5200a8ULL));
    if (with_button) bar.push_back(ability(2, 1, 0x5429e8494c3b0154ULL));
    bar.push_back(skill(2, 2, 0x5429e46212690559ULL, 0x5429e5b8e30e0216ULL));
    bar.push_back(skill(2, 3, 0x5429e5b8ca900000ULL, 0x5429e5b8e38d021aULL));
    bar.push_back(item(2, 4, 0x5429e6b1eef80000ULL));
    bar.push_back(skill(2, 5, 0x5429e8b6a2a00000ULL, 0x5429e8e6ace5091aULL));
    bar.push_back(skill(2, 6, 0x5429e5a7ec910000ULL, 0x5429e5f1b0810003ULL));
    bar.push_back(item(2, 7, 0x5429e894d5ff0006ULL));
    bar.push_back(item(2, 8, 0x5429e8e67a920002ULL));
    bar.push_back(item(2, 9, 0x5429e8e67a3d0001ULL));
    bar.push_back(item(2, 10, 0x5429e91879480013ULL));
    bar.push_back(item(2, 11, 0x5429e5df6df20014ULL));
    return bar;
}

/// The button as the pack's 213 carries it (docs/trading.md "The Drop Crate button: the 213 a pack sends"): bank 2, use type 1 (Ability), instigator
/// Player, General_DropCrate, every other field zero -- field for field the slot test_actionbar_codec writes to the 513 captured bits.
bool is_the_button(const std::optional<ActionbarSlot>& placed, int32_t slot) {
    if (!placed) return false;
    return placed->bank == 2 && placed->slot == slot && placed->use_type == 1 && placed->instigator == ActionbarCodec::kInstigatorPlayer &&
           placed->ability_id == 0x5429e8494c3b0154ULL && placed->ability_id == kDropCrateAbility && placed->skill_rank_id == 0 &&
           placed->pet_command_id == 0 && placed->item_record_id == 0 && placed->item_guid == std::array<uint32_t, 4>{} &&
           placed->rarity == 0 && placed->quality == 0 && placed->combo_button == 0;
}

} // namespace

int main() {
    // ---- free_bar_slot ----

    // 1. An empty bar holds nothing: the walk stops where it starts, whatever the bank and the start.
    {
        const Bar bar;
        assert(free_bar_slot(bar, 2, 0) == 0);
        assert(free_bar_slot(bar, 2, 5) == 5);
        assert(free_bar_slot(bar, 0, 11) == 11);
    }

    // 2. A held place is a bank AND a slot: other banks' slots do not hold this bank's (ASSUMED: hand-built).
    {
        Bar bar;
        fill(bar, 0, 4);
        fill(bar, 1, 4);
        assert(free_bar_slot(bar, 2, 0) == 0);
        assert(free_bar_slot(bar, 0, 0) == 4);
        assert(free_bar_slot(bar, 1, 2) == 4);
        assert(free_bar_slot(bar, 1, 4) == 4);
    }

    // 3. The walk starts at `from` and goes up: the first free slot at or above it (ASSUMED: hand-built; slots 0, 1, 2 held).
    {
        Bar bar;
        fill(bar, 2, 3);
        assert(free_bar_slot(bar, 2, 0) == 3);
        assert(free_bar_slot(bar, 2, 1) == 3);
        assert(free_bar_slot(bar, 2, 2) == 3);
        assert(free_bar_slot(bar, 2, 3) == 3);
        assert(free_bar_slot(bar, 2, 4) == 4);
        assert(free_bar_slot(bar, 2, 9) == 9);
    }

    // 4. A hole below `from` is not looked at, a hole at or above it is the answer, and the walk goes past a run only as far as the run (ASSUMED: slots 0, 1, 3, 4 held).
    {
        Bar bar{held_at(2, 0, 1), held_at(2, 1, 1), held_at(2, 3, 1), held_at(2, 4, 1)};
        assert(free_bar_slot(bar, 2, 0) == 2);
        assert(free_bar_slot(bar, 2, 1) == 2);
        assert(free_bar_slot(bar, 2, 2) == 2);
        assert(free_bar_slot(bar, 2, 3) == 5);
        assert(free_bar_slot(bar, 2, 4) == 5);
    }

    // 5. A full bank has no upper end: the slot after its last (ASSUMED; the sources give no width for a bank, and hotbar_slot_for walked past slot 11 before the move).
    {
        Bar bar;
        fill(bar, 2, 12);
        assert(free_bar_slot(bar, 2, 0) == 12);
        assert(free_bar_slot(bar, 2, 11) == 12);
        assert(free_bar_slot(bar, 2, 12) == 12);
    }

    // 6. A place held several times counts once: retail's own bar (pkt504) holds each of bank 4's slots 1-4 five times over.
    {
        Bar bar;
        for (int copy = 0; copy < 5; ++copy)
            for (int32_t slot = 1; slot <= 4; ++slot) bar.push_back(ability(4, slot, 0x621f69885678ULL));
        assert(free_bar_slot(bar, 4, 0) == 0);
        assert(free_bar_slot(bar, 4, 1) == 5);
        assert(free_bar_slot(bar, 4, 3) == 5);
    }

    // 7. An entry holds its place whatever it holds, an empty one too: the walk has always read the bar by place alone (hotbar_slot_for, before the move).
    {
        const Bar bar{ActionbarSlot{}};
        assert(bar[0].empty() && bar[0].bank == 0 && bar[0].slot == 0);
        assert(free_bar_slot(bar, 0, 0) == 1);
    }

    // 8. hotbar_slot_for's two cases, through the walk. A skill with no place of its own carries the default hint bank 1 slot 1, which is bank 0 slot 0
    //    (docs/abilities.md, "The hotbar"); with that place taken it moves on, past a run of taken ones, and a place that is free stays (ASSUMED: hand-built).
    {
        Bar bar;
        assert(free_bar_slot(bar, 0, 0) == 0);
        bar.push_back(skill(0, 0, 1, 2));
        assert(free_bar_slot(bar, 0, 0) == 1);
        bar.push_back(skill(0, 1, 3, 4));
        assert(free_bar_slot(bar, 0, 0) == 2);
        assert(free_bar_slot(bar, 1, 4) == 4);
    }

    // ---- drop_crate_bar_slot ----

    // 9. Kal Torhum's bank 2 as the capture has it, without the button: slots 0-10 held, so the first free slot is 11, where his pack put it (fits, does not prove: the
    //    bar is the one 36 minutes after the pack). Banks 0 and 1 are full (ASSUMED stand-ins, see kal_torhum_bar), so a rule that read bank 0 or bank 1 would say 12.
    {
        const auto bar = kal_torhum_bar();
        assert(bar.size() == 35);
        assert(is_the_button(drop_crate_bar_slot(bar), 11));
        assert(kDropCrateBank == 2);
    }

    // 10. Joeva's bank 2 as the capture has it: the button is on the bar, at slot 1, so there is nothing to place.
    {
        assert(!drop_crate_bar_slot(joeva_bank_2(true)));
    }

    // 11. Joeva's bank 2 with the button taken out: the first free slot is 1, the place retail has it at (fits: ASSUMED that the button went to the first free slot).
    {
        assert(is_the_button(drop_crate_bar_slot(joeva_bank_2(false)), 1));
    }

    // 12. The button is held wherever it stands, not only on bank 2 (ASSUMED: a player who dragged it to bank 0 keeps it there), and the ability is the key, not the slot.
    {
        Bar bar;
        fill(bar, 2, 3);
        bar.push_back(ability(0, 5, kDropCrateAbility));
        assert(!drop_crate_bar_slot(bar));
        bar.pop_back();
        bar.push_back(ability(1, 0, kDropCrateAbility));
        assert(!drop_crate_bar_slot(bar));
        bar.pop_back();
        // Another ability on the bar is not the button.
        bar.push_back(ability(2, 3, kDropCrateAbility + 1));
        assert(is_the_button(drop_crate_bar_slot(bar), 4));
    }

    // 13. An empty bar: bank 2 slot 0 (ASSUMED: hand-built).
    {
        assert(is_the_button(drop_crate_bar_slot(Bar{}), 0));
    }

    // 14. Bank 2's first free slot is the lowest one, a hole included; the other banks do not count (ASSUMED: hand-built; banks 0 and 1 full, bank 2 holding 0, 1, 2, 4).
    {
        Bar bar;
        fill(bar, 0, 12);
        fill(bar, 1, 12);
        bar.push_back(held_at(2, 0, 1));
        bar.push_back(held_at(2, 1, 1));
        bar.push_back(held_at(2, 2, 1));
        bar.push_back(held_at(2, 4, 1));
        assert(is_the_button(drop_crate_bar_slot(bar), 3));
        // Banks 0 and 1 full and bank 2 empty: slot 0, not slot 12.
        Bar other;
        fill(other, 0, 12);
        fill(other, 1, 12);
        assert(is_the_button(drop_crate_bar_slot(other), 0));
    }

    // 15. A full bank 2 (slots 0-11, no button) has no place for it: the walk's answer would be slot 12, a slot no captured bank 0-2 holds (none holds one above 11), and what the client does with
    //     it is NOT IN THE SOURCES. So none is placed, and no 213 goes (ASSUMED: the only safe reading of a bank width nobody shows).
    {
        Bar bar;
        fill(bar, 2, 12);
        assert(!drop_crate_bar_slot(bar));
        assert(drop_crate_bar_is_full(bar));
        assert(kDropCrateLastSlot == 11);
        // Past the bank the walk still answers slot 12 (hotbar_slot_for walks with it): the limit is the button's, not the walk's.
        assert(free_bar_slot(bar, kDropCrateBank, 0) == 12);
        // One slot short of full is still a place: the last one, 11; the bar is not full.
        Bar short_of_full;
        fill(short_of_full, 2, 11);
        assert(is_the_button(drop_crate_bar_slot(short_of_full), 11));
        assert(!drop_crate_bar_is_full(short_of_full));
        // Slots past the bank held as well change nothing: still no place.
        Bar beyond = bar;
        beyond.push_back(held_at(2, 12, 1));
        beyond.push_back(held_at(2, 13, 1));
        assert(!drop_crate_bar_slot(beyond) && drop_crate_bar_is_full(beyond));
        // The button on the bar, wherever it stands, is not a full bar: nothing to place and nothing to log (case 12's rule), the bank full or not.
        bar.push_back(ability(0, 5, kDropCrateAbility));
        assert(!drop_crate_bar_slot(bar) && !drop_crate_bar_is_full(bar));
        // Banks 0 and 1 full with bank 2 empty is not full either.
        Bar other;
        fill(other, 0, 12);
        fill(other, 1, 12);
        assert(!drop_crate_bar_is_full(other) && drop_crate_bar_slot(other));
        // The bracket hands the node pack and every Add site the no-slot answer as it is: the Add alone, no 213.
        int sends = 0;
        int adds = 0;
        const auto full_bar = bracket_with_drop_crate_button(
            drop_crate_bar_slot(beyond),
            [&](const ActionbarSlot&) {
                ++sends;
                return true;
            },
            [&] {
                ++adds;
                return true;
            });
        assert(sends == 0 && adds == 1 && full_bar.added && full_bar.told);
    }

    // 16. A slot: the 213, the crate's Add and the same 213 again, in that order -- the captured order of Kal Torhum's pack (Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE.txt:38-43: the 213 in pkt1122, the Add
    //     in pkt1123, the 213 in pkt1124) and of his PICKUP (probe P2: the 213 in pkt167, the Add and the 213 again in pkt168). The slot is the rule's answer handed in ONCE, so both 213s carry it: bank 2's first
    //     free slot of an empty bar (ASSUMED: hand-built).
    {
        std::vector<std::string> order;
        std::vector<ActionbarSlot> sent;
        const auto done = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}),
            [&](const ActionbarSlot& slot) {
                order.push_back("213");
                sent.push_back(slot);
                return true;
            },
            [&] {
                order.push_back("add");
                return true;
            });
        assert((order == std::vector<std::string>{"213", "add", "213"}));
        assert(sent.size() == 2 && is_the_button(sent[0], 0) && is_the_button(sent[1], 0));
        assert(done.added && done.told);
    }

    // 17. No slot -- the bar holds the button (Joeva's, the rule answers nothing), or was never read (the caller hands nothing): the Add alone, no 213, its result as it was.
    {
        int sends = 0;
        int adds = 0;
        const auto send = [&](const ActionbarSlot&) {
            ++sends;
            return true;
        };
        const auto joeva = bracket_with_drop_crate_button(drop_crate_bar_slot(joeva_bank_2(true)), send, [&] {
            ++adds;
            return true;
        });
        assert(sends == 0 && adds == 1 && joeva.added && joeva.told);
        const auto unread = bracket_with_drop_crate_button(std::nullopt, send, [&] {
            ++adds;
            return false;
        });
        assert(sends == 0 && adds == 2 && !unread.added && unread.told);
    }

    // 18. A 213 the client did not get, the first: the Add still runs and its result is the Add's, the second 213 is still tried, and `told` says one did not go (ASSUMED: the harbour's pack has always done so;
    //     retail has no such case in the sources).
    {
        std::vector<std::string> order;
        int sends = 0;
        const auto done = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}),
            [&](const ActionbarSlot&) {
                order.push_back("213");
                return ++sends != 1;
            },
            [&] {
                order.push_back("add");
                return true;
            });
        assert((order == std::vector<std::string>{"213", "add", "213"}));
        assert(done.added && !done.told);
    }

    // 19. A 213 the client did not get, the second: the Add's result stays the Add's, `told` is false.
    {
        int sends = 0;
        const auto done = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}),
            [&](const ActionbarSlot&) { return ++sends != 2; },
            [] { return true; });
        assert(sends == 2 && done.added && !done.told);
        // Both failing: still two tries, the Add's result untouched.
        sends = 0;
        const auto neither = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}),
            [&](const ActionbarSlot&) {
                ++sends;
                return false;
            },
            [] { return true; });
        assert(sends == 2 && neither.added && !neither.told);
    }

    // 20. An Add the client did not get: its false comes back as it is, and the second 213 is still sent, as the harbour's pack does (ASSUMED: retail's order after an Add that did not go is NOT IN THE SOURCES).
    {
        std::vector<std::string> order;
        const auto done = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}),
            [&](const ActionbarSlot&) {
                order.push_back("213");
                return true;
            },
            [&] {
                order.push_back("add");
                return false;
            });
        assert((order == std::vector<std::string>{"213", "add", "213"}));
        assert(!done.added && done.told);
    }

    // 21. The Add's result is handed back whatever it is, moved and not copied: a string comes back whole.
    {
        const auto done = bracket_with_drop_crate_button(
            drop_crate_bar_slot(Bar{}), [](const ActionbarSlot&) { return true; }, [] { return std::string("the Add's own answer"); });
        assert(done.added == "the Add's own answer" && done.told);
    }

    std::cout << "test_actionbar_placement: ok\n";
    return 0;
}
