// The crates of a KILLED wagon (features/caravans/net/wagon_cargo_drop.h, world/mule_cargo_drop.h `wagon_crate_spot`; docs/caravans-kill.md). CaravanService calls `drop_wagon_cargo`
// (from `ICaravanDamageSink::crates_down`; test_caravan_death drives that), so what is held here is the component by itself, driven the way the service drives it against a MODEL of the world that has the three places
// a crate can be in -- the wagon's row, the ground, a backpack -- and the database's one rule about them (item.instances: an instance is in ONE table, so a crate cannot be picked up while a row still holds it):
//
//   (a) the ORDER: every crate aboard is laid on the ground BEFORE the transaction, in slot order, and the transaction runs once per try;
//   (b) each crate in exactly ONE place at the end of every branch of the transaction's answer -- done, the store's definite refusal, a rollback by the server, healed while the row is still Active, healed and the row
//       gone, healed and done, unresolved (committed and not), and an exception out of the transaction -- and a vehicle with crates down on an unknown commit is "undecided" until an answer settles it;
//   (c) the RETRY: a crate an undecided try laid is never laid again, whether it still lies there or a player has picked it up meanwhile (which the model allows only once the row no longer holds it); a definite
//       refusal after an undecided try takes the earlier try's crates off the ground too; two wagons keep two lists; a ROLLBACK by the server (a deadlock, a full disk) is not the store's no: the crates come off the
//       ground, the answer is RolledBack and the next try lays them anew -- unless an earlier try is undecided, whose commit may have landed (the ground may then hold the only copy): nothing is lifted and it is a Retry;
//   (d) a crate that cannot be laid (it says no, or the sink throws) stops BEFORE the transaction, and the crates this call laid come off again;
//   (e) an empty wagon lays nothing and the transaction still runs; an owner with no connection (only a character id) goes through, and one with no character id at all is refused with nothing asked of the sink;
//       `Result::transaction_ran` tells a Refused of the store (the transaction ran: no try will change it) from a Refused before it (a crate could not be laid, no character id: a later try may), which
//       `crates_down` answers differently -- it is true for every answer the transaction gave (Done, Retry, RolledBack, Refused) and false for the refusals before it and for a lay failure after an undecided try;
//   (f) WHERE: a distinct spot for every crate slot a wagon has, on a ring inside the 6.3-6.6 m P8 measured and inside every reach the server has, and a picker standing where the retail attackers stood reaches it;
//   (g) GameServer's side, pinned at its call sites like test_class_pass_pins: a thin relay, the owner resolved as the turn-in resolves it, no login gate, no connection, the crate laid with a came_from and its NetGUID block
//       given back when it throws, the persistence's `destroy_vehicle` still saying what the component reads, and the registration in CMakeLists.txt.
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing: CHECK aborts in every build.
#include "features/caravans/data/basic_caravan.h"
#include "features/caravans/net/caravan_collect.h"
#include "features/caravans/net/wagon_cargo_drop.h"
#include "items/inventory.h"
#include "tests/source_pins.h"
#include "world/dropped_crates.h"
#include "world/mule_cargo_drop.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::net::BasicCaravan;
using aoc::net::CommitOutcome;
using aoc::net::CrateStore;
using aoc::net::IWagonCargoSink;
using aoc::net::WagonCargo;
using aoc::net::WagonCargoDrop;
using End = WagonCargoDrop::End;

const std::filesystem::path kRoot = AOC_REPO_ROOT;

// ---- the model of the world ------------------------------------------------------------------------------------------

/// What the next `destroy` does to the database and says about it. `Commit` is also what an empty script means.
enum class Answer {
    Commit,                // the row becomes Destroyed, its crates leave it: done
    Refuse,                // the store's definite refusal (VehicleWriteRefused): nothing stored, `refused`, neither done nor healed nor unresolved
    RolledBack,            // the SERVER rolled the transaction back (40P01): nothing stored, none of done, healed, unresolved, refused -- whatever the row is, even one an earlier unresolved try destroyed
    HealedStillActive,     // the outcome was unknown, the COMMIT did not land, the row read again is Active: healed, not done
    HealedDone,            // the outcome was unknown, the COMMIT landed, the row read again is Destroyed: healed and done
    HealedGone,            // the outcome was unknown and the row, read again, is not in the database (its crates with it): healed, not done, "the vehicle is gone from the database"
    UnresolvedCommitted,   // unknown and the database cannot be read; the COMMIT had landed
    UnresolvedLost,        // unknown and the database cannot be read; the COMMIT had not landed
};

struct World final : IWagonCargoSink {
    // the database
    std::set<std::string> row;   // the crate instances the wagon's row holds
    bool row_exists = true, destroyed = false;
    std::deque<Answer> answers;
    // the ground and the backpacks
    std::map<uint64_t, std::string> ground;   // serial -> instance
    std::set<std::string> backpack;
    uint64_t last_serial = 0;
    // what the component did
    std::vector<std::string> calls;   // "lay 0", "lift 3", "destroy"
    int lays = 0, lifts = 0, destroys = 0;
    std::string destroyed_character, destroyed_vehicle;
    // faults
    std::set<size_t> cannot_lay;
    std::set<size_t> lay_throws_at;
    bool destroy_throws = false;

    std::optional<uint64_t> lay(const WagonCargo& wagon, size_t slot, std::string& why) override {
        calls.push_back("lay " + std::to_string(slot));
        if (lay_throws_at.count(slot)) throw std::runtime_error("allocation");
        if (cannot_lay.count(slot)) {
            why = "no NetGUID block for the crate";
            return std::nullopt;
        }
        ++lays;
        const auto serial = ++last_serial;
        ground[serial] = wagon.aboard.slots[slot]->id;
        return serial;
    }

