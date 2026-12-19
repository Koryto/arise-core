// Holds the bodies moved out of character_persistence.h.
// The header's own file comment explains the thing.
#include "net/character/character_persistence.h"

#include <fmt/format.h>

#include <algorithm>
#include <stdexcept>

namespace aoc::net {

namespace {

// Two stores that hold the same instance in each slot: what "the move happened" means for a store that the database reported back (its rows round-trip a crate's columns, a float's digits among them, which a
// comparison of the whole instance would not forgive).
bool same_places(const aoc::net::CrateStore& a, const aoc::net::CrateStore& b) {
    if (a.slots.size() != b.slots.size()) return false;
    for (size_t slot = 0; slot < a.slots.size(); ++slot) {
        if (a.slots[slot].has_value() != b.slots[slot].has_value()) return false;
        if (a.slots[slot] && a.slots[slot]->id != b.slots[slot]->id) return false;
    }
    return true;
}

}  // namespace

// Whether a failure of a transaction leaves NO DOUBT that nothing was committed. Three kinds do: a refusal this layer made itself before it could commit anything (a vehicle that is not the character's:
// VehicleWriteRefused); the SERVER's own verdict -- AR001, AR002, 23505 at the COMMIT, a statement that failed: a SQLSTATE -- which is a rollback; and the inventory's own refusal of an item that does not fit or a value the
// tables cannot hold, a std::logic_error (std::invalid_argument) thrown before any statement. NOT these: a failure with no SQLSTATE, which is a connection that died with no answer -- the COMMIT may have landed --, the
// classes that say the connection or the server went away (08, 57, 58, XX), which a pooler or a dying backend can say after the COMMIT, and any other exception, which is not known to have changed nothing.
bool CharacterPersistence::nothing_committed(const std::exception& failure) {
    if (const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure)) {
        if (dynamic_cast<const aoc::storage::pg::VehicleWriteRefused*>(database)) return true;
        return !database->connection_gone();
    }
    return dynamic_cast<const std::logic_error*>(&failure) != nullptr;
}

std::vector<uint64_t> CharacterPersistence::store_money_with_also(
    const std::string& character_id, const std::vector<MoneyChange>& changes,
    const std::function<void(aoc::storage::pg::Session&)>& also) {
    std::vector<int64_t> stored(changes.size(), 0);
    std::vector<uint64_t> normalized_currencies(changes.size(), 0);
    auto session = database_.session();
    aoc::storage::pg::Transaction transaction(session);
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto norm =
            aoc::protocol::emit::WalletCodec::normalize_money_delta(changes[i].currency, changes[i].delta);
        normalized_currencies[i] = norm.currency;
        stored[i] = aoc::storage::pg::WalletStore::adjust(session, character_id, norm.currency,
                                                          norm.delta, changes[i].tag);
    }
    if (also) also(session);
    transaction.commit();
    std::vector<uint64_t> now;
    now.reserve(changes.size());
    for (size_t i = 0; i < changes.size(); ++i)
        now.push_back(apply_adjusted(character_id, normalized_currencies[i], stored[i]));
    return now;
}

void CharacterPersistence::restore(const std::string& character_id) {
        restored_[character_id] = 0;
        restore_leveling(character_id);
        restore_skills(character_id);
        restore_preferences(character_id);
        restore_actionbar(character_id);
        restore_customization(character_id);
        restore_attunements(character_id);
        restore_home_attunement(character_id);
        restore_node_roles(character_id);
        restore_node_reputation(character_id);
        restore_wallet(character_id);
        restore_mule_cargo(character_id);
        restore_vehicles(character_id);
        restore_known_recipes(character_id);
        restore_certifications(character_id);
}

