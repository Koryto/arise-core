// Included inside GameServer (net/game_server/game_server.h). The time of day (docs/time-of-day.md): the world clock,
// what each client was last told of it, and the two GameState scalars that set how fast its sky turns.
//
// The client's sky reads its hour from the game instance's game clock, and the server sets that clock two ways:
// ClientSetTime's NewGameTime (send_client_time, game_server_abilities.inl) and GameTimeScalar /
// GameTimeNightAccelerationScalar on the GameState (handles 28 and 29, GameTimeCodec). Each connection's
// ClientState::world_time says which clock its client runs (world/world_time.h, TimeSource):
//
//   * Client: what the server did before this file -- ClientSetTime(now, now) at login, though now twice like
//     every login -- and the client's own scalars restated after the GameState open (28 = 6.0, as retail's open
//     carries it; the night factor's 1.5 by way of 2.5), since its game instance keeps whatever an earlier session
//     set, game time and speeds alike (HeldScalars). The connection keeps a model of that clock at the client's
//     own rates, so `!time` can say the hour.
//   * World: the server's world clock, built from config/world-time.json. Stated at login (twice: the client's
//     guard is one send deep, so whatever an earlier session left in it, it holds this afterwards), again every
//     `resend_seconds` as retail does, and twice after every jump; its scalars replicated on channel 23.
//   * Own: `!time ... me`, this connection alone.
//
// config/world-time.json "enabled" puts every login on the world clock; a GM's global `!time` does the same until
// the server stops. Every ClientSetTime's synchronized parameter is the server's synchronized clock as it is at
// that moment, never a stored value: the RPC writes both clocks, and a stale one stops every cooldown on the client.

// ---- State ------------------------------------------------------------------------------------------------------

std::optional<aoc::world::WorldTimeSettings> world_time_settings_;
std::optional<std::filesystem::file_time_type> world_time_settings_written_;
std::chrono::steady_clock::time_point world_time_settings_checked_{};
/// The server's world clock, built on first use (world_clock).
std::optional<aoc::world::WorldTime> world_time_;
/// A GM's global `!time` put everyone on the world clock; it stays on until the server stops.
bool world_time_by_gm_ = false;
/// Any `!time` that changed a clock this run (global or `me`). Until then, with config/world-time.json off, a login
/// is exactly what it was before this file: one ClientSetTime(now, now) and no scalars on the GameState, so the
/// inferred night-factor handle (29) is never sent to a client nobody touched.
bool world_time_touched_ = false;
/// Counts the world clock's jumps; a follower told of an older one is told again, twice (tick_world_time).
uint64_t world_time_epoch_ = 1;
const aoc::world::WorldTimeSettings& world_time_settings();
static std::string world_rates_text(const aoc::world::WorldTime& clock);
aoc::world::WorldTime& world_clock();
aoc::world::SeasonTime world_season_now();
bool world_time_engaged();
const aoc::world::WorldTime* connection_clock(ClientState& cs);
bool send_game_time(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, double game, double sync,
                    bool forced);
void begin_world_time(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void reconcile_time_scalars(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void tick_world_time(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void engage_world_time(double sync);
size_t push_world_time();
static std::string jump_text(double from, double to);
std::string jump_world_clock(double hour, std::optional<double> from, const std::string& who);
static std::string clock_said(const aoc::world::WorldTime& clock, double sync);
std::string rate_world_clock(std::optional<bool> frozen, std::optional<aoc::world::TimeRates> rates,
                             const std::string& who);
std::string jump_world_time(ClientState& cs, const std::string& client_key, double hour, bool only_me);
std::string rate_world_time(ClientState& cs, const std::string& client_key, std::optional<bool> frozen,
                            std::optional<aoc::world::TimeRates> rates, bool only_me);
nlohmann::json world_clock_json();
std::vector<std::string> world_time_status(ClientState& cs);
