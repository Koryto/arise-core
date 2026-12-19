// What the server decides about a crate on the ground's row (src/features/commodity_crates/net/crate_ground.h; #646, migration 190; the user's rule of 2026-11-01:
// "crates dont disapear, they should exist in the world, like a 12 hour timer"). CrateGround holds the verdicts; everything outside it is an ICrateGroundSink, so a
// recording fake drives it here without a GameServer or a database:
//   * a crate is written as its row and comes back from it as it lay (to_row, from_row, row_seconds): the rule that sat in GameServer's relay, where no test could drive it;
//   * the memory deadline is the steady clock plus the seconds the row has left (the way LootPileRow's is made, loot_pile_store.h:57-60);
//   * a pick-up writes its row by the crate and the picker: a crate without a row alone, a
//     stored crate the companion `take`, a stored crate to a memory-only picker the row deleted FIRST in its own statement (`take_row_first`) and then `place_equipped`: a delete
//     that fails with its row still there, or whose read-back cannot be made, refuses the pick-up and the row stays with the crate on the ground, so no stale row stands a crate a second time at the next start;
//   * a crate is broken open only when its row is gone (`before_crack`): a stored crate loses the row of its drop first, a failed delete leaves it whole with its row, a crate
//     with no row cracks at once -- a cracked crate lives in memory only, and a row it kept would stand it whole again at the next start, to be looted twice;
//   * a row delete that THREW is read back like a pick-up that threw: a row gone is a delete that committed (the move goes on), a row there a refusal, a read that fails a refusal too; and a
//     STORED crate with no row of its drop is stale (picked up or removed meanwhile): `Gone`, nothing cracks or is placed, the crate leaves the ground;
//   * a pick-up that threw: a take over a missing row (GroundCrateGone) is "the crate is gone from the ground", whether or not the server calls it a rollback; nothing
//     committed leaves the row; an unknown outcome is read back -- a row gone is a pick-up that landed, a row there a refusal, an unreadable read-back unknown;
//   * expiry: the row is deleted best effort; a failure is said and never thrown, the row staying for `load` to delete once past; the delete names the DROP the memory crate was
//     laid by, so the expiry of a stale crate leaves the row of a later drop of the same id;
//   * the restore: every row stands with its own deadline; a row that cannot be stood (no creation state, no NetGUID block, a sink that throws) is left out, said, and
//     its row stays -- the rest still stand; a `load` that fails is said, the start goes on, no row is touched;
#include "features/commodity_crates/net/crate_ground.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int g_checks = 0;
#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

using namespace std::chrono_literals;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::net::CrackVerdict;
using aoc::net::CrateGround;
using aoc::net::GroundRow;
using aoc::net::PickupVerdict;
using aoc::net::PickupWrite;
using aoc::net::RowFirstVerdict;
using aoc::world::DroppedCrate;
using Clock = std::chrono::steady_clock;

const Clock::time_point kNow = Clock::time_point{} + 100h;
const std::string kDropper = "0123456789abcdef0123456789abcdef";
const std::string kPicker = "fedcba9876543210fedcba9876543210";
// The `dropped_at` two drops of one crate have (the database's text of the timestamptz): the first drop's and the one after the crate was picked up and laid again.
const int64_t kFirstDrop = 1793786400000001;
const int64_t kSecondDrop = 1793793600000002;

// A rollback the server calls one (a refusal before any statement), and the take over a row that is not there: both std::logic_errors, as the store throws them.
struct RowGone : std::logic_error {
    using std::logic_error::logic_error;
};

ItemInstance crate_item(const std::string& id, bool with_creation = true) {
    ItemInstance item;
    item.id = id;
    item.variant = {0x5429e8494c3b0154ULL, 0};
    item.quantity = 1;
    if (with_creation) item.creation = ItemCreationState{2, 1.0f, 1};
    return item;
}

GroundRow row_of(const std::string& id, double remaining, bool with_creation = true, int64_t dropped_at = kFirstDrop) {
    GroundRow row;
    row.crate.item = crate_item(id, with_creation);
    row.crate.dropped_by_id = kDropper;
    row.crate.dropped_by_name = "Ymir";
    row.crate.dropped_by_account = "abababababababababababababababab";
    row.crate.came_from = "saddle bag 1 of Alpine Baghorn Crate Mule";
    row.crate.died = true;
    row.crate.landing.spawn = {10.5, 20.5, 30.5};
    row.crate.landing.yaw_deg = 41.078;
    row.crate.landing.rest = {10.5, 20.5, 60.7};
    row.crate.stored = true;  // as the relay reads a row (ground_row_of): a crate from its row is a stored one
    row.crate.row_dropped_at = dropped_at;  // ... which also keeps the drop its row is
    row.remaining_seconds = remaining;
    return row;
}