    void lift(uint64_t serial, const std::string&) override {
        calls.push_back("lift " + std::to_string(serial));
        ++lifts;
        ground.erase(serial);   // a serial that is not on the ground is nothing
    }

    CommitOutcome destroy(const WagonCargo& wagon) override {
        calls.push_back("destroy");
        ++destroys;
        destroyed_character = wagon.character;
        destroyed_vehicle = wagon.vehicle_guid;
        if (destroy_throws) throw std::runtime_error("the database went away");
        CommitOutcome out;
        if (!answers.empty() && answers.front() == Answer::RolledBack) {   // the server's verdict comes before the row is looked at, as a deadlock does
            answers.pop_front();
            out.why = "deadlock detected";
            return out;
        }
        if (destroyed) {   // a retry on a Destroyed row answers done and runs nothing again
            out.done = true;
            return out;
        }
        if (!row_exists) {
            out.refused = true;
            out.why = "the vehicle is not one of the character's";
            return out;
        }
        const auto answer = answers.empty() ? Answer::Commit : answers.front();
        if (!answers.empty()) answers.pop_front();
        const auto commit = [&] {
            destroyed = true;
            row.clear();
        };
        switch (answer) {
        case Answer::Commit: commit(); out.done = true; break;
        case Answer::Refuse: out.refused = true; out.why = "the vehicle is in state 2, not Active"; break;
        case Answer::RolledBack: break;   // answered above
        case Answer::HealedStillActive: out.healed = true; out.why = "the connection was lost"; break;
        case Answer::HealedDone: commit(); out.healed = true; out.done = true; break;
        case Answer::HealedGone:
            row.clear();
            row_exists = false;
            out.healed = true;
            out.why = std::string(WagonCargoDrop::kVehicleGone);
            break;
        case Answer::UnresolvedCommitted: commit(); out.unresolved = true; out.why = "the database could not be read again"; break;
        case Answer::UnresolvedLost: out.unresolved = true; out.why = "the database could not be read again"; break;
        }
        return out;
    }

    /// A player takes the crate on the ground off it. item.instances refuses an instance that a row still holds, so while the row holds it the pick-up fails and the crate stays where it lies.
    bool pick_up(uint64_t serial) {
        const auto it = ground.find(serial);
        if (it == ground.end() || row.count(it->second)) return false;
        backpack.insert(it->second);
        ground.erase(it);
        return true;
    }
    std::optional<uint64_t> serial_of(const std::string& crate) const {
        for (const auto& [serial, id] : ground)
            if (id == crate) return serial;
        return std::nullopt;
    }
    /// In how many places the crate is: the row, the ground (as often as it lies there), a backpack.
    int places(const std::string& crate) const {
        int count = row.count(crate) + backpack.count(crate);
        for (const auto& [serial, id] : ground) count += id == crate;
        return count;
    }
    int lying() const { return static_cast<int>(ground.size()); }
};

aoc::items::ItemInstance crate_of(const std::string& id) {
    aoc::items::ItemInstance item;
    item.id = id;
    item.variant = {0x5429e8fa38110001ULL, 0};
    item.creation = aoc::items::ItemCreationState{1, 1.0f, 1759400000};
    item.crate = aoc::items::CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
    return item;
}

const std::string kVehicle = "0a0b0c0d0e0f10111213141516171819";
const std::string kOwner = "ffeeddccbbaa99887766554433221100";

/// A wagon of `slots` crate slots, holding the crates named (an empty name is an empty slot); the model's row holds the same.
WagonCargo wagon_with(World& world, const std::vector<std::string>& crates, const std::string& vehicle = kVehicle) {
    WagonCargo wagon;
    wagon.character = kOwner;
    wagon.owner_name = "Fiora";
    wagon.vehicle_guid = vehicle;
    wagon.aboard = CrateStore::of_size(static_cast<uint16_t>(crates.size()), 1);
    for (size_t slot = 0; slot < crates.size(); ++slot)
        if (!crates[slot].empty()) {
            wagon.aboard.slots[slot] = crate_of(crates[slot]);
            world.row.insert(crates[slot]);
        }
    wagon.at = {-614550.5, 389383.8, 12730.2};   // L's wagon (docs/caravans-kill.md section 4.5)
    wagon.facing_deg = 40.0;
    return wagon;
}

void each_in_one_place(const World& world, const std::vector<std::string>& crates, const char* when) {
    for (const auto& crate : crates)
        CHECK(world.places(crate) == 1, std::string(when) + ": crate " + crate + " is in " + std::to_string(world.places(crate)) + " places");
}

// ---- (a), (b): the order and the answers ---------------------------------------------------------------------------

void test_done_lays_first_and_keeps_them_down() {
    World world;
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    const auto result = drop.drop(wagon);
    CHECK(result.end == End::Done, "done is Done");
    CHECK(result.laid == 3 && result.kept == 0 && result.lifted == 0, "three laid, none kept, none lifted");
    CHECK(result.why.empty(), "a Done has no reason");
    CHECK(result.transaction_ran, "and its transaction ran");
    const std::vector<std::string> order{"lay 0", "lay 1", "lay 2", "destroy"};
    CHECK(world.calls == order, "every crate is laid, in slot order, BEFORE the transaction, which runs once");
    CHECK(world.destroyed && world.row.empty(), "the row is Destroyed and holds no crate");
    CHECK(world.lying() == 3, "the three crates lie on the ground");
    each_in_one_place(world, {"a", "b", "c"}, "done");
    CHECK(world.destroyed_character == kOwner && world.destroyed_vehicle == kVehicle, "the transaction is keyed by the owner's character id and the vehicle's guid");
    CHECK(drop.undecided() == 0, "a settled wagon leaves no list");
}

