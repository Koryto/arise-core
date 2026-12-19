#pragma once
// A clean stage between test items: `!reset`, `!clear [radius m]` and
// `!arena [set]` (the training dummy is `!spawn dummy`, in the `!spawn`
// command itself).
//
// A round's items ran on whatever the one before left: a cooldown still
// counting, a pool half spent, a song still standing, goblins from the last
// setup still in the way. The console had to guess at each (`!cast --prep`,
// `!revive`), and round A still failed one item for a reason that was not the
// ability's. These put the character and the ground around it back to a
// known start in one command each, and say in one `[Console]` line what they
// changed, so a failure after them is the ability's own.
//
// Everything it does to the world goes through `ITestStageSink`; the words,
// the radius and the lines are this component's, tested alone
// (test_test_stage).
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// What `!reset` changed, for its line.
struct ResetDone {
    std::string name;                         // the character's
    std::vector<std::string> pools;           // "Health 500->1119", one per pool that was not full
    bool revived = false;
    std::vector<std::string> cooldowns;       // abilities whose charges came back
    std::vector<std::string> effects;         // effects taken off, one name per entry
    size_t passives_kept = 0;                 // effects the skill tree grants, left on
};

/// One thing this character spawned, as `!clear` sees it.
struct StageSpawn {
    std::string id;           // its placement id, "gm-3"
    std::string what;         // its archetype, or the bot's name
    bool bot = false;
    double distance_cm = 0;   // from the character, flat
};

/// A place to stand, in world centimetres, and the yaw to face.
struct StagePoint {
    double x = 0, y = 0, z = 0;
    double yaw = 0;
};

class ITestStageSink {
public:
    virtual ~ITestStageSink() = default;
    /// Full pools, stood up if dead, every effect off but the skill tree's
    /// passives; `cooldowns` is left to `cooldowns_back`. Nothing when there
    /// is no character.
    virtual std::optional<ResetDone> reset(const std::string& client_key) = 0;
    /// Every cooldown's charges back: the abilities that had one. `!reset`
    /// asks after `reset`, since an effect taken off can put a cooldown on
    /// (a Fighter Form's ExpireCooldown).
    virtual std::vector<std::string> cooldowns_back(const std::string& client_key) = 0;
    /// Everything this connection spawned that still stands (or lies).
    virtual std::vector<StageSpawn> spawned(const std::string& client_key) = 0;
    /// Takes one out of the world; a bot goes with its body. False when it
    /// was already gone.
    virtual bool remove_spawn(const std::string& client_key, const StageSpawn& spawn) = 0;
    /// Ends every lingering zone the character left; how many.
    virtual size_t end_zones(const std::string& client_key) = 0;
    /// Where the character stands now.
    virtual std::optional<StagePoint> position(const std::string& client_key) = 0;
    /// Moves the character there; the refusal when it cannot.
    virtual std::optional<std::string> teleport(const std::string& client_key, const StagePoint& to) = 0;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    virtual void log(const std::string& line) = 0;
};

/// `!clear`'s radius: every spawn (nothing), or those within that many
/// metres. The error when the words are not one positive number.
std::optional<double> clear_radius_m(const std::vector<std::string>& words, std::string& error);

/// The `[Console]` lines, as the log gets them.
std::string reset_line(const ResetDone& done);
std::string clear_line(const std::string& name, const std::vector<StageSpawn>& removed, size_t kept, size_t zones,
                       std::optional<double> radius_m);

class TestStage {
public:
    /// `arena_file` keeps `!arena set`'s spot across restarts.
    TestStage(ITestStageSink& sink, std::filesystem::path arena_file)
        : sink_(sink), arena_file_(std::move(arena_file)) {}

    /// `!reset`
    void reset(const std::string& client_key, const std::string& name, const std::vector<std::string>& words);
    /// `!clear [radius m]`
    void clear(const std::string& client_key, const std::string& name, const std::vector<std::string>& words);
    /// `!arena [set [x y z [yaw]]]`: to the arena, then `!clear`; `set` makes
    /// where the character stands (or that point) the arena. There is no
    /// arena until one is set: no flat spot is known from the data.
    void arena(const std::string& client_key, const std::string& name, const std::vector<std::string>& words);

    /// The arena, read from its file; nothing when none was set.
    std::optional<StagePoint> arena_point() const;

private:
    bool save_arena(const StagePoint& at) const;

    ITestStageSink& sink_;
    std::filesystem::path arena_file_;
};

}  // namespace aoc::net