// A sink that records what the component asks and does, in order. `rows` is the table.
struct Fake final : aoc::net::ICrateGroundSink {
    bool memory_only = false;
    bool rolled_back = true;     // what `nothing_committed` says of a failure
    bool gone = false;           // what `row_gone` says of a failure
    bool resync_down = false;    // `resync_inventory` throws (the database is away, or a COMMIT is still in flight)
    bool find_down = false;
    bool remove_down = false;
    bool remove_odd = false;     // ... with something that is not a std::exception
    bool remove_lost_answer = false;  // the delete COMMITS (the row is gone) and then throws: the connection was lost before the answer
    bool find_down_after_remove = false;  // from the first delete asked on, the row cannot be read (the read-back of a delete that threw fails)
    bool remove_asked = false;
    bool load_down = false;
    int blocks = 1000;           // that many `stand` calls find a NetGUID block
    bool stand_throws = false;
    std::map<std::string, GroundRow> rows;
    std::vector<std::string> calls;      // resync, find, remove, load, stand: the asks that matter, in order
    std::vector<std::string> memory_asks;  // the characters `bags_are_memory_only` was asked about
    std::vector<std::string> removed;
    std::vector<int64_t> removed_drops;  // the `dropped_at` each delete named, in order
    std::vector<DroppedCrate> stood;

    bool bags_are_memory_only(const std::string& char_id) override {
        memory_asks.push_back(char_id);
        return memory_only;
    }
    bool nothing_committed(const std::exception&) override { return rolled_back; }
    bool row_gone(const std::exception& error) override { return gone || dynamic_cast<const RowGone*>(&error) != nullptr; }
    void resync_inventory(const std::string&) override {
        calls.push_back("resync");
        if (resync_down) throw std::runtime_error("the crate's inventory transaction is still completing");
    }
    std::optional<GroundRow> find_row(const std::string& id) override {
        calls.push_back("find");
        if (find_down || (find_down_after_remove && remove_asked)) throw std::runtime_error("the database is away");
        const auto at = rows.find(id);
        if (at == rows.end()) return std::nullopt;
        return at->second;
    }
    // As the store does: the row of that id and that drop, and no other; no row of that drop is not an error, and nothing says how many rows went.
    void remove_row(const std::string& id, int64_t dropped_at) override {
        calls.push_back("remove");
        remove_asked = true;
        if (remove_odd) throw 42;
        if (remove_down) throw std::runtime_error("the database is away");
        removed_drops.push_back(dropped_at);
        const auto at = rows.find(id);
        if (at != rows.end() && at->second.crate.row_dropped_at == dropped_at) {
            removed.push_back(id);
            rows.erase(at);
        }
        if (remove_lost_answer) throw std::runtime_error("the connection was lost before the answer");
    }
    std::vector<GroundRow> load_rows() override {
        calls.push_back("load");
        if (load_down) throw std::runtime_error("the table cannot be read");
        std::vector<GroundRow> out;
        for (const auto& [id, row] : rows) out.push_back(row);
        return out;
    }
    bool stand(DroppedCrate crate) override {
        calls.push_back("stand");
        if (stand_throws) throw std::runtime_error("the actor could not be made");
        if (blocks <= 0) return false;
        --blocks;
        stood.push_back(std::move(crate));
        return true;
    }
};

const std::vector<std::string> kReadBack{"resync", "find"};

// A crate as it lies on the ground, every field the row keeps set to something that is not a default (the DroppedCrate a lay builds, before its row is written).
DroppedCrate laid_crate(const std::string& id) {
    DroppedCrate crate;
    crate.item = crate_item(id);
    crate.dropped_by_id = kDropper;
    crate.dropped_by_name = "Ymir";
    crate.dropped_by_account = "abababababababababababababababab";
    crate.came_from = "saddle bag 1 of Alpine Baghorn Crate Mule";
    crate.died = true;
    crate.landing.spawn = {10.5, 20.5, 30.5};
    crate.landing.yaw_deg = 41.078;
    crate.landing.rest = {10.5, 20.5, 60.7};
    return crate;
}

void test_a_crate_comes_back_from_its_row_as_it_lay() {
    const auto crate = laid_crate("crate-1");
    auto row = CrateGround::to_row(crate);
    CHECK(row.item == crate.item && row.dropped_by_id == kDropper && row.dropped_by_name == "Ymir" && row.dropped_by_account == "abababababababababababababababab" &&
              row.came_from == "saddle bag 1 of Alpine Baghorn Crate Mule" && row.died,
          "the row holds who dropped the crate, where it came from and that its carrier died");
    CHECK(row.spawn == crate.landing.spawn && row.yaw == 41.078 && row.rest == crate.landing.rest, "and where the actor appeared, its angle and where it came to rest");
    row.remaining_seconds = 43000;   // what the store fills in on a read
    row.dropped_at = kFirstDrop;
    const auto back = CrateGround::from_row(row);
    const auto& got = back.crate;
    CHECK(got.item == crate.item && got.dropped_by_id == crate.dropped_by_id && got.dropped_by_name == crate.dropped_by_name && got.dropped_by_account == crate.dropped_by_account &&
              got.came_from == crate.came_from && got.died == crate.died && got.landing.spawn == crate.landing.spawn && got.landing.yaw_deg == crate.landing.yaw_deg &&
              got.landing.rest == crate.landing.rest,
          "the crate from its row is the crate that lay there");
    CHECK(got.stored && got.row_dropped_at == kFirstDrop && back.remaining_seconds == 43000, "and a stored one, which keeps the drop its row is and the seconds its row has left");
    CHECK(got.serial == 0 && got.guid_key.empty() && got.expires_at == Clock::time_point{}, "the memory-only fields are not set: the restore makes them");
    std::puts("  [ok] a crate comes back from its row as it lay");
}

