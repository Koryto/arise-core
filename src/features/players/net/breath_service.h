#pragma once
// BreathService: the underwater-breath rules (features/players/data/breath.h) and the head-under-water signal
// (features/players/data/head_under_water.h) run for every connected character, and what they decide acted on:
// PlayerInfo handles 60 (bIsBreathing) and 61 (CurrentBreathingTime) sent, and General_Drowning granted and revoked
// (docs/breath.md). A component with a sink, as EmberspringService is: it owns no connection and sends nothing
// itself, `IBreathSink` is the side that faces the connections and the effect engine. GameServer builds one (a nested
// `BreathRelay` is its sink, src/features/players/net/game_server_breath.cpp) and switches it off with AOC_BREATH_OFF.
//
// Where the state lives. One `CharacterBreath` per character, kept on the connection (`ClientState::breath`), so a
// new session starts clean and a service instance holds nothing but the water and the sink. The service is handed the
// character's record on each call and walks the records through `IBreathSink::for_each_breath`.
//
// What the server calls:
//   * `observe(breath, mode, location)` with the newest TRUSTED ServerMovePacked move of the character's own pawn
//     (`EmberspringService::TeleportMoves::trusted`), or of its ridden mount when that mount's CDO does not set
//     `bAllowsUnderwaterBreathing` (protocol-ref, #1010), once per packet. A rider on a mount with
//     `bAllowsUnderwaterBreathing` (or a wagon's driver) is cleared instead.
//   * `forget_head(breath)` when mounting or leaving a mount that does not clear the reserve: forgets the previous
//     channel's `head_under_water` without refilling the reserve instantly underwater.
//   * `tick(dt)` once per server tick, `dt` the seconds since the last.
//   * `clear(breath, client_key)` wherever something other than the character's own swimming puts it back to a full
//     reserve of air: death, respawn, teleport, or mounting a mount with `bAllowsUnderwaterBreathing`. A logout needs
//     no call: the record goes with the connection and the effect engine drops the character's effects
//     (docs/breath.md, "Logout").
//
// The send rule (docs/breath.md, "Not answered": retail's rate for handles 60 and 61 is not known, so the rate is ours,
// INFERRED). A send is the whole snapshot, 60 and 61 together (breath.h: a false 60 with no 61 behind it shows 0/30
// forever). It goes
//   * at once when the bool flips (`BreathStep::breathing_changed`);
//   * at once when the reserve reaches EXACTLY the full maximum or zero: PopulateBar (protocol-ref) hides the bar only
//     at a fraction of exactly 1, so a throttled last send would leave the bar open for good;
//   * at once for the closing send of a `clear`;
//   * otherwise at most once every kFloatSendIntervalSeconds while the reserve moves.
// A character at idle (breathing, full reserve) sends nothing.
#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "features/players/data/breath.h"

namespace aoc::world {
class WaterVolumes;
}

namespace aoc::players {

struct BreathServiceConstants {
    // General_Drowning, the effect granted when the reserve runs out and revoked when the character breathes again:
    // infinite, tick 2.0 s, ticks General_Drowning_Hit (design/effect-records.json:20645-20660; docs/breath.md).
    static constexpr uint64_t kDrowningEffectId = 0x5429e86e41520000ULL;
    // INFERRED (ours, not retail's): the least time between two sends of handle 61 while the reserve moves. Handle 60 is
    // in 0 of 405 captures and 61 in 2, both 30.0 (docs/breath.md, "Not answered"), so retail's rate is unknown.
    static constexpr double kFloatSendIntervalSeconds = 1.0;
};

/// What the service keeps about one character, on its connection (`ClientState::breath`). Plain data; a `= {}` is a
/// character that has never swum.
struct CharacterBreath {
    BreathState state;
    /// Whether the head was under water at the newest observed move: `head_under_water(mode, location, water)`. False
    /// until the character sends a move, and again after a `clear` (the move that comes next says where it is).
    bool head_under_water = false;
    /// Seconds ticked since the last send, for the rate of handle 61. Seconds, not a time point: the service has no clock.
    double seconds_since_send = 0.0;
    /// General_Drowning was granted for this character and has not been revoked yet. It is owed a revoke, and not paid
    /// at the edge that asked for it, when the character is dead: a granted passive outlives death (`EffectHolder::reap`,
    /// world/status_effects.cpp:220-231) and an effect cannot be taken off a corpse (`Character::hold_status` answers
    /// nothing for the dead, world/character.h:552-553), so the revoke waits for the first call of `tick` or `clear` that
    /// finds the character alive with air (docs/breath.md, "General_Drowning").
    bool drowning_granted = false;
};

/// The side of the service that faces the connections and the effect engine, implemented by whoever owns them.
/// Every call is made with the connection's lock held (the callbacks of `for_each_breath` included), so what the sink
/// sends leaves under that lock, and the sink must not take it again.
class IBreathSink {
public:
    virtual ~IBreathSink() = default;

