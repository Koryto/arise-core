#pragma once
// A dead player getting up at the Emberspring it chose, as far as one
// connection is concerned (docs/moving-a-player.md, "Respawning at an
// Emberspring").
//
// Retail runs it as one conversation. The tank capture (`captures.zip`,
// `unstuck_death_dying`, pawn channel 9) has all of it:
//
//   2499  C>S  141  RequestServerRespawnChoices, 6.03 s after the death
//   2503  S>C  147  SendClientRespawnChoices: the nearest shrine and the home
//   2873  C>S  148  SendServerRespawnChoice: the home
//   2878            the pawn hidden and phased out
//   2883  S>C  76   the dead character placed at the shrine, MOVE_None
//   3080  S>C       the revive at the new place: bIsDead 0, every pool full
//   4543  C>S  77   ServerClientIsReadyToPhaseIn
//   4546  S>C  76   let fall, MOVE_Falling
//
// "Unstuck to Home" (capture 241, 3036-3696) and "EmberSpring Revive Home"
// (capture 238, 235-1569) are the same at Kal Torhum. The wire is
// protocol/emit/respawn_choices_codec.h and the moving
// net/character/player_teleport.h; this is the half that decides, and it sends
// nothing: what to offer (`closest_legal_respawns`, `respawn_choices`),
// whether what comes back is one of them (`judge`, `announced`), when the
// revive goes out (`stand_up`), and that the auto-revive timer waits for it
// meanwhile (`holds_timer`). `EmberspringService` (net/emberspring_service.h)
// carries it out.
//
// **Moved first, stood up right behind it.** Retail moves the corpse and
// revives it where it has been put, never the other way round. Unstuck, a
// 280 m hop on one server, shows it plainest: the placing correction at 3372
// (19:17:42.3698) and, 1.5 ms on in the same burst of packets, bIsDead 0
// (3385). The tank's hop to another server spaces the two 0.86 s apart (2883,
// then 3080 from the new server). Retail hides the pawn around it -- bHidden
// and bIsPhasedOut, the same bits at tank 2878, Unstuck 3385 and Revive Home
// 245 -- until the client's 77 says it is ready to be shown. This server
// does the same since #1743 (EmberspringService::phase_out / phase_in, live
// switch respawn_phase_out; docs/moving-a-player.md, "The phase-out"), and the
// order below still holds with the switch off. Without the hiding, a revive before the move would stand a living
// player up at the old place, free to walk off before the correction
// arrives, and one that waited for the client to report the new place would
// leave a corpse lying at the shrine for a round trip. So the revive goes out
// as Unstuck's does, the moment the reliable correction that places the
// character has gone out: both are reliable bunches on the pawn channel, the
// correction first, so the client applies the move before the revive, and
// normally in the same tick, since they leave together -- and if the
// correction's packet is lost, the reliable channel
// holds the revive back until the resent correction has arrived. The client
// never shows a living player at the old place or a dead one at the new.
// From then on the teleport treats it as the living player it is: held
// frozen until its world has loaded, then let fall -- Unstuck's 2.15 s to
// 3689, the tank's 11.6 s alive and frozen after 3080 to 4546.
//
// **What the window does with HomeRespawn.** HomeRespawn is 0 for a player
// with no home set, which is what retail's own server sends (the home lookup
// protocol-ref returns 0 for an unset attunement); a character that has set
// one with a 142 (docs/embersprings.md, "Interacting with a shrine, and a
// home") gets its respawn record instead. The client's
// `URespawnAlert::SetRespawnChoices` (protocol-ref) shows a pick list only
// when HomeRespawn is set *and* ClosestLegalRespawns is not empty; otherwise
// it shows the one location as a line of text (`RespawnLocationMessageFormat`
// with the shrine's name) and registers no location to pick. Its revive then
// finds no selection, and `HandleForceRespawn` (protocol-ref) sends `Respawn`
// -- pawn 143 -- instead of 148. So a 143 from a player who was offered
// choices for this death takes the location the window named (`announced`);
// 148 is what a pick list sends.
//
// **A corrupted player is offered no Emberspring at all.** A character that
// dies holding Corruption stacks whose ZOI has corruption respawns is put at
// one of them, picked at random (`world::CorruptionRespawnSet::pick`;
// docs/pvp-corruption.md). Retail's `HandleSendClientRespawnChoices`
// (protocol-ref, static protocol analysis of the shipping client) then sends 147 with
// ClosestLegalRespawns empty and HomeRespawn 0, and keeps the corruption entry
// -- the record and its location -- server-side (player +0x26F8, location
// +0x2720); `SendServerRespawnChoice` (protocol-ref) accepts only what that
// cache holds, and the home only when it equals the cached home, 0 here. The
// window so has no pick list (closest is empty), takes the one-location branch
// above and sends 143, and the player lands on the cached point. A 148 that
// names an Emberspring or the home is not one of the choices: refused, and the
// choices go out again. So an offer can hold one `world::CorruptionRespawnPoint`
// (`offered`, `corruption`): while it does, that point's record is the only
// legal pick (`judge`) and the one location a 143 takes (`announced`), whatever
// else the offer's `Choices` carry -- a caller sends the empty ones -- and the
// choice made keeps the point (`Chosen::corruption`) for the move and for
// `chosen()` to find.
#include "net/character/character_position.h"
#include "net/character/player_teleport.h"
#include "protocol/emit/respawn_choices_codec.h"
#include "world/corruption_respawns.h"
#include "world/embersprings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