void test_a_row_is_written_for_the_settings_seconds() {
    aoc::world::CrateDropSettings settings;
    const auto crate = laid_crate("crate-1");
    CHECK(CrateGround::row_seconds(crate, settings) == 43200, "a crate lies 12 hours by default");
    settings.dropped_crate_seconds = 30;
    CHECK(CrateGround::row_seconds(crate, settings) == 30, "and the settings' own seconds when the file says so");
    std::puts("  [ok] a row is written for the settings' seconds");
}

// A crate laid by a despawning mule, built as GameServer::build_dropped_crate and drop_mule_cargo build it: its life is the rule's (`dropped_crate_lifetime_seconds`) from `laid_at`, its
// flags the ones the mule's death or its owner's set.
DroppedCrate mule_crate(const std::string& id, bool mule_died, bool lost, Clock::time_point laid_at, const aoc::world::CrateDropSettings& settings) {
    auto crate = laid_crate(id);
    crate.died = false;
    crate.mule_died = mule_died;
    crate.mule_lost = lost;
    const auto lies = aoc::world::dropped_crate_lifetime_seconds(settings, mule_died);
    crate.expires_at = laid_at + std::chrono::milliseconds(static_cast<int64_t>(std::llround(lies * 1000.0)));
    return crate;
}

// The crate's row as the table has it `elapsed` seconds after it was written, and as the sink hands it to the restore: the seconds left are what the row was written for, less the time
// that passed. (The store deletes a row with none left before it reads, so a row with 0 or less is not one a restart sees.)
GroundRow row_after(const DroppedCrate& crate, const aoc::world::CrateDropSettings& settings, double elapsed) {
    auto row = CrateGround::to_row(crate);
    row.dropped_at = kFirstDrop;
    row.remaining_seconds = CrateGround::row_seconds(crate, settings) - elapsed;
    return CrateGround::from_row(std::move(row));
}

// A killed mule's crate lies 10 minutes (the mule's self-revive cooldown) longer than a drop: 12 hours 10 minutes in memory. Its row was written for the 12 hours alone, so a restart between
// hour 12:00 and 12:10 after the kill lost a crate the running server still showed, and any earlier one brought it back 10 minutes short.
void test_a_killed_mules_crate_is_written_with_its_real_expiry() {
    const aoc::world::CrateDropSettings settings;   // 12 hours
    const auto killed = mule_crate("crate-1", true, true, kNow, settings);
    CHECK(killed.expires_at == kNow + 43800s, "(a killed mule's crate lies 12 hours and 10 minutes in memory)");
    CHECK(CrateGround::row_seconds(killed, settings) == 43800, "its row is written for the same 12 hours and 10 minutes");
    CHECK(CrateGround::row_seconds(mule_crate("crate-2", false, false, kNow, settings), settings) == 43200, "a crate of a living mule, or a drop, lies the 12 hours alone");
    CHECK(CrateGround::row_seconds(mule_crate("crate-3", false, true, kNow, settings), settings) == 43200, "so does one laid when the mule was put away while its owner lay dead: lost, but not killed");
    aoc::world::CrateDropSettings short_day;
    short_day.dropped_crate_seconds = 30;
    CHECK(CrateGround::row_seconds(mule_crate("crate-4", true, true, kNow, short_day), short_day) == 630, "the settings' seconds plus the mule's 600 s, whatever the settings say");

    // A restart at hour 0, 1, 12:00 (the old row's end) and 12:05 (between that and the crate's): the crate stands and expires when the running server's crate does.
    for (const double elapsed : {0.0, 3600.0, 43200.0, 43500.0}) {
        Fake fake;
        CrateGround ground(fake);
        const auto row = row_after(killed, settings, elapsed);
        CHECK(row.remaining_seconds > 0, "the row has time left, so the table's load returns it");
        fake.rows["crate-1"] = row;
        const auto restart = kNow + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(elapsed));
        const auto result = ground.restore(restart);
        CHECK(result.restored == 1 && fake.stood.size() == 1, "the crate stands again");
        CHECK(fake.stood[0].expires_at == killed.expires_at, "and expires when it would have, not 10 minutes before");
    }
    std::puts("  [ok] a killed mule's crate is written with its real expiry, and a restart restores it on that expiry");
}

void test_a_crate_keeps_its_flags_through_its_row() {
    const aoc::world::CrateDropSettings settings;
    for (int bits = 0; bits < 8; ++bits) {
        auto crate = laid_crate("crate-1");
        crate.died = (bits & 1) != 0;
        crate.mule_died = (bits & 2) != 0;
        crate.mule_lost = (bits & 4) != 0;
        const auto back = row_after(crate, settings, 0).crate;
        const std::string flags = " (died " + std::to_string(crate.died) + ", mule_died " + std::to_string(crate.mule_died) + ", mule_lost " + std::to_string(crate.mule_lost) + ")";
        CHECK(back.died == crate.died, ("a crate from its row has `died` as it lay" + flags).c_str());
        CHECK(back.mule_died == crate.mule_died, ("a crate from its row has `mule_died` as it lay" + flags).c_str());
        CHECK(back.mule_lost == crate.mule_lost, ("a crate from its row has `mule_lost` as it lay" + flags).c_str());
        CHECK(aoc::world::crate_is_loot(back) == aoc::world::crate_is_loot(crate), ("and is loot when it was" + flags).c_str());
    }
    std::puts("  [ok] died, mule_died and mule_lost go into the row and come back as they were");
}