CharacterPersistence::TradeStored CharacterPersistence::store_trade(aoc::items::PostgresInventoryRepository& inventory, aoc::items::IInventoryRepository& bots,
                                                                    const std::vector<TradeSide>& sides, const std::function<void(aoc::storage::pg::Session&)>& also) {
        // The gates, all before anything is stored. A side is stored in the database (a persistent session) or in memory (a transient one: a test bot).
        std::vector<const TradeSide*> stored_sides;
        std::vector<const TradeSide*> bot_sides;
        for (size_t i = 0; i < sides.size(); ++i) {
            const TradeSide& side = sides[i];
            bool listed_twice = false;
            for (size_t earlier = 0; earlier < i; ++earlier) listed_twice = listed_twice || sides[earlier].character_id == side.character_id;
            if (side.character_id.empty() || listed_twice || !characters_.find(side.character_id)) {
                spdlog::warn("[PlayerTrade] The trade was not stored: the side \"{}\" is {}", side.character_id,
                             listed_twice ? "listed twice" : "not a character in the world");
                return TradeStored::Failed;
            }
            if (side.inventory && side.inventory->snapshot.owner_id != side.character_id) {
                spdlog::warn("[PlayerTrade] The trade was not stored: the inventory of {} was staged for the side {}", side.inventory->snapshot.owner_id, side.character_id);
                return TradeStored::Failed;
            }
            if (!characters_.persistent(side.character_id)) {
                bot_sides.push_back(&side);
                continue;
            }
            if (!was_restored(side.character_id, kRestoredWallet)) {
                never_restored("[PlayerTrade]", side.character_id, "refusing to trade it");
                return TradeStored::Failed;
            }
            stored_sides.push_back(&side);
        }
        // A bot's purse is in memory and nowhere else, so nothing but this check can refuse a debit past it. The balance it will hold is worked out here and adopted after the commit.
        std::vector<uint64_t> bot_balance;
        for (const TradeSide* side : bot_sides) {
            const uint64_t held = copper(side->character_id);
            if (side->copper < 0) {
                const uint64_t debit = uint64_t{0} - static_cast<uint64_t>(side->copper);
                if (held < debit) {
                    spdlog::warn("[PlayerTrade] The trade was not stored: {} holds {} copper and was to give {}", side->character_id, held, debit);
                    return TradeStored::NoFunds;
                }
                bot_balance.push_back(held - debit);
            } else {
                // A stored wallet is a signed bigint (WalletStore::adjust): no purse in memory is made that no wallet could hold.
                if (held > static_cast<uint64_t>(INT64_MAX) - static_cast<uint64_t>(side->copper)) {
                    spdlog::warn("[PlayerTrade] The trade was not stored: {} holds {} copper, which {} more would take past what a wallet holds", side->character_id, held, side->copper);
                    return TradeStored::Failed;
                }
                bot_balance.push_back(held + static_cast<uint64_t>(side->copper));
            }
        }
        if (!stored_sides.empty()) {
            // Character-id order: the inventories (save_together sorts them) and then the wallets, here, so that every writer of two characters locks the inventory headers first and the wallet rows after, each in the one order.
            std::sort(stored_sides.begin(), stored_sides.end(), [](const TradeSide* a, const TradeSide* b) { return a->character_id < b->character_id; });
            std::vector<aoc::items::StagedInventory> owners;
            for (const TradeSide* side : stored_sides)
                if (side->inventory) owners.push_back(*side->inventory);
            std::vector<std::optional<int64_t>> balance(stored_sides.size());   // each wallet's balance after the trade: set by the companion, or by the re-read of a trade whose answer was lost (none: not known)
            // A purse the database could not be asked after a trade of unknown outcome: memory cannot vouch for the balance it holds, so the wallet is held as not read (its writers refuse until the next login).
            const auto hold_wallet_as_not_read = [&](const std::string& character_id) {
                restored_[character_id] &= ~static_cast<unsigned>(kRestoredWallet);
                spdlog::error("[PlayerTrade] The wallet of {} could not be read again after a trade of unknown outcome; it is held as not read until its next login", character_id);
            };
            // The ledger row of a side's Copper: a player trade, the other side of the two the party (a bot's too: its id names it).
            const auto tag_of = [&](const TradeSide& side) {
                aoc::storage::pg::MoneyTag tag{aoc::storage::pg::MoneyReason::PlayerTrade};
                for (const TradeSide& other : sides)
                    if (other.character_id != side.character_id) {
                        tag.kind = aoc::storage::pg::PartyKind::Character;
                        tag.party = other.character_id;
                    }
                return tag;
            };
            auto together = aoc::items::PostgresInventoryRepository::SavedTogether::Stale;
            // The ledger's tag: what the trade was and which received instance was made from which given one.
            aoc::storage::pg::ItemTag tag{aoc::storage::pg::ItemReason::PlayerTrade};
            for (const TradeSide* side : stored_sides) tag.from.insert(side->from.begin(), side->from.end());
            try {
                inventory.with_reason(std::move(tag), [&] {
                    together = inventory.save_together(std::move(owners), [&](aoc::storage::pg::Session& session) {
                        for (size_t i = 0; i < stored_sides.size(); ++i)
                            if (stored_sides[i]->copper != 0)   // economy.adjust by 0 would write a row of 0 for a currency the character never held
                                balance[i] = aoc::storage::pg::WalletStore::adjust(session, stored_sides[i]->character_id, kCopper, stored_sides[i]->copper, tag_of(*stored_sides[i]));
                        if (also) also(session);
                    });
                });
            } catch (const std::exception& failure) {
                const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure);
                if (database && database->is(aoc::storage::pg::kInsufficientFunds)) {
                    spdlog::warn("[PlayerTrade] The trade was not stored: a purse cannot pay it (AR001): {}", failure.what());
                    return TradeStored::NoFunds;
                }
                if (nothing_committed(failure)) {
                    spdlog::warn("[PlayerTrade] The trade was not stored: {}", failure.what());
                    return TradeStored::Failed;
                }
                // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the database is read again, here and once, and what it holds decides (launch_vehicle's rule): a staged inventory that is as the
                // trade would have left it is the proof that it landed, one still at the revision it was staged from the proof that it did not, and the wallets decide only when no inventory does (reread_trade). A trade that landed
                // is Done -- each wallet that moved takes its stored balance, one that cannot be read is held as not read, and the bot's half follows below, as after any commit --: Failed over it would leave a bot's half unapplied, and
                // with it a player's item destroyed and its payment minted, or a bot's item duplicated. In every other case memory takes what the database holds -- a cache left as it was over a trade that did commit would answer the
                // next load with the old items, and the purse would show the old balance, until a save met AR002 -- and the answer is Failed. The inventories' caches already took the database's rows in that re-read
                // (reread_trade resyncs each staged one), so the loop below reads the wallets only.
                spdlog::warn("[PlayerTrade] The trade: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", failure.what());
                const TradeReread reread = reread_trade(inventory, stored_sides, balance);
                if (reread != TradeReread::Landed) {
                    for (const TradeSide* side : stored_sides) {
                        // The wallet's bit goes first: a read that fails then leaves the purse held as not read (its writers refuse until the next login), not the old balance marked as read.
                        restored_[side->character_id] &= ~static_cast<unsigned>(kRestoredWallet);
                        restore_wallet(side->character_id);
                        if (!was_restored(side->character_id, kRestoredWallet)) hold_wallet_as_not_read(side->character_id);
                    }
                    if (reread == TradeReread::Undecided) {
                        std::string owed;
                        for (const TradeSide* bot : bot_sides) owed += (owed.empty() ? "" : ", ") + bot->character_id;
                        spdlog::error("[PlayerTrade] The trade could not be decided from the database: it is answered Failed and memory takes what the database holds{}",
                                      owed.empty() ? std::string() : "; the half of " + owed + " in it was not applied and may be owed");
                    }
                    return TradeStored::Failed;
                }
                together = aoc::items::PostgresInventoryRepository::SavedTogether::Committed;
            }
            if (together == aoc::items::PostgresInventoryRepository::SavedTogether::Stale) {
                spdlog::warn("[PlayerTrade] The trade was not stored: an inventory was saved by another writer since it was read (AR002); the inventories were read again");
                return TradeStored::Stale;
            }
            // Committed: each wallet takes the balance the database returned (the inventories' caches took theirs inside save_together), and only now. After a trade of unknown outcome that the re-read found landed it is the balance the
            // re-read read; a wallet that could not be read has none, and is held as not read.
            for (size_t i = 0; i < stored_sides.size(); ++i) {
                if (stored_sides[i]->copper == 0) continue;
                if (balance[i]) apply_adjusted(stored_sides[i]->character_id, kCopper, *balance[i]);
                else hold_wallet_as_not_read(stored_sides[i]->character_id);
            }
        }
        // The bots have no database: their half follows the commit of the others, or stands alone when no side is persistent.
        for (size_t i = 0; i < bot_sides.size(); ++i) {
            const TradeSide& side = *bot_sides[i];
            if (side.inventory) bots.save(side.inventory->snapshot);
            if (side.copper != 0) apply_adjusted(side.character_id, kCopper, static_cast<int64_t>(bot_balance[i]));
        }
        return TradeStored::Done;
}

namespace {

// Where a part of a stored trade stands when the database is read again after a transaction of unknown outcome: as the trade would have left it, as it was before it, or as neither.
enum class PartStanding { After, Before, Neither };

// How many parts of a kind stand each way.
struct PartCount {
    size_t after = 0, before = 0, neither = 0;
    void add(PartStanding standing) {
        if (standing == PartStanding::After) ++after;
        else if (standing == PartStanding::Before) ++before;
        else ++neither;
    }
};

// An inventory against the one the trade staged for it. After: the stored one IS the staged one, at the revision the save gives -- item.replace_inventory writes the header with revision + 1 (schema.h:4718-4727) -- and a received
// item is in it under a new instance id, which no other write can have stored, or in the equal stack it joined; no id changes owner (docs/player-trade.md:3078-3080). Before: the stored revision is still the one the staged inventory was
// derived from, so no save has touched it since. Neither: anything else, no stored inventory at all, and a staged inventory that named no revision (it is stored without the comparison, so what it leaves cannot be told from what stood).
PartStanding inventory_standing(const std::optional<aoc::items::InventorySnapshot>& stored, const aoc::items::StagedInventory& staged) {
    if (!stored || !staged.loaded_revision) return PartStanding::Neither;
    aoc::items::InventorySnapshot after = staged.snapshot;
    after.revision = *staged.loaded_revision + 1;
    if (*stored == after) return PartStanding::After;
    return stored->revision == *staged.loaded_revision ? PartStanding::Before : PartStanding::Neither;
}

// A purse against the change the trade makes to it. `held` is the purse in memory, which is what the database held before the trade (every writer adopts what it stored), and `delta` the trade's change to it, not 0. The sum is
// the unsigned one on purpose: a balance below zero, or past what a wallet's bigint holds, comes out as a number that no stored balance (at most INT64_MAX) is, so it is never After.
PartStanding purse_standing(uint64_t stored, uint64_t held, int64_t delta) {
    if (stored == held + static_cast<uint64_t>(delta)) return PartStanding::After;
    return stored == held ? PartStanding::Before : PartStanding::Neither;
}

}  // namespace