void test_an_empty_wagon_still_runs_the_transaction() {
    {
        World world;
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"", "", ""}));
        CHECK(result.end == End::Done && result.laid == 0, "an empty wagon is Done with nothing laid");
        const std::vector<std::string> only{"destroy"};
        CHECK(world.calls == only, "no crate is laid and the transaction still runs");
        CHECK(world.destroyed, "the wagon is Destroyed all the same");
    }
    {
        World world;
        world.answers = {Answer::Refuse};
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"", "", ""}));
        CHECK(result.end == End::Refused && result.lifted == 0, "an empty wagon that is refused lifts nothing");
        CHECK(result.transaction_ran, "the refusal is the database's");
        CHECK(world.lifts == 0, "nothing to take off the ground");
    }
    {
        World world;   // a store with one crate in the middle slot only
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"", "b", ""}));
        CHECK(result.end == End::Done && result.laid == 1 && world.lying() == 1, "only the slot that holds a crate lays one");
        const std::vector<std::string> order{"lay 1", "destroy"};
        CHECK(world.calls == order, "the empty slots are skipped");
    }
}

void test_a_definite_refusal_takes_the_crates_off_the_ground_and_is_not_retried() {
    World world;
    world.answers = {Answer::Refuse};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    const auto result = drop.drop(wagon);
    CHECK(result.end == End::Refused, "a definite refusal is Refused");
    CHECK(result.outcome.refused, "and the transaction said it was the store's");
    CHECK(result.transaction_ran, "a definite refusal is the TRANSACTION's: it ran, and a later try meets the same row");
    CHECK(result.laid == 3 && result.lifted == 3, "the three laid come off again");
    CHECK(!result.why.empty(), "the reason is given");
    CHECK(world.destroys == 1, "a definite refusal is not retried");
    CHECK(world.lying() == 0 && world.row.size() == 3 && !world.destroyed, "nothing on the ground, every crate still in its row");
    each_in_one_place(world, {"a", "b", "c"}, "refused");
    CHECK(drop.undecided() == 0, "a refused wagon leaves no list");
    // Asked again (CaravanDamage::kRetrySeconds later) it is a fresh try: laid once more, once each, and this time it commits.
    const auto again = drop.drop(wagon);
    CHECK(again.end == End::Done && again.laid == 3 && again.kept == 0, "a later try after a refusal lays them afresh");
    CHECK(world.lays == 6, "three crates laid twice over the two tries, never two at once");
    each_in_one_place(world, {"a", "b", "c"}, "refused, then done");
}

void test_a_rollback_by_the_server_takes_the_crates_off_the_ground_and_is_asked_again() {
    World world;
    world.answers = {Answer::RolledBack, Answer::RolledBack, Answer::Commit};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    const auto first = drop.drop(wagon);
    CHECK(first.end == End::RolledBack, "a rollback by the server is RolledBack, not Refused: it is not the store's no");
    CHECK(!first.outcome.refused, "the transaction did not say refused");
    CHECK(first.transaction_ran, "the transaction ran");
    CHECK(first.laid == 3 && first.lifted == 3, "the three laid come off again");
    CHECK(!first.why.empty(), "the reason is given");
    CHECK(world.lying() == 0 && world.row.size() == 3 && !world.destroyed, "nothing on the ground, every crate still in its row");
    each_in_one_place(world, {"a", "b", "c"}, "rolled back");
    CHECK(drop.undecided() == 0, "a rolled-back wagon leaves no list");
    // Asked again (CaravanDamage::kRetrySeconds later): a fresh try that lays them once more, once each -- and is rolled back again.
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::RolledBack && second.laid == 3 && second.kept == 0 && second.lifted == 3, "the second try lays them afresh and is rolled back again");
    each_in_one_place(world, {"a", "b", "c"}, "rolled back twice");
    // The third commits.
    const auto third = drop.drop(wagon);
    CHECK(third.end == End::Done && third.laid == 3 && third.kept == 0, "the third commits");
    CHECK(world.lays == 9 && world.lifts == 6, "nine lays and six lifts over three tries: never two at once");
    CHECK(world.lying() == 3 && world.row.empty() && world.destroyed, "the crates lie on the ground, in no row");
    each_in_one_place(world, {"a", "b", "c"}, "rolled back twice, then done");
    CHECK(drop.undecided() == 0, "settled");
}