// A mule killed, or put away while its owner lay dead, lays crates that are loot (`mule_lost`): a picker on probation is refused them (crate_pickup_probation), even where the server lets
// that picker take crates laid down on purpose. The flag was not in the row, so a restart made them crates laid down on purpose.
void test_a_restored_crate_that_was_lost_is_still_loot() {
    const aoc::world::CrateDropSettings settings;
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_after(mule_crate("crate-1", true, true, kNow, settings), settings, 100);    // its mule was killed
    fake.rows["crate-2"] = row_after(mule_crate("crate-2", false, true, kNow, settings), settings, 100);   // put away while its owner lay dead
    fake.rows["crate-3"] = row_after(mule_crate("crate-3", false, false, kNow, settings), settings, 100);  // a living mule's, dismissed: laid down on purpose
    CHECK(ground.restore(kNow + 100s).restored == 3, "all three stand");
    CHECK(fake.stood.size() == 3, "(each once)");
    for (const auto& crate : fake.stood) {
        const bool lost = crate.item.id != "crate-3";
        CHECK(aoc::world::crate_is_loot(crate) == lost, ("a restored crate is loot as it was: " + crate.item.id).c_str());
        // Picker on probation, dropper not, `probation_takes_dropped_crates` on (the shipped config): refused loot, allowed what was laid down on purpose.
        const bool blocked = aoc::world::crate_probation_blocks(false, true, false, aoc::world::crate_is_loot(crate), true);
        CHECK(blocked == lost, ("so a picker on probation is refused it as before the restart: " + crate.item.id).c_str());
    }
    std::puts("  [ok] a restored crate that was lost is still loot");
}

void test_the_deadline_is_the_steady_clock_plus_the_seconds_left() {
    CHECK(CrateGround::deadline(kNow, 43200) == kNow + 12h, "a fresh crate lies 12 hours");
    CHECK(CrateGround::deadline(kNow, 0.5) == kNow + 500ms, "what a row has left is not rounded to seconds");
    CHECK(CrateGround::deadline(kNow, 0) == kNow, "a row at its time is due now");
    CHECK(CrateGround::deadline(kNow, -2) < kNow, "a row past its time is already due");
    std::puts("  [ok] the deadline is the steady clock plus the seconds the row has left");
}

void test_a_pick_up_writes_its_row_by_the_crate_and_the_picker() {
    Fake fake;
    CrateGround ground(fake);
    CHECK(ground.pickup_write(false, kPicker) == PickupWrite::NoRow, "a crate with no row is placed alone");
    CHECK(fake.memory_asks.empty(), "the picker is not asked about when there is no row to take");
    CHECK(ground.pickup_write(true, kPicker) == PickupWrite::WithTake, "a stored crate and a picker with stored bags: the companion take");
    CHECK(fake.memory_asks.size() == 1 && fake.memory_asks[0] == kPicker, "the PICKER is the one asked about");
    fake.memory_only = true;
    CHECK(ground.pickup_write(true, kPicker) == PickupWrite::RowFirst, "a stored crate and a memory-only picker: the row deleted on its own FIRST, then placed");
    CHECK(ground.pickup_write(false, kPicker) == PickupWrite::NoRow, "a crate with no row stays row-less whoever picks it up");
    std::puts("  [ok] a pick-up writes its row by the crate and the picker");
}

void test_a_pick_up_over_a_missing_row_removes_the_stale_crate() {
    Fake fake;
    CrateGround ground(fake);
    const auto verdict = ground.after_failed_pickup(RowGone("Ground crate crate-1 has no row"), "crate-1", kPicker);
    CHECK(verdict == PickupVerdict::Gone, "GroundCrateGone: memory was stale, the crate leaves it");
    CHECK(fake.calls.empty(), "no read-back: the take said what it found");
    // The server calls the same failure a rollback; the more exact word wins.
    CHECK(fake.rolled_back, "(the fake calls it a rollback, as CharacterPersistence::nothing_committed does a std::logic_error)");
    std::puts("  [ok] a take over a missing row says the crate is gone, though it is a rollback too");
}

void test_a_pick_up_that_committed_nothing_leaves_the_row() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 100);
    const auto verdict = ground.after_failed_pickup(std::runtime_error("the back refused it"), "crate-1", kPicker);
    CHECK(verdict == PickupVerdict::Refused, "nothing committed: the row stays, the pick-up is refused");
    CHECK(fake.calls.empty() && fake.rows.contains("crate-1"), "no read-back, no row touched");
    std::puts("  [ok] a pick-up that committed nothing is refused and the row stays");
}