CharacterPersistence::TradeReread CharacterPersistence::reread_trade(aoc::items::PostgresInventoryRepository& inventory, const std::vector<const TradeSide*>& stored_sides,
                                                                     std::vector<std::optional<int64_t>>& balance) {
        // The inventories are read first, and one of them decides alone, as the vehicle's row does in launch_vehicle. An inventory as the trade would have left it -- the revision only this transaction's save gives, the
        // received items under new instance ids (or in the equal stack they joined) -- is the proof that the COMMIT landed; one still at the revision it was staged from is the proof that it did not. A purse is compared with the purse
        // in memory, which a drift, or a write between the COMMIT and this reading, can turn into any number, so the purses decide only when no inventory does. Nothing in memory moves here but the inventories' caches, which the cache's
        // own resync makes the database's whatever comes of the rest.
        PartCount inventories, purses;
        for (const TradeSide* side : stored_sides) {
            if (!side->inventory) continue;
            try {
                inventory.resync(side->character_id);
                inventories.add(inventory_standing(inventory.load(side->character_id), *side->inventory));
            } catch (const std::exception& unread) {
                inventories.add(PartStanding::Neither);
                spdlog::error("[PlayerTrade] The trade of unknown outcome: {} cannot be read again ({})", side->character_id, unread.what());
            }
        }
        // Each purse of a side whose Copper moved (one that did not has no part in this, and no row of 0 was written for it), as the database holds it: `balance[i]` for the caller to adopt, or none when it cannot be read.
        const auto read_purses = [&] {
            for (size_t i = 0; i < stored_sides.size(); ++i) {
                const TradeSide& side = *stored_sides[i];
                if (side.copper == 0) continue;
                try {
                    const auto wallet = wallets_.load(side.character_id);
                    const auto entry = wallet.find(kCopper);
                    balance[i] = static_cast<int64_t>(entry == wallet.end() ? uint64_t{0} : entry->second);
                } catch (const std::exception& unread) {
                    balance[i].reset();
                    spdlog::error("[PlayerTrade] The trade of unknown outcome: {} cannot be read again ({})", side.character_id, unread.what());
                }
            }
        };
        const auto undecided = [&] {
            spdlog::warn("[PlayerTrade] The trade was read again: the database holds {} parts of it as the trade made them, {} as they were and {} as neither (or could not be read), so whether it happened stays unknown",
                         inventories.after + purses.after, inventories.before + purses.before, inventories.neither + purses.neither);
            return TradeReread::Undecided;
        };
        if (inventories.after > 0 && inventories.before > 0) {
            spdlog::error("[PlayerTrade] The trade of unknown outcome: {} inventories are as the trade made them and {} as they were, which one transaction cannot leave", inventories.after, inventories.before);
            return undecided();
        }
        if (inventories.after > 0) {
            read_purses();   // the trade landed: each purse that moved takes its stored balance, not compared with anything
            spdlog::warn("[PlayerTrade] The trade was read again: the database holds {} of its inventories as the trade made them, so the trade happened", inventories.after);
            return TradeReread::Landed;
        }
        if (inventories.before > 0) {
            spdlog::warn("[PlayerTrade] The trade was read again: the database holds {} of its inventories as they were, so the trade did not happen", inventories.before);
            return TradeReread::DidNotLand;
        }
        // No inventory decides (none is staged, or none can be told: unreadable, moved on, staged without a revision): the purses do, each against the purse in memory.
        read_purses();
        for (size_t i = 0; i < stored_sides.size(); ++i)
            if (stored_sides[i]->copper != 0)
                purses.add(balance[i] ? purse_standing(static_cast<uint64_t>(*balance[i]), copper(stored_sides[i]->character_id), stored_sides[i]->copper) : PartStanding::Neither);
        if (purses.neither == 0 && purses.before == 0 && purses.after > 0) {
            spdlog::warn("[PlayerTrade] The trade was read again: the database holds {} of its wallets as the trade made them, so the trade happened", purses.after);
            return TradeReread::Landed;
        }
        // Nothing was stored when no inventory is staged and no Copper moved; an inventory that could not be told leaves that open.
        if (purses.neither == 0 && purses.after == 0 && (purses.before > 0 || inventories.neither == 0)) {
            spdlog::warn("[PlayerTrade] The trade was read again: the database holds {} of its wallets as they were, so the trade did not happen", purses.before);
            return TradeReread::DidNotLand;
        }
        return undecided();
}

void CharacterPersistence::restore_vehicles(const std::string& character_id) {
        vehicles_.erase(character_id);  // a failed read leaves no list, not the one of an earlier session
        guard("[Caravan] Cannot read the stabled vehicles of", character_id, [&] {
            auto held = vehicle_store_.load(character_id);
            size_t crates = 0;
            for (const auto& vehicle : held) crates += vehicle.crates.held();
            if (!held.empty())
                spdlog::info("[Caravan] {} keeps {} stabled vehicle{}{}", character_id, held.size(), held.size() == 1 ? "" : "s",
                             crates ? fmt::format(", {} crate{} in their stores", crates, crates == 1 ? "" : "s") : std::string());
            vehicles_[character_id] = std::move(held);
            restored_[character_id] |= kRestoredVehicles;
        });
}

bool CharacterPersistence::reread_vehicles(const std::string& character_id) {
        restore_vehicles(character_id);
        return was_restored(character_id, kRestoredVehicles);
}

CharacterPersistence::VehicleSale CharacterPersistence::purchase_vehicle(const std::string& character_id,
                                                                         const aoc::net::StabledVehicle& vehicle,
                                                                         uint64_t currency, int64_t price,
                                                                         const std::function<void(aoc::storage::pg::Session&)>& rows) {
        if (!was_restored(character_id, kRestoredVehicles) || !was_restored(character_id, kRestoredWallet)) {
            never_restored("[Caravan]", character_id, "refusing to sell it a vehicle");
            return VehicleSale::Failed;
        }
        if (!characters_.find(character_id)) return VehicleSale::Failed;
        int64_t balance = 0;
        try {
            balance = vehicle_store_.purchase(character_id, vehicle, currency, price, rows);
        } catch (const std::exception& failure) {
            const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure);
            const bool no_funds = database && database->is(aoc::storage::pg::kInsufficientFunds);
            if (no_funds || nothing_committed(failure)) {
                spdlog::warn("[Caravan] The purchase of vehicle {} for {} was not stored: {}", vehicle.guid, character_id, failure.what());
                return no_funds ? VehicleSale::NoFunds : VehicleSale::Failed;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed -- the vehicle and the debit are one transaction --, so the vehicle's row and the wallet are read again, here and once, and memory
            // takes what the database holds: a row that is there is a vehicle that was bought, with its price taken, and the list and the purse say so; one that is not is a purchase that did not happen (the weakness of
            // the reviewer review CR4a's finding 1, which the review CR4b did not audit here).
            spdlog::warn("[Caravan] The purchase of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle.guid, character_id, failure.what());
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle.guid);
                if (!stored) {
                    spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database does not hold it, so the purchase did not happen", vehicle.guid, character_id);
                    return VehicleSale::Failed;
                }
                // The price went with the transaction: the wallet takes the stored balance (read before anything of memory changes, so that a read that fails leaves memory as it was).
                const auto wallet = wallets_.load(character_id);
                const auto entry = wallet.find(currency);
                const auto stored_balance = entry == wallet.end() ? uint64_t{0} : entry->second;
                apply_adjusted(character_id, currency, static_cast<int64_t>(stored_balance));
                if (auto* now = find_vehicle(character_id, vehicle.guid)) *now = *stored;
                else vehicles_[character_id].push_back(*stored);
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database holds it, so the purchase happened", vehicle.guid, character_id);
                return VehicleSale::Done;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The purchase of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle.guid, character_id,
                              reread.what());
                return VehicleSale::Failed;
            }
        }
        // Committed: the wallet takes the stored balance and the list the vehicle, in that order and only now.
        apply_adjusted(character_id, currency, balance);
        vehicles_[character_id].push_back(vehicle);
        return VehicleSale::Done;
}

bool CharacterPersistence::add_active_vehicle(const std::string& character_id, const aoc::net::StabledVehicle& vehicle) {
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to store a wagon for it");
            return false;
        }
        if (!characters_.find(character_id)) return false;
        try {
            vehicle_store_.add_active(character_id, vehicle);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                spdlog::warn("[Caravan] The wagon of vehicle {} for {} was not stored: {}", vehicle.guid, character_id, failure.what());
                return false;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the vehicle's row is read again, here and once, and memory takes what the database holds -- a row that is there is a wagon
            // that is stored, and it stands; a row that is not is a wagon that is not made (the reviewer review CR4a of the caravans, finding 1).
            spdlog::warn("[Caravan] The wagon of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle.guid, character_id, failure.what());
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle.guid);
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database {}, so the wagon's row was {}", vehicle.guid, character_id, stored ? "holds it" : "does not hold it",
                             stored ? "stored" : "not stored");
                if (!stored) return false;
                auto& list = vehicles_[character_id];
                if (auto* now = find_vehicle(character_id, vehicle.guid)) *now = *stored;
                else list.push_back(*stored);
                return true;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The wagon of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle.guid,
                              character_id, reread.what());
                return false;
            }
        }
        // Committed: the list takes the vehicle now and not before.
        vehicles_[character_id].push_back(vehicle);
        return true;
}