void test_a_rollback_after_an_undecided_try_lifts_nothing_and_is_a_retry() {
    // The first try ended in doubt and its COMMIT HAD landed: the row is Destroyed and the ground holds the only copy of the crates. The second try is rolled back by the server (a deadlock on the very statement
    // that reads the state): lifting the crates now would put them nowhere.
    World world;
    world.answers = {Answer::UnresolvedCommitted, Answer::RolledBack};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    CHECK(drop.drop(wagon).end == End::Retry, "first: Retry");
    CHECK(world.destroyed && world.row.empty(), "the commit had landed");
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::Retry, "a rollback after an undecided try is a Retry, not RolledBack");
    CHECK(second.transaction_ran && second.laid == 0 && second.kept == 3, "the transaction ran and laid nothing");
    CHECK(second.lifted == 0 && world.lifts == 0, "nothing is lifted: the ground holds the only copy");
    CHECK(world.lying() == 3, "the three crates lie on the ground");
    each_in_one_place(world, {"a", "b", "c"}, "unresolved committed, then rolled back");
    CHECK(drop.undecided() == 1, "the wagon is still undecided");
    const auto third = drop.drop(wagon);
    CHECK(third.end == End::Done && third.laid == 0 && third.kept == 3, "the next try finds the row Destroyed and answers done");
    CHECK(world.lays == 3 && world.lifts == 0, "three laid in all, none lifted");
    each_in_one_place(world, {"a", "b", "c"}, "unresolved committed, rolled back, then done");

    // Healed while Active, then rolled back: nothing says the earlier try did not land either, so the crates stay down until a try settles.
    World healed;
    healed.answers = {Answer::HealedStillActive, Answer::RolledBack, Answer::Commit};
    WagonCargoDrop again(healed);
    const auto other = wagon_with(healed, {"a", "b", "c"});
    CHECK(again.drop(other).end == End::Retry, "first: Retry");
    const auto rolled = again.drop(other);
    CHECK(rolled.end == End::Retry && rolled.lifted == 0 && healed.lying() == 3, "a rollback after a healed-while-Active try keeps the crates down");
    CHECK(healed.row.size() == 3, "and the row still holds them: until a try settles, a crate is in its row and on the ground");
    const auto last = again.drop(other);
    CHECK(last.end == End::Done && last.laid == 0 && last.kept == 3 && healed.lays == 3, "and the next try commits without laying any again");
    each_in_one_place(healed, {"a", "b", "c"}, "healed active, rolled back, then done");
}

void test_healed_while_still_active_keeps_them_down_and_the_retry_lays_nothing() {
    World world;
    world.answers = {Answer::HealedStillActive};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    const auto first = drop.drop(wagon);
    CHECK(first.end == End::Retry && first.laid == 3 && first.lifted == 0, "healed while Active is Retry, the crates stay down");
    CHECK(world.lying() == 3 && world.row.size() == 3, "until a try settles, a crate is in its row and on the ground");
    CHECK(drop.undecided() == 1, "the wagon is undecided");
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::Done, "the retry commits");
    CHECK(second.laid == 0 && second.kept == 3 && world.lays == 3, "the retry lays nothing: three crates were laid in all");
    CHECK(world.destroys == 2, "and goes straight on with the transaction");
    CHECK(world.lying() == 3 && world.row.empty(), "the crates lie on the ground, in no row");
    each_in_one_place(world, {"a", "b", "c"}, "healed active, then done");
    CHECK(drop.undecided() == 0, "settled");
}

void test_healed_and_gone_leaves_the_crates_on_the_ground_without_a_retry() {
    World world;
    world.answers = {Answer::HealedGone};
    WagonCargoDrop drop(world);
    const auto result = drop.drop(wagon_with(world, {"a", "b", "c"}));
    CHECK(result.end == End::Done, "a row gone from the database with its crates leaves nothing to write: Done");
    CHECK(world.destroys == 1, "not retried");
    CHECK(!world.row_exists && world.row.empty() && world.lying() == 3, "the crates are in no row and lie on the ground");
    each_in_one_place(world, {"a", "b", "c"}, "healed gone");
    CHECK(drop.undecided() == 0, "settled");
}

void test_healed_and_done_is_done() {
    World world;
    world.answers = {Answer::HealedDone};
    WagonCargoDrop drop(world);
    const auto result = drop.drop(wagon_with(world, {"a", "b", "c"}));
    CHECK(result.end == End::Done && world.destroys == 1, "it landed and the answer was lost: Done, once");
    CHECK(world.destroyed && world.lying() == 3, "the crates lie on the ground");
    each_in_one_place(world, {"a", "b", "c"}, "healed done");
}

void test_unresolved_keeps_them_down_and_a_pick_up_between_the_tries_is_not_laid_again() {
    World world;
    world.answers = {Answer::UnresolvedCommitted};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    const auto first = drop.drop(wagon);
    CHECK(first.end == End::Retry, "unresolved is Retry");
    CHECK(world.lying() == 3 && drop.undecided() == 1, "the crates stay down");
    // The commit had landed, so no row holds the crates and a player may take one.
    CHECK(world.pick_up(*world.serial_of("b")), "a crate no row holds can be picked up");
    CHECK(world.backpack.count("b") == 1 && world.lying() == 2, "b is in a backpack now");
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::Done, "the retry finds the row Destroyed: done");
    CHECK(second.laid == 0 && second.kept == 3, "nothing is laid again");
    CHECK(world.lays == 3 && world.lying() == 2, "the picked-up crate is not laid a second time");
    each_in_one_place(world, {"a", "b", "c"}, "unresolved, picked up, done");
    CHECK(world.destroys == 2, "the transaction ran again and found the row Destroyed");
}

void test_unresolved_that_did_not_commit_keeps_a_pick_up_out_and_is_asked_again() {
    World world;
    world.answers = {Answer::UnresolvedLost, Answer::UnresolvedLost};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    CHECK(drop.drop(wagon).end == End::Retry, "first: Retry");
    CHECK(!world.pick_up(*world.serial_of("a")), "the row still holds the crate, so nobody can pick it up");
    CHECK(drop.drop(wagon).end == End::Retry, "second: Retry");
    CHECK(world.lays == 3, "three laid in all");
    const auto third = drop.drop(wagon);
    CHECK(third.end == End::Done && world.destroys == 3, "the third commits");
    each_in_one_place(world, {"a", "b", "c"}, "unresolved twice, then done");
}

