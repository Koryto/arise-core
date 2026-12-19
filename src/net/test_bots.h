#pragma once
// Stand-in players for testing what one player does to another:
// `!bot spawn <class> <level> friend|enemy [front <m>] [name]` and a party
// the server keeps, `!party add|remove|list`.
//
// A Bard's Shielding shields "allies", Epic buffs the party, and one player
// alone could never see either land on anyone else (Bard round 12). A second
// real client cannot help yet: nothing in this server shows one player's
// character to another client (docs/master-plan-multiplayer.md, "Only ONE
// player can meaningfully connect"). So a bot is a character the server
// keeps -- a class, a level, a side, party membership -- whose body the
// client draws with the creature path every GM spawn already takes
// (`GameServer::spawn_for_gm`). The client shows a creature unless
// `!bot look player` asks for another player's body (net/npc/player_body.h);
// either way the combat entry is the creature's. What the server decides about
// it is what matters for the test: a friend is one the caster may Help, an
// enemy one it may Harm (`permissions_of`, read by
// `GameServer::player_permissions_toward`, the one place every targeting
// rule asks), and a party member is `Party` to the caster's hits
// (`world::HitCandidate::party`).
//
// The party is the server's. The client's party frame shows it only when
// `!party frame on` (net/party_frame.h) sends it `ClientUpdateGroup`.
//
// A bot cannot use abilities yet: the use path answers a connection
// (confirmation, cooldown, effects on the pawn), and a bot has none.
// `!bot cast` says so rather than pretend.
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

enum class BotSide { Friend, Enemy };

/// The eight classes' own spelling for `word`, case-insensitively, or empty
/// when it names none of them -- the one class list, shared with
/// `TestPlayer` (net/test_player.h, `!bot login`) so the two commands never
/// answer to a different set of names.
std::string canonical_class(const std::string& word);

struct Bot {
    std::string name;       // what `!bot` and `!party` name it by
    std::string body;       // its creature's placement id, "gm-7": what `[World]` and `!cast` name
    std::string cls;        // one of the eight classes
    int level = 1;
    BotSide side = BotSide::Friend;
    std::string owner;      // the connection that spawned it
    bool as_player = false; // drawn as another player (`!bot look player`), not a creature
};

/// The CharacterGuid a bot is known by: on its body when drawn as a player
/// (net/npc/player_body.h) and on its party frame row (net/party_frame.h),
/// so the two agree. "BOT" and a hash of the name, stable across re-standing.
std::array<uint32_t, 4> bot_character_guid(const std::string& name);

/// Where a bot's body stands and how it is, for the `[Bots]` line.
struct BotBody {
    double x = 0, y = 0, z = 0;
    int32_t hp = 0, hp_max = 0;
    bool alive = true;
    std::vector<std::string> effects;   // one name per entry
};

/// What `TestBots` asks of the server.
class ITestBotSink {
public:
    virtual ~ITestBotSink() = default;
    /// The body's state now; nothing when it is gone.
    virtual std::optional<BotBody> body_state(const std::string& body) = 0;
    /// Stands the bot's body `ahead_cm` in front of the owner's character;
    /// its placement id, or nothing (and a reply saying why was sent).
    virtual std::optional<std::string> spawn_body(const std::string& owner, const Bot& bot, double ahead_cm) = 0;
    /// Takes the body out of the world. False when it was already gone.
    virtual bool remove_body(const std::string& owner, const std::string& body) = 0;
    /// Puts the body `ahead_cm` in front of the owner's character.
    virtual bool move_body(const std::string& owner, const std::string& body, double ahead_cm) = 0;
    /// Whether a connected character has this name (a real player for `!party add`).
    virtual bool player_named(const std::string& name) = 0;
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    virtual void log(const std::string& line) = 0;
};

class TestBots {
public:
    static constexpr int kMostBots = 10;
    // A player's cap: world/character_rules.h supports levels 1..50. (A monster may stand at 51, the adventuring
    // curve's last row: GameServer's `kGmSpawnLevelMax`.)
    static constexpr int kMostLevel = 50;
    static constexpr double kDefaultAheadM = 3.0;
    static constexpr double kMostAheadM = 30.0;

    explicit TestBots(ITestBotSink& sink) : sink_(sink) {}

    /// `!bot spawn|list|remove|removeall|move|cast ...`
    void bot(const std::string& client_key, const std::vector<std::string>& words);
    /// `!party add|remove|list ...`
    void party(const std::string& client_key, const std::vector<std::string>& words);

    /// What a player may do to this creature when it is a bot's body: Help
    /// for a friend, Harm for an enemy (`world::combat_action`); nothing for
    /// any other creature.
    std::optional<uint8_t> permissions_of(const std::string& body) const;
    /// Whether this body's bot, or this player, is in the party.
    bool in_party(const std::string& body_or_player) const;
    /// The party's creator or an invited player may receive its frame.
    bool party_viewer(const std::string& client_key, const std::string& player_name) const;
    /// The party's members (bots and players), and the connection whose `!party add` started it.
    std::vector<std::string> party_members() const { return {party_.begin(), party_.end()}; }
    const std::string& party_owner() const { return party_owner_; }
    /// The bot whose body this is.
    const Bot* by_body(const std::string& body) const;
    const std::vector<Bot>& all() const { return bots_; }
    /// A connection gone: its bots are removed and leave the party.
    void forget(const std::string& client_key);
    /// A body gone some other way (killed and not coming back): its bot goes.
    void body_gone(const std::string& body);
    /// The `[Bots]` line: every bot as the console's Players tab lists it --
    /// name, body id, class, level, side, party, position, health, effects --
    /// and the party's members. Written on every change and on `!bot list`.
    /// `t` is seconds since the Unix epoch.
    std::string bots_line(double t);

private:
    Bot* named(const std::string& word);
    void remove(const Bot& bot, bool take_body);
    /// Logs the `[Bots]` line now.
    void report();
    /// `!bot look player|creature`: the switch, and every bot re-stood in it.
    void look(const std::string& client_key, const std::vector<std::string>& words);

    /// Names compare without case, as `named` and `ITestBotSink::player_named` do: `!party add muffzz` puts the character
    /// Muffzz in the party, and `party_viewer` and `in_party` must find them under the spelling they log in with.
    struct NameLess {
        bool operator()(const std::string& left, const std::string& right) const {
            return std::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end(),
                                                [](unsigned char a, unsigned char b) { return std::tolower(a) < std::tolower(b); });
        }
    };

    ITestBotSink& sink_;
    std::vector<Bot> bots_;
    std::set<std::string, NameLess> party_;   // bot names and player names
    std::string party_owner_;       // creator's connection; the implicit "you" in !party list
    int spawned_ = 0;
    bool look_player_ = false;   // `!bot look player|creature`; creature until asked
};

}  // namespace aoc::net