CharacterPersistence::VehicleLaunch CharacterPersistence::launch_vehicle(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id,
                                                                         const std::string& vehicle_guid, uint64_t currency, int64_t price,
                                                                         const std::string& deploy_item_id, const std::function<void()>& goods) {
        if (!was_restored(character_id, kRestoredVehicles) || !was_restored(character_id, kRestoredWallet)) {
            never_restored("[Caravan]", character_id, "refusing to launch one of its vehicles");
            return VehicleLaunch::Failed;
        }
        if (!characters_.find(character_id)) return VehicleLaunch::Failed;
        if (price <= 0 || deploy_item_id.empty()) {
            spdlog::warn("[Caravan] The launch of vehicle {} for {} needs a fee and the deploy item's id; not launched", vehicle_guid, character_id);
            return VehicleLaunch::Failed;
        }
        // The list read at login is the character's truth about which vehicles are its own and Stabled; the row's compare-and-set below is the database's.
        aoc::net::StabledVehicle* vehicle = nullptr;
        if (const auto held = vehicles_.find(character_id); held != vehicles_.end())
            for (auto& candidate : held->second)
                if (candidate.guid == vehicle_guid) vehicle = &candidate;
        if (!vehicle || vehicle->state != aoc::net::StabledVehicle::kStabled) {
            spdlog::warn("[Caravan] Vehicle {} is not one of {}'s Stabled vehicles; not launched", vehicle_guid, character_id);
            return VehicleLaunch::Failed;
        }
        try {
            store_with_money(inventory, character_id, std::vector<MoneyChange>{{currency, -price, {aoc::storage::pg::MoneyReason::VehicleLaunch}}}, goods, [&](aoc::storage::pg::Session& session) {
                aoc::storage::pg::StabledVehicleStore::set_state(session, character_id, vehicle_guid, aoc::net::StabledVehicle::kStabled,
                                                                 aoc::net::StabledVehicle::kWaitingDeploy, deploy_item_id);
            });
        } catch (const std::exception& failure) {
            const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure);
            const bool no_funds = database && database->is(aoc::storage::pg::kInsufficientFunds);
            if (no_funds || nothing_committed(failure)) {
                spdlog::warn("[Caravan] The launch of vehicle {} for {} was not stored: {}", vehicle_guid, character_id, failure.what());
                return no_funds ? VehicleLaunch::NoFunds : VehicleLaunch::Failed;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the inventory's cache (the cache's own resync, as AR002 makes it) and the vehicle's row are read again, here and once, and
            // memory takes what the database holds: a row that is WaitingDeploy with THIS deploy item is a launch that happened, with its fee taken and its item granted (the reviewer review CR4a of the caravans, finding 1).
            spdlog::warn("[Caravan] The launch of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle_guid, character_id,
                         failure.what());
            inventory.resync(character_id);
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                if (!stored) {
                    // The vehicle is not the character's any more (deleted behind this transaction's back): memory lets go of it.
                    let_go_of_vehicle(character_id, vehicle_guid);
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return VehicleLaunch::Failed;
                }
                const bool launched = stored->state == aoc::net::StabledVehicle::kWaitingDeploy && stored->deploy_item == deploy_item_id;
                // The fee went with the transaction: the wallet takes the stored balance (read before anything of memory changes, so that a read that fails leaves memory as it was).
                std::optional<uint64_t> balance;
                if (launched) {
                    const auto wallet = wallets_.load(character_id);
                    const auto entry = wallet.find(currency);
                    balance = entry == wallet.end() ? 0 : entry->second;
                }
                *vehicle = *stored;
                if (balance) characters_.set_currency(character_id, currency, *balance);
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says it is in state {}, so the launch {}", vehicle_guid, character_id, static_cast<unsigned>(stored->state),
                             launched ? "happened" : "did not happen");
                return launched ? VehicleLaunch::Done : VehicleLaunch::Failed;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The launch of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle_guid,
                              character_id, reread.what());
                return VehicleLaunch::Failed;
            }
        }
        // Committed: `store_with_money` has made the wallet adopt the stored balance; the list takes the vehicle's new state now and not before.
        vehicle->state = aoc::net::StabledVehicle::kWaitingDeploy;
        vehicle->deploy_item = deploy_item_id;
        return VehicleLaunch::Done;
}

bool CharacterPersistence::place_vehicle(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id, const std::string& vehicle_guid,
                                         const std::string& deploy_item_id, const aoc::net::DeployedAt& at, const std::function<void()>& goods) {
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to place one of its vehicles");
            return false;
        }
        if (!characters_.find(character_id)) return false;
        if (deploy_item_id.empty()) {
            spdlog::warn("[Caravan] The placement of vehicle {} for {} needs the deploy item's id; not placed", vehicle_guid, character_id);
            return false;
        }
        // The list read at login is the character's truth about which vehicles are its own and wait for THIS item; the row's compare-and-set below is the database's.
        aoc::net::StabledVehicle* vehicle = nullptr;
        if (const auto held = vehicles_.find(character_id); held != vehicles_.end())
            for (auto& candidate : held->second)
                if (candidate.guid == vehicle_guid) vehicle = &candidate;
        if (!vehicle || !vehicle->awaits_placement() || vehicle->deploy_item != deploy_item_id) {
            spdlog::warn("[Caravan] Vehicle {} is not one of {}'s that wait to be placed with the item {}; not placed", vehicle_guid, character_id, deploy_item_id);
            return false;
        }
        try {
            inventory.with_companion(
                [&](aoc::storage::pg::Session& session) { aoc::storage::pg::StabledVehicleStore::place(session, character_id, vehicle_guid, deploy_item_id, at); }, goods);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                spdlog::warn("[Caravan] The placement of vehicle {} for {} was not stored: {}", vehicle_guid, character_id, failure.what());
                return false;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the inventory's cache (the cache's own resync, as AR002 makes it) and the vehicle's row are read again, here and once, and
            // memory takes what the database holds: a row that is placed is a placement that happened -- the item is out of the backpack, the caller goes on and its pile stands -- and one that still waits for its item is
            // one that did not (the reviewer review CR4a of the caravans, finding 1).
            spdlog::warn("[Caravan] The placement of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle_guid, character_id,
                         failure.what());
            inventory.resync(character_id);
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                if (!stored) {
                    // The vehicle is not the character's any more (deleted behind this transaction's back): memory lets go of it.
                    let_go_of_vehicle(character_id, vehicle_guid);
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return false;
                }
                const bool placed = stored->state == aoc::net::StabledVehicle::kWaitingDeploy && stored->deploy_item.empty() && stored->placed.has_value();
                *vehicle = *stored;
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says it {}, so the placement {}", vehicle_guid, character_id, placed ? "is placed" : "is not placed",
                             placed ? "happened" : "did not happen");
                return placed;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The placement of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle_guid,
                              character_id, reread.what());
                return false;
            }
        }
        // Committed: the item is out of the backpack and the row says where the deployable stands; the list says so now and not before.
        vehicle->deploy_item.clear();
        vehicle->placed = at;
        return true;
}