void test_a_refusal_after_an_undecided_try_takes_the_earlier_crates_off_too() {
    World world;
    world.answers = {Answer::HealedStillActive, Answer::Refuse};
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b", "c"});
    CHECK(drop.drop(wagon).end == End::Retry, "first: Retry");
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::Refused, "second: a definite refusal");
    CHECK(second.laid == 0 && second.kept == 3 && second.lifted == 3, "the crates of the earlier try come off the ground");
    CHECK(world.lying() == 0 && world.row.size() == 3, "all in the row");
    each_in_one_place(world, {"a", "b", "c"}, "retry then refused");
    CHECK(drop.undecided() == 0, "settled");
}

void test_an_exception_out_of_the_transaction_is_an_unknown_outcome() {
    World world;
    world.destroy_throws = true;
    WagonCargoDrop drop(world);
    const auto wagon = wagon_with(world, {"a", "b"});
    const auto first = drop.drop(wagon);
    CHECK(first.end == End::Retry && first.outcome.unresolved, "a throw is unresolved: Retry");
    CHECK(first.transaction_ran, "a transaction that threw ran");
    CHECK(world.lying() == 2 && world.lifts == 0, "the crates stay down");
    world.destroy_throws = false;
    const auto second = drop.drop(wagon);
    CHECK(second.end == End::Done && second.kept == 2 && world.lays == 2, "the next try commits and lays nothing again");
    each_in_one_place(world, {"a", "b"}, "throw, then done");
}

// ---- (d): a crate that cannot be laid ------------------------------------------------------------------------------

void test_a_crate_that_cannot_be_laid_stops_before_the_transaction() {
    {
        World world;
        world.cannot_lay = {1};
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"a", "b", "c"}));
        CHECK(result.end == End::Refused, "a crate that cannot be laid is Refused");
        CHECK(!result.transaction_ran, "before the transaction: the database was never asked, so this refusal is not the database's");
        CHECK(world.destroys == 0, "the transaction, which would delete its row, never runs");
        CHECK(result.lifted == 1 && world.lying() == 0, "the one laid before it comes off again");
        CHECK(result.why.find("slot 2") != std::string::npos && result.why.find("b") != std::string::npos, "the reason names the slot and the crate");
        each_in_one_place(world, {"a", "b", "c"}, "cannot lay");
        CHECK(drop.undecided() == 0, "nothing is held");
    }
    {
        World world;   // the sink throws at the third slot
        world.lay_throws_at = {2};
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"a", "b", "c"}));
        CHECK(result.end == End::Refused && world.destroys == 0, "a throw while laying is Refused, before the transaction");
        CHECK(!result.transaction_ran, "and says the transaction did not run");
        CHECK(result.lifted == 2 && world.lying() == 0, "both laid crates come off again");
        each_in_one_place(world, {"a", "b", "c"}, "lay throws");
    }
    {
        World world;   // an earlier try is undecided: a crate it did not have (a fourth slot) cannot be laid now
        world.answers = {Answer::HealedStillActive};
        WagonCargoDrop drop(world);
        auto wagon = wagon_with(world, {"a", "b", "c"});
        CHECK(drop.drop(wagon).end == End::Retry, "first: Retry");
        wagon.aboard = CrateStore::of_size(4, 1);
        for (size_t slot = 0; slot < 4; ++slot) wagon.aboard.slots[slot] = crate_of(std::string(1, static_cast<char>('a' + slot)));
        world.row.insert("d");
        world.cannot_lay = {3};
        const auto second = drop.drop(wagon);
        CHECK(second.end == End::Retry && second.lifted == 0, "an undecided wagon stays undecided and the earlier crates are not touched");
        CHECK(!second.transaction_ran, "a lay failure after an undecided try asks the database nothing");
        CHECK(world.destroys == 1 && world.lying() == 3, "no transaction, the three earlier crates still lie");
        CHECK(drop.undecided() == 1, "still held");
    }
}

// ---- (e): the owner ------------------------------------------------------------------------------------------------

void test_an_offline_owner_goes_through_and_no_owner_is_refused() {
    {
        World world;   // the component has no connection and no list to ask for: the character id is all
        WagonCargoDrop drop(world);
        const auto result = drop.drop(wagon_with(world, {"a"}));
        CHECK(result.end == End::Done, "an owner with no connection is destroyed from the row");
        CHECK(world.destroyed_character == kOwner, "by the character id");
    }
    {
        World world;
        WagonCargoDrop drop(world);
        auto wagon = wagon_with(world, {"a", "b"});
        wagon.character.clear();
        const auto result = drop.drop(wagon);
        CHECK(result.end == End::Refused && !result.why.empty(), "no character id: Refused");
        CHECK(!result.transaction_ran, "before the transaction");
        CHECK(world.calls.empty() && world.lying() == 0, "nothing was asked of the sink");
        CHECK(drop.undecided() == 0, "and nothing held");
    }
}