void test_an_unknown_pick_up_is_read_back() {
    Fake landed;
    landed.rolled_back = false;
    CrateGround first(landed);
    CHECK(first.after_failed_pickup(std::runtime_error("lost"), "crate-1", kPicker) == PickupVerdict::Landed, "the row is gone: the pick-up landed, the crate is on the back");
    CHECK(landed.calls == kReadBack, "the picker's bags first, then the row");

    Fake stayed;
    stayed.rolled_back = false;
    stayed.rows["crate-1"] = row_of("crate-1", 100);
    CrateGround second(stayed);
    CHECK(second.after_failed_pickup(std::runtime_error("lost"), "crate-1", kPicker) == PickupVerdict::Refused, "the row is there: the transaction did not land, refused");
    CHECK(stayed.calls == kReadBack && stayed.rows.contains("crate-1"), "read back, the row left alone");

    Fake bags_down;
    bags_down.rolled_back = false;
    bags_down.resync_down = true;
    CrateGround third(bags_down);
    CHECK(third.after_failed_pickup(std::runtime_error("lost"), "crate-1", kPicker) == PickupVerdict::Unknown, "bags that cannot be read: unknown, never 'landed' for a row that merely was not looked at");
    CHECK(bags_down.calls == std::vector<std::string>{"resync"}, "the row is not read over a COMMIT that may still land");

    Fake row_down;
    row_down.rolled_back = false;
    row_down.find_down = true;
    CrateGround fourth(row_down);
    CHECK(fourth.after_failed_pickup(std::runtime_error("lost"), "crate-1", kPicker) == PickupVerdict::Unknown, "a row that cannot be read: unknown");
    std::puts("  [ok] an unknown pick-up is read back: gone = landed, there = refused, unreadable = unknown");
}

void test_the_expiry_deletes_the_row_and_never_throws() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", -5);
    CHECK(ground.remove_row("crate-1", kFirstDrop, "its time on the ground is up"), "the row is deleted");
    CHECK(fake.removed == std::vector<std::string>{"crate-1"} && fake.rows.empty(), "the one asked for, and no other");
    CHECK(fake.removed_drops == std::vector<int64_t>{kFirstDrop}, "and the sink was told which drop's row it is");

    fake.remove_down = true;
    fake.rows["crate-2"] = row_of("crate-2", -5);
    CHECK(!ground.remove_row("crate-2", kFirstDrop, "its time on the ground is up"), "a failed delete is said, not thrown");
    CHECK(fake.rows.contains("crate-2"), "the row stays: a past-time row that `load` deletes");
    fake.remove_down = false;
    fake.remove_odd = true;
    CHECK(!ground.remove_row("crate-2", kFirstDrop, "its time on the ground is up"), "whatever the sink throws");
    std::puts("  [ok] the expiry deletes the row best effort and never throws");
}

// The crate is laid (drop 1), picked up with a lost ack (the memory crate stays), and laid again (drop 2): one row, of drop 2. The stale crate's expiry names drop 1.
void test_the_expiry_of_a_stale_crate_leaves_the_row_of_a_later_drop() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 7200, true, kSecondDrop);
    CHECK(ground.remove_row("crate-1", kFirstDrop, "its time on the ground is up"), "the stale crate's delete is not a failure: no row is of its drop");
    CHECK(fake.removed_drops == std::vector<int64_t>{kFirstDrop}, "it named its own drop");
    CHECK(fake.rows.contains("crate-1") && fake.removed.empty(), "the row of the later drop stays: the crate laid again is not lost");
    CHECK(ground.remove_row("crate-1", kSecondDrop, "its time on the ground is up"), "the later drop's own expiry deletes its row");
    CHECK(fake.rows.empty() && fake.removed == std::vector<std::string>{"crate-1"}, "and then it is gone");
    std::puts("  [ok] the expiry of a stale crate leaves the row of a later drop of the same id");
}

// A memory-only picker has no companion to carry the take: the row of the drop is deleted FIRST, and only a row that is gone lets the crate be placed. The old order (place, then a
// best-effort delete) left a stale row beside a crate on a back when the delete failed, and the next start stood the crate a second time.
void test_a_memory_only_picker_deletes_the_row_first_and_a_failed_delete_refuses_the_pick_up() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 100, true, kFirstDrop);
    CHECK(ground.take_row_first("crate-1", kFirstDrop) == RowFirstVerdict::Taken, "the row is gone: the pick-up goes on to place the crate");
    CHECK(fake.rows.empty() && fake.removed == std::vector<std::string>{"crate-1"} && fake.removed_drops == std::vector<int64_t>{kFirstDrop},
          "the row of the crate's own drop, and no other");

    fake.rows["crate-2"] = row_of("crate-2", 100, true, kFirstDrop);
    fake.remove_down = true;
    CHECK(ground.take_row_first("crate-2", kFirstDrop) == RowFirstVerdict::Refused, "a delete that failed with its row still there: the pick-up is refused");
    CHECK(fake.rows.contains("crate-2"), "and the row stays, with the crate that stays on the ground");
    fake.remove_down = false;
    fake.remove_odd = true;
    CHECK(ground.take_row_first("crate-2", kFirstDrop) == RowFirstVerdict::Refused, "whatever the sink throws: with the row still there the pick-up is refused too");
    CHECK(fake.rows.contains("crate-2"), "and nothing was deleted");

    // A stale crate whose id was laid again since: its pick-up names its own drop, so the later row stays. No row is of ITS drop, which is a stale crate (Gone), not a pick-up that goes on:
    // it used to be placed on the bot's back beside the later drop's row and crate, two live copies (this test asserted that "goes on" until the second correctness run of 57235890d).
    fake.remove_odd = false;
    fake.removed_drops.clear();
    fake.rows["crate-3"] = row_of("crate-3", 100, true, kSecondDrop);
    CHECK(ground.take_row_first("crate-3", kFirstDrop) == RowFirstVerdict::Gone, "no row is of the crate's own drop: it is stale, not placed");
    CHECK(fake.rows.contains("crate-3") && fake.removed_drops.empty(), "the row of a later drop of the same id is not touched, and no delete was asked");
    std::puts("  [ok] a memory-only picker deletes the row first, and a failed delete refuses the pick-up");
}