/// How many Embersprings ClosestLegalRespawns carries: one. Retail's
/// `AAoCGameModeBase::GetClosestRespawnsToPlayer` (protocol-ref) puts a forward
/// base in it when one is in range -- this world has none -- and then the
/// single shrine `GetClosestAttunedShrineLocation` (protocol-ref) finds, and
/// the client's window reads only the first entry. Both retail offers hold
/// exactly one, though the next shrines stood 977 m (tank) and 1197 m
/// (Unstuck) away across the ground.
inline constexpr size_t kClosestLegalRespawns = 1;

/// How far `shrine` is from `where` across the ground: x and y, as
/// `GetClosestAttunedShrineLocation` measures, never height.
inline double ground_distance_cm(const world::Emberspring& shrine, const CharacterPosition& where) {
    return std::hypot(shrine.x_cm - where[0], shrine.y_cm - where[1]);
}

/// The Embersprings the player is attuned to nearest `where`, nearest first,
/// at most `cap` of them; a tie keeps file order. `attuned` is the
/// character's attune records (world::Character, "Attunement"), and a shrine
/// not among them is not offered, as retail's `GetClosestAttunedShrineLocation`
/// asks `IsAttuned` (protocol-ref) of every shrine before it measures it
/// ("player is attuned to shrine, checking distance"). With none attuned the
/// list is empty. From the two retail deaths, with the shrines they were
/// offered attuned, it gives retail's own offers: NODE_RVR_Halcyon 55 m from
/// the tank's death point, NODE_ANV_Kal_Torhum 283 m from Unstuck's.
std::vector<const world::Emberspring*> closest_legal_respawns(
        const world::EmberspringSet& shrines, const CharacterPosition& where,
        const std::vector<uint64_t>& attuned, size_t cap = kClosestLegalRespawns);

/// What 147 carries for these shrines: their respawn records, the home (0:
/// none), and whether a choice that came back was refused.
protocol::emit::RespawnChoicesCodec::Choices respawn_choices(
        const std::vector<const world::Emberspring*>& closest, uint64_t home = 0,
        bool previous_choice_invalid = false);

/// Where the server sends a dead character that nobody picks for: the place
/// a respawn window names first. That is the nearest Emberspring the
/// character is attuned to from `body`, else its home (`home_attune_record`,
/// 0 for none), else nothing. `body` is null when the server does not know
/// where the body lies; `offer_respawn_choices` offers no nearest shrine
/// then, only the home. It is what `respawn_choices` and
/// `PlayerRespawn::announced` make of this death's offer, in one call, for a
/// character with no window to offer it in: one that leaves the world dead
/// (`EmberspringService::respawn_on_departure`). Retail's window selects the
/// first entry of its pick list, the nearest, by default (protocol-ref), and
/// its countdown sends that (`HandleForceRespawn`, protocol-ref). The home is
/// named only when no nearest shrine was offered.
struct ServerRespawnPick {
    const world::Emberspring* shrine = nullptr;
    bool home = false;   // the home: no Emberspring it is attuned to could be offered
};
ServerRespawnPick server_respawn_pick(const world::EmberspringSet& shrines, const CharacterPosition* body,
                                      const std::vector<uint64_t>& attuned, uint64_t home_attune_record);

/// How long after a respawn at the home the next one at it is refused: retail's
/// `SendServerRespawnChoice_Implementation` (protocol-ref) takes the home "unless
/// the last home respawn was under 7200 s ago" (docs/moving-a-player.md).
constexpr double kHomeRespawnCooldownSeconds = 7200.0;

