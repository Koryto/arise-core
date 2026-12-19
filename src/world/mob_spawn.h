#pragma once
// The words of `!mob` and `!mobs` (net/game_server/monster_commands.inl),
// kept out of GameServer so they can be tested: what a GM typed, which
// creature class it names, where the creatures stand and what temper they
// get (issue #8, docs/chat-commands.md).
#include "net/chat_commands.h"
#include "world/appearance.h"
#include "world/monster_definition.h"
#include "world/npc.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// `NPCPawn`'s own `AggroRadius` (config/monsters/blueprints, the root most
/// classes inherit): what `hostile` gives a class whose data says 0.
inline constexpr double kHostileAggroRadiusCm = 2000.0;

/// The name `!mob` and its log line use, and the word back to a behaviour.
/// `aggressive` is read as `hostile`; `patrol` is not a behaviour here.
const char* behaviour_name(MobBehaviour behaviour);
std::optional<MobBehaviour> behaviour_from_word(const std::string& word);

/// The temper the aggro tick reads for a creature with this behaviour:
/// `hostile` notices at its own radius or NPCPawn's, whichever is wider;
/// `defensive` notices nobody. Leash, sight and threat stay the data's.
/// `passive` is not a temper (it drops every grudge, `tick_npc_attacks`).
NpcIntelligence temper(MobBehaviour behaviour, const NpcIntelligence& data);

/// The GM spawn limits, passed in so there is one copy of them (GameServer).
struct MobLimits {
    uint32_t count;
    uint32_t level;
    int rank;
    double front_max_m;             // supplied from GameServer's GM spawn limit
};

/// Where `!mob` stands its creatures: `front <m>` (or the GM spawn default), `at x y z`
/// in world centimetres, `at here` (`at me`) where the GM stands, or `at target`
/// where the creature the GM has selected stands. The last two need no numbers
/// read off `!where` (sign-off round 1: "too complicated").
enum class MobPlace : uint8_t { Front, Point, Here, Target };

/// `!mob <type> [count] [level] [rank|auto] [behaviour] [seed <n>] [front <m> | at <x> <y> <z> | at here | at target]`.
/// The type is every word before the first number or keyword; after it the
/// numbers are count, level, rank in that order (`!spawn`'s order), and the
/// keywords may come in any order. `seed` is a keyword only before a number,
/// so a class name that has the word keeps it.
struct MobSpawnWords {
    std::string type;
    uint32_t count = 1;
    uint32_t level = 1;
    std::optional<int> rank;        // empty: the class's own for the level (`auto`)
    MobBehaviour behaviour = MobBehaviour::Data;
    std::optional<uint32_t> seed;   // 0..2147483647 (RandomSeed is an int32); empty: the creatures' look as it is
    MobPlace place = MobPlace::Front;
    std::array<double, 3> at{};     // MobPlace::Point
    std::optional<double> front_m;  // empty: GameServer's GM spawn distance
    std::string error;              // set: refused, and why
};
/// Numbers are read by the invocation's own `number` and `decimal`, so a
/// coordinate pasted from a log line, "(-1269199.5,", is taken as typed. The
/// seed is read here: `number` stops at nine digits and a seed has ten.
MobSpawnWords parse_mob_words(const net::ChatCommandInvocation& in, const MobLimits& limits);

/// `!spawn [archetype|dummy] [count] [level] [rank] [behaviour] [front <m> | at <x> <y> <z>]`
/// (net/game_server/game_server_console.inl). The words before the place are
/// whole numbers (count, level, rank, in that order) and at most one
/// behaviour; a count, level or rank over its limit is the limit, not an
/// error (as `!spawn` has always answered); a word that is neither is refused
/// by name rather than skipped. Level 0 and rank 0 are what was not typed.
/// What it spawns is a captured template, which has no Blueprint and never
/// fights: `hostile` and `defensive` are refused, the other behaviours taken.
struct SpawnWords {
    bool named = false;             // the first word is an archetype (or `dummy`), not a number or keyword
    std::string archetype;          // as typed; empty when not named
    bool dummy = false;             // `!spawn dummy`: a training dummy, no level, rank or behaviour
    uint32_t count = 1;
    uint32_t level = 0;             // 0: the roster's own
    uint32_t rank = 0;              // 0..rank limit; `!spawn`'s default is 0, `!mob`'s is `auto`
    bool behaviour_given = false;
    MobBehaviour behaviour = MobBehaviour::Data;
    bool at_point = false;          // `at <x> <y> <z>`
    std::optional<double> front_m;  // `front <m>`
    std::array<double, 3> at{};
    std::string error;              // set: refused, and why
};
SpawnWords parse_spawn_words(const net::ChatCommandInvocation& in, const MobLimits& limits);

