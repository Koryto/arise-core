#pragma once
// What a game master's character sees around it, as one log line a script
// can read: `!where [radius]`, `!worldfeed on [hz]|off` and `!face <target>`.
//
// A test run aimed abilities blind: a creature `!spawn` put down was often
// not in front of the character, and nothing said where it stood relative to
// the way the character looks. This component answers that from what the
// server already tracks -- the character's position and `ControlRotation`
// yaw from its own moves (`ClientState::position_current`, `facing_deg`,
// protocol/wire/packed_character_move.h) and each creature's position
// (`NpcCombatant::x/y/z`, moved by its walks) -- and writes it as a
// fixed-shape `[World]` line (docs/self-testing.md, "World feed").
//
// Everything it asks of the world goes through `IWorldSink`; the geometry
// is free functions, so both are tested alone (test_world_view).
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

/// Where (dx, dy) lies relative to a character facing `facing_deg`, in
/// degrees: 0 straight ahead, + to the right, - to the left, in (-180, 180].
/// Retail's yaw turns right as it grows (+Y is to the right of +X), the
/// convention `world::heading_deg` and `AbilityReach::contains` read.
double bearing_deg(double facing_deg, double dx, double dy);

/// Within 45 degrees either side of straight ahead.
bool in_front(double bearing);

/// One place to stand a creature, and the yaw it faces there.
struct Spot {
    double x = 0, y = 0;
    double yaw_deg = 0;
};

/// `count` places on an arc `distance_cm` ahead of a character at (x, y)
/// facing `facing_deg`: the middle one straight ahead, the rest
/// `spacing_cm` of arc apart to either side. Each faces back at the
/// character.
std::vector<Spot> arc_ahead(double x, double y, double facing_deg, double distance_cm, int count,
                            double spacing_cm);

/// The same arc, centred on a point (px, py) as the character at (x, y)
/// sees it: the middle place is the point itself. A point under the
/// character puts every place there, facing +X.
std::vector<Spot> arc_through(double x, double y, double px, double py, int count, double spacing_cm);

/// The character a `[World]` line is about.
struct WorldCharacter {
    std::string name;
    double x = 0, y = 0, z = 0;
    double yaw = 0;                  // `ControlRotation` yaw, the newest move that carried one
    std::optional<double> pitch;     // the same move's pitch, when one has come
    std::optional<double> yaw_age_s; // since that move; nothing when none has
    std::optional<int32_t> hp;
    std::optional<std::string> target; // the selection's actor id, "0x..."
};

/// A creature around it.
struct WorldCreature {
    uint64_t actor = 0;
    std::string name;        // its placement id, "gm-3": what `!cast`/`!face` name
    std::string cls;         // its archetype
    double x = 0, y = 0, z = 0;
    int32_t hp = 0;
    std::string state;       // "alive", "dead" or "untouchable"
    int32_t hp_max = 0;
    std::string side;        // a bot's body: "friend" or "enemy"; empty for a creature
    std::string bot;         // that bot's name (net/test_bots.h)
    bool party = false;      // in the server's party
    std::vector<std::string> effects;   // what stands on it, one name per entry
};

/// What the next use will be judged against, read from the stores the use
/// path itself checks: the pools and class resources a cost is paid from,
/// the charges a cooldown counts, what stands on the character, whether a
/// use is still playing, and whether it is dead (`!state`, `[State]`).
struct WorldState {
    struct Pool {
        double current = 0, maximum = 0;
    };
    struct Cooldown {
        std::string ability;
        double remaining_s = 0;   // until the next charge comes back
        int charges = 0, max_charges = 0;
    };
    struct Effect {
        std::string name;
        int stacks = 1;
        std::optional<double> remaining_s;   // nothing for one that does not run out
        std::string source;                  // whose it is
    };
    struct Casting {
        std::string ability;
        int64_t use = 0;
        double elapsed_s = 0;
    };
    std::string name;
    Pool hp, mana, stamina;
    std::map<std::string, double> resources;   // the stats a class resource cost is paid from
    std::vector<Cooldown> cooldowns;
    std::vector<Effect> effects;
    std::optional<Casting> casting;
    bool dead = false;
    bool god = false;
};

/// The `[State]` line: `{"t", "char", "hp", "hp_max", "mana", "mana_max",
/// "stamina", "stamina_max", "resources", "cooldowns", "effects", "casting",
/// "dead", "god"}`, in that order.
std::string state_line(double t, const WorldState& state);