bool CharacterPersistence::summon_empty_vehicle(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id, const std::string& vehicle_guid,
                                                const aoc::net::DeployedAt& at, const std::function<void()>& goods) {
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to summon one of its empty vehicles");
            return false;
        }
        if (!characters_.find(character_id)) return false;
        aoc::net::StabledVehicle* vehicle = nullptr;
        if (const auto held = vehicles_.find(character_id); held != vehicles_.end()) {
            for (auto& candidate : held->second) {
                if (candidate.type == aoc::net::StabledVehicle::kCaravan &&
                    (candidate.state == aoc::net::StabledVehicle::kActive ||
                     (candidate.state == aoc::net::StabledVehicle::kWaitingDeploy && candidate.placed.has_value()))) {
                    spdlog::warn("[Caravan] Character {} already has caravan {} in the world; refusing to summon {}", character_id, candidate.guid, vehicle_guid);
                    return false;
                }
                if (candidate.guid == vehicle_guid) vehicle = &candidate;
            }
        }
        if (!vehicle || vehicle->type != aoc::net::StabledVehicle::kCaravan || vehicle->state != aoc::net::StabledVehicle::kStabled || !vehicle->deploy_item.empty() ||
            vehicle->placed.has_value() || vehicle->crates.held() != 0) {
            spdlog::warn("[Caravan] Vehicle {} is not an empty stabled caravan of {}; not summoned", vehicle_guid, character_id);
            return false;
        }
        try {
            inventory.with_companion(
                [&](aoc::storage::pg::Session& session) { aoc::storage::pg::StabledVehicleStore::place_summoned_empty(session, character_id, vehicle_guid, at); }, goods);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                spdlog::warn("[Caravan] The beacon summon of vehicle {} for {} was not stored: {}", vehicle_guid, character_id, failure.what());
                return false;
            }
            spdlog::warn("[Caravan] The beacon summon of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read",
                         vehicle_guid, character_id, failure.what());
            inventory.resync(character_id);
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                if (!stored) {
                    let_go_of_vehicle(character_id, vehicle_guid);
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return false;
                }
                const bool placed = stored->state == aoc::net::StabledVehicle::kWaitingDeploy && stored->deploy_item.empty() && stored->placed.has_value();
                *vehicle = *stored;
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says it {}, so the beacon summon {}", vehicle_guid, character_id,
                             placed ? "is placed" : "is not placed", placed ? "happened" : "did not happen");
                return placed;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The beacon summon of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login",
                              vehicle_guid, character_id, reread.what());
                return false;
            }
        }
        vehicle->state = aoc::net::StabledVehicle::kWaitingDeploy;
        vehicle->deploy_item.clear();
        vehicle->placed = at;
        return true;
}

bool CharacterPersistence::install_vehicle_part(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id, const std::string& vehicle_guid,
                                                const std::vector<aoc::net::StabledPart>& parts, uint16_t width, uint16_t height, const std::string& installed_item_id,
                                                const std::function<void()>& goods) {
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to install a part on one of its vehicles");
            return false;
        }
        if (!characters_.find(character_id)) return false;
        auto* vehicle = find_vehicle(character_id, vehicle_guid);
        if (!vehicle || vehicle->type != aoc::net::StabledVehicle::kCaravan || vehicle->state != aoc::net::StabledVehicle::kStabled) {
            spdlog::warn("[Caravan] Vehicle {} is not a stabled caravan of {}; part not installed", vehicle_guid, character_id);
            return false;
        }
        const size_t max_slots = static_cast<size_t>(width) * static_cast<size_t>(height);
        for (size_t slot = max_slots; slot < vehicle->crates.slots.size(); ++slot) {
            if (vehicle->crates.slots[slot]) {
                spdlog::warn("[Caravan] Vehicle {} of {} holds a crate in slot {} >= {}; part not installed", vehicle_guid, character_id, slot, max_slots);
                return false;
            }
        }
        try {
            inventory.with_companion(
                [&](aoc::storage::pg::Session& session) { aoc::storage::pg::StabledVehicleStore::replace_parts(session, character_id, vehicle_guid, parts, max_slots); }, goods);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                spdlog::warn("[Caravan] Installing part {} on vehicle {} for {} was not stored: {}", installed_item_id, vehicle_guid, character_id, failure.what());
                return false;
            }
            spdlog::warn("[Caravan] Installing part {} on vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read",
                         installed_item_id, vehicle_guid, character_id, failure.what());
            inventory.resync(character_id);
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                if (!stored) {
                    let_go_of_vehicle(character_id, vehicle_guid);
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return false;
                }
                const bool landed = std::any_of(stored->parts.begin(), stored->parts.end(),
                                                [&](const aoc::net::StabledPart& part) { return !part.base && part.item.id == installed_item_id; });
                *vehicle = *stored;
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says part {} {}, so the install {}", vehicle_guid, character_id, installed_item_id,
                             landed ? "is installed" : "is not installed", landed ? "happened" : "did not happen");
                return landed;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] Installing part {} on vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login",
                              installed_item_id, vehicle_guid, character_id, reread.what());
                return false;
            }
        }
        vehicle->parts = parts;
        (void)aoc::net::resize_crate_store(vehicle->crates, width, height);
        return true;
}

bool CharacterPersistence::activate_vehicle(const std::string& character_id, const std::string& vehicle_guid, const aoc::net::ParkedAt& at) {
        try {
            vehicle_store_.activate(character_id, vehicle_guid, at);
        } catch (const std::exception& failure) {
            spdlog::warn("[Caravan] The birth of vehicle {} for {} was not stored: {}", vehicle_guid, character_id, failure.what());
            return false;
        }
        // Committed. A character the server has read the vehicles of this session sees its vehicle Active; any other reads the row at its next login.
        if (const auto held = vehicles_.find(character_id); held != vehicles_.end())
            for (auto& vehicle : held->second)
                if (vehicle.guid == vehicle_guid) {
                    vehicle.state = aoc::net::StabledVehicle::kActive;
                    vehicle.deploy_item.clear();
                    vehicle.placed.reset();
                    vehicle.parked = at;
                }
        return true;
}

bool CharacterPersistence::park_vehicle(const std::string& vehicle_guid, const aoc::net::ParkedAt& at) {
        bool stored = false;
        try {
            stored = vehicle_store_.park(vehicle_guid, at);
        } catch (const std::exception& failure) {
            spdlog::warn("[Caravan] The place of vehicle {} was not stored: {}", vehicle_guid, failure.what());
            return false;
        }
        if (!stored) return false;
        for (auto& [character_id, held] : vehicles_)
            for (auto& vehicle : held)
                if (vehicle.guid == vehicle_guid && vehicle.state == aoc::net::StabledVehicle::kActive) vehicle.parked = at;
        return true;
}

bool CharacterPersistence::delete_vehicle(const std::string& vehicle_guid, bool* refused) {
        bool removed = false;
        try {
            removed = vehicle_store_.remove(vehicle_guid);
        } catch (const std::exception& failure) {
            spdlog::warn("[Caravan] Vehicle {} was not deleted: {}", vehicle_guid, failure.what());
            if (refused) *refused = true;
            return false;
        }
        for (auto& [character_id, held] : vehicles_)
            held.erase(std::remove_if(held.begin(), held.end(), [&](const aoc::net::StabledVehicle& vehicle) { return vehicle.guid == vehicle_guid; }), held.end());
        return removed;
}

aoc::net::CommitOutcome CharacterPersistence::turn_in_vehicle(const std::string& character_id, const std::string& vehicle_guid, uint64_t node, uint32_t limit,
                                                              const std::function<void(aoc::storage::pg::Session&)>& rows) {
        return store_stabled_vehicle(character_id, vehicle_guid, node, "turn-in", [&] {
            vehicle_store_.turn_in(character_id, vehicle_guid, node, limit, rows);
        });
}

aoc::net::CommitOutcome CharacterPersistence::restable_vehicle_after_logout(const std::string& character_id, const std::string& vehicle_guid, uint64_t home_node) {
        return store_stabled_vehicle(character_id, vehicle_guid, home_node, "logout restabling", [&] {
            vehicle_store_.restable_after_logout(character_id, vehicle_guid, home_node);
        });
}

