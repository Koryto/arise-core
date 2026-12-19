#pragma once
// A GM character with no client behind it: `!bot login <Class> <level>
// [name] [at x y z [yaw]]`, so one player's effect on another -- a Cleric's
// heal, a Bard's buff, a taunt's redirect -- can be tested by addressing a
// second character instead of standing up a second retail client
// (docs/self-testing.md, "A test bot with no client").
//
// Up to `TestPlayer::kMostBots` at once (PvP, a party of casters and a
// target-count test need more than one). Each enters the world exactly where a real login
// does (`GameServer::seat_character`), under a connection key of its own
// ("bot:<name>", never an ip:port, `ClientState::bot`) and a 32-hex
// character id derived from its name (`aoc::net::bot_character_guid`, the
// same one a body bot's party frame row carries) -- so every path that
// reads a character off a connection, `!grant`, `!skill`, `!cast` aimed at
// it, the console's own player list, already works for it with no change.
// The class-and-level bot persists nothing: `WorldState::login_transient`.
// `!bot login stored <name>` seats a character already in the database
// instead (`seat_character` with no transient identity: the restore, the
// Postgres attach), so a wallet or a bag it changes is saved. That one is
// meant for a DB copy, never a live world.
//
// Everything it does to the server goes through `ITestPlayerSink`; the
// words, the class list (shared with `TestBots`, `canonical_class`) and the
// precedence for where it stands are this component's own, tested alone
// (test_test_player).
#include "net/bot_sink.h"
#include "net/test_player_key.h"
#include "world/character.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// A place to stand, in world centimetres, and the yaw to face -- `!arena`'s
/// own `StagePoint` (test_stage.h) in all but name; kept separate so this
/// header does not have to include that one for one struct.
struct TestPlayerSpot {
    double x = 0, y = 0, z = 0;
    std::optional<double> yaw;
};

/// What `!bot login` hands the sink: everything `seat_character` needs to
/// put the bot in the world as a character of its own.
struct TestPlayerIdentity {
    std::string id;            // 32-hex CharacterGuid, bot_character_guid(name)
    std::string name;
    std::string class_name;    // canonical_class's own spelling
    uint32_t level = 1;
    bool game_master = true;   // always: a bot exists to run GM commands as itself
    int slot = -1;             // place in the default-spot row; -1 when given an explicit spot
};

/// The world a bot is given. It is in none of the stored ones (nothing persists it, `WorldState::login_transient`),
/// but `world::Character` refuses an identity with no world at all, and until 2026-09-29 the sink handed it none:
/// every `!bot login` on a live server answered "Incomplete character identity", which no test saw because a
/// test builds its own identity.
inline constexpr const char* kTestPlayerWorldId = "test-player";

/// What `WorldState::login_transient` seats for the bot.
inline world::CharacterIdentity world_identity_of(const TestPlayerIdentity& bot) {
    world::CharacterIdentity out;
    out.id = bot.id;
    out.world_id = kTestPlayerWorldId;
    out.name = bot.name;
    out.class_name = bot.class_name;
    out.level = bot.level;
    out.game_master = bot.game_master;
    return out;
}