/// Seconds of the home's respawn cooldown still to run: `used_at` is when the
/// last one was taken and `now` the time asked, both on `GameClock::seconds()`;
/// 0 for a home never respawned at (`used_at` 0) or one whose 7200 s are over.
/// A stamp in the future (a clock set back) counts as just taken, not as
/// longer than the window; `EmberspringService::take_respawn_choice` restamps
/// it to now, so no clock can lock a player out for more than 7200 s.
double home_respawn_cooldown_left(double used_at, double now);

/// Whether taking `choice` out of `offered` is a respawn at the home, the one
/// the cooldown guards: it is the home's record and not also one of the closest
/// (a choice among the closest takes no stamp and meets no check).
bool is_home_respawn(const protocol::emit::RespawnChoicesCodec::Choices& offered, uint64_t choice);

class PlayerRespawn {
public:
    using Clock = std::chrono::steady_clock;
    using Choices = protocol::emit::RespawnChoicesCodec::Choices;

    /// How long a choice that has been taken keeps the auto-revive timer
    /// waiting for the revive it brings: the time a teleport is given to be
    /// taken. Past it the timer stands the player up wherever it is, so a
    /// respawn that went wrong can keep nobody down.
    static constexpr auto kTimerHold = PlayerTeleport::kGiveUp;

    /// What a `SendServerRespawnChoice` is.
    enum class Verdict {
        Take,            // one of the choices offered for this death
        NotDead,         // a living player has nowhere to respawn
        UnderWay,        // a choice was taken already and is on its way
        NothingOffered,  // no choices went out for this death
        NotOffered,      // not one of the choices that went out
    };
    static const char* describe(Verdict verdict);

    /// A choice taken: which shrine, for which death, since when. For a
    /// corrupted player `shrine` is the corruption point's name and
    /// `corruption` is the point, where it is to be moved to; an Emberspring's
    /// is looked up by `respawn_record` in the shrine set instead, and
    /// `corruption` is empty.
    struct Chosen {
        Clock::time_point died_at;
        uint64_t respawn_record = 0;
        std::string shrine;
        Clock::time_point at;
        std::optional<world::CorruptionRespawnPoint> corruption;
    };

    /// 147 went out for the death at `died_at`. A later one replaces it,
    /// as each 141 is answered afresh. `corruption` is the point the server
    /// put a corrupted player at (docs above): with it the offer is that point
    /// alone, and `choices` is what went out beside it -- retail's are empty,
    /// `respawn_choices({}, 0, previous_choice_invalid)`.
    void offered(Clock::time_point died_at, Choices choices,
                 std::optional<world::CorruptionRespawnPoint> corruption = std::nullopt) {
        offer_ = Offer{died_at, std::move(choices), std::move(corruption)};
    }
    /// What went out for this death, if anything.
    const Choices* offer(Clock::time_point died_at) const {
        return offer_ && offer_->died_at == died_at ? &offer_->choices : nullptr;
    }
    /// The corruption point this death's offer holds, if it holds one: the
    /// place `chose_corruption` takes. Gone once the offer is spent, so a
    /// caller reads it before `spend`, or finds it in `chosen` afterwards.
    const world::CorruptionRespawnPoint* corruption(Clock::time_point died_at) const {
        return offer_ && offer_->died_at == died_at && offer_->corruption ? &*offer_->corruption : nullptr;
    }

    /// A 148 naming `choice`. An offer with a corruption point has that
    /// point's record for its only legal pick; an Emberspring's and the home's
    /// are `NotOffered`.
    Verdict judge(bool dead, Clock::time_point died_at, uint64_t choice, Clock::time_point now) const;

    /// What a 143 takes: the one location a window without a pick list names
    /// -- the corruption point when the offer holds one, else the nearest
    /// shrine offered, or the home when only that was -- and 0 when nothing
    /// was offered for this death, which leaves 143 the revive in place it has
    /// always been.
    uint64_t announced(Clock::time_point died_at) const;

