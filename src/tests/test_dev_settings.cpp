// These standalone regression checks must also run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "config/dev_settings.h"
#include <cassert>
#include <iostream>
#include <set>

using aoc::config::dev_settings::Entry;
using aoc::config::dev_settings::Kind;
using aoc::config::dev_settings::entries;
using aoc::config::dev_settings::detail::find_index;
using aoc::config::dev_settings::detail::resolve;

// resolve() is the pure parse/validate function the caching getters call --
// exercising it directly avoids setenv/unsetenv races with dev_settings'
// per-process cache (each real switch is only ever read once).
int main() {
    // defaults are applied when unset (env == nullptr), one kind each.
    const Entry bool_entry{"X", Kind::Bool, "0", "", 0, 0, "d", "a", "[X]"};
    assert(resolve(bool_entry, nullptr) == "0");
    const Entry uint_entry{"X", Kind::UInt, "7", "", 1, 1000, "d", "a", "[X]"};
    assert(resolve(uint_entry, nullptr) == "7");
    const Entry string_entry{"X", Kind::String, "fallback", "", 0, 0, "d", "a", "[X]"};
    assert(resolve(string_entry, nullptr) == "fallback");
    const Entry choice_entry{"X", Kind::Choice, "a", "a|b|c|d", 0, 0, "d", "a", "[X]"};
    assert(resolve(choice_entry, nullptr) == "a");

    // a valid env value is read.
    assert(resolve(bool_entry, "1") == "1");
    assert(resolve(uint_entry, "42") == "42");
    assert(resolve(string_entry, "hello") == "hello");
    assert(resolve(choice_entry, "C") == "c");  // case-insensitive

    // an invalid Choice or UInt falls back to the default.
    assert(resolve(uint_entry, "not-a-number") == "7");
    assert(resolve(uint_entry, "9999") == "7");   // above max
    assert(resolve(uint_entry, "0") == "7");      // below min
    assert(resolve(choice_entry, "z") == "a");
    assert(resolve(choice_entry, "") == "a");

    // every entry in all() has a non-empty name and description, and names
    // are unique.
    std::set<std::string_view> names;
    for (const auto& effective : aoc::config::dev_settings::all()) {
        assert(!effective.entry.name.empty());
        assert(!effective.entry.description.empty());
        assert(names.insert(effective.entry.name).second);
    }
    assert(!names.empty());

    // Real kEntries rows, looked up by name through the registry's own
    // table (never re-typed by hand) -- resolve() is pure, so no
    // setenv/unsetenv races.
    auto entry_named = [](std::string_view name) -> const Entry& {
        const int idx = find_index(name);
        assert(idx >= 0);
        return entries()[idx];
    };

    assert(resolve(entry_named("AOC_TETHER_REPLY_DELAY_MS"), "500") == "500");
    assert(resolve(entry_named("AOC_TETHER_REPLY_DELAY_MS"), "4000") == "4000");

    // "0" is the documented off value (docs/dev-settings.md) and sits below
    // the entry's own 1 minimum on purpose; it must resolve to itself
    // through the default-bypasses-range-check branch in resolve(), not by
    // rejecting "0" and warning (the fallback happens to also be "0", but
    // for the wrong reason, if that branch regresses).
    assert(resolve(entry_named("AOC_GATHERING_FORCE_QUALITY"), "0") == "0");

    // AOC_CERTIFICATION_CAPS: retail is the default, off lifts the caps, junk falls back to retail.
    assert(resolve(entry_named("AOC_CERTIFICATION_CAPS"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_CERTIFICATION_CAPS"), "OFF") == "off");
    assert(resolve(entry_named("AOC_CERTIFICATION_CAPS"), "none") == "retail");

    // AOC_RELOG_EFFECTS (docs/persistence.md "Effects across a relog"): a relog keeps its meals' and scrolls' buffs by
    // default, their clocks running; paused keeps what they had left, off loses them as before; junk falls back to runs.
    assert(entry_named("AOC_RELOG_EFFECTS").kind == Kind::Choice && entry_named("AOC_RELOG_EFFECTS").area == "abilities");
    assert(resolve(entry_named("AOC_RELOG_EFFECTS"), nullptr) == "runs");
    assert(resolve(entry_named("AOC_RELOG_EFFECTS"), "Paused") == "paused");
    assert(resolve(entry_named("AOC_RELOG_EFFECTS"), "off") == "off");
    assert(resolve(entry_named("AOC_RELOG_EFFECTS"), "frozen") == "runs");

    // AOC_DRAWN_SET_ATTACK_OFF, R4-2's off switch: off unless set to exactly 1, so the drawn set's attack alone is known
    // as shipped and anything but "1" keeps it so.
    assert(entry_named("AOC_DRAWN_SET_ATTACK_OFF").kind == Kind::Bool && entry_named("AOC_DRAWN_SET_ATTACK_OFF").area == "abilities");
    assert(resolve(entry_named("AOC_DRAWN_SET_ATTACK_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_DRAWN_SET_ATTACK_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_DRAWN_SET_ATTACK_OFF"), "yes") == "0");

    // AOC_UDP_TUNNEL: allow is the default, off is a valid third value (a live test before the account system), junk falls back.
    assert(resolve(entry_named("AOC_UDP_TUNNEL"), nullptr) == "allow");
    assert(resolve(entry_named("AOC_UDP_TUNNEL"), "off") == "off");
    assert(resolve(entry_named("AOC_UDP_TUNNEL"), "OFF") == "off");
    assert(resolve(entry_named("AOC_UDP_TUNNEL"), "require") == "require");
    assert(resolve(entry_named("AOC_UDP_TUNNEL"), "none") == "allow");

    // AOC_AUTH_DEVICE: off is the default (the launcher gate is rolled out in steps), log and require are the other two, junk falls back to off.
    assert(resolve(entry_named("AOC_AUTH_DEVICE"), nullptr) == "off");
    assert(resolve(entry_named("AOC_AUTH_DEVICE"), "log") == "log");
    assert(resolve(entry_named("AOC_AUTH_DEVICE"), "REQUIRE") == "require");
    assert(resolve(entry_named("AOC_AUTH_DEVICE"), "on") == "off");

    // AOC_AUTH_INTEGRITY and AOC_AUTH_MOD_SHA256 (docs/client-integrity.md): log is the safe rollout default, off/enforce are the other choices, junk falls back to log.
    assert(entry_named("AOC_AUTH_INTEGRITY").kind == Kind::Choice && entry_named("AOC_AUTH_INTEGRITY").area == "auth");
    assert(resolve(entry_named("AOC_AUTH_INTEGRITY"), nullptr) == "log");
    assert(resolve(entry_named("AOC_AUTH_INTEGRITY"), "off") == "off");
    assert(resolve(entry_named("AOC_AUTH_INTEGRITY"), "ENFORCE") == "enforce");
    assert(resolve(entry_named("AOC_AUTH_INTEGRITY"), "require") == "log");
    assert(entry_named("AOC_AUTH_MOD_SHA256").kind == Kind::String && entry_named("AOC_AUTH_MOD_SHA256").area == "auth");
    assert(resolve(entry_named("AOC_AUTH_MOD_SHA256"), nullptr).empty());
    assert(resolve(entry_named("AOC_AUTH_MOD_SHA256"), "aaaa,bbbb") == "aaaa,bbbb");

    // AOC_TPM_ROOTS: a path, empty by default (no roots: every TPM check is unverified/no_roots), taken as it is.
    assert(resolve(entry_named("AOC_TPM_ROOTS"), nullptr).empty());
    assert(resolve(entry_named("AOC_TPM_ROOTS"), "/etc/arise/tpm-roots.pem") == "/etc/arise/tpm-roots.pem");

    // AOC_PROBATION_*: 10 h played and 24 h of age by default, probation off at 0 hours, and the review of a linked account lasts until a moderator clears it at 0.
    assert(resolve(entry_named("AOC_PROBATION_HOURS"), nullptr) == "10");
    assert(resolve(entry_named("AOC_PROBATION_AGE_HOURS"), nullptr) == "24");
    assert(resolve(entry_named("AOC_PROBATION_DEVICE_HOURS"), nullptr) == "0");
    assert(resolve(entry_named("AOC_PROBATION_HOURS"), "0") == "0");        // 0 is a value here (probation off), not below the minimum
    assert(resolve(entry_named("AOC_PROBATION_HOURS"), "1000") == "1000");
    assert(resolve(entry_named("AOC_PROBATION_HOURS"), "1001") == "10");    // above the maximum: the default
    assert(resolve(entry_named("AOC_PROBATION_AGE_HOURS"), "8760") == "8760");
    assert(resolve(entry_named("AOC_PROBATION_AGE_HOURS"), "8761") == "24");
    assert(resolve(entry_named("AOC_PROBATION_DEVICE_HOURS"), "24") == "24");
    assert(resolve(entry_named("AOC_PROBATION_DEVICE_HOURS"), "x") == "0");

    assert(resolve(entry_named("AOC_FOLIAGE_REOPEN_MODE"), "B") == "b");
    assert(resolve(entry_named("AOC_FOLIAGE_REOPEN_MODE"), "x") == "a");

    // A completed cast's receipt moves with its schedule (docs/dev-settings.md, docs/abilities.md "Cancelling a cast";
    // move_running_cast): on unless set to exactly 1, so an unset or mistyped value keeps the fix.
    assert(entry_named("AOC_DIVINE_INFUSION_RECEIPT_OFF").kind == Kind::Bool);
    assert(entry_named("AOC_DIVINE_INFUSION_RECEIPT_OFF").area == "abilities");
    assert(resolve(entry_named("AOC_DIVINE_INFUSION_RECEIPT_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_DIVINE_INFUSION_RECEIPT_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_DIVINE_INFUSION_RECEIPT_OFF"), "yes") == "0");

    assert(resolve(entry_named("AOC_LOOTPILE_HAS_LOOT"), "1") == "1");
    assert(resolve(entry_named("AOC_LOOT_TOAST_MERGE"), "1") == "1");

    // Registered ahead of their own call sites (the gathering tuning file
    // and the gatherable-actor respawn override, docs/gathering-wire.md
    // "Rarity" / "Actor-Pfad (GatherableActor)") -- find_index() must still
    // resolve them, and each behaves like every other switch of its Kind.
    assert(find_index("AOC_GATHERING_TUNING") >= 0);
    assert(resolve(entry_named("AOC_GATHERING_TUNING"), nullptr) == "config/gathering-tuning.json");
    assert(resolve(entry_named("AOC_GATHERING_TUNING"), "config/custom-tuning.json") == "config/custom-tuning.json");

    assert(find_index("AOC_GATHERABLE_RESPAWN_SECONDS") >= 0);
    assert(resolve(entry_named("AOC_GATHERABLE_RESPAWN_SECONDS"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GATHERABLE_RESPAWN_SECONDS"), "3600") == "3600");
    // "0" is the documented off value and sits below the entry's own 1
    // minimum on purpose, same as AOC_GATHERING_FORCE_QUALITY above.
    assert(resolve(entry_named("AOC_GATHERABLE_RESPAWN_SECONDS"), "0") == "0");
    assert(resolve(entry_named("AOC_GATHERABLE_RESPAWN_SECONDS"), "90000") == "0"); // above max -> falls back to 0

    // The runtime half of the dev-tools gate: registered, off unless set to
    // exactly "1" (a dev build started without it must act like live).
    assert(find_index("AOC_DEV_TOOLS") >= 0);
    assert(resolve(entry_named("AOC_DEV_TOOLS"), nullptr) == "0");
    assert(resolve(entry_named("AOC_DEV_TOOLS"), "1") == "1");
    assert(resolve(entry_named("AOC_DEV_TOOLS"), "yes") == "0");

    // The PvP harm test switch is gone: every class asks retail's pair rule
    // (GameServer::pair_permissions), and no setting lets players harm each
    // other beyond it.
    assert(find_index("AOC_PVP_HARM") < 0);

    // A ground loot pile's lifetime (a harvest's overflow): emulator policy,
    // default 300 = LootPile::kDefaultExpirySeconds, valid 10-86400; out of
    // range or junk falls back to the default, so a pile never lives 0s.
    assert(find_index("AOC_LOOT_PILE_SECONDS") >= 0);
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), nullptr) == "300");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "60") == "60");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "86400") == "86400");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "0") == "300");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "9") == "300");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "86401") == "300");
    assert(resolve(entry_named("AOC_LOOT_PILE_SECONDS"), "five") == "300");

    // The drop log (docs/drop-log.md, docs/dev-settings.md): on by default, a UInt 0-1 and not a Bool (an unset Bool resolves to "0"), and each number
    // inside its range; a value outside it or junk falls back to the default, so a typo never switches the log off, makes a batch the database refuses
    // (more than 5000 rolls) or purges everything (0 days).
    for (const char* name : {"AOC_DROP_LOG", "AOC_DROP_LOG_FLUSH_INTERVAL_S", "AOC_DROP_LOG_BATCH_ROWS", "AOC_DROP_LOG_QUEUE_ROWS",
                             "AOC_DROP_LOG_RETENTION_DAYS", "AOC_DROP_LOG_EXPECTED_SAMPLES"}) {
        assert(find_index(name) >= 0);
        assert(entry_named(name).kind == Kind::UInt && entry_named(name).area == "drops");
    }
    assert(resolve(entry_named("AOC_DROP_LOG"), nullptr) == "1" && resolve(entry_named("AOC_DROP_LOG"), "0") == "0" &&
           resolve(entry_named("AOC_DROP_LOG"), "2") == "1");
    assert(resolve(entry_named("AOC_DROP_LOG_FLUSH_INTERVAL_S"), nullptr) == "10" && resolve(entry_named("AOC_DROP_LOG_FLUSH_INTERVAL_S"), "0") == "10" &&
           resolve(entry_named("AOC_DROP_LOG_FLUSH_INTERVAL_S"), "3600") == "3600" && resolve(entry_named("AOC_DROP_LOG_FLUSH_INTERVAL_S"), "3601") == "10");
    assert(resolve(entry_named("AOC_DROP_LOG_BATCH_ROWS"), nullptr) == "1000" && resolve(entry_named("AOC_DROP_LOG_BATCH_ROWS"), "5000") == "5000" &&
           resolve(entry_named("AOC_DROP_LOG_BATCH_ROWS"), "5001") == "1000" && resolve(entry_named("AOC_DROP_LOG_BATCH_ROWS"), "0") == "1000");
    assert(resolve(entry_named("AOC_DROP_LOG_QUEUE_ROWS"), nullptr) == "50000" && resolve(entry_named("AOC_DROP_LOG_QUEUE_ROWS"), "999") == "50000" &&
           resolve(entry_named("AOC_DROP_LOG_QUEUE_ROWS"), "1000000") == "1000000" && resolve(entry_named("AOC_DROP_LOG_QUEUE_ROWS"), "1000001") == "50000");
    assert(resolve(entry_named("AOC_DROP_LOG_RETENTION_DAYS"), nullptr) == "30" && resolve(entry_named("AOC_DROP_LOG_RETENTION_DAYS"), "0") == "30" &&
           resolve(entry_named("AOC_DROP_LOG_RETENTION_DAYS"), "365") == "365" && resolve(entry_named("AOC_DROP_LOG_RETENTION_DAYS"), "366") == "30");
    assert(resolve(entry_named("AOC_DROP_LOG_EXPECTED_SAMPLES"), nullptr) == "1000" && resolve(entry_named("AOC_DROP_LOG_EXPECTED_SAMPLES"), "0") == "0" &&
           resolve(entry_named("AOC_DROP_LOG_EXPECTED_SAMPLES"), "100000") == "100000" && resolve(entry_named("AOC_DROP_LOG_EXPECTED_SAMPLES"), "100001") == "1000");

    // The telemetry (docs/telemetry.md, docs/dev-settings.md): every family ships OFF and is a UInt 0-1; the intervals, bounds and retentions stay inside what the database
    // function takes (telemetry.note refuses more than 20000 rows) and what makes sense (a retention of 0 days would delete at once), a value outside falls back to the default.
    for (const char* name : {"AOC_TELEMETRY_COMBAT", "AOC_TELEMETRY_PROGRESSION", "AOC_TELEMETRY_ACTIONS", "AOC_TELEMETRY_POSITIONS", "AOC_TELEMETRY_SUSPECTS"}) {
        assert(find_index(name) >= 0 && entry_named(name).kind == Kind::UInt && entry_named(name).area == "telemetry");
        assert(resolve(entry_named(name), nullptr) == "0" && resolve(entry_named(name), "1") == "1" && resolve(entry_named(name), "2") == "0" && resolve(entry_named(name), "on") == "0");
    }
    assert(resolve(entry_named("AOC_TELEMETRY_POSITION_INTERVAL_S"), nullptr) == "5" && resolve(entry_named("AOC_TELEMETRY_POSITION_INTERVAL_S"), "0") == "5" &&
           resolve(entry_named("AOC_TELEMETRY_POSITION_INTERVAL_S"), "300") == "300" && resolve(entry_named("AOC_TELEMETRY_POSITION_INTERVAL_S"), "301") == "5");
    assert(resolve(entry_named("AOC_TELEMETRY_FLUSH_INTERVAL_S"), nullptr) == "10" && resolve(entry_named("AOC_TELEMETRY_FLUSH_INTERVAL_S"), "3601") == "10");
    assert(resolve(entry_named("AOC_TELEMETRY_BATCH_ROWS"), nullptr) == "5000" && resolve(entry_named("AOC_TELEMETRY_BATCH_ROWS"), "5001") == "5000" &&
           resolve(entry_named("AOC_TELEMETRY_BATCH_ROWS"), "0") == "5000");
    assert(resolve(entry_named("AOC_TELEMETRY_QUEUE_ROWS"), nullptr) == "50000" && resolve(entry_named("AOC_TELEMETRY_QUEUE_ROWS"), "999") == "50000" &&
           resolve(entry_named("AOC_TELEMETRY_QUEUE_ROWS"), "1000001") == "50000");
    for (const auto& [name, days] : {std::pair{"AOC_TELEMETRY_COMBAT_RETENTION_DAYS", "365"}, {"AOC_TELEMETRY_PROGRESSION_RETENTION_DAYS", "365"},
                                     {"AOC_TELEMETRY_SUSPECTS_RETENTION_DAYS", "365"}, {"AOC_TELEMETRY_ACTIONS_RETENTION_DAYS", "365"},
                                     {"AOC_TELEMETRY_POSITIONS_RETENTION_DAYS", "365"}, {"AOC_TELEMETRY_PRESENCE_RETENTION_DAYS", "365"}}) {
        assert(find_index(name) >= 0 && entry_named(name).kind == Kind::UInt && entry_named(name).area == "telemetry");
        assert(resolve(entry_named(name), nullptr) == days && resolve(entry_named(name), "0") == days && resolve(entry_named(name), "3650") == "3650" &&
               resolve(entry_named(name), "3651") == days);
    }
    assert(entry_named("AOC_TELEMETRY_TABLESPACE").kind == Kind::String && resolve(entry_named("AOC_TELEMETRY_TABLESPACE"), nullptr).empty() &&
           resolve(entry_named("AOC_TELEMETRY_TABLESPACE"), "bulk") == "bulk");

    // A UDP tunnel's idle timeout (docs/udp-tunnel.md section 4, #1675): 300 s by default, as UdpTunnels::kDefaultIdleTimeout,
    // never under two of the launcher's 15 s keepalives; a value outside 30-3600 falls back to the default.
    assert(entry_named("AOC_UDP_TUNNEL_IDLE_S").kind == Kind::UInt && entry_named("AOC_UDP_TUNNEL_IDLE_S").area == "net");
    assert(resolve(entry_named("AOC_UDP_TUNNEL_IDLE_S"), nullptr) == "300" && resolve(entry_named("AOC_UDP_TUNNEL_IDLE_S"), "60") == "60" &&
           resolve(entry_named("AOC_UDP_TUNNEL_IDLE_S"), "29") == "300" && resolve(entry_named("AOC_UDP_TUNNEL_IDLE_S"), "3601") == "300");

    // A vendor purchase's node tax reaches the vendor node's treasury (docs/dev-settings.md, docs/node-taxes.md "Treasury"):
    // on unless 0 is asked for.
    assert(entry_named("AOC_VENDOR_TAX_TREASURY").kind == Kind::Bool && entry_named("AOC_VENDOR_TAX_TREASURY").area == "trade");
    assert(resolve(entry_named("AOC_VENDOR_TAX_TREASURY"), nullptr) == "1");
    assert(resolve(entry_named("AOC_VENDOR_TAX_TREASURY"), "0") == "0");

    // A freehold's storage chest always opens the estate's window (docs/freeholds.md "The storage chest", #216 "Retail split"): the
    // switch that chose between the node's window and the estate's own is gone, from the table as from the docs, and nothing is left to
    // choose with.
    assert(find_index("AOC_FREEHOLD_STORAGE") < 0);

    // Freeholds overlapping Harbinger corrupted zones (#1888): suppressed by default (0), kept if 1.
    assert(find_index("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF") >= 0);
    assert(entry_named("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF").kind == Kind::Bool &&
           entry_named("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF").area == "freeholds");
    assert(resolve(entry_named("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF"), "yes") == "0");

    // Wilderness mob clearance around buildable freehold fences (#1908): 2000 cm default, 0 = off, max 10000 cm.
    assert(find_index("AOC_FREEHOLD_MOB_EXCLUSION_CM") >= 0);
    assert(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM").kind == Kind::UInt &&
           entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM").area == "freeholds");
    assert(resolve(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM"), nullptr) == "2000");
    assert(resolve(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM"), "0") == "0");
    assert(resolve(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM"), "5000") == "5000");
    assert(resolve(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM"), "10001") == "2000");
    assert(resolve(entry_named("AOC_FREEHOLD_MOB_EXCLUSION_CM"), "-1") == "2000");

    // A mayoral election's timer (docs/dev-settings.md, docs/mayor-elections.md "The timer"): the true end unless `retail` is asked for,
    // whatever the case; a typo falls back to the true end.
    assert(find_index("AOC_ELECTION_TIMER") >= 0);
    assert(entry_named("AOC_ELECTION_TIMER").kind == Kind::Choice && entry_named("AOC_ELECTION_TIMER").area == "nodes");
    assert(resolve(entry_named("AOC_ELECTION_TIMER"), nullptr) == "true-end");
    assert(resolve(entry_named("AOC_ELECTION_TIMER"), "true-end") == "true-end");
    assert(resolve(entry_named("AOC_ELECTION_TIMER"), "RETAIL") == "retail");
    assert(resolve(entry_named("AOC_ELECTION_TIMER"), "days") == "true-end");

    // A private test server's whole mayoral cycle in minutes (docs/dev-settings.md, docs/mayor-elections.md section 9): off unless a
    // length in range is asked for, so a length that is too short or too long leaves a server on the calendar.
    assert(find_index("AOC_ELECTION_TEST_SECONDS") >= 0);
    assert(entry_named("AOC_ELECTION_TEST_SECONDS").kind == Kind::UInt && entry_named("AOC_ELECTION_TEST_SECONDS").area == "nodes");
    assert(resolve(entry_named("AOC_ELECTION_TEST_SECONDS"), nullptr) == "0");
    assert(resolve(entry_named("AOC_ELECTION_TEST_SECONDS"), "120") == "120");
    assert(resolve(entry_named("AOC_ELECTION_TEST_SECONDS"), "9") == "0");
    assert(resolve(entry_named("AOC_ELECTION_TEST_SECONDS"), "86401") == "0");

    // The dispel guard (docs/dev-settings.md, abilities/dispel_hits.h): Purify and Shear leave internal cooldowns,
    // endless entries and summoning sickness unless 1 is asked for; anything but 1 keeps the guard.
    assert(find_index("AOC_DISPEL_GUARD_OFF") >= 0);
    assert(entry_named("AOC_DISPEL_GUARD_OFF").kind == Kind::Bool && entry_named("AOC_DISPEL_GUARD_OFF").area == "abilities");
    assert(resolve(entry_named("AOC_DISPEL_GUARD_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_DISPEL_GUARD_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_DISPEL_GUARD_OFF"), "yes") == "0");

    // A character that leaves the world dead (docs/dev-settings.md, docs/moving-a-player.md "A character that leaves
    // the world dead"): it comes back at its respawn point unless 1 is asked for; anything but 1 keeps it.
    assert(find_index("AOC_DEAD_DEPARTURE_RESPAWN_OFF") >= 0);
    assert(entry_named("AOC_DEAD_DEPARTURE_RESPAWN_OFF").kind == Kind::Bool &&
           entry_named("AOC_DEAD_DEPARTURE_RESPAWN_OFF").area == "abilities");
    assert(resolve(entry_named("AOC_DEAD_DEPARTURE_RESPAWN_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_DEAD_DEPARTURE_RESPAWN_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_DEAD_DEPARTURE_RESPAWN_OFF"), "yes") == "0");

    // Where a town's Cargo tab opens (docs/dev-settings.md, docs/warehouse.md section 1): retail's gate unless `any` is asked for, whatever the
    // case; a value that is neither -- a level's name, a typo -- falls back to retail, so nothing but the exact word opens Cargo below Village.
    assert(find_index("AOC_WAREHOUSE_CARGO_LEVEL") >= 0);
    assert(entry_named("AOC_WAREHOUSE_CARGO_LEVEL").kind == Kind::Choice && entry_named("AOC_WAREHOUSE_CARGO_LEVEL").area == "warehouse");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), "retail") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), "any") == "any");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), "ANY") == "any");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), "village") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CARGO_LEVEL"), "") == "retail");
    // The rank a citizen's storage expansions are judged at (docs/dev-settings.md, docs/warehouse.md section 1; round 10, Bug 1): the
    // citizen's own unless `commoner` is asked for, whatever the case; anything else, a rank's name or empty included, keeps retail's.
    assert(find_index("AOC_WAREHOUSE_CITIZEN_RANK") >= 0);
    assert(entry_named("AOC_WAREHOUSE_CITIZEN_RANK").kind == Kind::Choice && entry_named("AOC_WAREHOUSE_CITIZEN_RANK").area == "warehouse");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), "retail") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), "commoner") == "commoner");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), "COMMONER") == "commoner");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), "peasant") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CITIZEN_RANK"), "") == "retail");
    // One town per account and one mayoral ballot per account (docs/dev-settings.md, docs/citizenship.md section 8,
    // docs/mayor-elections.md section 4; round 14): both on unless `off` / `replace` is asked for, whatever the case;
    // anything else, empty included, keeps the rule.
    assert(find_index("AOC_CITIZENSHIP_PER_ACCOUNT") >= 0);
    assert(entry_named("AOC_CITIZENSHIP_PER_ACCOUNT").kind == Kind::Choice && entry_named("AOC_CITIZENSHIP_PER_ACCOUNT").area == "nodes");
    assert(resolve(entry_named("AOC_CITIZENSHIP_PER_ACCOUNT"), nullptr) == "on");
    assert(resolve(entry_named("AOC_CITIZENSHIP_PER_ACCOUNT"), "OFF") == "off");
    assert(resolve(entry_named("AOC_CITIZENSHIP_PER_ACCOUNT"), "character") == "on");
    assert(resolve(entry_named("AOC_CITIZENSHIP_PER_ACCOUNT"), "") == "on");
    assert(find_index("AOC_MAYOR_BALLOT_PER_ACCOUNT") >= 0);
    assert(entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT").kind == Kind::Choice && entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT").area == "nodes");
    assert(resolve(entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT"), nullptr) == "refuse");
    assert(resolve(entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT"), "Replace") == "replace");
    assert(resolve(entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT"), "off") == "refuse");
    assert(resolve(entry_named("AOC_MAYOR_BALLOT_PER_ACCOUNT"), "") == "refuse");
    // Claim to Warehouse at a processing station (docs/dev-settings.md, docs/warehouse.md "Claim to Warehouse"): a station's F lists its node's warehouse, as
    // retail's does, unless `off` is asked for, whatever the case; anything else, empty included, keeps retail's.
    assert(find_index("AOC_PROCESSING_WAREHOUSE") >= 0);
    assert(entry_named("AOC_PROCESSING_WAREHOUSE").kind == Kind::Choice && entry_named("AOC_PROCESSING_WAREHOUSE").area == "warehouse");
    assert(resolve(entry_named("AOC_PROCESSING_WAREHOUSE"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_PROCESSING_WAREHOUSE"), "off") == "off");
    assert(resolve(entry_named("AOC_PROCESSING_WAREHOUSE"), "OFF") == "off");
    assert(resolve(entry_named("AOC_PROCESSING_WAREHOUSE"), "no") == "retail");
    assert(resolve(entry_named("AOC_PROCESSING_WAREHOUSE"), "") == "retail");
    // A delete from the Storage Clerk's window (docs/dev-settings.md, docs/warehouse.md section 4 "Deleting"): a Remove deletes the stack, as retail's does, unless
    // `off` is asked for, whatever the case; anything else, empty included, keeps retail's.
    assert(find_index("AOC_WAREHOUSE_DELETE") >= 0);
    assert(entry_named("AOC_WAREHOUSE_DELETE").kind == Kind::Choice && entry_named("AOC_WAREHOUSE_DELETE").area == "warehouse");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), "retail") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), "off") == "off");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), "OFF") == "off");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), "no") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_DELETE"), "") == "retail");
    // A crate's delete while the Caravan Master's window is open (docs/dev-settings.md, docs/warehouse.md section 6 "Deleting"): refused -- the user's decision of 2026-10-30,
    // not retail's -- unless `retail` is asked for, whatever the case; anything else, empty included, keeps the refusal.
    assert(find_index("AOC_WAREHOUSE_CRATE_DELETE") >= 0);
    assert(entry_named("AOC_WAREHOUSE_CRATE_DELETE").kind == Kind::Choice && entry_named("AOC_WAREHOUSE_CRATE_DELETE").area == "warehouse");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), nullptr) == "guarded");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), "guarded") == "guarded");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), "retail") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), "RETAIL") == "retail");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), "off") == "guarded");
    assert(resolve(entry_named("AOC_WAREHOUSE_CRATE_DELETE"), "") == "guarded");

    // AFK fishing's water check (docs/dev-settings.md, docs/fishing.md "Where you can fish"): retail's -- a press with no
    // water within 15 m is refused -- unless `off` is asked for; anything else keeps it on.
    assert(find_index("AOC_FISHING_WATER") >= 0);
    assert(entry_named("AOC_FISHING_WATER").kind == Kind::Choice && entry_named("AOC_FISHING_WATER").area == "gathering");
    assert(resolve(entry_named("AOC_FISHING_WATER"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_FISHING_WATER"), "off") == "off");
    assert(resolve(entry_named("AOC_FISHING_WATER"), "Off") == "off");
    assert(resolve(entry_named("AOC_FISHING_WATER"), "no") == "retail");
    // Processing Speed (docs/dev-settings.md, docs/crafting.md "Processing Speed"): a job's Duration reads the crafter's ratings at
    // the queue, as retail's, unless `off` is asked for, whatever the case; anything else, empty included, keeps retail's.
    assert(find_index("AOC_PROCESSING_SPEED") >= 0);
    assert(entry_named("AOC_PROCESSING_SPEED").kind == Kind::Choice && entry_named("AOC_PROCESSING_SPEED").area == "professions");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), "retail") == "retail");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), "off") == "off");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), "OFF") == "off");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), "no") == "retail");
    assert(resolve(entry_named("AOC_PROCESSING_SPEED"), "") == "retail");
    // Processing ratings at the town and plot benches (docs/crafting.md "Processing ratings at every station"): a job's rolls read the
    // crafter's Processing Quantity and Rarity, as the starting places' do, unless `off` is asked for; anything else keeps retail's.
    assert(find_index("AOC_BENCH_PROCESSING_RATINGS") >= 0);
    assert(entry_named("AOC_BENCH_PROCESSING_RATINGS").kind == Kind::Choice &&
           entry_named("AOC_BENCH_PROCESSING_RATINGS").area == "professions");
    assert(resolve(entry_named("AOC_BENCH_PROCESSING_RATINGS"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_BENCH_PROCESSING_RATINGS"), "off") == "off");
    assert(resolve(entry_named("AOC_BENCH_PROCESSING_RATINGS"), "Off") == "off");
    assert(resolve(entry_named("AOC_BENCH_PROCESSING_RATINGS"), "no") == "retail");
    // The settlement player marketplace (docs/dev-settings.md, docs/marketplace.md): on unless `off` is asked for; the seller's
    // proceeds into the purse unless `hold`; the window's tax table on unless 0. A value that is none of them keeps the default.
    assert(entry_named("AOC_MARKETPLACE").kind == Kind::Choice && entry_named("AOC_MARKETPLACE").area == "trade");
    assert(resolve(entry_named("AOC_MARKETPLACE"), nullptr) == "on");
    assert(resolve(entry_named("AOC_MARKETPLACE"), "OFF") == "off");
    assert(resolve(entry_named("AOC_MARKETPLACE"), "no") == "on");
    // The seller's proceeds: retail's mail by default, the purse stand-in and the hold on request (docs/mail.md); a value that is
    // none of them keeps mail.
    assert(resolve(entry_named("AOC_MARKETPLACE_PROCEEDS"), nullptr) == "mail");
    assert(resolve(entry_named("AOC_MARKETPLACE_PROCEEDS"), "mail") == "mail");
    assert(resolve(entry_named("AOC_MARKETPLACE_PROCEEDS"), "WALLET") == "wallet");
    assert(resolve(entry_named("AOC_MARKETPLACE_PROCEEDS"), "hold") == "hold");
    assert(resolve(entry_named("AOC_MARKETPLACE_PROCEEDS"), "purse") == "mail");
    // An expired listing stays in escrow until its seller cancels it (`keep`, the user's rules of 2026-10-28 and 2026-11-20) unless
    // `mail` is asked for (non-retail, an opt-in); a value that is neither keeps the default. Mail itself is on unless `off`.
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED"), nullptr) == "keep");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED"), "keep") == "keep");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED"), "mail") == "mail");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED"), "return") == "keep");
    // ... the grace of `mail` alone: 7 days EXPIRED (OUR CHOICE, no retail source); 0 mails at once; past a year or junk is the default.
    assert(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS").kind == Kind::UInt && entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS").area == "trade");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), nullptr) == "604800");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), "0") == "0");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), "3600") == "3600");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), "31536000") == "31536000");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), "31536001") == "604800");
    assert(resolve(entry_named("AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS"), "a week") == "604800");
    assert(entry_named("AOC_MAIL").kind == Kind::Choice && entry_named("AOC_MAIL").area == "trade");
    assert(resolve(entry_named("AOC_MAIL"), nullptr) == "on");
    assert(resolve(entry_named("AOC_MAIL"), "off") == "off");
    assert(resolve(entry_named("AOC_MAIL"), "0") == "on");
    // The guild cooldown after a leave or a kick (docs/dev-settings.md): retail's unless 0; an unset value keeps it on.
    assert(entry_named("AOC_GUILD_LEAVE_COOLDOWN").kind == Kind::UInt && entry_named("AOC_GUILD_LEAVE_COOLDOWN").area == "guilds");
    assert(resolve(entry_named("AOC_GUILD_LEAVE_COOLDOWN"), nullptr) == "1");
    assert(resolve(entry_named("AOC_GUILD_LEAVE_COOLDOWN"), "0") == "0");
    // The guild bank's closing deadline (docs/dev-settings.md, docs/guilds.md "Guild bank"): a unix time, 0 (not closing) unless set; a value past the range keeps 0.
    assert(entry_named("AOC_GUILD_BANK_CLOSES_AT").kind == Kind::UInt && entry_named("AOC_GUILD_BANK_CLOSES_AT").area == "guilds");
    assert(resolve(entry_named("AOC_GUILD_BANK_CLOSES_AT"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GUILD_BANK_CLOSES_AT"), "1795000000") == "1795000000");
    assert(resolve(entry_named("AOC_GUILD_BANK_CLOSES_AT"), "4294967296") == "0");
    // The chat line after a guild XP grant (docs/dev-settings.md, docs/guilds.md "Level, XP and skills"): on unless 0; an unset value keeps it on.
    assert(entry_named("AOC_GUILD_XP_LINE").kind == Kind::UInt && entry_named("AOC_GUILD_XP_LINE").area == "guilds");
    assert(resolve(entry_named("AOC_GUILD_XP_LINE"), nullptr) == "1");
    assert(resolve(entry_named("AOC_GUILD_XP_LINE"), "0") == "0");
    assert(resolve(entry_named("AOC_GUILD_XP_LINE"), "2") == "1");
    // The buildings' lights (docs/dev-settings.md, docs/plot-actors.md "Building-state actors"): every MasterLightActor light
    // retail opens unless `torch` is asked for; a value that is neither keeps all.
    assert(entry_named("AOC_BUILDING_LIGHTS").kind == Kind::Choice && entry_named("AOC_BUILDING_LIGHTS").area == "plots");
    assert(resolve(entry_named("AOC_BUILDING_LIGHTS"), nullptr) == "all");
    assert(resolve(entry_named("AOC_BUILDING_LIGHTS"), "TORCH") == "torch");
    assert(resolve(entry_named("AOC_BUILDING_LIGHTS"), "off") == "all");
    // World.json's slots on the typed node towns' own landscape (docs/dev-settings.md, docs/monster-population.md "On a
    // node town's own landscape"): applied unless 1 is asked for.
    assert(entry_named("AOC_POPULATION_PLATFORM_GROUND_OFF").kind == Kind::Bool &&
           entry_named("AOC_POPULATION_PLATFORM_GROUND_OFF").area == "population");
    assert(resolve(entry_named("AOC_POPULATION_PLATFORM_GROUND_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_POPULATION_PLATFORM_GROUND_OFF"), "1") == "1");
    assert(entry_named("AOC_MARKETPLACE_OPEN_TAX").kind == Kind::Bool);
    assert(resolve(entry_named("AOC_MARKETPLACE_OPEN_TAX"), nullptr) == "1");
    assert(resolve(entry_named("AOC_MARKETPLACE_OPEN_TAX"), "0") == "0");
    // The Academic Settlement Vendor's citizen store (vendors.inl): on by default; off stands him with no F, as before.
    assert(entry_named("AOC_CITIZEN_VENDOR").kind == Kind::Choice && entry_named("AOC_CITIZEN_VENDOR").area == "trade");
    assert(resolve(entry_named("AOC_CITIZEN_VENDOR"), nullptr) == "on");
    assert(resolve(entry_named("AOC_CITIZEN_VENDOR"), "Off") == "off");
    assert(resolve(entry_named("AOC_CITIZEN_VENDOR"), "maybe") == "on");
    // A held node boon follows its node and the bearer's citizenship (docs/dev-settings.md, docs/mayor-commissions.md "Node boons"):
    // on unless 0.
    assert(entry_named("AOC_NODE_BOON_REPUT").kind == Kind::Bool && entry_named("AOC_NODE_BOON_REPUT").area == "commissions");
    assert(resolve(entry_named("AOC_NODE_BOON_REPUT"), nullptr) == "1");
    assert(resolve(entry_named("AOC_NODE_BOON_REPUT"), "0") == "0");
    assert(entry_named("AOC_NODE_BOON_GLOBAL").kind == Kind::Bool && entry_named("AOC_NODE_BOON_GLOBAL").area == "commissions");
    assert(resolve(entry_named("AOC_NODE_BOON_GLOBAL"), nullptr) == "1");
    // A finished War Preparations gives its node a war token (docs/dev-settings.md, docs/mayor-commissions.md "War tokens"): on
    // unless 0.
    assert(entry_named("AOC_MAYOR_WAR_TOKENS").kind == Kind::Bool && entry_named("AOC_MAYOR_WAR_TOKENS").area == "commissions");
    assert(resolve(entry_named("AOC_MAYOR_WAR_TOKENS"), nullptr) == "1");
    assert(resolve(entry_named("AOC_MAYOR_WAR_TOKENS"), "0") == "0");
    // A mayoral commission's Currency (docs/dev-settings.md, docs/mayor-commissions.md "Currency"): shown and paid as retail's
    // tables say unless `off` is asked for, whatever the case; anything else, empty included, keeps retail's.
    assert(entry_named("AOC_COMMISSION_CURRENCY").kind == Kind::Choice && entry_named("AOC_COMMISSION_CURRENCY").area == "commissions");
    assert(resolve(entry_named("AOC_COMMISSION_CURRENCY"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_COMMISSION_CURRENCY"), "off") == "off");
    assert(resolve(entry_named("AOC_COMMISSION_CURRENCY"), "Off") == "off");
    assert(resolve(entry_named("AOC_COMMISSION_CURRENCY"), "none") == "retail");
    assert(resolve(entry_named("AOC_COMMISSION_CURRENCY"), "") == "retail");
    // The PvP force flag's buff (docs/dev-settings.md, docs/pvp-flag.md "The force flag's icon"): shown unless 1 is asked for;
    // anything but 1 keeps it.
    assert(entry_named("AOC_PVP_FORCE_FLAG_EFFECT_OFF").kind == Kind::Bool && entry_named("AOC_PVP_FORCE_FLAG_EFFECT_OFF").area == "pvp");
    assert(resolve(entry_named("AOC_PVP_FORCE_FLAG_EFFECT_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_PVP_FORCE_FLAG_EFFECT_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_PVP_FORCE_FLAG_EFFECT_OFF"), "yes") == "0");
    // Opt-in protection (docs/pvp-flag.md "Opt-in protection"): our re-grant delay, 120 s unless asked, at most an hour;
    // our zone rule off unless 1.
    assert(entry_named("AOC_PVP_PROTECTION_REGRANT_SECONDS").kind == Kind::UInt);
    assert(resolve(entry_named("AOC_PVP_PROTECTION_REGRANT_SECONDS"), nullptr) == "120");
    assert(resolve(entry_named("AOC_PVP_PROTECTION_REGRANT_SECONDS"), "0") == "0");
    assert(resolve(entry_named("AOC_PVP_PROTECTION_REGRANT_SECONDS"), "3601") == "120");
    assert(entry_named("AOC_PVP_PROTECTION_ZONE_RULE").kind == Kind::Bool && entry_named("AOC_PVP_PROTECTION_ZONE_RULE").area == "pvp");
    assert(resolve(entry_named("AOC_PVP_PROTECTION_ZONE_RULE"), nullptr) == "0");
    assert(resolve(entry_named("AOC_PVP_PROTECTION_ZONE_RULE"), "1") == "1");
    // A gear set's tier (docs/dev-settings.md, docs/inventory-domain.md "Set bonuses"): retail's k-th best piece
    // unless `lowest` is asked for; a value that is neither keeps retail.
    assert(entry_named("AOC_SET_BONUS_TIER").kind == Kind::Choice && entry_named("AOC_SET_BONUS_TIER").area == "items");
    assert(resolve(entry_named("AOC_SET_BONUS_TIER"), nullptr) == "retail");
    assert(resolve(entry_named("AOC_SET_BONUS_TIER"), "LOWEST") == "lowest");
    assert(resolve(entry_named("AOC_SET_BONUS_TIER"), "highest") == "retail");

    // every registered entry default resolves to itself (env unset).
    for (const Entry& e : entries()) assert(resolve(e, nullptr) == e.default_value);
    // A Bool keeps its default when unset, and anything but "1" when set reads as 0: AOC_TESTING_VENDORS is on
    // until the launch sets it to 0.
    assert(entry_named("AOC_TESTING_VENDORS").kind == Kind::Bool);
    assert(resolve(entry_named("AOC_TESTING_VENDORS"), nullptr) == "1");
    assert(resolve(entry_named("AOC_TESTING_VENDORS"), "0") == "0");
    assert(resolve(entry_named("AOC_TESTING_VENDORS"), "") == "0");
    assert(resolve(entry_named("AOC_LOOTPILE_HAS_LOOT"), nullptr) == "0");
    // The additional unanswered-945 fallback (docs/gathering-wire.md "Every 945 is answered"): on unless the switch
    // is set to exactly 1; explicit refusal replies stay enabled either way.
    assert(find_index("AOC_GATHER_REFUSAL_175_OFF") >= 0);
    assert(entry_named("AOC_GATHER_REFUSAL_175_OFF").kind == Kind::Bool &&
           entry_named("AOC_GATHER_REFUSAL_175_OFF").area == "gathering");
    assert(resolve(entry_named("AOC_GATHER_REFUSAL_175_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GATHER_REFUSAL_175_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_GATHER_REFUSAL_175_OFF"), "yes") == "0");
    // A harvest's depletion goes out in the combat tick that paid it (docs/gathering-wire.md "A full bag and the gathering
    // gate"): on unless the switch is set to exactly 1.
    assert(find_index("AOC_GATHER_DEPLETION_SAME_TICK_OFF") >= 0);
    assert(entry_named("AOC_GATHER_DEPLETION_SAME_TICK_OFF").kind == Kind::Bool &&
           entry_named("AOC_GATHER_DEPLETION_SAME_TICK_OFF").area == "gathering");
    assert(resolve(entry_named("AOC_GATHER_DEPLETION_SAME_TICK_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GATHER_DEPLETION_SAME_TICK_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_GATHER_DEPLETION_SAME_TICK_OFF"), "yes") == "0");
    // A rare on a Basalt or Granite rock leans with the landscape (docs/gathering-wire.md "A rare on a rock leans with
    // the ground"): on unless the switch is set to exactly 1.
    assert(find_index("AOC_GATHERABLE_GROUND_TILT_OFF") >= 0);
    assert(entry_named("AOC_GATHERABLE_GROUND_TILT_OFF").kind == Kind::Bool &&
           entry_named("AOC_GATHERABLE_GROUND_TILT_OFF").area == "gathering");
    assert(resolve(entry_named("AOC_GATHERABLE_GROUND_TILT_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GATHERABLE_GROUND_TILT_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_GATHERABLE_GROUND_TILT_OFF"), "yes") == "0");
    // ... and with the cliff or rock mesh a rock off the landscape stands on: on unless that switch is exactly 1.
    assert(find_index("AOC_GATHERABLE_FLOOR_TILT_OFF") >= 0);
    assert(entry_named("AOC_GATHERABLE_FLOOR_TILT_OFF").kind == Kind::Bool &&
           entry_named("AOC_GATHERABLE_FLOOR_TILT_OFF").area == "gathering");
    assert(resolve(entry_named("AOC_GATHERABLE_FLOOR_TILT_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_GATHERABLE_FLOOR_TILT_OFF"), "1") == "1");
    assert(resolve(entry_named("AOC_GATHERABLE_FLOOR_TILT_OFF"), "yes") == "0");

    // the 8 names every call site actually asks dev_settings for must
    // resolve through the table. A typo here throws in resolved() at
    // runtime rather than failing to compile (see dev_settings.h's note on
    // why this isn't a consteval lookup), so this list stands in for that.
    for (std::string_view name : {"AOC_WIRE_JOURNAL", "AOC_GATHERING_FORCE_QUALITY",
                                   "AOC_COOLDOWN_PROBE", "AOC_FOLIAGE_REOPEN_MODE",
                                   "AOC_LOOTPILE_HAS_LOOT", "AOC_LOOT_TOAST_MERGE",
                                   "AOC_TETHER_REPLY_DELAY_MS", "AOC_TETHER_SKIP_REPLY",
                                   "AOC_TESTING_VENDORS"})
        assert(find_index(name) >= 0);

    // The worn-gear resend to other players' views (docs/dev-settings.md, docs/remote-players.md "Worn gear"): on unless
    // AOC_REMOTE_APPEARANCE_OFF is set to 1 -- a Bool that is unset reads 0, the views told.
    assert(resolve(entry_named("AOC_REMOTE_APPEARANCE_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_REMOTE_APPEARANCE_OFF"), "1") == "1");
    assert(std::string_view(entry_named("AOC_REMOTE_APPEARANCE_OFF").area) == "net");

    // MSVC's `long` is 32 bits: a naive strtol()+cast comparison wraps
    // max_value=0xFFFFFFFF to -1 and rejects every value. resolve() parses
    // with strtoull and compares in uint64_t instead.
    assert(resolve(entry_named("AOC_TETHER_REPLY_DELAY_MS"), "4294967295") == "4294967295");
    // A leading '-' must not wrap through strtoull into a huge unsigned value.
    assert(resolve(entry_named("AOC_TETHER_REPLY_DELAY_MS"), "-1") == "0");

    // NodeLayoutReplicator open throttling and riding streaming-quiet safety floor (docs/node-layout-wire.md).
    assert(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK").kind == Kind::UInt &&
           entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK").area == "nodes");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK"), nullptr) == "1");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK"), "0") == "0");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK"), "16") == "16");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK"), "17") == "1");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_OPENS_PER_TICK"), "x") == "1");
    assert(entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM").kind == Kind::UInt &&
           entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM").area == "nodes");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM"), nullptr) == "120000");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM"), "0") == "0");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM"), "210000") == "210000");
    assert(resolve(entry_named("AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM"), "210001") == "120000");

    // #1907: combat-logout linger switches (docs/dev-settings.md, docs/pvp-corruption.md).
    assert(entry_named("AOC_COMBAT_LOGOUT_LINGER_OFF").kind == Kind::Bool &&
           entry_named("AOC_COMBAT_LOGOUT_LINGER_OFF").area == "pvp");
    assert(resolve(entry_named("AOC_COMBAT_LOGOUT_LINGER_OFF"), nullptr) == "0");
    assert(resolve(entry_named("AOC_COMBAT_LOGOUT_LINGER_OFF"), "1") == "1");
    assert(entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS").kind == Kind::UInt &&
           entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS").area == "pvp");
    assert(resolve(entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS"), nullptr) == "30");
    assert(resolve(entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS"), "0") == "0");
    assert(resolve(entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS"), "300") == "300");
    assert(resolve(entry_named("AOC_PVP_LOGOUT_LINGER_SECONDS"), "301") == "30");
    assert(entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS").kind == Kind::UInt &&
           entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS").area == "pvp");
    assert(resolve(entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS"), nullptr) == "60");
    assert(resolve(entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS"), "0") == "0");
    assert(resolve(entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS"), "300") == "300");
    assert(resolve(entry_named("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS"), "301") == "60");

    // #1497 / #81: static plain-Actor world props switch (on by default; 0 disables at start).
    assert(find_index("AOC_WORLD_PROPS") >= 0);
    assert(entry_named("AOC_WORLD_PROPS").kind == Kind::Bool &&
           entry_named("AOC_WORLD_PROPS").area == "population" &&
           entry_named("AOC_WORLD_PROPS").log_tag == "[WorldProps]");
    assert(resolve(entry_named("AOC_WORLD_PROPS"), nullptr) == "1");
    assert(resolve(entry_named("AOC_WORLD_PROPS"), "1") == "1");
    assert(resolve(entry_named("AOC_WORLD_PROPS"), "0") == "0");

    std::cout << "dev_settings checks passed\n";
}