class ITestPlayerSink {
public:
    virtual ~ITestPlayerSink() = default;
    /// Seats `identity` as a connection at `where`, the same door a real
    /// login uses (`GameServer::seat_character`), under `test_player_key(name)`.
    virtual void login(const TestPlayerIdentity& identity, const TestPlayerSpot& where) = 0;
    /// Seats the stored character called `name` at `where`, restored from the
    /// database, under `test_player_key` of its stored name. Nothing, with the
    /// reason in `refusal`, when no such character exists, the name is
    /// ambiguous or the character is online.
    virtual std::optional<TestPlayerIdentity> login_stored(const std::string& name, const TestPlayerSpot& where,
                                                           std::string& refusal) = 0;
    /// Runs one line as the bot `client_key`, through the same table a typed GM command
    /// runs (`GameServer::run_gm_line`); the replies, for the log -- there
    /// is no chat to send them to.
    virtual std::vector<std::string> run_line(const std::string& client_key, const std::string& line) = 0;
    /// Takes the bot's connection out of the world the way a real logout does.
    virtual void logout(const std::string& client_key) = 0;
    /// One upkeep pass (`GameServer::connection_upkeep_locked`) for the
    /// bot's own connection.
    virtual void upkeep(const std::string& client_key) = 0;
    /// The server's `!arena set` spot, if one was ever set.
    virtual std::optional<TestPlayerSpot> arena() = 0;
    /// Where `client_key` stands now; nothing for a server request (no
    /// connection issued it) or a connection the server does not know is
    /// standing anywhere yet.
    virtual std::optional<TestPlayerSpot> position_of(const std::string& client_key) = 0;
    /// The landscape's height at (x, y), world cm; nothing where the heights file does not reach.
    virtual std::optional<double> ground(double x, double y) { (void)x; (void)y; return std::nullopt; }
    /// The name of the character on `client_key`: whose "me" an order typed in chat means. Nothing for a server request.
    virtual std::optional<std::string> name_of(const std::string& client_key) { (void)client_key; return std::nullopt; }
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    virtual void log(const std::string& line) = 0;
};

class TestPlayer {
public:
    /// How many player bots may be logged in at once, unless a load test raises it (`set_most_bots`).
    static constexpr size_t kMostBots = 8;
    /// The names `!bot swarm` gives its bots: Swarm0001, Swarm0002, ...; `swarm stop` logs out these alone.
    static constexpr const char* kSwarmPrefix = "Swarm";
    /// How far around its own spot a swarm bot patrols.
    static constexpr double kSwarmPatrolCm = 2000.0;
    /// Bots that take the default spot (arena or the GM's own) are set this far apart along x, so they do not stand
    /// inside each other.
    static constexpr double kSpacingCm = 100.0;
    /// How far in front of the GM a bot logs in (`at me`, or no `at` from someone standing in the world).
    static constexpr double kInFrontCm = 300.0;

    /// The sequencer's own rate for a real connection's upkeep
    /// (native_connect_sequencer.cpp:273); `GameServer::combat_loop` ticks
    /// this component every pass and it runs no faster than this.
    static constexpr auto kUpkeepPeriod = std::chrono::milliseconds(200);

    /// `loadout_file` is `data/test_player.json`: one entry per class,
    /// holding the GM lines `!bot login` runs once the bot is standing
    /// (`!skill set`, `!grant`, ...). Missing, or with no entry for the
    /// class just logged in, is not a refusal -- the bot logs in with an
    /// empty bar, and the reply says so.
    TestPlayer(ITestPlayerSink& sink, std::filesystem::path loadout_file)
        : sink_(sink), loadout_file_(std::move(loadout_file)) {}

    /// `login <Class> <level> [name] [at x y z [yaw] | at me] | login stored <name> [at ...] | logout [name|all] | list`.
    /// `client_key` is the issuing GM's own connection for a typed chat
    /// command, or empty for a server request (`console_command_inbox.h`,
    /// `{"server": true, ...}`) -- which then has no GM position to fall
    /// back to for `login`'s spot. `login` and `logout` issued as the bot
    /// itself (its own key: an inbox request by `character_name`, or a
    /// loadout line) are refused: the caller is still holding the bot's
    /// record, which `logout` erases.
    void command(const std::string& client_key, const std::vector<std::string>& words);

    /// `AOC_TEST_BOTS_MAX` (config/dev_settings.h): never below `kMostBots`.
    void set_most_bots(size_t most) { most_bots_ = std::max(most, kMostBots); }
    size_t most_bots() const { return most_bots_; }