void test_two_wagons_keep_two_lists_and_forget_lets_one_go() {
    World world;
    world.answers = {Answer::HealedStillActive, Answer::Refuse};
    WagonCargoDrop drop(world);
    const std::string other = "1f1e1d1c1b1a19181716151413121110";
    const auto first = wagon_with(world, {"a", "b"}, kVehicle);
    const auto second = wagon_with(world, {"x", "y"}, other);
    CHECK(drop.drop(first).end == End::Retry, "the first wagon is undecided");
    CHECK(drop.drop(second).end == End::Refused, "the second is refused");
    CHECK(drop.undecided() == 1, "only the first is held");
    CHECK(world.places("a") == 2 && world.places("b") == 2, "the first wagon's crates were not lifted by the second's refusal");
    CHECK(world.places("x") == 1 && world.places("y") == 1 && world.lying() == 2, "the second wagon's crates are in its row");
    CHECK(drop.forget(kVehicle), "the first wagon is let go of");
    CHECK(!drop.forget(kVehicle) && !drop.forget("nope"), "and a vehicle held is not held twice");
    CHECK(drop.undecided() == 0, "nothing held");
    CHECK(world.lying() == 2, "the crates stay where they lie");
}

// ---- (f): where ------------------------------------------------------------------------------------------------------

double flat(const aoc::world::MuleCrateSpot& spot, const std::array<double, 3>& from) { return std::hypot(spot.x - from[0], spot.y - from[1]); }

void test_every_slot_has_its_own_spot_on_the_ring() {
    using namespace aoc::world;
    const std::array<double, 3> wagon{-614550.5, 389383.8, 12730.2};
    // P8: a crate lay 6.60 m (L) and 6.27 m (A) from the point the lethal hit struck (docs/caravans-kill.md section 4.5).
    constexpr double kP8LowCm = 627.2, kP8HighCm = 660.4;
    CHECK(kWagonCrateRingCm >= kP8LowCm && kWagonCrateRingCm <= kP8HighCm, "the ring is inside the band P8 measured");
    // The farthest a spot is ever stepped out to: the first tries all taken.
    const double farthest = kWagonCrateRingCm + (kMuleCrateTries - 1) * kMuleCrateClearCm;
    CHECK(farthest < aoc::net::CaravanCollect::kReachCm, "even stepped out as far as it goes, a spot is inside Collect Cargo's reach round the wagon");

    // The slots of a Basic caravan (3 x 1) and of other sizes, with the crates of the wagon lying where the earlier slots put them, and then with none lying (the angles alone).
    for (const size_t slots : {size_t{1}, size_t{2}, static_cast<size_t>(BasicCaravan::kCrateStoreWidth) * BasicCaravan::kCrateStoreHeight, size_t{4}, size_t{6}, size_t{9}}) {
        for (const double facing : {0.0, 40.0, 179.0, -90.0, 725.0}) {
            std::vector<MuleCrateSpot> laid, angles;
            std::vector<std::array<double, 3>> occupied;
            for (size_t slot = 0; slot < slots; ++slot) {
                const auto spot = wagon_crate_spot(wagon, facing, slot, slots, occupied);
                CHECK(std::abs(flat(spot, wagon) - kWagonCrateRingCm) < 1e-6, "a free ring gives the ring");
                for (const auto& other : laid) CHECK(std::hypot(other.x - spot.x, other.y - spot.y) >= kMuleCrateClearCm, "no two crates of one wagon overlap");
                laid.push_back(spot);
                occupied.push_back({spot.x, spot.y, wagon[2]});
                angles.push_back(wagon_crate_spot(wagon, facing, slot, slots, {}));
            }
            for (size_t i = 0; i < angles.size(); ++i)
                for (size_t j = i + 1; j < angles.size(); ++j)
                    CHECK(std::hypot(angles[i].x - angles[j].x, angles[i].y - angles[j].y) >= kMuleCrateClearCm, "the slots' own angles are distinct without any crate lying");
        }
    }
    // Slot 0 lies to the wagon's left as a mule's bag 1 does, and the two slots of a two-slot wagon have the mule's two flanks.
    for (const double facing : {0.0, 40.0, 200.0}) {
        for (size_t slot = 0; slot < 2; ++slot) {
            const auto mule = mule_crate_spot(wagon, facing, slot, {});
            const auto ours = wagon_crate_spot(wagon, facing, slot, 2, {});
            CHECK(std::abs((mule.x - wagon[0]) * kWagonCrateRingCm - (ours.x - wagon[0]) * kMuleCrateSideCm) < 1e-6 &&
                      std::abs((mule.y - wagon[1]) * kWagonCrateRingCm - (ours.y - wagon[1]) * kMuleCrateSideCm) < 1e-6,
                  "slot " + std::to_string(slot) + " of two lies on the mule's flank of bag " + std::to_string(slot + 1));
            CHECK(std::abs(ours.yaw_deg - mule.yaw_deg) < 1e-9, "and faces as the wagon does");
        }
    }
    // A crowded ring: a crate lying 20 cm inside each slot's own spot takes it (closer than the clearance), so the spot steps out one clearance along its heading, to 740 cm.
    {
        std::vector<std::array<double, 3>> occupied;
        for (size_t slot = 0; slot < 3; ++slot) {
            const auto free_spot = wagon_crate_spot(wagon, 40.0, slot, 3, {});
            const double inward = (kWagonCrateRingCm - 20.0) / kWagonCrateRingCm;
            occupied.push_back({wagon[0] + (free_spot.x - wagon[0]) * inward, wagon[1] + (free_spot.y - wagon[1]) * inward, wagon[2]});
        }
        for (size_t slot = 0; slot < 3; ++slot) {
            const auto spot = wagon_crate_spot(wagon, 40.0, slot, 3, occupied);
            CHECK(std::abs(flat(spot, wagon) - (kWagonCrateRingCm + kMuleCrateClearCm)) < 1e-6, "a taken spot steps out one clearance along its heading");
        }
        // Taken at every step: the first spot is used anyway.
        std::vector<std::array<double, 3>> packed;
        const auto first = wagon_crate_spot(wagon, 0.0, 0, 3, {});
        const double heading = -90.0 * 3.14159265358979323846 / 180.0;   // facing 0, slot 0 of 3: yaw 0 less 90 degrees
        for (int step = 0; step < kMuleCrateTries; ++step)
            packed.push_back({first.x + step * kMuleCrateClearCm * std::cos(heading), first.y + step * kMuleCrateClearCm * std::sin(heading), wagon[2]});
        const auto anyway = wagon_crate_spot(wagon, 0.0, 0, 3, packed);
        CHECK(std::abs(flat(anyway, wagon) - kWagonCrateRingCm) < 1e-6, "a ring taken all the way takes the first spot anyway");
        // A crate on another floor (more than 3 m off) does not count against the spot.
        const auto free_spot = wagon_crate_spot(wagon, 40.0, 0, 3, {});
        const std::vector<std::array<double, 3>> up_a_floor{{free_spot.x, free_spot.y, wagon[2] + kMuleCrateSameFloorCm + 1.0}};
        const auto kept = wagon_crate_spot(wagon, 40.0, 0, 3, up_a_floor);
        CHECK(std::abs(kept.x - free_spot.x) < 1e-9 && std::abs(kept.y - free_spot.y) < 1e-9, "a crate on another floor leaves the spot where it is");
    }
}