/// One standing entry into `effects`: entries of one name are one row, their
/// stacks added, the longest time left kept.
void add_effect(std::vector<WorldState::Effect>& effects, WorldState::Effect entry);

/// The `[World]` line: the character, then every creature within
/// `radius_cm` of it, nearest first, each with its distance (metres),
/// bearing and whether it is in front. `t` is seconds since the Unix epoch.
std::string world_line(double t, const WorldCharacter& character, const std::vector<WorldCreature>& around,
                        double radius_cm, const WorldState* state = nullptr);

/// What `WorldView` asks of the server, and what it tells it.
class IWorldSink {
public:
    virtual ~IWorldSink() = default;
    /// The connection's character, when it is in the world and placed.
    virtual std::optional<WorldCharacter> character(const std::string& client_key) = 0;
    /// Every creature this connection has been shown.
    virtual std::vector<WorldCreature> creatures(const std::string& client_key) = 0;
    /// The character's state, as the next use will be judged against it.
    virtual std::optional<WorldState> state(const std::string& client_key) = 0;
    /// Makes `actor` the selection, as `!cast` does.
    virtual void select(const std::string& client_key, uint64_t actor) = 0;
    /// Asks the client to turn the character and its camera to `yaw_deg`
    /// (`SetPlayerAndCameraRotation`, protocol/emit/pawn_rpc_codec.h).
    /// False when nothing could be sent.
    virtual bool turn(const std::string& client_key, double yaw_deg) = 0;
    /// A line in the game master's chat.
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    /// A line in the server log.
    virtual void log(const std::string& line) = 0;
};

class WorldView {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr double kDefaultRadiusM = 30.0;
    static constexpr double kMostRadiusM = 200.0;
    static constexpr double kMostHz = 4.0;
    // One line in 100 s. Below it 1/hz stops fitting the clock's tick type, and the interval that comes out is negative.
    static constexpr double kLeastHz = 0.01;

    explicit WorldView(IWorldSink& sink) : sink_(sink) {}

    /// `!where [radius m]`: one `[World]` line, and a short chat answer.
    void where(const std::string& client_key, const std::vector<std::string>& words);
    /// `!worldfeed on [hz]|off`: the `[World]` line every 1/hz s while on.
    void feed(const std::string& client_key, const std::vector<std::string>& words, Clock::time_point now);
    /// `!state`: one `[State]` line, and a short chat answer.
    void state(const std::string& client_key);
    /// `!face <nearest|0xactor|name>`: selects it and says how far to turn.
    /// With `!face turn on`, also turns the character and camera to it and
    /// checks the turn against the next move's yaw (a second `[Face]` line).
    /// `!face turn on|off` is the switch, off until the turn is seen live:
    /// no protocol observations sends the RPC it uses.
    void face(const std::string& client_key, const std::vector<std::string>& words, Clock::time_point now);
    /// Writes the lines that are due. Called from the combat tick.
    void tick(Clock::time_point now);
    /// A connection gone: its feed and switch go with it.
    void forget(const std::string& client_key);
    /// Whether `!face` turns this connection's character.
    bool turning(const std::string& client_key) const { return turn_on_.count(client_key) != 0; }

    /// How far the move's yaw may be from the asked one and still count.
    static constexpr double kTurnToleranceDeg = 5.0;
    /// How long a turn is waited for before it is written down as not seen.
    static constexpr std::chrono::seconds kTurnWait{3};

private:
    struct Feed {
        Clock::duration every{};
        Clock::time_point next{};
    };
    struct Turn {
        std::string name;
        double wanted_deg = 0;
        Clock::time_point sent{};
    };
    /// A turn's `[Face]` result, once a move newer than it has come or it
    /// has waited `kTurnWait`. True when the turn is done with.
    bool check_turn(const std::string& client_key, const Turn& turn, Clock::time_point now);
    /// The line for this connection now, or nothing when its character is
    /// not placed.
    std::optional<std::string> line_for(const std::string& client_key, double radius_cm);

    IWorldSink& sink_;
    std::map<std::string, Feed> feeds_;
    std::set<std::string> turn_on_;
    std::map<std::string, Turn> turns_;
};

}  // namespace aoc::net