    /// Every connection that has a character in the world, with the record kept on it. In no order. `visit` calls the
    /// other methods of this sink for the same `client_key`.
    virtual void for_each_breath(const std::function<void(const std::string& client_key, CharacterBreath&)>& visit) = 0;

    /// Whether the character is alive. A dead character is cleared, not stepped, and General_Drowning is not revoked from
    /// one (the effect engine cannot take an effect off a corpse): the service revokes it once the character stands up.
    virtual bool alive(const std::string& client_key) = 0;
    /// Its OxygenConsumptionRate (features/players/data/oxygen_consumption.h): reserve seconds lost per second under
    /// water (a potion lowers it, to 0.1 at the least; ~0 breathes).
    virtual float oxygen_consumption_rate(const std::string& client_key) = 0;

    /// An effect on the character: `EffectEngine::grant(owner_key, actor, effect_id)` and `revoke(actor, effect_id)`
    /// (net/effect_engine.cpp:1144, :1163). The service asks for exactly one of each per time the reserve runs out and
    /// comes back, and only ever for BreathServiceConstants::kDrowningEffectId.
    virtual void grant_effect(const std::string& client_key, uint64_t effect_id) = 0;
    virtual void revoke_effect(const std::string& client_key, uint64_t effect_id) = 0;

    /// PlayerInfo handles 60 (`is_breathing`) and 61 (`current_seconds`) to the character's own client. Whether it goes
    /// at all is the sink's: a bot has no client, and sends nothing.
    virtual void send_breath(const std::string& client_key, bool is_breathing, float current_seconds) = 0;
};

class BreathService {
public:
    /// The water is the server's one `WaterVolumes` (design/water-volumes.json); both outlive the service, none is copied.
    BreathService(const aoc::world::WaterVolumes& water, IBreathSink& sink) : water_(water), sink_(sink) {}

    /// The character's newest trusted move: its packed movement mode byte and its position (x, y, z in cm).
    /// Keeps whether its head is under water, for the next `tick`. Sends nothing.
    void observe(CharacterBreath& breath, uint8_t packed_movement_mode, const std::array<double, 3>& location) const;

    /// `dt` seconds passed: steps every character's reserve, grants General_Drowning to one that ran out and revokes it
    /// from one that breathes again, and sends what is due. A dead character is cleared.
    void tick(float dt);

    /// Back to idle: breathing, a full reserve, the head not known to be under water. Ends General_Drowning if it ran (for
    /// a living character at once; for a dead one at the clear that finds it alive, the respawn's), and sends the idle
    /// snapshot if the client holds something else (the closing send is never throttled).
    void clear(CharacterBreath& breath, const std::string& client_key);

    /// Forgets where the head was last seen (a seat change on a mount that does not breathe under water, a dismount, or a
    /// mount's despawn) without granting an instant lung refill underwater: the next move or recovery tick decides.
    void forget_head(CharacterBreath& breath);

private:
    /// Acts on one step or clear: the effect edges, then the send if one is due. `closing` forces the send.
    void act(const std::string& client_key, CharacterBreath& breath, const BreathStep& step, bool closing);
    /// Revokes General_Drowning when it was granted, the reserve is not empty and the character is alive; otherwise it
    /// stays owed (`CharacterBreath::drowning_granted`).
    void release_drowning(const std::string& client_key, CharacterBreath& breath);

    const aoc::world::WaterVolumes& water_;
    IBreathSink& sink_;
};

}  // namespace aoc::players