aoc::net::CommitOutcome CharacterPersistence::store_stabled_vehicle(const std::string& character_id, const std::string& vehicle_guid, uint64_t node,
                                                                   const char* operation, const std::function<void()>& write) {
        aoc::net::CommitOutcome out;
        try {
            write();
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                out.why = failure.what();
                spdlog::warn("[Caravan] The {} of vehicle {} for {} at node {:#x} was not stored: {}", operation, vehicle_guid, character_id, node, failure.what());
                return out;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the vehicle's row is read again, here and once, and memory takes what the database holds -- a wagon that was turned in is
            // never stabled in the database and standing Active in the list, nor the other way round.
            spdlog::warn("[Caravan] The {} of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", operation, vehicle_guid, character_id, failure.what());
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                out.healed = true;
                if (!stored) {
                    // The vehicle is not the character's any more (deleted behind this transaction's back): memory lets go of it.
                    let_go_of_vehicle(character_id, vehicle_guid);
                    out.why = "the vehicle is gone from the database";
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return out;
                }
                if (auto* now = find_vehicle(character_id, vehicle_guid)) *now = *stored;
                out.done = stored->state == aoc::net::StabledVehicle::kStabled && stored->stabled_node == node;
                if (!out.done) out.why = failure.what();
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says it is in state {} at node {:#x}, so the {} {}", vehicle_guid, character_id, static_cast<unsigned>(stored->state),
                             stored->stabled_node, operation, out.done ? "happened" : "did not happen");
                return out;
            } catch (const std::exception& reread) {
                // The database cannot be read either, so what memory holds may be wrong in either direction: it holds nothing, and this character's vehicles read as not read this session -- every later write is
                // refused -- until the next login's restore reads them again.
                hold_vehicles_as_not_read(character_id);
                out.unresolved = true;   // neither done nor refused: the row may be Stabled already, and nothing here can say (the reviewer review CR4b)
                out.why = std::string("the outcome is unknown and the database could not be read again: ") + reread.what();
                spdlog::error("[Caravan] The {} of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", operation, vehicle_guid, character_id,
                              reread.what());
                return out;
            }
        }
        // Committed: memory follows -- Stabled at the node, no place in the world -- and not before. A character the server holds no list of reads the row at its next login.
        if (auto* now = find_vehicle(character_id, vehicle_guid)) {
            now->state = aoc::net::StabledVehicle::kStabled;
            now->stabled_node = node;
            now->parked.reset();
            now->placed.reset();
            now->deploy_item.clear();
        }
        out.done = true;
        return out;
}

aoc::net::CommitOutcome CharacterPersistence::destroy_vehicle(const std::string& character_id, const std::string& vehicle_guid, const std::function<void(aoc::storage::pg::Session&)>& rows) {
        aoc::net::CommitOutcome out;
        try {
            vehicle_store_.destroy(character_id, vehicle_guid, rows);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                out.why = failure.what();
                // Only the store's own refusal is a DEFINITE one (`CommitOutcome::refused`): the row is not the character's, not a caravan, not Active. A rollback by the server -- a deadlock, a full disk, any other
                // SQLSTATE -- stored nothing too, but says nothing about the row, and the same destruction may commit the next time.
                out.refused = dynamic_cast<const aoc::storage::pg::VehicleWriteRefused*>(&failure) != nullptr;
                spdlog::warn("[Caravan] The destruction of vehicle {} of {} was not stored ({}): {}", vehicle_guid, character_id, out.refused ? "refused by the store" : "rolled back", failure.what());
                return out;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the vehicle's row is read again, here and once, and memory takes what the database holds -- a wagon that was destroyed is never
            // Destroyed in the database and standing Active in the list, nor the other way round.
            spdlog::warn("[Caravan] The destruction of vehicle {} of {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle_guid, character_id, failure.what());
            try {
                const auto stored = vehicle_store_.load_vehicle(character_id, vehicle_guid);
                out.healed = true;
                if (!stored) {
                    // The vehicle is not the character's any more (deleted behind this transaction's back, its crates with it): memory lets go of it.
                    let_go_of_vehicle(character_id, vehicle_guid);
                    out.why = "the vehicle is gone from the database";
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return out;
                }
                if (auto* now = find_vehicle(character_id, vehicle_guid)) *now = *stored;
                out.done = stored->state == aoc::net::StabledVehicle::kDestroyed;
                if (!out.done) out.why = failure.what();
                spdlog::warn("[Caravan] The vehicle {} of {} was read again: the database says it is in state {} holding {} crate(s), so the destruction {}", vehicle_guid, character_id, static_cast<unsigned>(stored->state),
                             stored->crates.held(), out.done ? "happened" : "did not happen");
                return out;
            } catch (const std::exception& reread) {
                // The database cannot be read either, so what memory holds may be wrong in either direction: it holds nothing, and this character's vehicles read as not read this session -- every later write is
                // refused -- until the next login's restore reads them again.
                hold_vehicles_as_not_read(character_id);
                out.unresolved = true;   // neither done nor refused: the row may be Destroyed already, and nothing here can say
                out.why = std::string("the outcome is unknown and the database could not be read again: ") + reread.what();
                spdlog::error("[Caravan] The destruction of vehicle {} of {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle_guid, character_id,
                              reread.what());
                return out;
            }
        }
        // Committed: memory follows -- Destroyed, no place in the world, an empty store -- and not before. A character the server holds no list of reads the row at its next login.
        if (auto* now = find_vehicle(character_id, vehicle_guid)) {
            now->state = aoc::net::StabledVehicle::kDestroyed;
            now->parked.reset();
            now->placed.reset();
            now->deploy_item.clear();
            now->crates = aoc::net::empty_crate_store(now->template_id);
        }
        out.done = true;
        return out;
}

std::optional<std::vector<aoc::net::StabledVehicle>> CharacterPersistence::reset_vehicles(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id,
                                                                                          const std::vector<std::string>& guids, const std::function<void()>& goods) {
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to reset its vehicles");
            return std::nullopt;
        }
        if (!characters_.find(character_id)) return std::nullopt;
        std::vector<aoc::storage::pg::StabledVehicleStore::Removed> removed;
        try {
            if (goods)
                inventory.with_companion(
                    [&](aoc::storage::pg::Session& session) { removed = aoc::storage::pg::StabledVehicleStore::remove_in_the_world(session, character_id, guids); }, goods);
            else
                removed = vehicle_store_.remove_in_the_world(character_id, guids);
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                spdlog::warn("[Caravan] The reset of the vehicles of {} was not stored: {}", character_id, failure.what());
                return std::nullopt;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so the inventory's cache (when deploy items were taken: the cache's own resync, as AR002 makes it) and the character's vehicles
            // are read again, here and once. The named vehicles that memory holds and the database no longer has ARE the deleted ones -- a reset that did not commit leaves every one of them there --, and memory
            // lets go of exactly those; the caller tears their wagons and piles down from the answer, as it does after a commit it saw (the reviewer review CR4a of the caravans, finding 1).
            spdlog::warn("[Caravan] The reset of the vehicles of {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", character_id, failure.what());
            if (goods) inventory.resync(character_id);
            try {
                const auto stored = vehicle_store_.load(character_id);
                std::vector<aoc::net::StabledVehicle> deleted;
                if (const auto held = vehicles_.find(character_id); held != vehicles_.end())
                    for (const auto& guid : guids) {
                        const auto it = std::find_if(held->second.begin(), held->second.end(), [&](const aoc::net::StabledVehicle& vehicle) { return vehicle.guid == guid; });
                        if (it == held->second.end()) continue;
                        if (std::any_of(stored.begin(), stored.end(), [&](const aoc::net::StabledVehicle& vehicle) { return vehicle.guid == guid; })) continue;
                        deleted.push_back(*it);
                        held->second.erase(it);
                    }
                spdlog::warn("[Caravan] The vehicles of {} were read again: {} of the {} named are no longer in the database, so the reset {}", character_id, deleted.size(), guids.size(),
                             deleted.empty() ? "did not happen" : "happened");
                if (deleted.empty()) return std::nullopt;
                return deleted;
            } catch (const std::exception& reread) {
                hold_vehicles_as_not_read(character_id);
                spdlog::error("[Caravan] The reset of the vehicles of {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", character_id,
                              reread.what());
                return std::nullopt;
            }
        }
        // Committed: the list lets go of what the database deleted, and of nothing else -- the vehicles as it held them, which the caller takes the world's share from.
        std::vector<aoc::net::StabledVehicle> deleted;
        const auto held = vehicles_.find(character_id);
        for (const auto& row : removed) {
            aoc::net::StabledVehicle gone;
            gone.guid = row.guid;
            gone.state = row.state;
            gone.deploy_item = row.deploy_item;   // a vehicle the list did not hold: what the row said
            if (held != vehicles_.end()) {
                const auto it = std::find_if(held->second.begin(), held->second.end(), [&](const aoc::net::StabledVehicle& vehicle) { return vehicle.guid == row.guid; });
                if (it != held->second.end()) {
                    gone = *it;
                    held->second.erase(it);
                }
            }
            deleted.push_back(std::move(gone));
        }
        return deleted;
}

