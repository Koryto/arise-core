#pragma once
// The seam between the public anti-cheat core and its detection module (modules/anticheat/README.md). The core calls these free functions and links one definition of
// them: the module's (modules/anticheat/, target aoc_anticheat_module) or the public default's (no_module.cpp, which does nothing). Every function here is one step of
// the module's cut; a step adds what it needs and no more. private_migrations() is declared in module_migrations.h (light enough for schema.h to include).
#include "features/anticheat/data/move_judge.h"
#include "features/anticheat/data/suspect.h"
#include "features/anticheat/net/module_migrations.h"
#include "features/anticheat/net/module_watch.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::devtools {
class DevApi;
namespace live {
struct DoorRequest;
struct Operator;
}  // namespace live
}  // namespace aoc::devtools
namespace aoc::storage::pg {
class Database;
}
namespace aoc::world {
class StructureCollision;
class TerrainHeights;
}  // namespace aoc::world

namespace aoc::anticheat {

/// What the cases' registration asks of the dev tools' relay: whether it is the live door's, who the live callback is running for (nothing outside one), and the live door's
/// off-game hook (devtools/dev_tools.h `live`, `live_operator`, `answer_off_game_with`: the hook is nothing for a file tool).
struct DevToolsHooks {
    std::function<bool()> live;
    std::function<const aoc::devtools::live::Operator*()> live_operator;
    std::function<void(std::function<std::optional<nlohmann::json>(const aoc::devtools::live::DoorRequest&)>)> answer_off_game_with;
};

/// Registers the module's operations on the console's dev API (GameServer::install_dev_api, once, before the dev tools start). `allows(account, capability)` is the account's
/// power (the GM permissions, safe on the live door's HTTP thread); `database()` the pool (throws DatabaseError when there is none).
void install_dev_api(aoc::devtools::DevApi& api, const DevToolsHooks& dev, std::function<bool(const std::string&, std::string_view)> allows,
                     std::function<aoc::storage::pg::Database&()> database);

/// The module takes every report from now on (suspect.h g_suspect_sink; GameServer::start): it writes the [Suspect] line, counts the report under its account and tells
/// `tell` what it says, for the game telemetry's row (may be empty). Without the module a report stays a count per kind. `stop_reports` ends it (GameServer::stop,
/// before what `tell` reaches is stopped).
void start_reports(std::function<void(Kind kind, std::string_view who, std::string_view detail, std::string_view account, bool summary)> tell);
void stop_reports();

/// `who` (a connection's key) reports under `account` (32 lowercase hex digits) from now on, until `forget_account` (the connection's teardown): its [Suspect] lines end
/// in `acct=`, and its reports are counted per (account, kind) for `take_account_counts`, which hands over what the accounts tripped since the last call and forgets it
/// (about once a minute, for account.note_suspects; docs/anticheat.md "Suspects by account"). Nothing is bound or counted without the module.
void bind_account(std::string_view who, std::string_view account);
void forget_account(std::string_view who);
std::vector<AccountCount> take_account_counts();

/// Reads the module's own keys of config/anticheat.json (GameServer::start, native mode, right after AnticheatTuning::load and before any thread runs). A missing or
/// unreadable file is the module's defaults; a call replaces what an earlier one read.
void load_tuning(const std::filesystem::path& path);

/// A client reported its cast's branch (ServerRequestBranchVerification) `since_trigger_s` after the trigger arrived, on a cast the server ends `cast_end_s` after it
/// (both wall seconds). The module reports a branch that comes too early (docs/anticheat.md "Abilities"); the core takes the branch either way.
void on_branch(std::string_view who, uint64_t ability, double since_trigger_s, double cast_end_s);

/// One swing of a weapon combo as the client named it (use_ability): the record, the step (AnimationIndex) and the 1-based press that step stands at
/// (combo_press_of, above 0), the chain's presses without the extended finisher and whether that pick stands, the wall seconds of its arrival and how long the
/// swing holds the character (its AoCAnimEnd on the wall clock).
struct ComboPress {
    uint64_t ability = 0;
    std::string_view ability_name, character;
    int step = 0, press = 0, bare_len = 0;
    bool extended = false;
    double now_s = 0.0, lock_s = 0.0;
};

/// Judges the press against the one before it on this connection (docs/anticheat.md entry 17) and reports what an honest client does not name. True when the
/// core is to refuse the swing (end_refused_trigger): only with `combo.enforce`, and only for an impossible press.
bool combo_refuses(WatchPtr& watch, const ComboPress& press, std::string_view who);

/// The walk's judge has judged a move of the pawn on foot (MoveJudge::feed, `config` the gate's limits, `wall_s` its arrival): every one, quiet or not. The module
/// counts and says the findings (docs/anticheat.md entry 8); the core has already answered the move, and without the module a finding is corrected and never said.
/// `name` is asked only when a line is said (it takes the world's lock); `account` is the connection's.
void on_move(WatchPtr& watch, const MoveJudge::Verdict& verdict, const MoveGate::Config& config, double wall_s, const std::function<std::string()>& name,
             std::string_view account);

enum class Carrier : uint8_t { mount, boat, wagon };

/// A rider's own move on its carrier, as it arrived and before the core writes it (so `placed`, the pawn's place, is still where the last move left it).
struct RideMove {
    Carrier carrier = Carrier::mount;
    uint32_t channel = 0;
    double speed_factor = 1.0;   ///< a mount: how much faster than its run it was sent (a road, a Dash; GameServer::mount_speed)
    double wagon_cm_s = 0.0;     ///< a wagon: its top speed
    double run_cm_s = 0.0;       ///< a mount: its class's MaxRunSpeed (ActiveMount::run_cm_s, docs/mounts.md "Speeds by class"); 0 = the module's default
    double swim_cm_s = 0.0;      ///< a mount: its class's MaxSwimSpeed; a swim is held to it where it is above the run speed
    bool grounded = false;       ///< a mount: a known class with no fly speed, which never flies
    std::array<double, 3> location{};
    uint8_t mode = 0;            ///< the move's movement mode
    double client_ts = 0.0;      ///< the move's own time, seconds
    double wall_s = 0.0;         ///< wall seconds of its arrival
    uint64_t drop_epoch = 0;     ///< the server's count of inbound stretches that lost datagrams
    bool teleporting = false;    ///< a teleport of the pawn is under way
    bool exempt = false;         ///< the core's terms call the move exempt (a GM's no-clip or speed, a movement ability)
    std::optional<std::array<double, 3>> placed;
};

/// Judges a ride against the carrier's speed (docs/anticheat.md "Vehicles") with the walk's gate limits and modes, and reports. True when the core is to
/// refuse the move: it writes nothing of it and answers it with the correction back to where the mount's last accepted move left it (ActiveMount::where), on
/// the mount's channel -- under `vehicles.enforce` `correct`, a mount's Speed or Teleport finding far enough over its limit, a flight of a class that does not
/// fly, and the moves of the refusal after it. Never for a boat or a wagon. `name` is asked only when a line is said (it takes the world's lock); `account` is the connection's.
bool on_ride(WatchPtr& watch, const RideMove& ride, const MoveGate::Config& gate, const MoveEnforce& enforce, const std::function<std::string()>& name,
             std::string_view account);

/// Something other than the pawn's own walking put it where it is (a teleport, a lift, a dismount, a seat, a death, an ability window): the position check
/// forgets what it knew and judges nothing for a while.
void reset_position(WatchPtr& watch, double wall_s);

/// What the position check reads of the world, each asked only when a sample is due and its signals are on: the collision and heights files (loaded on the
/// first call), whether (x, y) is where they do not hold what is built (a node town, a freehold estate, a runtime shrine or station), whether the landscape
/// has a hole there, the walkable heights of the landscapes laid over the main one there, and the water surface at (x, y) for feet at feet_z.
struct PositionWorld {
    std::function<const aoc::world::StructureCollision&()> structures;
    std::function<const aoc::world::TerrainHeights&()> terrain;
    std::function<bool(double, double)> exempt_area;
    std::function<bool(double, double)> hole;
    std::function<std::vector<double>(double, double)> floors;
    std::function<std::optional<double>(double, double, double)> water_surface;
};

/// Holds a walked move the gate did not refuse against the world data (docs/anticheat.md "Position against the world data") and reports what it finds. A place
/// when the core is to put the pawn back there (its Falling correction; `movement.enforce.{inside,hover,under}` at `correct`), nothing otherwise.
/// `name` is asked only when a line is said (it takes the world's lock); `account` is the connection's.
std::optional<std::array<double, 3>> check_position(WatchPtr& watch, const std::array<double, 3>& location, uint8_t mode, double wall_s, const PositionWorld& world,
                                                    const std::function<std::string()>& name, std::string_view account);


/// Optional PostgreSQL NOTIFY channel for external guard kicks (empty in standalone core).
std::string kick_notify_channel();

}  // namespace aoc::anticheat
