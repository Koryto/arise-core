// The rules of crates on the ground (world/dropped_crates.h, docs/trading.md
// "M5 as built"): config/trade.json's settings and what they refuse, where a
// dropped crate lands (retail's two drops), who may pick one up and when a
// pick-up's IC ticks, and the in-memory registry -- its serials, its
// lookup by InteractableComponent and its expiry -- on the one clock every
// crate on the ground lies by, 12 hours from the moment it touched it
// (#646).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/dropped_crates.h"
#include "world/death_crate_drop.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifndef AOC_TEST_TRADE_SETTINGS
#define AOC_TEST_TRADE_SETTINGS "config/trade.json"
#endif

using namespace aoc::world;
using namespace std::chrono_literals;

namespace {

bool refused(const char* text) {
    try {
        CrateDropSettings::from_json(nlohmann::json::parse(text));
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    // ---- config/trade.json ------------------------------------------------
    {
        const CrateDropSettings defaults;
        // One clock, 12 hours (the user's rule of 2026-11-01 on #646: "crates dont disapear, they should exist in the world, like
        // a 12 hour timer"), here and in the shipped file.
        assert(defaults.dropped_crate_seconds == 43200 && defaults.drop_delay_seconds == 0.65);
        assert(defaults.pickup_seconds == 1.0 && defaults.pickup_reach_cm == 500);
        // A missing file is the defaults; the repo's own file names them.
        assert(CrateDropSettings::load("no/such/trade.json").dropped_crate_seconds == 43200);
        const auto shipped = CrateDropSettings::load(AOC_TEST_TRADE_SETTINGS);
        assert(shipped.dropped_crate_seconds == 43200 && shipped.drop_delay_seconds == 0.65);
        {
            std::ifstream file(AOC_TEST_TRADE_SETTINGS);
            const auto document = nlohmann::json::parse(file);
            assert(document.at("dropped_crate_seconds") == 43200);
            assert(!document.contains("dropped_crate_departed_seconds"));   // the second clock is gone from the file
        }
        assert(shipped.pickup_seconds == 1.0 && shipped.pickup_reach_cm == 500);
        // The trade's other keys are passed over; these are read.
        const auto set = CrateDropSettings::from_json(nlohmann::json::parse(
            R"({"pack_on_purchase": true, "dropped_crate_seconds": 30, "drop_crate_delay_seconds": 0,
                "crate_pickup_seconds": 0, "crate_pickup_reach_cm": 800})"));
        assert(set.dropped_crate_seconds == 30 && set.drop_delay_seconds == 0 && set.pickup_seconds == 0 &&
               set.pickup_reach_cm == 800);
        // A leftover key of the earlier two-clock rule in an operator's own file is passed over like any key the settings do not
        // name: not read, not refused, even where it was out of range.
        assert(CrateDropSettings::from_json(nlohmann::json::parse(R"({"dropped_crate_departed_seconds": 60})"))
                   .dropped_crate_seconds == 43200);
        assert(CrateDropSettings::from_json(nlohmann::json::parse(
                   R"({"dropped_crate_departed_seconds": 0, "dropped_crate_seconds": 30})")).dropped_crate_seconds == 30);
        assert(refused(R"({"dropped_crate_seconds": 0})"));
        assert(refused(R"({"dropped_crate_seconds": "long"})"));
        assert(refused(R"({"drop_crate_delay_seconds": -1})"));
        assert(refused(R"({"crate_pickup_seconds": 31})"));
        assert(refused(R"({"crate_pickup_reach_cm": 50})"));
        assert(refused(R"([1, 2])"));
        // A despawning crate mule lays its crates down unless the file says
        // otherwise (world/mule_cargo_drop.h); the repo's file says it is on.
        assert(defaults.mule_drops_crates && shipped.mule_drops_crates && set.mule_drops_crates);
        assert(CrateDropSettings::load("no/such/trade.json").mule_drops_crates);
        assert(!CrateDropSettings::from_json(nlohmann::json::parse(R"({"mule_despawn_drops_crates": false})"))
                    .mule_drops_crates);
        assert(refused(R"({"mule_despawn_drops_crates": "yes"})"));
        assert(refused(R"({"mule_despawn_drops_crates": 1})"));
        // A carrier who dies leaves the crate on their back on the ground
        // unless the file says otherwise (world/death_crate_drop.h); the
        // repo's file says it is on. The two switches are each their own.
        assert(defaults.death_drops_crate && shipped.death_drops_crate && set.death_drops_crate);
        {
            std::ifstream file(AOC_TEST_TRADE_SETTINGS);
            const auto document = nlohmann::json::parse(file);
            assert(document.contains("death_drops_crate") && document.at("death_drops_crate").is_boolean());
        }
        assert(CrateDropSettings::load("no/such/trade.json").death_drops_crate);
        const auto off = CrateDropSettings::from_json(nlohmann::json::parse(R"({"death_drops_crate": false})"));
        assert(!off.death_drops_crate && off.mule_drops_crates);
        assert(!CrateDropSettings::from_json(nlohmann::json::parse(R"({"mule_despawn_drops_crates": false})"))
                    .mule_drops_crates);
        assert(CrateDropSettings::from_json(nlohmann::json::parse(R"({"mule_despawn_drops_crates": false})"))
                   .death_drops_crate);
        assert(refused(R"({"death_drops_crate": "no"})"));
        assert(refused(R"({"death_drops_crate": 0})"));
        assert(refused(R"({"death_drops_crate": null})"));
        // A player on probation picks up no crate of another account (the rule of 2026-10-28) unless the file
        // switches Round 18 #9's rule on. The code's default stays off (a file without the key fails closed); the
        // repo's file ships it on since the owner's yes on 2026-11-07. Its own switch.
        assert(!defaults.probation_takes_dropped_crates && !set.probation_takes_dropped_crates);
        assert(shipped.probation_takes_dropped_crates);
        {
            std::ifstream file(AOC_TEST_TRADE_SETTINGS);
            const auto document = nlohmann::json::parse(file);
            assert(document.contains("probation_takes_dropped_crates") && document.at("probation_takes_dropped_crates").is_boolean());
        }
        assert(!CrateDropSettings::load("no/such/trade.json").probation_takes_dropped_crates);
        const auto opened = CrateDropSettings::from_json(nlohmann::json::parse(R"({"probation_takes_dropped_crates": true})"));
        assert(opened.probation_takes_dropped_crates && opened.death_drops_crate && opened.mule_drops_crates);
        assert(refused(R"({"probation_takes_dropped_crates": "yes"})"));
        assert(refused(R"({"probation_takes_dropped_crates": 1})"));
    }

    // ---- Where it lands ----------------------------------------------------
    {
        // drop_commodity_crate_b: the pawn at (-1268191.7, -464194.7, 5640.2),
        // yaw 41.078; the crate spawned at (-1268138.9, -464148.7, 5569.8) and
        // came to rest at z 5600.
        const auto coa = crate_landing({-1268191.7, -464194.7, 5640.2}, 41.077880859375);
        assert(std::abs(coa.spawn[0] - -1268138.9) < 0.1 && std::abs(coa.spawn[1] - -464148.7) < 0.1);
        assert(std::abs(coa.spawn[2] - 5569.8) < 0.01 && std::abs(coa.rest[2] - 5600.0) < 0.01);
        assert(coa.rest[0] == coa.spawn[0] && coa.rest[1] == coa.spawn[1]);
        // drop_crate, on a slope: 70.1 cm ahead where this server says 70,
        // 67.9 below where it says 70.4 -- within 4 cm on flat ground's rule.
        const auto lance = crate_landing({-614618.4, 389492.2, 12840.3}, 307.584228515625);
        assert(std::hypot(lance.spawn[0] - -614572.4, lance.spawn[1] - 389439.3) < 5.0);
        assert(lance.yaw_deg == 307.584228515625);
        // A yaw out of range is wrapped.
        assert(std::abs(crate_landing({0, 0, 0}, -90).yaw_deg - 270) < 1e-9);
        assert(std::abs(crate_landing({0, 0, 0}, 90).spawn[1] - 70) < 1e-9);
    }

    // ---- Who may pick it up ------------------------------------------------
    {
        DroppedCrate crate;
        assert(decide_crate_pickup(nullptr, "a", false, false, 10.0, 500) == CratePickupRefusal::Gone);
        assert(decide_crate_pickup(&crate, "a", false, false, 10.0, 500) == CratePickupRefusal::None);
        // Anyone, not only the dropper: the crate names no owner here.
        crate.dropped_by_id = "someone else";
        assert(decide_crate_pickup(&crate, "a", false, false, 499.0, 500) == CratePickupRefusal::None);
        assert(decide_crate_pickup(&crate, "a", false, true, 10.0, 500) == CratePickupRefusal::BackFull);
        assert(crate_pickup_callout(CratePickupRefusal::BackFull) ==
               "Cannot pickup crate.  Only one crate may be carried.");  // ICD_CargoActor's own FailMessage
        assert(decide_crate_pickup(&crate, "a", false, false, 501.0, 500) == CratePickupRefusal::TooFar);
        assert(decide_crate_pickup(&crate, "a", false, false, std::nullopt, 500) == CratePickupRefusal::TooFar);
        assert(decide_crate_pickup(&crate, "a", true, false, 10.0, 500) == CratePickupRefusal::Dead);
        crate.picker = "b";
        assert(decide_crate_pickup(&crate, "a", false, false, 10.0, 500) == CratePickupRefusal::Busy);
        assert(decide_crate_pickup(&crate, "b", false, false, 10.0, 500) == CratePickupRefusal::None);
        for (const auto why : {CratePickupRefusal::Gone, CratePickupRefusal::Busy, CratePickupRefusal::TooFar,
                               CratePickupRefusal::Dead})
            assert(!crate_pickup_callout(why).empty());
    }

    // ---- Probation (docs/accounts.md "Probation"): a crate of another account does not change hands when either account is restricted ----
    {
        // crate_probation_blocks(own, picker_restricted, dropper_restricted)
        assert(!crate_probation_blocks(false, false, false));
        assert(crate_probation_blocks(false, true, false) && crate_probation_blocks(false, false, true) && crate_probation_blocks(false, true, true));
        assert(!crate_probation_blocks(true, true, true) && !crate_probation_blocks(true, true, false));   // one's own crate always
        // Round 18 #9 ("New players cannot pick up dropped commodity crates"), config/trade.json probation_takes_dropped_crates on:
        // crate_probation_blocks(own, picker_restricted, dropper_restricted, loot, picker_takes_dropped)
        assert(!crate_probation_blocks(false, true, false, false, true));    // a new player picks up a crate another player dropped for them
        assert(crate_probation_blocks(false, true, false, true, true));      // ... but loots none: a death's or a destroyed wagon's crate
        assert(crate_probation_blocks(false, false, true, false, true) && crate_probation_blocks(false, true, true, false, true));   // a new account hands no crate on
        assert(crate_probation_blocks(false, false, true, true, true));
        assert(!crate_probation_blocks(false, false, false, true, true) && !crate_probation_blocks(false, false, false, false, true));   // nobody on probation: anything
        assert(!crate_probation_blocks(true, true, true, true, true));       // one's own crate always, loot or not
        // Off: the rule of 2026-10-28, any crate of another account, loot or not.
        assert(crate_probation_blocks(false, true, false, false, false) && crate_probation_blocks(false, true, false, true, false));
        assert(!crate_probation_blocks(false, false, false, false, false));
        {
            // What is loot: a crate somebody lost, not one laid down on purpose (a drop, a logout, a mule's bags).
            DroppedCrate laid;
            assert(!crate_is_loot(laid));
            DroppedCrate departed;
            departed.came_from = "saddle bag 1 of Alpine Baghorn Crate Mule";
            assert(!crate_is_loot(departed));
            DroppedCrate death;
            death.died = true;
            assert(crate_is_loot(death));
            DroppedCrate wreck;
            wreck.came_from = "slot 1 of Anna's wagon";
            wreck.wagon_wrecked = true;
            assert(crate_is_loot(wreck));
            // A mule killed in a fight, or put away while its owner lay dead (ridden or not): what the fight left.
            DroppedCrate killed_mule;
            killed_mule.came_from = "saddle bag 2 of Alpine Baghorn Crate Mule";
            killed_mule.mule_lost = true;
            assert(crate_is_loot(killed_mule));
        }
        DroppedCrate crate;
        crate.dropped_by_id = "someone else";
        crate.dropped_by_account = "0123456789abcdef0123456789abcdef";
        assert(decide_crate_pickup(&crate, "a", false, false, 10.0, 500, false) == CratePickupRefusal::None);
        assert(decide_crate_pickup(&crate, "a", false, false, 10.0, 500, true) == CratePickupRefusal::Probation);
        // Gone and Dead come first; the rest (a full back, too far, busy) are not asked of a player who may not pick it up anyway.
        assert(decide_crate_pickup(nullptr, "a", false, false, 10.0, 500, true) == CratePickupRefusal::Gone);
        assert(decide_crate_pickup(&crate, "a", true, false, 10.0, 500, true) == CratePickupRefusal::Dead);
        assert(decide_crate_pickup(&crate, "a", false, true, 501.0, 500, true) == CratePickupRefusal::Probation);
        assert(!crate_pickup_callout(CratePickupRefusal::Probation).empty() && crate_pickup_callout(CratePickupRefusal::Probation).find("probation") == std::string_view::npos);
    }

    // ---- The pick-up's ticks ------------------------------------------------
    {
        // Retail's: the start, then fourteen ticks over the second (pickup_crate
        // pkt172-223), the lock after.
        assert(pickup_ticks_due(0ms, 1000ms) == 0);
        assert(pickup_ticks_due(66ms, 1000ms) == 0 && pickup_ticks_due(67ms, 1000ms) == 1);
        assert(pickup_ticks_due(1000ms, 1000ms) == 14 && pickup_ticks_due(5000ms, 1000ms) == 14);
        assert(pickup_ticks_due(500ms, 0ms) == 0);
    }

    // ---- The registry ------------------------------------------------------
    {
        DroppedCrates crates;
        const auto now = std::chrono::steady_clock::now();
        DroppedCrate one;
        one.actor = {0x1000100, 60, 7};
        one.expires_at = now + 600s;
        DroppedCrate two;
        two.actor = {0x1000200, 60, 9};
        two.expires_at = now + 10s;
        const auto first = crates.add(one).serial;
        const auto second = crates.add(two).serial;
        assert(first == 1 && second == 2 && crates.size() == 2);
        // A 78 names the IC, actor + 8, by the whole GUID.
        assert(crates.by_interactable({0x1000108, 60, 7}, 8)->serial == first);
        assert(crates.by_interactable({0x1000208, 60, 9}, 8)->serial == second);
        assert(!crates.by_interactable({0x1000108, 60, 8}, 8));   // another randomizer
        assert(!crates.by_interactable({0x1000100, 60, 7}, 8));   // the actor itself
        // Expiry: the one whose time is up, unless a pick-up is under way.
        assert(crates.expired(now).empty());
        assert(crates.expired(now + 11s) == std::vector<uint64_t>{second});
        crates.find(second)->picker = "client";
        assert(crates.expired(now + 11s).empty());
        assert(crates.expired(now + 601s) == std::vector<uint64_t>{first});
        crates.remove(first);
        assert(!crates.find(first) && crates.size() == 1);
        // Serials are never reused.
        assert(crates.add(one).serial == 3);
    }

    // One clock (#646: "I logged out briefly and then it was gone"): a crate lies `dropped_crate_seconds` -- 12 hours -- from the
    // moment it touched the ground, whatever put it there: a General_DropCrate, a logout with it on the back, a mule that went with
    // its owner, a death. Nothing restarts it, so the owner coming back and going again moves no crate's time; the registry has no
    // call that could (the source pin below).
    {
        const CrateDropSettings settings;
        const auto lies = std::chrono::milliseconds(static_cast<int64_t>(std::llround(settings.dropped_crate_seconds * 1000.0)));
        assert(lies == 12h);
        DroppedCrates crates;
        const auto now = std::chrono::steady_clock::now();
        const auto lay = [&](const char* owner, std::chrono::steady_clock::time_point touched_ground) {
            DroppedCrate crate;
            crate.dropped_by_id = owner;
            crate.expires_at = touched_ground + lies;   // crate_drop.inl `build_dropped_crate`
            return crates.add(crate).serial;
        };
        // A crate has no row in item.ground_crates until the one who lays it writes it (#646, `stored`): the registry's default is the memory-only crate.
        DroppedCrate fresh;
        assert(!fresh.stored);
        const auto dropped = lay("delulu", now);          // her General_DropCrate
        const auto logout = lay("delulu", now + 1h);      // off her back as she logged out
        const auto mule = lay("delulu", now + 2h);        // out of her mule's saddle bag
        const auto other = lay("someone", now + 3h);      // another character's
        // 12 h is the boundary, each from its own laying down.
        assert(crates.expired(now + 12h - 1s).empty());
        assert(crates.expired(now + 12h) == std::vector<uint64_t>{dropped});
        assert(crates.expired(now + 13h - 1s) == std::vector<uint64_t>{dropped});
        assert(crates.expired(now + 13h) == (std::vector<uint64_t>{dropped, logout}));
        assert(crates.expired(now + 14h) == (std::vector<uint64_t>{dropped, logout, mule}));
        assert(crates.expired(now + 15h) == (std::vector<uint64_t>{dropped, logout, mule, other}));
        // A crate being picked up is not taken from under its picker, then or later.
        crates.find(dropped)->picker = "client";
        assert(crates.expired(now + 15h) == (std::vector<uint64_t>{logout, mule, other}));
    }

    // The second clock is gone from the sources (#646): no wait for an owner who is away, no hold as one leaves, no rearm as one
    // returns. A crate laid down for a logout or a mule is built in `build_dropped_crate` like any other. These names are not in the
    // files, not even in a comment.
    {
        const std::filesystem::path root = AOC_REPO_ROOT;
        for (const char* file : {"src/world/dropped_crates.h", "src/net/game_server/crate_drop.inl", "src/net/game_server/crate_drop.cpp",
                                 "src/net/game_server/game_server.cpp", "config/trade.json"}) {
            std::ifstream input(root / file, std::ios::binary);
            assert(input);
            std::ostringstream contents;
            contents << input.rdbuf();
            const std::string text = contents.str();
            for (const char* name : {"rearm_for_owner", "hold_departed_crates", "rearm_departed_crates", "departing_owner_id",
                                     "owner_departed", "dropped_crate_departed_seconds"}) {
                if (text.find(name) != std::string::npos) std::fprintf(stderr, "%s still names %s\n", file, name);
                assert(text.find(name) == std::string::npos);
            }
        }
    }

    // Issue #915: a crate mule that dies locks its item for kMountReviveCooldownSeconds (600 s, 10 m) via
    // MountVitals::die, so the crates spilled from its saddle bags (mule_died = true) must outlive that 10-minute
    // self-revive lock by the normal dropped_crate_seconds pickup window (600 s + 12 hours). Ordinary drops and
    // voluntary/non-death mule dismissals (desummon_mount, mule_died = false) keep dropped_crate_seconds (12 hours).
    {
        const auto shipped = CrateDropSettings::load(AOC_TEST_TRADE_SETTINGS);
        assert(shipped.dropped_crate_seconds == 43200);
        assert(kMountReviveCooldownSeconds == 600.0);
        assert(dropped_crate_lifetime_seconds(shipped, false) == 43200.0);
        assert(dropped_crate_lifetime_seconds(shipped, true) == 43200.0 + 600.0);
        const auto lies = std::chrono::seconds(static_cast<int64_t>(shipped.dropped_crate_seconds));

        const auto at = [](std::chrono::steady_clock::time_point t, double s) {
            return t + std::chrono::milliseconds(static_cast<int64_t>(std::llround(s * 1000.0)));
        };
        const auto now = std::chrono::steady_clock::now();
        constexpr int64_t kDiedUnix = 1759400000;

        MountVitals dead_mule = MountVitals::full(1000.0f);
        dead_mule.die(kDiedUnix);
        assert(dead_mule.dead && dead_mule.locked(kDiedUnix));
        assert(dead_mule.seconds_left(kDiedUnix) == 600);

        const MountVitals dismissed_mule = MountVitals::full(1000.0f);
        assert(!dismissed_mule.dead && !dismissed_mule.locked(kDiedUnix));

        DroppedCrates crates;
        const auto lay = [&](const char* id, const char* came_from, bool mule_died) {
            DroppedCrate crate;
            crate.item.id = id;
            crate.dropped_by_id = "delulu";
            crate.came_from = came_from;
            crate.mule_died = mule_died;
            crate.expires_at = at(now, dropped_crate_lifetime_seconds(shipped, mule_died));
            return crates.add(crate).serial;
        };
        const auto dead_bag_1 = lay("dead-mule-crate-1", "saddle bag 1 of Alpine Baghorn Crate Mule", true);
        const auto dead_bag_2 = lay("dead-mule-crate-2", "saddle bag 2 of Alpine Baghorn Crate Mule", true);
        const auto dismissed_bag = lay("dismissed-mule-crate", "saddle bag 1 of Alpine Baghorn Crate Mule", false);
        const auto ordinary_drop = lay("ordinary-back-crate", "", false);

        // While the dead mule's 10-minute revive lock is active (t < 600 s), the mule cannot be resummoned and all
        // crates are still on the ground.
        bool revived = false;
        assert(dead_mule.locked(kDiedUnix + 599));
        (void)summoned_vitals(dead_mule, 1000.0f, kDiedUnix + 599, &revived);
        assert(!revived);
        assert(crates.expired(now + 599s).empty());

        // At t = 600 s / 601 s, the 10-minute mule respawn timer finishes and the mule can be resummoned.
        // Negative controls: the ordinary drop and the voluntarily dismissed mule's crate expire at dropped_crate_seconds.
        // Dead-mule cargo: both saddle-bag crates remain on the ground and available for pickup + reload.
        assert(!dead_mule.locked(kDiedUnix + 600));
        dead_mule = summoned_vitals(dead_mule, 1000.0f, kDiedUnix + 600, &revived);
        assert(revived && !dead_mule.dead);
        assert(crates.expired(now + 601s).empty());
        assert(crates.expired(now + lies - 1s).empty());
        assert(crates.expired(now + lies) == (std::vector<uint64_t>{dismissed_bag, ordinary_drop}));
        assert(crates.expired(now + lies + 1s) == (std::vector<uint64_t>{dismissed_bag, ordinary_drop}));
        crates.remove(dismissed_bag);
        crates.remove(ordinary_drop);

        assert(crates.expired(now + lies + 1s).empty());
        assert(crates.expired(now + lies + 599s).empty());
        assert(decide_crate_pickup(crates.find(dead_bag_1), "delulu", false, false, 100.0, shipped.pickup_reach_cm) ==
               CratePickupRefusal::None);
        assert(decide_crate_pickup(crates.find(dead_bag_2), "delulu", false, false, 100.0, shipped.pickup_reach_cm) ==
               CratePickupRefusal::None);

        // After the 10-minute revive lock plus the full pickup window, uncollected dead-mule crates expire normally.
        assert(crates.expired(now + lies + 601s) == (std::vector<uint64_t>{dead_bag_1, dead_bag_2}));
    }

    // A trade pack and a fish crate, off a hand, a dismissed mule or a
    // death, are each picked up by the dropper and by a second player. The
    // rule does not read the item or how the crate got there, so both kinds
    // and all three sources take the same path.
    {
        for (const char* from : {"", "saddle bag 1 of Alpine Baghorn Crate Mule"}) {
            for (const bool died : {false, true}) {
                if (from[0] != '\0' && died) continue;
                DroppedCrate crate;
                crate.dropped_by_id = "dropper";
                crate.came_from = from;
                crate.died = died;
                crate.item.id = died ? "fish-crate" : "trade-pack";
                assert(decide_crate_pickup(&crate, "dropper", false, false, 10.0, 500) == CratePickupRefusal::None);
                assert(decide_crate_pickup(&crate, "second", false, false, 10.0, 500) == CratePickupRefusal::None);
            }
        }
    }

    // Two players channel one crate. The first to finish takes it; the
    // other's channel is refused with this server's words (no capture shows
    // a race FailMessage; ICD_CargoActor's is only the full back). After
    // the first takes it, the crate is gone and nothing is left to copy.
    {
        DroppedCrates crates;
        DroppedCrate lying;
        lying.picker = "first";
        lying.item.id = "the-one";
        const auto serial = crates.add(lying).serial;
        auto* crate = crates.find(serial);
        assert(decide_crate_pickup(crate, "second", false, false, 10.0, 500) == CratePickupRefusal::Busy);
        assert(crate_pickup_callout(CratePickupRefusal::Busy) == "Someone else is picking up this crate.");
        assert(crate_pickup_callout(CratePickupRefusal::Busy) != crate_pickup_callout(CratePickupRefusal::BackFull));
        assert(crate_pickup_finishes(crate, "first"));
        assert(!crate_pickup_finishes(crate, "second"));
        assert(!crate_pickup_finishes(nullptr, "first"));
        const auto taken = crate->item.id;
        crates.remove(serial);
        assert(decide_crate_pickup(crates.find(serial), "second", false, false, 10.0, 500) == CratePickupRefusal::Gone);
        assert(crates.empty() && taken == "the-one");
    }

    // A dock 2 m over the landscape, the carrier standing on the dock: the
    // dock wins, so the crate is not left under it. A slope with only the
    // landscape uses that. Over water deeper than the reach, with no
    // structure, nothing: the caller keeps the living-drop height. A hand
    // drop from a pawn on the dock stays at the pawn, above the dock. Two
    // structures at one spot -- a dock over a walkway -- the nearer wins, a
    // tie the higher (found in review: one pick, not two).
    {
        constexpr double landscape = 1000;
        constexpr double dock = 1200;
        const auto on_dock = crate_floor_z(dock, kDeathCrateFloorReachCm, landscape, {dock});
        assert(on_dock && *on_dock == dock);
        const auto slope = crate_floor_z(1050, kDeathCrateFloorReachCm, landscape, {});
        assert(slope && *slope == landscape);
        assert(!crate_floor_z(5000, kDeathCrateFloorReachCm, landscape, {}));
        const auto tie = crate_floor_z(1100, 200, landscape, {dock});
        assert(tie && *tie == dock);
        constexpr double walkway = 1100;
        const auto on_walkway = crate_floor_z(1110, kDeathCrateFloorReachCm, landscape, {dock, walkway});
        assert(on_walkway && *on_walkway == walkway);
        const auto between_two = crate_floor_z(1150, 100, landscape, {walkway, dock});
        assert(between_two && *between_two == dock);
        const auto hand = crate_landing({0, 0, dock + 74.7}, 0);
        assert(hand.rest[2] > dock);
    }

    // ---- When a crate opens for a viewer who does not have it yet ------------
    // Client round of 2026-11-23: opened while its dropper's world loaded at login, the crate fell out of the client's world (read at z -1 764 495 in its memory) and was never seen.
    {
        aoc::world::DroppedCrate crate;
        assert(aoc::world::crate_opens_for(crate, 4999.0, 5000.0, false) && aoc::world::crate_opens_for(crate, 5000.0, 5000.0, false));
        assert(!aoc::world::crate_opens_for(crate, 5001.0, 5000.0, false));   // out of range
        assert(!aoc::world::crate_opens_for(crate, 0.0, 5000.0, true));       // the viewer's world is loading: not yet, however near
        crate.cracked = true;
        assert(!aoc::world::crate_opens_for(crate, 0.0, 5000.0, false));      // a cracked crate is not opened afresh
    }

    std::puts("test_dropped_crates: all checks passed");
    return 0;
}