aoc::net::StabledVehicle* CharacterPersistence::find_vehicle(const std::string& character_id, const std::string& vehicle_guid) {
        const auto held = vehicles_.find(character_id);
        if (held == vehicles_.end()) return nullptr;
        for (auto& vehicle : held->second)
            if (vehicle.guid == vehicle_guid) return &vehicle;
        return nullptr;
}

void CharacterPersistence::let_go_of_vehicle(const std::string& character_id, const std::string& vehicle_guid) {
        if (const auto list = vehicles_.find(character_id); list != vehicles_.end())
            list->second.erase(std::remove_if(list->second.begin(), list->second.end(), [&](const aoc::net::StabledVehicle& vehicle) { return vehicle.guid == vehicle_guid; }), list->second.end());
}

void CharacterPersistence::hold_vehicles_as_not_read(const std::string& character_id) {
        vehicles_.erase(character_id);
        restored_[character_id] &= ~static_cast<unsigned>(kRestoredVehicles);   // an entry for a character this process had not read as well: the gate is the character's, and `vehicles_held_as_not_read` says so
}

const aoc::net::CrateStore* CharacterPersistence::vehicle_crates(const std::string& character_id, const std::string& vehicle_guid) const {
        const auto held = vehicles_.find(character_id);
        if (held == vehicles_.end()) return nullptr;
        for (const auto& vehicle : held->second)
            if (vehicle.guid == vehicle_guid) return &vehicle.crates;
        return nullptr;
}

void CharacterPersistence::adopt_vehicle_crates(const std::string& character_id, const std::string& vehicle_guid,
                                               const aoc::net::CrateStore& after) {
        if (auto* held = find_vehicle(character_id, vehicle_guid)) held->crates = after;
}

void CharacterPersistence::mark_vehicle_crates_unread(const std::string& character_id) {
        hold_vehicles_as_not_read(character_id);
}

aoc::net::CommitOutcome CharacterPersistence::store_vehicle_crates_with_goods(aoc::items::PostgresInventoryRepository& inventory, const std::string& character_id,
                                                                              const std::string& vehicle_guid, const aoc::net::CrateStore& next,
                                                                              const std::function<void()>& goods) {
        if (!goods) {
            aoc::net::CommitOutcome refused;
            refused.why = "a crate moves with the inventory change that goes with it, and none was given";
            return refused;
        }
        // The vehicle's rows are the companion of the save that moves the crate: one transaction, and the registry refuses the instance in the inventory and the vehicle's rows at COMMIT.
        return store_vehicle_crates(character_id, vehicle_guid, next, [&] {
            inventory.with_companion(
                [&](aoc::storage::pg::Session& session) { aoc::storage::pg::StabledVehicleStore::write_crates(session, character_id, vehicle_guid, next); }, goods);
        }, &inventory);
}

aoc::net::CommitOutcome CharacterPersistence::store_vehicle_crates_with_rows(const std::string& character_id, const std::string& vehicle_guid, const aoc::net::CrateStore& next,
                                                                             const std::function<void(aoc::storage::pg::Session&)>& rows) {
        return store_vehicle_crates(character_id, vehicle_guid, next, [&] { vehicle_store_.save_crates(character_id, vehicle_guid, next, rows); }, nullptr);
}

aoc::net::CommitOutcome CharacterPersistence::store_vehicle_crates(const std::string& character_id, const std::string& vehicle_guid, const aoc::net::CrateStore& next,
                                                                   const std::function<void()>& run, aoc::items::PostgresInventoryRepository* inventory) {
        aoc::net::CommitOutcome out;
        if (!was_restored(character_id, kRestoredVehicles)) {
            never_restored("[Caravan]", character_id, "refusing to write over the crates of its vehicles");
            out.why = "the character's vehicles were not read this session";
            return out;
        }
        if (!characters_.find(character_id)) {
            out.why = "the character is not in the world";
            return out;
        }
        // The list read at login is the character's truth about which vehicles are its own and how big their stores are; the rows' own compare-and-set below is the database's.
        const aoc::net::StabledVehicle* held = find_vehicle(character_id, vehicle_guid);
        if (!held) {
            out.why = "vehicle " + vehicle_guid + " is not one of the character's";
            spdlog::warn("[Caravan] The crates of vehicle {} for {} were not stored: it is not one of the character's vehicles", vehicle_guid, character_id);
            return out;
        }
        if (next.width != held->crates.width || next.height != held->crates.height || next.slots.size() != held->crates.slots.size()) {
            out.why = "the store is not the grid of the vehicle's";
            spdlog::warn("[Caravan] The crates of vehicle {} for {} were not stored: the store handed in is {} x {} and the vehicle's is {} x {}", vehicle_guid, character_id, next.width, next.height,
                         held->crates.width, held->crates.height);
            return out;
        }
        try {
            run();
        } catch (const std::exception& failure) {
            if (nothing_committed(failure)) {
                out.why = failure.what();
                spdlog::warn("[Caravan] The crates of vehicle {} for {} were not stored: {}", vehicle_guid, character_id, failure.what());
                return out;
            }
            // THE OUTCOME IS UNKNOWN: the exception does not say whether the COMMIT landed, so memory is brought to what the database says, here and once -- the inventory through the cache's own resync (as AR002 makes
            // it), the vehicle's rows read again -- and the answer is what the database now holds: a crate is never in memory in one place and in the database in another (docs/persistence.md "The AR002 contract").
            spdlog::warn("[Caravan] The crates of vehicle {} for {}: the transaction ended with \"{}\", which does not say whether it committed -- outcome unknown, re-read", vehicle_guid, character_id,
                         failure.what());
            if (inventory) inventory->resync(character_id);
            try {
                const auto stored = vehicle_store_.load_crates(character_id, vehicle_guid);
                if (!stored) {
                    // The vehicle is not the character's any more (deleted behind this transaction's back): memory lets go of it.
                    let_go_of_vehicle(character_id, vehicle_guid);
                    out.healed = true;
                    out.why = "the vehicle is gone from the database";
                    spdlog::warn("[Caravan] The vehicle {} of {} is not in the database: the list lets go of it", vehicle_guid, character_id);
                    return out;
                }
                if (auto* now = find_vehicle(character_id, vehicle_guid)) now->crates = *stored;
                out.healed = true;
                out.done = same_places(*stored, next);
                if (!out.done) out.why = failure.what();
                spdlog::warn("[Caravan] The crates of vehicle {} for {} were read again: the database holds {} crate{} there, so the move {}", vehicle_guid, character_id, stored->held(),
                             stored->held() == 1 ? "" : "s", out.done ? "happened" : "did not happen");
                return out;
            } catch (const std::exception& reread) {
                // The database cannot be read either, so what memory holds may be wrong in either direction: it holds nothing, and this character's vehicles read as not read this session -- every later write is
                // refused -- until the next login's restore reads them again.
                hold_vehicles_as_not_read(character_id);
                out.unresolved = true;   // neither done nor refused: the move may have committed, and nothing here can say (the reviewer review CR4b)
                out.why = std::string("the outcome is unknown and the database could not be read again: ") + reread.what();
                spdlog::error("[Caravan] The crates of vehicle {} for {}: outcome unknown and the database cannot be read again ({}); its vehicles are held as not read until its next login", vehicle_guid,
                              character_id, reread.what());
                return out;
            }
        }
        // Committed: memory takes the store now and not before.
        if (auto* now = find_vehicle(character_id, vehicle_guid)) now->crates = next;
        out.done = true;
        return out;
}

void CharacterPersistence::save_preference(const std::string& character_id,
                                           const std::function<void(CharacterPreferences&)>& change) {
        if (!was_restored(character_id, kRestoredPreferences)) {
            never_restored("[Preferences]", character_id, "refusing to write over it");
            return;
        }
        CharacterPreferences preferences;
        if (const auto state = characters_.find(character_id)) {
            preferences = {state->gm_tag_wanted, state->helmet_visible, state->cape_visible};
            preferences.dev_tag = state->dev_tag_wanted;
        }
        change(preferences);
        guard("[Preferences] Cannot store the preferences of", character_id,
              [&] { preferences_.save(character_id, preferences); });
}