void test_a_picker_on_the_crates_side_of_the_wagon_reaches_it() {
    using namespace aoc::world;
    const std::array<double, 3> wagon{-614550.5, 389383.8, 12730.2};
    const double reach = CrateDropSettings{}.pickup_reach_cm;   // 500 cm unless config/trade.json says otherwise
    constexpr double kAttackerCm = 384.1;                        // L: the attacker's 3.84 m from the point struck, the farthest of the two captures (docs/caravans-kill.md section 4.5)
    const DroppedCrate lying{};
    for (const double facing : {0.0, 40.0, 250.0}) {
        for (size_t slot = 0; slot < 3; ++slot) {
            const auto spot = wagon_crate_spot(wagon, facing, slot, 3, {});
            const double heading = std::atan2(spot.y - wagon[1], spot.x - wagon[0]);
            // Standing 3.84 m out from the wagon on the crate's side, the crate is 2.66 m away: inside the 5 m a hand pick-up reaches.
            const double near_cm = std::hypot(spot.x - (wagon[0] + kAttackerCm * std::cos(heading)), spot.y - (wagon[1] + kAttackerCm * std::sin(heading)));
            CHECK(near_cm < reach, "the crate lies inside a hand pick-up's reach of a picker where the attackers stood, on its side");
            CHECK(decide_crate_pickup(&lying, "p", false, false, near_cm, reach) == CratePickupRefusal::None, "so that picker takes it where it lies");
            // From the wagon's middle it is out of reach (the ring lies beyond 5 m): the picker walks up to it, as everywhere.
            CHECK(decide_crate_pickup(&lying, "p", false, false, flat(spot, wagon), reach) == CratePickupRefusal::TooFar, "from the wagon's middle the picker walks up to it");
        }
    }
}

// ---- (g): GameServer's side, pinned at its call sites ---------------------------------------------------------------

using source_pins::between;
using source_pins::has;
using source_pins::read_source;