/// Whether a `!spawn` line is `!mob`'s to run: its first word names something
/// that is neither a behaviour, `dummy` nor an archetype the roster has a
/// captured template for (`has_template`). Such a name is a creature class of
/// the catalog (`!mobs`), spawned on the verified stat route from `!mob`'s own
/// words (`parse_mob_words`); every other line is a captured template or a
/// dummy, and `parse_spawn_words` reads it. A first word `!mob` reads as one
/// of its options (`auto`, `FRONT`, a decimal) is no name there either, so
/// every line handed over is one `parse_mob_words` finds a type in.
bool spawn_names_a_class(const net::ChatCommandInvocation& in,
                         const std::function<bool(const std::string&)>& has_template);

/// Whether a parsed `!spawn` line names an archetype there is nothing to
/// replay for: a name of its own (not `dummy`) the roster has no captured
/// template of. A GM spawn is queued, so such a one fails later and in the log
/// only, after the command has answered "Spawning ..."; the command refuses
/// the name instead. With `spawn_names_a_class` run first, what is left to
/// refuse is a first word `!mob` reads as one of its options (`!spawn auto`).
bool spawn_lacks_template(const SpawnWords& words, const std::function<bool(const std::string&)>& has_template);

/// What `!mob` sets on a GM spawn beyond class, level and rank
/// (`GameServer::spawn_for_gm`). The default is what every other GM spawn
/// has always had: the data's temper, facing 180 degrees.
struct MobSpawnStyle {
    MobBehaviour behaviour = MobBehaviour::Data;
    double yaw_deg = 180.0;
    /// The look every creature of the command wears instead of its class's own
    /// (`seed <n>`: the captured look with that RandomSeed). Empty: the class's.
    std::optional<NpcLook> look;
    /// `!spawn`'s captured template (a dummy too) stands in the world for
    /// everyone through its archetype's class, as a creature class's spawn
    /// does. Off for a test bot's body, which its relay moves on its owner's
    /// connection alone.
    bool template_in_world = false;
};

/// One class as the search sees it.
struct MobEntry {
    std::string archetype, display_name, class_path;
};

/// How well an entry matched: lower is better.
enum class MobMatch : uint8_t { Exact, DisplayName, Prefix, Words };

struct MobHit {
    size_t index = 0;               // into the entries searched
    MobMatch match = MobMatch::Words;
};

struct MobLookup {
    std::vector<MobHit> hits;           // best match first, then by archetype
    std::vector<size_t> suggestions;    // nothing matched: the closest names
    /// The one entry to spawn: the only hit of the best kind, if exactly one.
    std::optional<size_t> single() const;
};

/// Case-insensitive search of archetype, display name and class path.
/// Exact archetype or class path beats exact display name beats a prefix of
/// either beats every word found somewhere; `_` and spaces both split words.
/// With no hit, `suggestions` holds up to five names within a few typos.
MobLookup find_mobs(const std::vector<MobEntry>& entries, const std::string& typed);

/// The `!spawnmonster list` reply, using the same ranked hits as `!mobs`.
/// An empty filter lists the whole catalog in its original order.
std::string format_mob_list(const std::vector<MobEntry>& entries, const MobLookup& lookup,
                            bool unfiltered, size_t rejected);

/// Levenshtein distance, for the suggestions.
size_t edit_distance(const std::string& a, const std::string& b);

} // namespace aoc::world