    /// `GameServer::combat_loop`'s own tick: runs one upkeep pass every
    /// `kUpkeepPeriod` while a bot is logged in; nothing otherwise.
    void tick(std::chrono::steady_clock::time_point now);

    /// The server's side of what the bots ask beyond a login (net/bot_sink.h). Without one, `seen`, `watch`,
    /// `invariants` and `fight` answer that this server has none, and no rule is checked.
    void attach(IBotSink& sink) { bot_sink_ = &sink; }

    /// The player bots logged in now, for the orders from the bot inbox (net/bot_orders.h).
    const std::vector<TestPlayerIdentity>& logged_in() const { return bots_; }
    /// Whether a player bot of this name is logged in (`!bot move` and `!bot cast` are a body bot's words too).
    bool is_player_bot(const std::string& name) const { return find(name) != nullptr; }
    /// Whether the bot of this name (its own spelling) is in a `!bot fight` now.
    bool fighting(const std::string& name) const { return fights_.count(name) > 0; }

private:
    void login(const std::string& client_key, const std::vector<std::string>& words);
    /// `login stored <name> [at ...]`: a stored character seated as a bot, with no loadout run.
    /// Quests and the item store need this: a made-up bot has no character row.
    void login_stored(const std::string& client_key, const std::vector<std::string>& words);
    /// The spot `login` words from `at_word` on name (`at x y z [yaw]`, `at me`, `at arena`, or none), spaced
    /// into the default-spot row with its place in `slot` (-1 for an explicit spot); nothing, replied, when refused.
    std::optional<TestPlayerSpot> spot_for(const std::string& client_key, const std::vector<std::string>& words,
                                           size_t at_word, const char* usage, int& slot);
    void logout(const std::string& client_key, const std::vector<std::string>& words);
    /// `swarm <count> <Class> <level> [radius <m>]` | `swarm stop`: a load test (docs/load-test.md). `count` bots
    /// log in at random spots within the radius of the issuer (50 m when not given), each streamed the world as a
    /// client (`IBotSink::stream`) and patrolling four points round its spot, looped.
    void swarm(const std::string& client_key, const std::vector<std::string>& words);
    void list(const std::string& client_key) const;
    /// `fight <name> <nearest|creature> [reach <m>] [ability ...]` | `fight <name> stop` (net/bot_fight.h).
    void fight(const std::string& client_key, const std::vector<std::string>& words);
    /// `!bot <verb> <name> [args]`: the words as one order (net/bot_orders.h), through `IBotSink::order`.
    void order(const std::string& client_key, const std::vector<std::string>& words);
    /// `!bot status <name>`: one line from `IBotSink::status`.
    void status(const std::string& client_key, const std::vector<std::string>& words) const;
    void help(const std::string& client_key) const;
    /// Logs `[Bot] <name> fight ended: <reason> after <s> s, <n> presses`.
    void fight_ended(const std::string& name, const BotFight& fight, const std::string& reason);
    /// The logged-in bot of this name (case-insensitively), or null.
    const TestPlayerIdentity* find(const std::string& name) const;
    /// Whether `client_key` is one of the bots' own keys.
    bool is_bot_key(const std::string& client_key) const;
    /// `data/test_player.json`'s entry for `class_name`; empty when the file
    /// or the entry is missing, or is not a list of strings.
    std::vector<std::string> loadout_lines(const std::string& class_name) const;

    ITestPlayerSink& sink_;
    std::filesystem::path loadout_file_;
    std::vector<TestPlayerIdentity> bots_;
    size_t most_bots_ = kMostBots;
    std::chrono::steady_clock::time_point last_slice_{};   // a swarm's sliced upkeep (`tick`)
    size_t upkeep_cursor_ = 0;
    double slice_carry_ = 0;
    std::chrono::steady_clock::time_point last_upkeep_{};
    std::map<std::string, BotFight> fights_;   // by bot name: the fights running now
    IBotSink* bot_sink_ = nullptr;
};

}  // namespace aoc::net
