// PvP opt-in protection (docs/pvp-flag.md, "Opt-in protection"; features/pvp/data/opt_in_protection.h): a player at or
// below GameSettings.PVP.OptInProtectionLevel is protected unless in PvP combat, Combatant, Corrupted or holding
// bRemovePVPOptInProtection (retail's HasPVPOptInProtection protocol-ref), and the bit stands while a crate is on the back
// or a crate mule is out (UpdateHasPVPOptInProtectionRemoved protocol-ref) and, our rule, for a re-grant delay after; our
// zone rule, when switched on, adds the ZOIs that do not allow it. Players reported crate runners under level 10 carrying
// in safety (2026-11-24).
//
// What is pinned: one rule per case on the pure function and the timer, the allowing ZOIs against the CacheDB read, and
// GameServer's half by reading the source.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/pvp/data/opt_in_protection.h"
#include "tests/source_pins.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>

#ifndef AOC_REPO_ROOT
#error "AOC_REPO_ROOT must be defined by CMake"
#endif

int main() {
    using aoc::pvp::has_opt_in_protection;
    using aoc::pvp::OptInProtectionTarget;
    const OptInProtectionTarget level5{.level = 5, .protection_level = 10};

    // An ordinary level 5 player is protected; level 11 is not; level 10 is (<=, protocol-ref setle).
    assert(has_opt_in_protection(level5));
    assert(!has_opt_in_protection({.level = 11, .protection_level = 10}));
    assert(has_opt_in_protection({.level = 10, .protection_level = 10}));

    // A crate carrier (or a crate mule's owner, or anyone inside the re-grant delay) at level 5: the bit stands, harmable.
    auto carrier = level5;
    carrier.removed = true;
    assert(!has_opt_in_protection(carrier));
    // The bit wins over a granting effect too (+0x846 is read before +0x845).
    carrier.granting_effect = true;
    assert(!has_opt_in_protection(carrier));

    // Combatant, Corrupted and bInPVPCombat are never protected, as before (Combatant/Corrupted) and as retail reads it.
    for (auto t : {OptInProtectionTarget{.combatant = true, .level = 5, .protection_level = 10},
                   OptInProtectionTarget{.corrupted = true, .level = 5, .protection_level = 10},
                   OptInProtectionTarget{.in_pvp_combat = true, .level = 5, .protection_level = 10}})
        assert(!has_opt_in_protection(t));

    // A granting effect (Emberspring_PVPOptInProtection) protects a level 30 player.
    assert(has_opt_in_protection({.granting_effect = true, .level = 30, .protection_level = 10}));

    // The removal and its re-grant delay.
    using Clock = aoc::pvp::OptInRemoval::Clock;
    const auto t0 = Clock::time_point{} + std::chrono::hours(1);
    const auto delay = std::chrono::seconds(120);
    aoc::pvp::OptInRemoval removal;
    assert(!removal.update(false, t0, delay) && !removal.removed());     // nothing on the back: protected
    assert(removal.update(true, t0, delay));                                  // a crate goes on the back
    assert(removal.update(true, t0 + std::chrono::seconds(600), delay));     // still carrying ten minutes later
    const auto put_down = t0 + std::chrono::seconds(601);
    assert(removal.update(false, put_down, delay));                           // put away: still removed
    assert(removal.update(false, put_down + std::chrono::seconds(118), delay));
    assert(!removal.update(false, put_down + std::chrono::seconds(121), delay));  // the delay ran out: protected again
    aoc::pvp::OptInRemoval none;
    assert(none.update(true, t0, std::chrono::seconds(0)) && !none.update(false, t0, std::chrono::seconds(0)));

    // The zone rule: a level 5 player outside an allowing zone is harmable (the rule feeds `removed`), inside one protected.
    assert(aoc::pvp::kOptInProtectionZois.size() == 10);
    assert(aoc::pvp::zone_allows_opt_in_protection(0x5429e40f31610001ULL));   // Verra_RVR_StartingArea_RuinsOfAela
    assert(aoc::pvp::zone_allows_opt_in_protection(0x5429e835cc780000ULL));   // Verra_ANV_StartingArea_DivineGate
    assert(!aoc::pvp::zone_allows_opt_in_protection(0x5429e40f23b10019ULL));  // Verra_RVR_Node_Joeva
    assert(!aoc::pvp::zone_allows_opt_in_protection(0x5429e80635190000ULL));  // Verra_Lawless_Ocean
    assert(!aoc::pvp::zone_allows_opt_in_protection(0));                      // no zone painted
    auto outside = level5;
    outside.removed = !aoc::pvp::zone_allows_opt_in_protection(0x5429e40f23b10019ULL);
    assert(!has_opt_in_protection(outside));
    auto inside = level5;
    inside.removed = !aoc::pvp::zone_allows_opt_in_protection(0x5429e40f31610001ULL);
    assert(has_opt_in_protection(inside));

    // GameServer's half.
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto pair = without_comments(read_source(root / "src/features/pvp/net/game_server_pair_permissions.cpp"));
    pin(has(pair, "aoc::pvp::has_opt_in_protection(") && has(pair, ".removed = target->controller->opt_in_removal.removed()")
            && has(pair, ".in_pvp_combat = target->controller->pvp_combat.active("),
        "pair_permissions asks has_opt_in_protection with the target's removal and PvP combat");
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto carry = between(server, "void GameServer::replicate_crate_carry(", "\nvoid GameServer::", "replicate_crate_carry");
    pin(has(carry, "cs.opt_in_removal.update(carrying || crate_mule_out || zone_disallows"),
        "the removal holds while a crate is on the back, a crate mule is out, or the zone rule says so");
    pin(has(carry, "cs.active_mount->saddle_bags"), "a crate mule is a mount with saddle bags");
    pin(has(carry, "AOC_PVP_PROTECTION_ZONE_RULE") && has(carry, "AOC_PVP_PROTECTION_REGRANT_SECONDS"),
        "the zone rule and the re-grant delay are switches");
    pin(has(carry, "CrateCarryFlagCodec::owner_block(stats, removed)"), "the owner is sent the removal, not the slot alone");
    pin(has(carry, "remote_players_.opt_in_removed_changed(clients_, cs.char_id, removed)"), "the open views are told");
    const auto remote = without_comments(read_source(root / "src/features/players/net/remote_players.cpp"));
    pin(has(remote, "opt_in_removed_owed(cs, client_key, *by_actor.at(actor));"), "a view that opens later is told on completion");
    pin(has(remote, "PlayerBody::at(subject.guid, PlayerBody::kStats), aoc::protocol::emit::CrateCarryFlagCodec::properties("),
        "the views are told on the body's stats component, handle 3");

    std::printf("test_pvp_opt_in_protection: protection, removal, re-grant delay and zone rule hold\n");
    return 0;
}
