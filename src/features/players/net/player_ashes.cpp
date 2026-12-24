// The bodies of player_ashes.h; the header's file comment has the order of the writes.
#include "features/players/net/player_ashes.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/pvp/data/corruption_guard.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <iterator>
#include <utility>

namespace aoc::net {

namespace {

using aoc::items::InventorySession;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;
using aoc::players::DeathLossPlan;
using aoc::players::DeathStack;

/// How many of the instance `id` the bags hold, wherever it lies: the backpack, a worn resource bag, the body, the quest storage.
uint64_t held_of(const InventorySnapshot& bags, const std::string& id) {
    uint64_t held = 0;
    const auto count = [&](const ItemInstance& item) {
        if (item.id == id) held += item.quantity;
    };
    for (const auto& [cell, item] : bags.backpack) count(item);
    for (const auto& [bag, cells] : bags.resource_bags)
        for (const auto& [cell, item] : cells) count(item);
    for (const auto& [slot, item] : bags.equipment) count(item);
    for (const auto& [cell, item] : bags.quest) count(item);
    return held;
}

uint64_t quantity_of(const std::vector<DeathStack>& stacks, const std::string& id) {
    uint64_t total = 0;
    for (const auto& stack : stacks)
        if (stack.item.id == id) total += stack.item.quantity;
    return total;
}

/// Whether `stored` shows a write that took `takes` from `before`: every taken instance is held by that much less. The quantities, not the whole snapshot: a save by another
/// writer (the death's wear settles right after the ashes) moves the snapshot's revision and no quantity, and is not the write's commit.
bool took(const InventorySnapshot& before, const InventorySnapshot& stored, const std::vector<InventorySession::Take>& takes) {
    if (takes.empty()) return false;
    for (const auto& take : takes)
        if (held_of(stored, take.id) + take.quantity > held_of(before, take.id)) return false;
    return true;
}

void add_take(std::vector<InventorySession::Take>& takes, const std::string& id, uint32_t quantity) {
    for (auto& take : takes)
        if (take.id == id) {
            take.quantity += quantity;
            return;
        }
    takes.push_back({id, quantity});
}

/// The pile's items from the plan, one slot for each stack that gives to it (a stack named twice -- its share of the materials and the rest of it as a corrupted
/// drop -- is one slot). A stack that leaves the bags whole keeps its GUID and its state into the pile; a part split off a stack is a new instance, so that one
/// GUID is never in the pile and in a bag at once (the rule PlayerPile::carried_item keeps on the way back).
std::map<uint32_t, aoc::world::LootPileItem> pile_items(const DeathLossPlan& plan, const std::vector<ItemInstance>& glint_pile_stacks,
                                                        const InventorySnapshot& bags, IPlayerAshesSink& sink, bool owner_corrupted,
                                                        const std::string& owner_char_id) {
    std::vector<ItemInstance> shares;  // `quantity` is what the pile gets of that stack
    for (const auto& stack : plan.to_pile) {
        const auto same = std::find_if(shares.begin(), shares.end(), [&](const ItemInstance& share) { return share.id == stack.item.id; });
        if (same != shares.end()) same->quantity += stack.item.quantity;
        else shares.push_back(stack.item);
    }
    const double drop_wear = owner_corrupted ? aoc::balance::corruption_drop_durability_loss_fraction() : 0.0;
    const std::string return_block_account =
        (owner_corrupted && aoc::balance::corruption_drop_return_block_enabled()) ? sink.account_of(owner_char_id) : std::string{};
    std::map<uint32_t, aoc::world::LootPileItem> items;
    uint32_t slot = 0;
    for (auto& share : shares) {
        const bool whole = quantity_of(plan.destroyed, share.id) == 0 && share.quantity == held_of(bags, share.id);
        if (!whole) share.id = sink.new_id();
        if (drop_wear > 0.0 && share.creation) {
            const float max_dur = sink.max_durability_of(share);
            if (max_dur > 0.0f)
                share.creation->durability =
                    aoc::pvp::durability_after_corrupted_drop(share.creation->durability, max_dur, drop_wear);
        }
        if (!return_block_account.empty())
            aoc::pvp::stamp_corrupted_drop_owner(share.custom_data, return_block_account);
        items.emplace(slot++, aoc::world::LootPileItem::from_instance(std::move(share)));
    }
    for (auto glint : glint_pile_stacks) {
        glint.id = sink.new_id();
        items.emplace(slot++, aoc::world::LootPileItem::from_instance(std::move(glint)));
    }
    return items;
}

}  // namespace

AshesOutcome PlayerAshes::settle(const AshesDeath& death, Clock::time_point now, bool reviving) {
    try {
        auto found = deaths_.find(death.char_id);
        if (found == deaths_.end() || found->second.died_at != death.died_at) {
            // The first ask of this death: the tier the death found. The Corruption comes off a little later in the same settle pass, so this is the only
            // time it can be read, and a retry, or an ask after a restart of the pass, keeps what was read here. A tier read that throws (the relay's does not) fails
            // the ask below with no entry made, so the next ask is a first ask again and never a latched 0.
            Entry entry;
            entry.died_at = death.died_at;
            entry.name = death.name;
            entry.tier = sink_.corruption_tier(death.char_id);
            entry.tier_latched = true;
            found = deaths_.insert_or_assign(death.char_id, std::move(entry)).first;
        }
        auto& entry = found->second;
        if (entry.exempt) {
            // A death that costs nothing (told before this ask): settled by it, whatever the wait or the place of the body, with the sink asked for nothing. The ledger takes it, so
            // every later ask, the revive's last one included, finds it settled.
            const bool first = !(entry.ledger.settled_for && *entry.ledger.settled_for == death.died_at);
            entry.ledger.settled(death.died_at);
            if (first) spdlog::info("[Ashes] The death of {} costs nothing (GM kill): their bags are left as they are and no pile is laid", death.name);
            return first ? AshesOutcome::Exempt : AshesOutcome::Settled;
        }
        if (!entry.tier_latched) {
            // Entry was pre-registered (General_Unstuck) before the first settle ask: latch Corruption_Tier now,
            // before settle_player_death clears Corruption. If corruption_tier throws, tier_latched remains false
            // so the next ask retries without losing drop_all_materials.
            entry.tier = sink_.corruption_tier(death.char_id);
            entry.tier_latched = true;
        }
        if (!entry.body && death.body) {
            entry.body = death.body;
            entry.yaw_deg = death.yaw_deg;
            entry.airborne = death.airborne;
        }
        const auto step = entry.ledger.step(true, death.died_at, now, reviving);
        if (step == aoc::world::DeathCrateStep::Settled) return AshesOutcome::Settled;
        if (step == aoc::world::DeathCrateStep::Wait) return AshesOutcome::Waiting;
        try {
            return lay(death, entry, now, reviving);
        } catch (const std::exception& error) {
            return fail(death, entry, now, reviving, error.what());
        } catch (...) {
            return fail(death, entry, now, reviving, "an unknown error");
        }
    } catch (const std::exception& error) {
        spdlog::warn("[Ashes] The ashes of {} could not be settled ({}); tried again on the next ask", death.name, error.what());
    } catch (...) {
        spdlog::warn("[Ashes] The ashes of {} could not be settled; tried again on the next ask", death.name);
    }
    return AshesOutcome::Failed;
}

bool PlayerAshes::exempt(const std::string& char_id, const std::string& name, Clock::time_point died_at) {
    // The death's entry is made here when the death has none: the first ask finds it and reads the flag, where an entry made by a first ask has already latched what it found.
    const auto found = deaths_.find(char_id);
    if (found != deaths_.end() && found->second.died_at == died_at) {
        if (!found->second.exempt) spdlog::warn("[Ashes] The death of {} was asked about before it was made to cost nothing; it is settled as any other", name);
        return found->second.exempt;
    }
    Entry entry;
    entry.died_at = died_at;
    entry.name = name;
    entry.exempt = true;
    deaths_.insert_or_assign(char_id, std::move(entry));
    return true;
}

bool PlayerAshes::mark_drop_all_materials(const std::string& char_id, const std::string& name, Clock::time_point died_at) {
    const auto found = deaths_.find(char_id);
    if (found != deaths_.end() && found->second.died_at == died_at) {
        if (found->second.drop_all_materials && !found->second.exempt) return true;
        spdlog::warn("[Ashes] The death of {} was already tracked before mark_drop_all_materials; keeping existing settlement mode", name);
        return false;
    }
    Entry entry;
    entry.died_at = died_at;
    entry.name = name;
    entry.drop_all_materials = true;
    deaths_.insert_or_assign(char_id, std::move(entry));
    return true;
}

AshesOutcome PlayerAshes::fail(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving, const std::string& why) {
    const auto failures = entry.ledger.failed(death.died_at, now);
    // The first failure of a death is a warning; nothing has moved, so the bags are as they were.
    spdlog::log(failures == 1 ? spdlog::level::warn : spdlog::level::debug,
                "[Ashes] {} has died and their bags are not settled yet: {} ({}; try {})", death.name, why,
                reviving ? "they are revived in place, so the bags stay as they were" : "tried again in a second while they are dead", failures);
    return AshesOutcome::Failed;
}

AshesOutcome PlayerAshes::lay(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving) {
    // 0. An earlier try of this death whose COMMIT was not answered is read back before anything is planned again: it may have stored this very death.
    if (const auto earlier = find_unknown(death.char_id, death.died_at); earlier != unknown_.end()) {
        switch (read_back(*earlier, now)) {
            case ReadBack::Committed: {
                const bool expired = std::chrono::duration<double>(now - earlier->started).count() >= sink_.pile_lifetime_seconds();
                unknown_.erase(earlier);
                return expired ? AshesOutcome::Settled : AshesOutcome::Laid;
            }
            case ReadBack::Held:
                return fail(death, entry, now, reviving, "an earlier try's transaction is not known to have failed yet");
            case ReadBack::Nothing:
                if (std::chrono::duration<double>(now - earlier->started).count() >= sink_.pile_lifetime_seconds()) {
                    unknown_.erase(earlier);
                    return AshesOutcome::Settled;
                }
                // Planned again below, under the same pile id. A pile's row is inserted, so a COMMIT that lands after this read finds its id taken (step 3); a write with
                // no row was read twice. The record of a pile stays until the planned-again store has committed, in case that insert is what finds it.
                if (!earlier->has_row) unknown_.erase(earlier);
                break;
        }
    }

    // 1. What they hold, and what the death takes of it. Nothing is written yet.
    std::optional<InventorySnapshot> stored;
    try {
        // Bags held in memory only (a `!bot login` bot) have no stored row to write against: the pile's companion write would throw after memory had changed, and every retry
        // would take its share again until nothing was left. Such a character pays nothing: the plan is over empty bags, so the item write is empty, no `store` is made and the
        // pile is the open-only one below (docs/player-death-ashes.md, "A character whose bags are memory only").
        if (!sink_.bags_are_memory_only(death.char_id)) stored = sink_.inventory_of(death.char_id);
    } catch (const std::exception& error) {
        return fail(death, entry, now, reviving, std::string("the bags could not be read: ") + error.what());
    }
    if (!entry.body) return fail(death, entry, now, reviving, "where they lie is not known");
    const InventorySnapshot bags = stored ? *stored : InventorySnapshot{};  // no stored bags (or memory-only ones): nothing to lose, and still a pile to draw
    const auto material_loss = entry.drop_all_materials
                                   ? aoc::players::MaterialDeathLoss::DropAll
                                   : aoc::players::MaterialDeathLoss::Standard;
    const auto plan = aoc::players::plan_death_loss(
        bags, sink_.corrupted_drop(entry.tier), sink_.glint_tiers(), [this](const ItemInstance& item) { return sink_.traits_of(item); }, dice_,
        sink_.glint_destroy_percent(), sink_.glint_drop_percent(), material_loss);

    // The write of a plan, with the Glint payment `glint` (or none).
    const auto compose = [&](const aoc::world::GlintFeePayment* glint) {
        AshesWrite out;
        out.char_id = death.char_id;
        out.class_name = death.class_name;
        out.backpack_capacity = bags.backpack_capacity;
        for (const auto& stack : plan.destroyed) add_take(out.takes, stack.item.id, stack.item.quantity);
        for (const auto& stack : plan.to_pile) {
            if (stack.worn) {
                if (std::find(out.given_up.begin(), out.given_up.end(), stack.item.id) == out.given_up.end()) out.given_up.push_back(stack.item.id);
            } else {
                add_take(out.takes, stack.item.id, stack.item.quantity);
            }
        }
        if (glint) {
            for (const auto& take : glint->takes) add_take(out.takes, take.instance_id, take.quantity);
            out.change = glint->change;
        }
        return out;
    };
    const aoc::world::GlintFeePayment* glint = plan.glint ? &*plan.glint : nullptr;
    uint64_t glint_lost = plan.glint_lost;
    uint64_t glint_piled = plan.glint_piled;
    const std::vector<ItemInstance>* glint_pile_stacks = &plan.glint_to_pile;
    AshesWrite write = compose(glint);
    if (!write.change.empty() && !sink_.change_fits(write)) {
        // Emulator policy (docs/player-death-ashes.md R3): a death does not wait for room. The change is new stacks; with no room for them the payment that gives
        // nothing back is taken instead (`glint_exact`), and the piled Glint scales to at most what was actually taken so full bags can never duplicate Glint.
        glint = plan.glint_exact ? &*plan.glint_exact : nullptr;
        glint_lost = plan.glint_exact_lost;
        glint_piled = plan.glint_exact_piled;
        glint_pile_stacks = &plan.glint_exact_to_pile;
        write = compose(glint);
        spdlog::warn("[Ashes] The bags of {} have no room for the Glint change (planned {} destroyed / {} piled); {} destroyed and {} piled with no change instead",
                     death.name, plan.glint_lost, plan.glint_piled, glint_lost, glint_piled);
    }

    // 2. The pile: 98.2 cm under the body, at the body's heading. Its id is minted before anything is written, and once a death: a try made again is the same pile.
    // A body that died in the air (a jump, a drop) has its pile on the floor under that point, not hanging where the body was (#1309); with no floor known under it,
    // where it was. A death on the ground keeps the 98.2 cm as it is.
    if (entry.pile_id.empty()) entry.pile_id = sink_.new_id();
    const auto& body = *entry.body;
    double pile_z = body[2] - kAshesBelowBodyCm;
    if (entry.airborne)
        if (const auto floor = sink_.floor_under(body[0], body[1], pile_z)) pile_z = *floor;
    AshesPile pile{entry.pile_id,
                   aoc::world::LootPile(death.char_id, pile_items(plan, *glint_pile_stacks, bags, sink_, entry.tier > 0, death.char_id), aoc::world::LootPileKind::Player, death.name, entry.tier > 0),
                   body[0], body[1], pile_z, entry.yaw_deg};
    if (PlayerPile::stored(pile.pile)) write.pile = pile;
    const bool item_write = !write.takes.empty() || !write.given_up.empty() || !write.change.empty() || write.pile;

    // 3. and 4. The one transaction. A failure it is known to have rolled back is a failure before the commit: nothing moved, nothing below ran.
    InventorySnapshot after = bags;
    if (item_write) {
        try {
            after = sink_.store(write);
        } catch (const std::exception& error) {
            // The pile's id has a row already: an earlier try of this death committed after its read-back found nothing. The insert was refused and the transaction taken
            // back whole, so these stacks were not taken a second time; the death is settled from that row.
            const bool stored_already = write.pile && sink_.pile_already_stored(error);
            if (!stored_already && sink_.nothing_committed(error)) throw;
            // Otherwise the COMMIT may have landed and its answer been lost. Planning the death again would take the same stacks a second time.
            if (stored_already)
                spdlog::warn("[Ashes] The pile {} of {}'s death has a row already: an earlier try committed after all -- read back", pile.id, death.name);
            else
                spdlog::warn("[Ashes] The transaction of {}'s death ended with \"{}\", which does not say whether it committed -- outcome unknown, read back", death.name,
                             error.what());
            return keep_unknown(death, entry, now, reviving, write, bags, pile, error.what());
        }
        // Committed: no earlier try of this death can land under it any more (its insert would find the id taken).
        drop_unknown(death.char_id, death.died_at);
    }

    // 5. After the commit.
    after_commit(death.char_id, death.name, death.died_at, now, bags, after, item_write, pile);
    spdlog::info("[Ashes] {} dies (corruption tier {}): {} stack(s) destroyed, {} Dull Glint destroyed ({} piled); pile {} at ({:.0f}, {:.0f}, {:.0f}) holds {} slot(s){}{}",
                 death.name, entry.tier, plan.destroyed.size(), glint_lost, glint_piled, pile.id, pile.x_cm, pile.y_cm, pile.z_cm, pile.pile.items().size(),
                 pile.pile.empty() ? " (open-only: no row)" : "", unregistered_.empty() || unregistered_.back().pile.id != pile.id ? "" : " (not in the world yet: tried again every second)");
    return AshesOutcome::Laid;
}

std::vector<PlayerAshes::Unknown>::iterator PlayerAshes::find_unknown(const std::string& char_id, Clock::time_point died_at) {
    return std::find_if(unknown_.begin(), unknown_.end(), [&](const Unknown& unknown) { return unknown.char_id == char_id && unknown.died_at == died_at; });
}

void PlayerAshes::drop_unknown(const std::string& char_id, Clock::time_point died_at) {
    std::erase_if(unknown_, [&](const Unknown& unknown) { return unknown.char_id == char_id && unknown.died_at == died_at; });
}

AshesOutcome PlayerAshes::keep_unknown(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving, const AshesWrite& write, const InventorySnapshot& bags,
                                       const AshesPile& pile, const std::string& why) {
    auto at = find_unknown(death.char_id, death.died_at);
    if (at == unknown_.end()) {
        // The bags as they are NOW are the "before" of the Removes. An earlier unknown outcome of this death (a pile's) keeps the record it made: its bags are older, and truer.
        unknown_.push_back(Unknown{death.char_id, death.name, death.died_at, now, now, write.pile.has_value(), write.takes, bags, pile, 0});
        at = std::prev(unknown_.end());
    }
    if (read_back(*at, now) == ReadBack::Committed) {
        unknown_.erase(at);
        return AshesOutcome::Laid;
    }
    return fail(death, entry, now, reviving, std::string("the transaction was not found to have committed (") + why + ")");
}

PlayerAshes::ReadBack PlayerAshes::read_back(Unknown& unknown, Clock::time_point now) {
    std::optional<InventorySnapshot> stored;
    std::optional<AshesPile> row;
    bool committed = false;
    try {
        // Memory is the database's before anything else reads it. Either of these throws when the database still cannot answer; the unknown outcome then stays.
        sink_.resync_inventory(unknown.char_id);
        stored = sink_.inventory_of(unknown.char_id);
        if (unknown.has_row) {
            row = sink_.stored_pile(unknown.pile.id);  // the pile's row is written in the same transaction as the bags: it is there exactly when the bags were stored
            committed = row.has_value();
        } else {
            committed = stored && took(unknown.before, *stored, unknown.takes);  // a write with no row to look for: the stacks it took are lighter
        }
    } catch (const std::exception& error) {
        spdlog::warn("[Ashes] The transaction of {}'s death could not be read back yet: {}", unknown.name, error.what());
        unknown.next_try = now + aoc::world::kDeathCrateRetry;
        return ReadBack::Held;
    } catch (...) {
        unknown.next_try = now + aoc::world::kDeathCrateRetry;
        return ReadBack::Held;
    }
    if (!committed && std::chrono::duration<double>(now - unknown.started).count() >= sink_.pile_lifetime_seconds()) {
        // The commit gate is free, but an expired pile's receipt may already be gone. Close this death without risking another loss; use only the inventory read now.
        if (stored) {
            try {
                sink_.sync_inventory(unknown.char_id, *stored);
            } catch (const std::exception& error) {
                spdlog::warn("[Ashes] The current bags of {} could not be synced in memory: {}", unknown.name, error.what());
            }
        }
        mark_settled(unknown.char_id, unknown.died_at);
        spdlog::warn("[Ashes] The transaction of {}'s death has finished after its pile expired; the death is closed without another loss", unknown.name);
        return ReadBack::Nothing;
    }
    if (!committed) {
        // A read counts as one that found nothing once a second at most, so the second read of a write with no row is a different moment than the first.
        if (unknown.nothing_found == 0 || now >= unknown.next_try) {
            ++unknown.nothing_found;
            unknown.next_try = now + aoc::world::kDeathCrateRetry;
        }
        // A pile's row is inserted: a COMMIT that lands after this read finds its id taken. A write with no row has no such guard; it is read twice.
        const bool settled_nothing = unknown.has_row || unknown.nothing_found >= 2;
        spdlog::log(unknown.nothing_found <= 2 ? spdlog::level::info : spdlog::level::debug, "[Ashes] The transaction of {}'s death was found not to have committed (read {}){}",
                    unknown.name, unknown.nothing_found, settled_nothing ? "; the death is tried again" : "; read once more before it is");
        return settled_nothing ? ReadBack::Nothing : ReadBack::Held;
    }
    const InventorySnapshot after = stored ? *stored : unknown.before;
    after_commit(unknown.char_id, unknown.name, unknown.died_at, now, unknown.before, after, true, row ? *row : unknown.pile);
    spdlog::info("[Ashes] The transaction of {}'s death was found committed; pile {} is laid from what is stored", unknown.name, unknown.pile.id);
    return ReadBack::Committed;
}

void PlayerAshes::read_back_unknown(Clock::time_point now) {
    try {
        const double lifetime = sink_.pile_lifetime_seconds();
        for (auto it = unknown_.begin(); it != unknown_.end();) {
            if (now >= it->next_try) {
                const auto outcome = read_back(*it, now);
                if (outcome == ReadBack::Committed ||
                    (outcome == ReadBack::Nothing && std::chrono::duration<double>(now - it->started).count() >= lifetime)) {
                    it = unknown_.erase(it);
                    continue;
                }
            }
            ++it;  // Age alone cannot prove that a transaction has finished; keep a held commit gate even after the pile expires.
        }
    } catch (const std::exception& error) {
        spdlog::warn("[Ashes] The stores of unknown outcome could not be read back: {}", error.what());
    } catch (...) {
        spdlog::warn("[Ashes] The stores of unknown outcome could not be read back");
    }
}

void PlayerAshes::mark_settled(const std::string& char_id, Clock::time_point died_at) {
    // Only the character's current death has an entry to mark: a death that a later one has replaced is settled by this alone.
    const auto found = deaths_.find(char_id);
    if (found != deaths_.end() && found->second.died_at == died_at) found->second.ledger.settled(died_at);
}

void PlayerAshes::after_commit(const std::string& char_id, const std::string& name, Clock::time_point died_at, Clock::time_point now, const InventorySnapshot& before,
                               const InventorySnapshot& after, bool item_write, const AshesPile& pile) {
    // The death is settled whatever any of these does; each is its own, so one that fails does not keep the rest from running.
    if (item_write) {
        try {
            sink_.sync_inventory(char_id, after);
        } catch (const std::exception& error) {
            spdlog::warn("[Ashes] The bags of {} were stored but could not be synced in memory: {}", name, error.what());
        }
    }
    mark_settled(char_id, died_at);
    // Only the newest death's pile stands (docs/player-death-ashes.md R10). A newer death that has its pile planned already (its id is minted) cancels this one out: a store of an
    // older death found committed late is retired instead of put in the world, and never retires the newer pile.
    const auto current = deaths_.find(char_id);
    const bool superseded = current != deaths_.end() && current->second.died_at != died_at && !current->second.pile_id.empty();
    const std::string& keep_id = superseded ? current->second.pile_id : pile.id;
    // An earlier pile that is committed but not in the world yet would stand after the newest: it is dropped, and its rows go with the others below.
    std::erase_if(unregistered_, [&](const Unregistered& older) { return older.pile.pile.owner_character_id() == char_id && older.pile.id != keep_id; });
    try {
        sink_.retire_earlier_piles(char_id, keep_id);
    } catch (const std::exception& error) {
        spdlog::warn("[Ashes] The earlier piles of {} could not be retired: {}", name, error.what());
    }
    // The pile is committed. Not standing yet is not the end of it: it stays on the list until register_pile says it stands (or its hour is over).
    if (!superseded) {
        const auto earlier = find_unknown(char_id, died_at);
        const auto laid_at = earlier == unknown_.end() ? now : earlier->started;
        Unregistered laid{name, pile, laid_at, now, 0};
        if (!register_laid(laid, now)) unregistered_.push_back(std::move(laid));
    }
    if (item_write) {
        try {
            sink_.tell_removed(char_id, before, after);
        } catch (const std::exception& error) {
            spdlog::warn("[Ashes] The removals of {}'s bags could not be sent: {}", name, error.what());
        }
    }
}

bool PlayerAshes::register_laid(Unregistered& laid, Clock::time_point now) {
    try {
        const double left = sink_.pile_lifetime_seconds() - std::chrono::duration<double>(now - laid.laid_at).count();
        if (left <= 0) {
            spdlog::warn("[Ashes] The pile {} of {} ran out before it could be put in the world; it is gone", laid.pile.id, laid.name);
            return true;
        }
        if (sink_.register_pile(laid.pile, left)) return true;
        ++laid.failures;
        spdlog::log(laid.failures == 1 ? spdlog::level::warn : spdlog::level::debug, "[Ashes] The pile {} of {} could not be put in the world (try {}); tried again in a second",
                    laid.pile.id, laid.name, laid.failures);
    } catch (const std::exception& error) {
        ++laid.failures;
        spdlog::log(laid.failures == 1 ? spdlog::level::warn : spdlog::level::debug, "[Ashes] The pile {} of {} could not be put in the world (try {}): {}; tried again in a second",
                    laid.pile.id, laid.name, laid.failures, error.what());
    } catch (...) {
        ++laid.failures;
    }
    laid.next_try = now + aoc::world::kDeathCrateRetry;
    return false;
}

void PlayerAshes::retry_registrations(Clock::time_point now) {
    for (auto it = unregistered_.begin(); it != unregistered_.end();) {
        if (now >= it->next_try && register_laid(*it, now)) it = unregistered_.erase(it);
        else ++it;
    }
}

}  // namespace aoc::net