// A crate cracked open is emptied by its looter and lives in memory only. Its row is deleted BEFORE it is cracked, or a restart stands it whole again from the row: looted twice.
void test_a_crate_loses_its_row_before_it_cracks_and_a_failed_delete_leaves_it_whole() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 100, true, kFirstDrop);
    CHECK(ground.before_crack(true, "crate-1", kFirstDrop) == CrackVerdict::Cracks, "the row of its drop is deleted: the crate cracks");
    CHECK(fake.rows.empty() && fake.removed == std::vector<std::string>{"crate-1"} && fake.removed_drops == std::vector<int64_t>{kFirstDrop},
          "the row is gone BEFORE the crate is cracked, and it is the row of the crate's own drop");
    CHECK(fake.calls == std::vector<std::string>({"find", "remove"}), "the row is read (to know it is of the drop), then deleted once");
    // The restart the old code allowed: nothing of a cracked crate stands again.
    const auto restored = ground.restore(kNow);
    CHECK(restored.read && restored.restored == 0 && fake.stood.empty(), "a restart stands nothing of the cracked crate");

    Fake norow;
    CrateGround second(norow);
    CHECK(second.before_crack(false, "crate-2", 0) == CrackVerdict::Cracks, "a crate with no row (a bot's drop, a mule's, a wagon's, a relic, or one already cracked) cracks at once");
    CHECK(norow.calls.empty(), "and nothing is asked of the table");

    Fake down;
    CrateGround third(down);
    down.rows["crate-3"] = row_of("crate-3", 100, true, kFirstDrop);
    down.remove_down = true;
    CHECK(third.before_crack(true, "crate-3", kFirstDrop) == CrackVerdict::Refused, "a delete that failed: the crate stays whole");
    CHECK(down.rows.contains("crate-3"), "with its row: a restart still stands it, whole, once");
    down.remove_down = false;
    down.remove_odd = true;
    CHECK(third.before_crack(true, "crate-3", kFirstDrop) == CrackVerdict::Refused, "whatever the sink throws: an outcome that is not known leaves the crate whole too");
    CHECK(down.rows.contains("crate-3"), "and nothing was deleted");
    down.remove_odd = false;
    CHECK(third.before_crack(true, "crate-3", kFirstDrop) == CrackVerdict::Cracks && down.rows.empty(), "the break-open tried again, with the database back, cracks it");

    // A stale crate whose id was laid again since: its row is not the row of the drop it names, and the later row stays. It is a stale crate (Gone) that does not crack: this test asserted
    // `Cracks` until the second correctness run of 57235890d, which loots a crate twice when its row went with a pick-up that landed.
    Fake later;
    CrateGround fourth(later);
    later.rows["crate-4"] = row_of("crate-4", 100, true, kSecondDrop);
    CHECK(fourth.before_crack(true, "crate-4", kFirstDrop) == CrackVerdict::Gone, "no row is of the crate's own drop: it is stale, it does not crack");
    CHECK(later.rows.contains("crate-4") && later.removed_drops.empty(), "the row of a later drop of the same id is not touched, and no delete was asked");
    std::puts("  [ok] a crate loses its row before it cracks, and a failed delete leaves it whole with its row");
}

// A delete that COMMITTED but threw (the connection was lost before the answer) is not a refusal: its row is gone. Refused, the crate kept `stored` true in memory with no row, and the
// next durable picker's `take` found 0 rows (GroundCrateGone) and took a whole crate off the ground. The delete that threw is read back, as a pick-up that threw is.
void test_a_delete_that_committed_but_threw_goes_on() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 100, true, kFirstDrop);
    fake.remove_lost_answer = true;
    CHECK(ground.before_crack(true, "crate-1", kFirstDrop) == CrackVerdict::Cracks, "the delete threw but the row is gone: the crate cracks, it is not refused");
    CHECK(fake.rows.empty(), "its row is gone");
    CHECK(fake.calls == std::vector<std::string>({"find", "remove", "find"}), "the row is read, deleted and, the delete having thrown, read back");

    Fake picked;
    CrateGround second(picked);
    picked.rows["crate-2"] = row_of("crate-2", 100, true, kFirstDrop);
    picked.remove_lost_answer = true;
    CHECK(second.take_row_first("crate-2", kFirstDrop) == RowFirstVerdict::Taken, "a memory-only picker whose delete committed but threw goes on to place the crate: the row is gone");
    CHECK(picked.rows.empty(), "and its row is gone");

    // The row still there after the throw: nothing committed, the crate stays whole with its row.
    Fake stayed;
    CrateGround third(stayed);
    stayed.rows["crate-3"] = row_of("crate-3", 100, true, kFirstDrop);
    stayed.remove_down = true;
    CHECK(third.before_crack(true, "crate-3", kFirstDrop) == CrackVerdict::Refused, "a delete that threw with the row still there: refused");
    CHECK(third.take_row_first("crate-3", kFirstDrop) == RowFirstVerdict::Refused, "and a memory-only picker's too");
    CHECK(stayed.rows.contains("crate-3") && stayed.calls == std::vector<std::string>({"find", "remove", "find", "find", "remove", "find"}), "the row stays, read back after each throw");

    // The read-back itself fails: neither is known, so the crate is refused and left as it is.
    Fake unknown;
    CrateGround fourth(unknown);
    unknown.rows["crate-4"] = row_of("crate-4", 100, true, kFirstDrop);
    unknown.remove_lost_answer = true;
    unknown.find_down_after_remove = true;
    CHECK(fourth.before_crack(true, "crate-4", kFirstDrop) == CrackVerdict::Refused, "a delete that threw, whose read-back fails: unknown, refused");
    std::puts("  [ok] a delete that committed but threw goes on, as a pick-up that threw is read back");
}

