#pragma once
// Ships whose owner left the world while they were out (docs/boats.md 4.13, #1247). Retail's ABaseVehicle keeps a
// vehicle in the world after its owner logs out until a timer runs out (LogoutDespawnTime, bIsLogoutTimerPaused,
// LogoutPausedAtTime, LogoutPausedDuration: client type layout), so a
// logout does not pull a ship out of reach. The boat is taken off the departing connection and kept here, shown to
// the players around it, until its owner is back (it rises again where it lay) or its time runs out (it goes, and
// the next read of the owner's ships puts it back in its harbour). Under client_mu_, as ClientState is.
#include "net/boats/boat_state.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct ParkedShip {
    ActiveBoat boat;
    /// The departed session's launch count, so the boat that rises again at the owner's return takes a NetGUID block
    /// of its own ("boat:<character>:<n>") and not the one the players around it still hold.
    uint32_t launches = 0;
    std::chrono::steady_clock::time_point despawn_at{};
    /// Retail ABaseVehicle::bIsLogoutTimerPaused / LogoutPausedAtTime (#1939): set while the parked ship's hull is in
    /// combat so the logout despawn timer pauses until combat ends.
    std::optional<std::chrono::steady_clock::time_point> logout_paused_at;
    std::string owner_char_id;
};

/// Where a character stood on a ship's deck when it left the world, in the ship's own frame: its last place on the deck,
/// or, at the helm, the place leaving the helm puts it (the ship's place, the seat's height over it). Its next login
/// within `until` stands it there on the ship as the ship lies then, not at its last grounded checkpoint -- the shore it
/// sailed from, as a deck move is no checkpoint (docs/boats.md 4.13 "Relog at sea"). The ship is named by its row guid:
/// a parked ship rises again for its owner as a new actor.
struct DeckSpot {
    std::string ship;                   // ActiveBoat::vehicle_guid
    std::array<double, 3> relative{};   // from the ship's place, unturned by its facing
    std::chrono::steady_clock::time_point until{};
};

/// The spot of `world`, a place on `boat`'s deck as the boat lies now.
DeckSpot deck_spot_on(const ActiveBoat& boat, const CharacterPosition& world, std::chrono::steady_clock::time_point until);

/// The login place for `spot`: its place on `boat` as the boat lies now. Nothing once `spot` is out of time, when `boat`
/// is absent or another ship, or when it is no ship afloat (the Rowboat goes with its owner).
std::optional<CharacterPosition> deck_login_point(const DeckSpot& spot, const ActiveBoat* boat,
                                                  std::chrono::steady_clock::time_point now);

class ParkedShips {
public:
    using Clock = std::chrono::steady_clock;

    /// Whether `boat` stays when its owner leaves: a ship (the Corsair or the Caravel) whose actor is open. The
    /// Rowboat goes with its owner, as it goes once its owner is 100 m from it (bEnableMountDistanceDesummon), and a
    /// boat still on its deployable or already leaving ends as it did.
    static bool parks(const ActiveBoat& boat);

    /// Keeps `boat` for `character_id` until `now + lifetime`, nobody at its helm. Nothing is kept when it does not
    /// park. A ship already kept for the character is handed back, for its views to be closed.
    std::optional<ParkedShip> park(const std::string& character_id, ActiveBoat boat, uint32_t launches,
                                   Clock::time_point now, std::chrono::milliseconds lifetime);

    /// The character's ship, taken out (its owner is back).
    std::optional<ParkedShip> take(const std::string& character_id);

    /// Every ship whose time has come (and whose logout timer is not paused by active combat), taken out.
    std::vector<ParkedShip> expire(Clock::time_point now);

    /// Pauses `despawn_at` for any parked ship whose hull is in active combat and resumes it once combat clears (#1939).
    void sync_combat_pause(Clock::time_point now);

    /// Finds a parked ship by its open ship actor ObjectId.
    ParkedShip* find_by_actor(uint64_t actor);
    const ParkedShip* find_by_actor(uint64_t actor) const;

    /// Whether the ship with this row guid is kept here.
    bool holds(const std::string& vehicle_guid) const;

    bool has(const std::string& character_id) const { return ships_.count(character_id) != 0; }
    const std::map<std::string, ParkedShip>& all() const { return ships_; }
    std::map<std::string, ParkedShip>& all_mutable() { return ships_; }

private:
    std::map<std::string, ParkedShip> ships_;
};

}  // namespace aoc::net
