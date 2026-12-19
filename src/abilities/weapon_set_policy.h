#pragma once
// Which weapon set the server holds as drawn, and when it takes the client's
// word for it (docs/abilities.md, "The client and the drawn set", 2026-09-29).
//
// `bIsUsingRangedWeapon` is the one piece of combat state the client reports
// and the server only echoes. `ServerSetUseRangedWeapon` sets it on the
// server, and the client changes its own copy only when the server
// replicates it back: `SetUseRangedWeapon` "sets nothing locally" and
// `SetUseRangedWeapon_Local` returns at once unless the actor has authority
// (protocol notes, protocol-ref, protocol-ref). The
// client's general actions bar then picks its weapon slot when the skill
// line arrives, reading that flag at that moment (docs/abilities.md, "'No
// valid weapon available'").
//
// So the two copies can drift, and the server cannot tell from its own side.
// Live 2026-09-29 (a Bard with a Scepter and a Book): in 103 s the client
// asked for the ranged set five times and for the melee set never, and swung
// `WeaponCombo_Melee_1H_Scepter` sixteen times, every swing refused "wants a
// melee weapon, a ranged one is drawn"; not one `WeaponCombo_Ranged_Book`
// was ever sent. The first request (11 ms after a Story landed, unasked
// for as far as the log shows) was answered -- flag, KnownAbilities, skill
// line -- and the four after it found the flag already set, changed nothing
// on the server, and so produced nothing at all. The client stayed as it
// was. Nothing in that log says why the first answer did not take, and it is
// not known (docs/open-defects.md). What the log does say is what the client
// believed: it asked for the same set again and again, and it swung the melee
// attack, which its own `CanUseAbility` refuses before sending whenever the
// other set is drawn (docs/abilities.md, "'No valid weapon available'"). A
// swing that reaches the server names the set the client thinks it has
// drawn.
//
// The rules here are this server's own, not retail's -- retail's client and
// server never drift -- and each is the smallest thing that keeps the two
// from staying apart:
//   * A request for the set already held is answered again, in full, instead
//     of by silence (`Answer::Resync`).
//   * A worn weapon's own basic attack of the other set moves the server's
//     drawn set to the client's (`set_to_adopt`), instead of being refused
//     for good.
// Both wait `kSettle` after the last answer, because the client keeps sending
// what its stale copy says until the answer reaches it.
//
// And one rule for the login, before the client has ever swapped:
// `login_draws_ranged`, the set drawn when no Q choice is stored.
//
// Nothing here knows a weapon or an ability by name; the classes that draw
// their ranged set at login are named once, in `login_draws_ranged`.
#include "abilities/weapon_attack_catalog.h"
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aoc::abilities {

class WeaponSetPolicy {
public:
    /// How long after answering a swap the server still takes what the client
    /// sends as spoken from the old state. A held attack key repeats its
    /// trigger every 34 ms, so until the flag reaches the client it goes on
    /// offering the set it just left -- one round trip, and a link of 200 ms
    /// each way is a slow one. Twice that plus a frame is 500 ms. This is a
    /// choice of this server's: shorten it to adopt sooner, lengthen it if a
    /// play test on a slow link sees a swap undone by its own stragglers.
    static constexpr std::chrono::milliseconds kSettle{500};

    /// What a `ServerSetUseRangedWeapon(requested)` is answered with.
    enum class Answer {
        Switch, // the set changes: flag, then KnownAbilities, then the skill line
        Resync, // the client asks for what the server holds: everything is sent again
        Wait,   // the same, but the last answer is still on its way
    };

    /// `drawn_ranged` is the server's flag, `since_answer` the time since the
    /// server last answered a swap on this connection.
    static Answer answer(bool drawn_ranged, bool requested, std::chrono::milliseconds since_answer);

    /// The set a worn weapon's own basic attack belongs to: true for the
    /// ranged set, false for the melee one. Nothing when `ability_id` is
    /// neither worn weapon's attack, or is both's (two weapons that share an
    /// attack say nothing about which one is in hand).
    static std::optional<bool> set_of_attack(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                             uint64_t primary_weapon, uint64_t ranged_weapon);

    /// The set the server moves to on a trigger of `ability_id`, when that is
    /// not the one it holds: the set `set_of_attack` names, once `kSettle` has
    /// passed since the last answer. Nothing otherwise -- a trigger that is
    /// not a worn weapon's attack, one of the set already drawn, or one that
    /// may still be the client's echo of the old set.
    ///
    /// Such a trigger only gets this far because `GameServer::handle_ability_trigger`
    /// decodes against RecordsToLoad, which holds both worn sets' attacks, and
    /// not against KnownAbilities, which holds the drawn set's alone
    /// (`AbilityLoadout::abilities`, under either rule since R4-2).
    /// The one drift on record (the Bard of 2026-09-29, above) came on a
    /// build that knew the drawn set's attack alone, the rule R4-2 brings
    /// back, and the server logs kept since hold no Story cast: a new Bard's
    /// first Story and swing is in R4-2's live check (docs/abilities.md,
    /// "Only the drawn set's attack is known").
    static std::optional<bool> set_to_adopt(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                            uint64_t primary_weapon, uint64_t ranged_weapon, bool drawn_ranged,
                                            std::chrono::milliseconds since_answer);

    /// Keep the drawn set after an equipment change unless it is empty and
    /// the other set holds a weapon. The fallback attack and skill line must
    /// name the same set as the flag: CanUseAbility rejects the other set's
    /// own attack (protocol notes).
    static bool after_equipment(bool drawn_ranged, uint64_t primary_weapon, uint64_t ranged_weapon);

    /// Whether a character of `class_name` with these weapons in slots 15
    /// (`primary_weapon`) and 17 (`ranged_weapon`) draws its ranged set at
    /// login, when it has no stored Q choice (`CharacterPreferences::ranged_weapon`,
    /// which wins whenever there is one). The Ranger, the Mage and the
    /// Summoner draw the ranged set and every other class the melee one, and
    /// whichever set is preferred, an empty one yields to the other.
    ///
    /// The Bard draws its melee set: a retail Bard's login at a Riverlands
    /// start (fixtures/reference trace, 918 s) never sends PlayerCombatInfo
    /// handle 29, `bIsUsingRangedWeapon`, whose default is false -- its
    /// CombatInfo goes out twice, at the pawn's open (pkt78: handles 5 and 23)
    /// and 58 ms later (pkt107: handle 5), beside HeldItems with the Rusty
    /// Scepter in 15, the Dull Focus in 16 and the Musty Spellbook in 17. So
    /// it stands there with the scepter and the focus in hand, and pkt107's
    /// OwnerInfo says so outright: handle 63, the drawn weapon's skill line,
    /// is 0x5429e6f8b7ff0e43, `Weapon_1H_Scepter`, and no later OwnerInfo
    /// update sends handle 63 again. Until bug #11
    /// (2026-10-08) the Bard was with the three ranged classes, from a reading
    /// of the class-record call `SetUseRangedWeapon(!bPrefersMelee)` (client
    /// protocol-ref, at protocol-ref) that the capture contradicts for the
    /// Bard. That call asks the server only when the equipment slot it names
    /// already holds an item (protocol notes), which a pawn
    /// that has just opened may not; no login of the other three has been
    /// captured (docs/held-items-wire.md, "Which set is drawn at login").
    /// A new Bard so starts where the live round of 2026-09-29 stood when its
    /// client asked for the ranged set right after a Story: `answer`'s
    /// resync and `set_to_adopt` above are what keep its swings landing
    /// (docs/open-defects.md, "The client asked for the ranged set the moment
    /// a Bard Story landed").
    static bool login_draws_ranged(std::string_view class_name, uint64_t primary_weapon, uint64_t ranged_weapon);
};

}  // namespace aoc::abilities