// A STORED crate with no row of its drop is stale: a durable picker's pick-up landed with its read-back unknown (PickupVerdict::Unknown), or another delete committed, and nobody told memory. The
// crate on the ground was cracked all the same ("no row to delete" read as "fine"), its loot rolled while the original lay on somebody's back: looted twice. It is Gone now: nothing cracks,
// nothing is placed on a bot's back, and nothing is deleted (the row of a later drop of the same id stays).
void test_a_stored_crate_with_no_row_of_its_drop_is_stale() {
    Fake fake;
    CrateGround ground(fake);
    CHECK(ground.before_crack(true, "crate-1", kFirstDrop) == CrackVerdict::Gone, "a stored crate with no row at all is stale: it does not crack");
    CHECK(fake.calls == std::vector<std::string>({"find"}) && fake.removed_drops.empty(), "the row was read, and nothing was deleted: there was nothing of its drop to delete");
    CHECK(ground.take_row_first("crate-1", kFirstDrop) == RowFirstVerdict::Gone, "a memory-only picker's pick-up of it: stale, nothing is placed on their back");
    CHECK(fake.calls == std::vector<std::string>({"find", "find"}) && fake.removed_drops.empty(), "read again, still nothing deleted");

    // A row that cannot be read tells nothing: refused, the crate left as it is, nothing deleted.
    Fake blind;
    CrateGround second(blind);
    blind.find_down = true;
    blind.rows["crate-2"] = row_of("crate-2", 100, true, kFirstDrop);
    CHECK(second.before_crack(true, "crate-2", kFirstDrop) == CrackVerdict::Refused, "a row that cannot be read: not 'stale', not 'cracks': refused");
    CHECK(second.take_row_first("crate-2", kFirstDrop) == RowFirstVerdict::Refused, "and a memory-only picker's pick-up too");
    CHECK(blind.rows.contains("crate-2") && blind.removed_drops.empty() && blind.calls == std::vector<std::string>({"find", "find"}), "nothing was deleted without the read");

    // A stored crate that names no drop is a caller's mistake (the store refuses a drop of 0): left as it is, never taken for a stale crate and taken off the ground.
    Fake nameless;
    CrateGround third(nameless);
    CHECK(third.before_crack(true, "crate-3", 0) == CrackVerdict::Refused && third.take_row_first("crate-3", 0) == RowFirstVerdict::Refused, "a drop of 0 is refused, not Gone");
    CHECK(nameless.calls.empty(), "and the table is not asked");

    // The chain the findings meet in: a delete that threw whose read-back failed is refused (unknown) with the crate whole, `stored` still true. If that delete had landed, the crate is stale,
    // and the NEXT ask settles it: Gone, where it used to crack with no row to delete and be looted a second time.
    Fake chain;
    CrateGround fourth(chain);
    chain.rows["crate-4"] = row_of("crate-4", 100, true, kFirstDrop);
    chain.remove_lost_answer = true;
    chain.find_down_after_remove = true;
    CHECK(fourth.before_crack(true, "crate-4", kFirstDrop) == CrackVerdict::Refused && chain.rows.empty(), "the delete landed, its answer and the read-back were lost: refused, the crate left as it is");
    chain.find_down_after_remove = false;
    CHECK(fourth.before_crack(true, "crate-4", kFirstDrop) == CrackVerdict::Gone, "the next break-open reads no row: the crate is stale, it does not crack");
    std::puts("  [ok] a stored crate with no row of its drop is stale: Gone, nothing cracks or is placed");
}

void test_the_restore_stands_every_row_on_its_own_clock() {
    Fake fake;
    CrateGround ground(fake);
    fake.rows["crate-1"] = row_of("crate-1", 100);
    fake.rows["crate-2"] = row_of("crate-2", 43199.5);
    fake.rows["crate-3"] = row_of("crate-3", 5);
    const auto result = ground.restore(kNow);
    CHECK(result.read && result.restored == 3 && result.left_out == 0, "three rows, three crates");
    CHECK(fake.stood.size() == 3, "each stood once");
    for (const auto& crate : fake.stood) {
        const auto& source = fake.rows.at(crate.item.id);
        CHECK(crate.expires_at == kNow + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(source.remaining_seconds)),
              "each crate's deadline is the steady now plus the seconds its row has left");
        CHECK(crate.dropped_by_name == "Ymir" && crate.died && crate.came_from == source.crate.came_from && crate.landing.rest[2] == 60.7,
              "and the crate is the row's");
        CHECK(crate.stored, "and a stored one: its pick-up takes the row, its expiry deletes it");
        CHECK(crate.row_dropped_at == source.crate.row_dropped_at && crate.row_dropped_at != 0, "and it keeps the drop its row is, which that expiry deletes it by");
    }
    CHECK(fake.removed.empty(), "a restore deletes nothing");
    std::puts("  [ok] the restore stands every row on its own clock");
}