void CharacterPersistence::save_build(const std::string& character_id) {
        if (!was_restored(character_id, kRestoredSkills)) {
            never_restored("[Skills]", character_id, "refusing to write over its build");
            return;
        }
        const auto state = characters_.find(character_id);
        if (!state) return;
        guard("[Skills] Cannot store the build of", character_id,
              [&] { skills_.save(character_id, state->skills); });
}

void CharacterPersistence::save_leveling(const std::string& character_id, uint64_t leveling_type, int64_t experience) {
        if (!was_restored(character_id, kRestoredLeveling)) {
            never_restored("[Leveling]", character_id, "refusing to write over its progress");
            return;
        }
        guard("[Leveling] Cannot store the progress of", character_id,
              [&] { leveling_.save(character_id, leveling_type, experience); });
}

void CharacterPersistence::save_actionbar(const std::string& character_id) {
        if (!was_restored(character_id, kRestoredActionbar)) {
            never_restored("[Actionbar]", character_id, "refusing to write over its bar");
            return;
        }
        guard("[Actionbar] Cannot store the bar of", character_id,
              [&] { actionbars_.save(character_id, bar(character_id)); });
}

void CharacterPersistence::save_attunements(const std::string& character_id) {
        if (!was_restored(character_id, kRestoredAttunements)) {
            never_restored("[Attune]", character_id, "refusing to write over its attunements");
            return;
        }
        const auto state = characters_.find(character_id);
        if (!state) return;
        guard("[Attune] Cannot store the attunements of", character_id,
              [&] { attunements_.save(character_id, state->attunements); });
}

void CharacterPersistence::save_home_attunement(const std::string& character_id) {
        const auto state = characters_.find(character_id);
        if (!state) return;
        guard("[Attune] Cannot store the home of", character_id,
              [&] { home_.save(character_id, {state->home_attune_record, state->home_respawn_used_at}); });
}

void CharacterPersistence::restore_preferences(const std::string& character_id) {
        guard("[Preferences] Cannot read the preferences of", character_id, [&] {
            const auto stored = preferences_.load(character_id);
            if (stored) {
                characters_.set_gm_tag_wanted(character_id, stored->gm_tag);
                characters_.set_dev_tag_wanted(character_id, stored->dev_tag);
                characters_.set_helmet_visible(character_id, stored->helmet_visible);
                characters_.set_cape_visible(character_id, stored->cape_visible);
                if (stored->ranged_weapon) {
                    characters_.set_using_ranged_weapon(character_id, *stored->ranged_weapon);
                    spdlog::info("[WeaponSet] {} logs in with the {} weapon set it last drew",
                                 character_id, *stored->ranged_weapon ? "ranged" : "melee");
                }
                spdlog::info("[GM] Stored nameplate preference of {}: {}", character_id,
                             stored->dev_tag ? "dev" : (stored->gm_tag ? "on" : "off"));
                if (!stored->helmet_visible || !stored->cape_visible)
                    spdlog::info("[Appearance] {} keeps {} hidden", character_id,
                                 !stored->helmet_visible && !stored->cape_visible
                                     ? "helmet and cape"
                                     : (stored->helmet_visible ? "the cape" : "the helmet"));
            }
            restored_[character_id] |= kRestoredPreferences;
        });
}

void CharacterPersistence::restore_customization(const std::string& character_id) {
        guard("[Appearance] Cannot read the customization of", character_id, [&] {
            const auto blob = repository_.create_info_of(character_id);
            if (!blob) {
                spdlog::info("[Appearance] {} has no creation blob; customization stays undeclared",
                             character_id);
                return;
            }
            const auto values = aoc::net::world_state::customization_of(*blob);
            if (!values) {
                spdlog::warn("[Appearance] Could not read the customization of {}", character_id);
                return;
            }
            characters_.set_customization(character_id, *values);
            spdlog::info("[Appearance] Customization of {} read: seed {}, race {}, gender {}",
                         character_id, values->random_seed, values->race, values->gender);
        });
}

void CharacterPersistence::restore_actionbar(const std::string& character_id) {
        guard("[Actionbar] Cannot read the bar of", character_id, [&] {
            auto slots = actionbars_.load(character_id);
            // One entry per place, newest wins: a file written by an older
            // build may hold two.
            std::vector<aoc::protocol::emit::ActionbarSlot> unique;
            for (const auto& slot : slots) {
                const auto at = std::find_if(unique.begin(), unique.end(),
                                             [&](const auto& held) { return held.same_place(slot); });
                if (at == unique.end()) unique.push_back(slot);
                else *at = slot;
            }
            if (unique.size() != slots.size())
                spdlog::info("[Actionbar] {} duplicate places dropped for {}",
                             slots.size() - unique.size(), character_id);
            bars_[character_id] = std::move(unique);
            restored_[character_id] |= kRestoredActionbar;
        });
}

void CharacterPersistence::restore_leveling(const std::string& character_id) {
        guard("[Leveling] Cannot read the progress of", character_id, [&] {
            const auto earned = leveling_.load(character_id);
            for (const auto& [leveling_type, experience] : earned)
                characters_.set_leveling_experience(character_id, leveling_type, experience);
            if (!earned.empty())
                spdlog::info("[Leveling] {} leveling types restored for {}", earned.size(),
                             character_id);
            restored_[character_id] |= kRestoredLeveling;
        });
}

void CharacterPersistence::restore_attunements(const std::string& character_id) {
        guard("[Attune] Cannot read the attunements of", character_id, [&] {
            const auto records = attunements_.load(character_id);
            characters_.set_attunements(character_id, records);
            spdlog::info("[Attune] {} is attuned to {} Emberspring{}", character_id, records.size(),
                         records.size() == 1 ? "" : "s");
            restored_[character_id] |= kRestoredAttunements;
        });
}

void CharacterPersistence::restore_node_roles(const std::string& character_id) { reload_node_roles(character_id); }

std::optional<aoc::storage::pg::NodeRoles> CharacterPersistence::reload_node_roles(const std::string& character_id) {
    std::optional<aoc::storage::pg::NodeRoles> roles;
    guard("[Mayor] Cannot read the node roles of", character_id, [&] {
        roles = node_roles_.load(character_id);
        node_roles_cache_[character_id] = *roles;
    });
    return roles;
}

void CharacterPersistence::restore_node_reputation(const std::string& character_id) {
    // A read that fails leaves the cache as it was (empty at a first login): nothing is sent for it, and a grant stores a
    // sum in the database all the same, so the next login reads the true total.
    guard("[Reputation] Cannot read the reputation of", character_id,
          [&] { node_reputation_cache_[character_id] = node_reputation_store_.load(character_id); });
}

void CharacterPersistence::restore_home_attunement(const std::string& character_id) {
        guard("[Attune] Cannot read the home of", character_id, [&] {
            const auto row = home_.load_row(character_id);
            // The stamp comes back whatever the home: it is the player's own.
            if (row.respawn_used_at > 0) characters_.set_home_respawn_used(character_id, row.respawn_used_at);
            if (!row.attune_record) return;
            characters_.set_home_attunement(character_id, row.attune_record);
            spdlog::info("[Attune] {} has a home Emberspring", character_id);
        });
}

void CharacterPersistence::restore_skills(const std::string& character_id) {
        guard("[Skills] Cannot read the stored build of", character_id, [&] {
            const auto purchases = skills_.load(character_id);
            for (const auto& purchase : purchases)
                characters_.purchase_skill(character_id, purchase, true);
            // After the loop, not before it: a build that throws halfway
            // through must not count as restored, or a save right after
            // would store only the ranks that were applied before the throw.
            restored_[character_id] |= kRestoredSkills;
            if (!purchases.empty())
                spdlog::info("[Skills] {} stored ranks restored for {}", purchases.size(),
                             character_id);
        });
}

}  // namespace aoc::net