void test_game_server_side_is_pinned_at_its_call_sites() {
    const auto server = read_source(kRoot / "src/net/game_server/game_server.h");
    const auto crates = read_source(kRoot / "src/net/game_server/crate_drop.cpp");
    const auto persistence = read_source(kRoot / "src/net/character/character_persistence.cpp");
    const auto cmake = read_source(kRoot / "CMakeLists.txt");

    // GameServer is a THIN RELAY for the component: three forwards and no rule, one component owned.
    CHECK(has(server, "#include \"features/caravans/net/wagon_cargo_drop.h\""), "game_server.h includes the component");
    const auto relay = between(server, "struct WagonCargoRelay final : aoc::net::IWagonCargoSink {", "WagonCargoRelay wagon_cargo_relay_{*this};", "the WagonCargoRelay struct");
    CHECK(has(relay, "return server.lay_wagon_crate(wagon, slot, why);"), "the relay lays through lay_wagon_crate");
    CHECK(has(relay, "server.remove_dropped_crate(serial, why);"), "the relay lifts through remove_dropped_crate, the function every crate leaves the ground by");
    CHECK(has(relay, "return server.wagon_cargo_destroy(wagon);"), "the relay destroys through wagon_cargo_destroy");
    for (const std::string_view rule : {"if (", "for (", "while (", "switch (", "&&", "||"}) CHECK(!has(relay, rule), "the relay holds no rule: " + std::string(rule));
    CHECK(has(server, "aoc::net::WagonCargoDrop wagon_cargo_drop_{wagon_cargo_relay_};"), "the server owns one component, built on its relay");

    // The call: the owner resolved as the turn-in resolves it, one drop, and none of the connection / login gates (the owner may be offline at the kill).
    const auto call = between(crates, "aoc::net::WagonCargoDrop::Result GameServer::drop_wagon_cargo(", "\n}", "drop_wagon_cargo");
    CHECK(has(call, "wagon.character = caravan_turn_in_character(owner);"), "the owner is resolved as the turn-in resolves it");
    CHECK(has(call, "wagon_cargo_drop_.drop(wagon)"), "the drop goes through the component");
    for (const std::string_view gate : {"clients_", "snapshot(", "vehicles_restored", "was_restored", "stored_.", "login", "client_key"})
        CHECK(!has(call, gate), "the call asks for no connection or login: " + std::string(gate));

    // The transaction: the persistence's, by the character id and the guid alone.
    const auto destroy = between(crates, "aoc::net::CommitOutcome GameServer::wagon_cargo_destroy(", "\n}", "wagon_cargo_destroy");
    CHECK(has(destroy, "return stored_.destroy_vehicle(wagon.character, wagon.vehicle_guid);"), "destroy_vehicle by the character id and the vehicle's guid");
    for (const std::string_view gate : {"clients_", "snapshot(", "vehicles_restored", "was_restored", "client_key"})
        CHECK(!has(destroy, gate), "the transaction asks for no connection: " + std::string(gate));

    // The crate: on the ring by its slot, on the floor crate_floor_z picks, as the item it was with a came_from, memory only, its NetGUID block given back when anything throws.
    const auto lay = between(crates, "std::optional<uint64_t> GameServer::lay_wagon_crate(", "\n}", "lay_wagon_crate");
    CHECK(has(lay, "world::wagon_crate_spot(wagon.at, wagon.facing_deg, slot, wagon.aboard.slots.size(), occupied)"), "the spot is wagon_crate_spot's, one per slot");
    CHECK(has(lay, "world::crate_floor_z(wagon.at[2], world::kMuleCrateSameFloorCm,"), "the floor is crate_floor_z's");
    CHECK(has(lay, "dropped_crates_.add(build_dropped_crate(crate, wagon.character, wagon.owner_name, landing, allocation, key,"), "built by build_dropped_crate, dropped by the owner");
    CHECK(has(lay, "fmt::format(\"slot {} of {}'s wagon\", slot + 1, wagon.owner_name)"), "with a non-empty came_from");
    const auto thrown = between(lay, "} catch (...) {", "throw;", "the catch in lay_wagon_crate");
    CHECK(has(thrown, "native_pc_allocator_.release_player_block(key);"), "a throw gives the NetGUID block back");
    for (const std::string_view stored : {"stored_.", "clients_"}) CHECK(!has(lay, stored), "laying a crate stores nothing and asks for no connection: " + std::string(stored));

    // The persistence still says what the component reads, and still has no gate in front of it.
    const auto destroy_vehicle = between(persistence, "aoc::net::CommitOutcome CharacterPersistence::destroy_vehicle(", "\n}", "CharacterPersistence::destroy_vehicle");
    CHECK(has(destroy_vehicle, "\"" + std::string(WagonCargoDrop::kVehicleGone) + "\""), "destroy_vehicle answers a vanished row with kVehicleGone");
    CHECK(has(destroy_vehicle, "out.unresolved = true;") && has(destroy_vehicle, "hold_vehicles_as_not_read(character_id);"), "and an unreadable database with unresolved");
    CHECK(has(destroy_vehicle, "out.refused = dynamic_cast<const aoc::storage::pg::VehicleWriteRefused*>(&failure) != nullptr;"), "and only the store's own VehicleWriteRefused with refused: a rollback by the server is not final");
    for (const std::string_view gate : {"was_restored(", "characters_.find(", "never_restored("}) CHECK(!has(destroy_vehicle, gate), "destroy_vehicle has no login gate: " + std::string(gate));

    // Registered: the component compiles into aoc_caravans and the test runs.
    CHECK(has(between(cmake, "add_library(aoc_caravans STATIC", "\n)", "aoc_caravans' sources in CMakeLists.txt"), "src/features/caravans/net/wagon_cargo_drop.cpp"), "the component is in aoc_caravans");
    // (A Windows checkout may have CRLF line ends: read_source drops them, and the second spelling is the one this looked for before it did.)
    const auto tests = between(cmake, "set(AOC_TEST_TARGETS", "\n)", "AOC_TEST_TARGETS in CMakeLists.txt");
    CHECK(has(tests, "\n    test_wagon_cargo_drop\n") || has(tests, "\n    test_wagon_cargo_drop\r\n"), "the test is in AOC_TEST_TARGETS");
}

}  // namespace

int main() {
    test_done_lays_first_and_keeps_them_down();
    test_an_empty_wagon_still_runs_the_transaction();
    test_a_definite_refusal_takes_the_crates_off_the_ground_and_is_not_retried();
    test_a_rollback_by_the_server_takes_the_crates_off_the_ground_and_is_asked_again();
    test_a_rollback_after_an_undecided_try_lifts_nothing_and_is_a_retry();
    test_healed_while_still_active_keeps_them_down_and_the_retry_lays_nothing();
    test_healed_and_gone_leaves_the_crates_on_the_ground_without_a_retry();
    test_healed_and_done_is_done();
    test_unresolved_keeps_them_down_and_a_pick_up_between_the_tries_is_not_laid_again();
    test_unresolved_that_did_not_commit_keeps_a_pick_up_out_and_is_asked_again();
    test_a_refusal_after_an_undecided_try_takes_the_earlier_crates_off_too();
    test_an_exception_out_of_the_transaction_is_an_unknown_outcome();
    test_a_crate_that_cannot_be_laid_stops_before_the_transaction();
    test_an_offline_owner_goes_through_and_no_owner_is_refused();
    test_two_wagons_keep_two_lists_and_forget_lets_one_go();
    test_every_slot_has_its_own_spot_on_the_ring();
    test_a_picker_on_the_crates_side_of_the_wagon_reaches_it();
    test_game_server_side_is_pinned_at_its_call_sites();
    std::printf("test_wagon_cargo_drop: all checks pass\n");
    return 0;
}