void test_an_empty_table_restores_nothing() {
    Fake fake;
    CrateGround ground(fake);
    const auto result = ground.restore(kNow);
    CHECK(result.read && result.restored == 0 && result.left_out == 0 && fake.stood.empty(), "nothing lying there, nothing stood");
    std::puts("  [ok] an empty table restores nothing");
}

void test_a_row_that_cannot_be_stood_is_left_out_and_the_rest_stand() {
    // No creation state: crate_rules::crate_can_be_told refuses it, and it is never offered to the sink.
    Fake bare;
    CrateGround first(bare);
    bare.rows["crate-1"] = row_of("crate-1", 100);
    bare.rows["crate-2"] = row_of("crate-2", 100, /*with_creation=*/false);
    bare.rows["crate-3"] = row_of("crate-3", 100);
    const auto a = first.restore(kNow);
    CHECK(a.read && a.restored == 2 && a.left_out == 1, "the crate without creation state is left out");
    CHECK(bare.stood.size() == 2 && bare.stood[0].item.id == "crate-1" && bare.stood[1].item.id == "crate-3", "the rest stand, in order");
    CHECK(bare.calls == std::vector<std::string>({"load", "stand", "stand"}), "the sink was never asked to stand it");
    CHECK(bare.rows.contains("crate-2") && bare.removed.empty(), "left out is not deleted: its row stays, its clock runs, `load` deletes it once past");

    // No NetGUID block left.
    Fake blockless;
    CrateGround second(blockless);
    blockless.blocks = 1;
    blockless.rows["crate-1"] = row_of("crate-1", 100);
    blockless.rows["crate-2"] = row_of("crate-2", 100);
    blockless.rows["crate-3"] = row_of("crate-3", 100);
    const auto b = second.restore(kNow);
    CHECK(b.restored == 1 && b.left_out == 2 && blockless.stood.size() == 1, "a crate with no block is left out");
    CHECK(blockless.rows.size() == 3 && blockless.removed.empty(), "all three rows stay");

    // A sink that throws for one.
    Fake throwing;
    CrateGround third(throwing);
    throwing.stand_throws = true;
    throwing.rows["crate-1"] = row_of("crate-1", 100);
    throwing.rows["crate-2"] = row_of("crate-2", 100);
    const auto c = third.restore(kNow);
    CHECK(c.restored == 0 && c.left_out == 2 && throwing.rows.size() == 2, "a throw leaves the crate out and the loop goes on to the next");
    std::puts("  [ok] a row that cannot be stood is left out, its row stays, the rest stand");
}

void test_a_restore_that_cannot_read_the_table_lets_the_start_go_on() {
    Fake fake;
    CrateGround ground(fake);
    fake.load_down = true;
    fake.rows["crate-1"] = row_of("crate-1", 100);
    const auto result = ground.restore(kNow);
    CHECK(!result.read && result.restored == 0 && result.left_out == 0, "the failure is the result, not a throw");
    CHECK(fake.stood.empty() && fake.removed.empty() && fake.rows.size() == 1 && fake.calls == std::vector<std::string>{"load"}, "nothing is stood or deleted: the rows stay for the next start");
    std::puts("  [ok] a table that cannot be read is said and the start goes on");
}

}  // namespace

int main() {
    test_a_crate_comes_back_from_its_row_as_it_lay();
    test_a_row_is_written_for_the_settings_seconds();
    test_a_killed_mules_crate_is_written_with_its_real_expiry();
    test_a_crate_keeps_its_flags_through_its_row();
    test_a_restored_crate_that_was_lost_is_still_loot();
    test_the_deadline_is_the_steady_clock_plus_the_seconds_left();
    test_a_pick_up_writes_its_row_by_the_crate_and_the_picker();
    test_a_pick_up_over_a_missing_row_removes_the_stale_crate();
    test_a_pick_up_that_committed_nothing_leaves_the_row();
    test_an_unknown_pick_up_is_read_back();
    test_the_expiry_deletes_the_row_and_never_throws();
    test_the_expiry_of_a_stale_crate_leaves_the_row_of_a_later_drop();
    test_a_memory_only_picker_deletes_the_row_first_and_a_failed_delete_refuses_the_pick_up();
    test_a_crate_loses_its_row_before_it_cracks_and_a_failed_delete_leaves_it_whole();
    test_a_delete_that_committed_but_threw_goes_on();
    test_a_stored_crate_with_no_row_of_its_drop_is_stale();
    test_the_restore_stands_every_row_on_its_own_clock();
    test_an_empty_table_restores_nothing();
    test_a_row_that_cannot_be_stood_is_left_out_and_the_rest_stand();
    test_a_restore_that_cannot_read_the_table_lets_the_start_go_on();
    std::printf("test_crate_ground: %d checks passed\n", g_checks);
    return 0;
}