    /// The choice is taken, and a teleport to it is being attempted. Does
    /// not spend what was offered by itself: `GameServer::take_respawn_choice`
    /// calls `teleport_player` right behind this, and only `spend` once that
    /// has actually started the move, so a refused teleport (`cancel`)
    /// leaves the offer as it was for a retry.
    void chose(Clock::time_point died_at, uint64_t respawn_record, std::string shrine, Clock::time_point now) {
        chosen_ = Chosen{died_at, respawn_record, std::move(shrine), now, std::nullopt};
        answered_ = Answered{died_at};
    }
    /// The same for the corruption point the offer holds (`corruption`): the
    /// choice carries the point, whose `name` is its `shrine`, and it outlives
    /// `spend` in `chosen` and `stand_up`. `spend` and `cancel` work as they
    /// do for `chose`.
    void chose_corruption(Clock::time_point died_at, const world::CorruptionRespawnPoint& point,
                          Clock::time_point now) {
        chosen_ = Chosen{died_at, point.respawn_record, point.name, now, point};
        answered_ = Answered{died_at};
    }
    /// The teleport to the choice actually started: what was offered for
    /// this death is spent, as retail empties its CachedRespawnChoices once
    /// a choice has been carried out.
    void spend(Clock::time_point died_at) {
        if (offer_ && offer_->died_at == died_at) offer_.reset();
    }
    /// The teleport could not even start: nothing is on its way, and the
    /// offer -- never spent, since `chose` alone does not touch it -- is
    /// still there for a retry.
    void cancel() { chosen_.reset(); }

    /// A choice taken for this death, recently enough to still be on its way.
    bool under_way(Clock::time_point died_at, Clock::time_point now) const {
        return chosen_ && chosen_->died_at == died_at && now - chosen_->at < kTimerHold;
    }
    /// The choice that is on its way for this death (`under_way`), if any.
    const Chosen* chosen(Clock::time_point died_at, Clock::time_point now) const {
        return under_way(died_at, now) ? &*chosen_ : nullptr;
    }

    /// Whether to stand the character up now, and at which shrine: `placed`
    /// says a reliable correction that puts the character in MOVE_None has
    /// just gone out, which for a dead character is only ever the placing one
    /// (a dead character is never let fall). Once only; a death that is over
    /// by the time the correction goes out forgets its choice instead.
    std::optional<Chosen> stand_up(bool dead, Clock::time_point died_at, bool placed);

    /// How long an offered, unanswered window holds the auto-revive timer: the character lies where it fell until
    /// it picks, as retail leaves it (no 30 s stand-up was ever captured), and only a player who never answers is
    /// sent on by the server's timer, as a death with no window is (`first_timeout`).
    static constexpr auto kOfferHold = std::chrono::minutes(10);

    /// Whether the auto-revive timer waits this pass: a choice is on its way
    /// and its revive has not gone out -- standing the player up in place now
    /// would stand it up at the old place, a moment before the correction
    /// moves it (bounded by `kTimerHold`) -- or the window that offered the
    /// choices for this death is still open and unanswered (bounded by
    /// `kOfferHold`; #72: EchosEnd was stood up in place 30 s after dying,
    /// under its open window, alive and able to act with the window saying
    /// dead).
    bool holds_timer(bool dead, Clock::time_point died_at, Clock::time_point now) const {
        if (!dead) return false;
        if (under_way(died_at, now)) return true;
        // A client that chose closed its window: a choice whose teleport never got a move, or could not start, leaves
        // the old stand-up in place (`kTimerHold`), as before.
        if (answered_ && answered_->died_at == died_at) return false;
        return offer_ && offer_->died_at == died_at && now - died_at < kOfferHold;
    }

    /// Whether the server's timer may still send this death to a respawn
    /// point: true once per death, the first time it asks. The timer's
    /// respawn is the client's argless `Respawn` done by the server
    /// (net/character/player_death.h); should that move fail, or be given up
    /// (`kTimerHold`), the next pass stands the player up in place rather than
    /// asking for the same move every few seconds for ever.
    bool first_timeout(Clock::time_point died_at) {
        if (timed_out_ && *timed_out_ == died_at) return false;
        timed_out_ = died_at;
        return true;
    }

    /// A new handshake, or the pawn opened again: the window that asked is
    /// gone with the pawn it belonged to, and the teleport with it. The
    /// timer's one try stays spent: it is the death's, not the window's.
    void reset() {
        offer_.reset();
        chosen_.reset();
        answered_.reset();
    }

private:
    struct Offer {
        Clock::time_point died_at;
        Choices choices;
        std::optional<world::CorruptionRespawnPoint> corruption;
    };
    /// A choice was sent for this death (148 or 143), whatever became of it: the client's window closed with it.
    struct Answered {
        Clock::time_point died_at;
    };
    std::optional<Offer> offer_;
    std::optional<Chosen> chosen_;
    std::optional<Answered> answered_;
    std::optional<Clock::time_point> timed_out_;
};

}
