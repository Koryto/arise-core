#pragma once
// The passives a character's skills grant, as the connection holding it
// keeps them standing (`GameServer::sync_granted_passives`; docs/abilities.md,
// "Passives stand").
//
// The heartbeat compares what the held ranks grant with what this
// connection has put on the character, and moves only the difference. That
// record is all it knows of what stands, so it has to be what went on and
// not what was asked for. Nothing here grants anything: the server hands in
// its own `grant` and `revoke` and gets the record back, so the rule is held
// by a test rather than a live session (test_player_death).
#include <cstdint>
#include <functional>
#include <set>

namespace aoc::net {

/// Whether the heartbeat may move passives on this connection yet. A client
/// waits until it has its stored skills and its character replication, so an
/// effect it is shown lands on a pawn it knows. A test bot has neither, ever:
/// nothing streams to it (`TestPlayerRelay::login`), and its picks never
/// stood, so no finisher it bought could fire (Rapier A/B round 3 (bot),
/// 2026-09-29: Weapon_Finisher_Wound bought, no "holds ... as a passive").
/// Its effects are world state only, so they may stand from its first upkeep.
inline bool passives_can_move(bool bot, bool stored_skills_sent, bool replication_ready) {
    return bot || (stored_skills_sent && replication_ready);
}

/// One pass: every wanted passive that does not stand is granted, every one
/// that stands and is no longer wanted is revoked, and what stands
/// afterwards is handed back for the next pass to compare against.
///
/// Only a grant that went through is recorded. The pass used to record what
/// the skills wanted whatever `grant` answered, so a passive refused once was
/// never asked for again: a rank bought while the character lay dead was
/// recorded as standing and never granted (found in review, 2026-09-23).
///
/// And nothing moves on a corpse, which takes no effect and gives none back
/// (`world::Character::hold_status`). A rank bought while dead would be asked
/// for on every heartbeat to no purpose, and one given up while dead would
/// leave the record with its passive still on; both wait for the revive, and
/// the first pass after it finds the difference still there. A revoke that
/// fails on the living found nothing standing, so the record lets it go too.
std::set<uint64_t> settle_passives(bool dead, const std::set<uint64_t>& wanted,
                                   std::set<uint64_t> standing,
                                   const std::function<bool(uint64_t)>& grant,
                                   const std::function<void(uint64_t)>& revoke);

/// `settle_passives` for the effects a worn set earns. Their amounts are read off the character at the moment they go
/// on (`ArmorType_Force_STR_n` is a share of Strength, design/effect-records.json magnitudes), and an effect that
/// stands keeps the amount it was given. So when the gear's stats changed since the last pass (`stale`), every standing
/// effect comes off first and the wanted ones go on again, in effect id order, against the finished set: what a
/// character holds is then a function of the gear it wears and not of the order it was put on in (#785).
/// Nothing moves on a corpse (as in `settle_passives`); `stale` stays owed to the caller until a pass ran.
std::set<uint64_t> settle_set_bonus(bool dead, bool stale, const std::set<uint64_t>& wanted,
                                    std::set<uint64_t> standing,
                                    const std::function<bool(uint64_t)>& grant,
                                    const std::function<void(uint64_t)>& revoke);

}  // namespace aoc::net
