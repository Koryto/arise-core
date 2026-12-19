#pragma once
// Orders for the player bots of net/test_player.h, from a file inbox: walk here, follow that character, stop, face,
// teleport, fight -- so a dev tool drives a bot with no chat command.
//
// The files, in the server's data folder:
//  - `bot_inbox\<anything>.json` in: one order, or {"orders": [...]}. Polled every 250 ms, taken in name order,
//    renamed to `.json.done` before it is answered, answered in `.json.result`:
//    {"ok": true, "orders": [{"id", "accepted": true, "summary"} | {"id", "accepted": false, "reason"}]}.
//  - `bot_events.jsonl` out: {seq, utc, ms, order, who, event, ...} per line (accepted, refused, started, arrived,
//    finished, failed, cancelled, replaced, target_lost, teleported; joined, left and said for the party and say verbs,
//    held and freed while crowd control holds a bot).
//  - `bot_status.json` out, once a second: every logged-in bot, where it stands, its health and mana, its order.
// Dev only: `GameServer::start` makes a `BotOrders` on an instance started with AOC_DEV_TOOLS=1 alone, and a live
// build (-DAOC_DEV_TOOLS=OFF) compiles none of it (docs/game/devtools-gating.md).
//
// An order's `who` must be a logged-in player bot's name: anything else is refused "not a bot", here in the server,
// so nothing that writes the inbox can move a real player. One running order per bot; a new one replaces it.
//
// The walk is `bot_move_step`: pure, tested alone (test_bot_orders). A follow walks the leader's own footsteps (a
// point each metre he moved), so off the landscape -- towns, bridges, stairs -- the bot goes where he went, not
// through the wall between; on the landscape every step is put on the ground (`bot_step_z`).
#include "net/bot_fight.h"
#include "world/standing_height.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace aoc::net {

struct BotMind;
struct BotMindSense;
struct BotRoleBook;
struct BotRoleTable;
struct BotPoiBook;

enum class BotVerb { Move, Follow, Stop, Face, Teleport, Fight, SetBehaviour, SetRole, Cast, JoinParty, LeaveParty, Say };

struct BotOrder {
    std::string id;        // empty: one is minted ("b-<n>")
    std::string who;       // the bot's name
    std::string target;    // move/follow/face/teleport: a character's name or "me"; fight: "nearest", "gm-N" or
                           // "target_of:<character>", the creature that character has selected
    // move/teleport, or set_behaviour patrol: a real place from net/bot_poi.h instead of `to`/`route` --
    // "<Town>:vendor", "<Town>:crafting_station", "<Town>:shrine", "<Town>:gate", "<Town>:camp[:<name>]" (move,
    // teleport), "<Town>:camps" (patrol, every one of the town's camps in file order). Resolved in BotOrders
    // itself (it alone has the loaded book); parse_bot_order only checks the string is given, not that it means
    // anything.
    std::string place;
    std::string by;        // who sent it: a tool's name, "chat"
    std::string gm;        // whose "me" this is: a GM's character name
    BotVerb verb = BotVerb::Stop;
    std::optional<std::array<double, 3>> to;   // world cm; z is the ground there (what the Map picks)
    std::optional<double> yaw;                 // face
    double stop_m = 1.0;                       // follow: 3
    double timeout_s = 60.0;                   // move only
    double speed_cm_s = BotFight::kDefaultSpeedCmS;
    double reach_m = 3.0;                      // fight
    // set_behaviour (net/bot_mind.h): idle | follow | guard | patrol, and what each takes.
    std::string behaviour;
    std::string formation;                     // follow as a squad: line, column, wedge, circle
    int slot = 1, of = 1;                      // its place in the squad (1 = first behind the leader) of how many bots
    double spacing_m = 2.5;
    double radius_m = 0;                       // guard / patrol: 0 is the behaviour's own default (10 / 8)
    std::vector<std::array<double, 3>> route;  // patrol: points on the ground, world cm
    bool loop = true;
    double pause_s = 2;
    std::optional<bool> assist;                // follow: fights what attacks the party (true when not given)
    std::string role;                          // set_role: tank, healer, support, damage, or auto (its class's own)
    std::string ability;                       // cast
    std::string text;                          // say: one line in /say, as a player types it (no `!` command)
};

/// The longest line a `say` order takes.
inline constexpr size_t kBotSayMost = 200;

const char* bot_verb_name(BotVerb verb);

/// The order in `json`, or why it is refused: not an object, a non-string id/who/target/by/gm/place, no `who`, an
/// unknown verb, move/teleport with none of `to`, `target` or `place`, follow without `target`, face with neither
/// `target` nor `yaw`,
/// `to` not three numbers, `stop_m` outside 0.5..50, `timeout_s` outside 1..600, `speed_cm_s` outside 100..1500,
/// `reach_m` outside 0.5..40, or an `after` (not done for bots yet); set_behaviour without a known behaviour or (a
/// patrol) with neither a route of points nor a place, set_role without a role, cast without an ability,
/// `radius_m` outside 1..100,
/// `spacing_m` outside 0.5..20, `pause_s` outside 0..120, `slot`/`of` outside 1..8; say without a `text`, a text
/// longer than `kBotSayMost` or one that starts with `!` (a GM command). join_party without a target joins "me".
std::variant<BotOrder, std::string> parse_bot_order(const nlohmann::json& json);

/// Where a character stands: capsule centre, world cm, and its yaw in degrees.
struct BotPlace {
    double x = 0, y = 0, z = 0, yaw = 0;
};

/// A move or follow while it runs.
struct BotMover {
    /// Footsteps are kept this far apart, and a bot this near one has reached it.
    static constexpr double kTrailStepCm = 100.0;
    static constexpr size_t kTrailMost = 400;
    /// A leader who jumped this far between two looks (a teleport) leaves no footsteps between.
    static constexpr double kLeaderJumpCm = 1500.0;
    /// A follower this far behind is put beside the leader instead of running the whole way.
    static constexpr double kCatchUpCm = 5000.0;
    /// Further than stop distance plus this, a follower runs faster to close the gap.
    static constexpr double kHurryCm = 500.0;
    static constexpr double kHurryFactor = 1.3;
    /// A standing follower walks again only once the leader is this much further than its stop distance.
    static constexpr double kRestartCm = 100.0;
    /// A standing follower turns to the leader's yaw once they differ by more than this.
    static constexpr double kTurnDeg = 15.0;

    BotVerb verb = BotVerb::Move;
    std::array<double, 3> goal{};     // move: capsule centre to walk to
    double stop_cm = 100.0;
    double speed_cm_s = BotFight::kDefaultSpeedCmS;
    double timeout_s = 60.0;          // move; a follow runs until it is stopped or replaced
    double elapsed_s = 0;
    std::deque<std::array<double, 3>> trail;   // follow: the leader's footsteps, oldest first
    std::optional<BotPlace> leader_seen;       // follow: where the leader stood at the last look
    bool standing = false;                     // follow: at rest within the stop distance
};

struct BotMoveAction {
    enum class Kind { Wait, Walk, Face, Teleport, Arrived, Failed };
    Kind kind = Kind::Wait;
    double x = 0, y = 0, z = 0;   // Walk: the capsule centre to step to (the whole step); Teleport: where
    double yaw = 0;               // Face, Teleport
    std::string reason;           // Failed: timeout, target_lost
};

/// One pass of a move or follow, `dt_s` after the last. `leader`: the followed character now (nothing: not in the
/// world any more); unused for a move.
BotMoveAction bot_move_step(BotMover& mover, const BotPlace& me, const std::optional<BotPlace>& leader, double dt_s);

/// The capsule height for a step from `z_now` to a point `fraction` (0..1) of the way to `goal_z`: on the ground
/// when the heights file knows the ground where it lands and either the bot stands on the landscape or the height
/// it was heading for there is on it (`on_landscape`: so a bot that got under or over the ground is put back on
/// it), else part of the way to `goal_z` (a footstep's own height), else where it was.
double bot_step_z(double z_now, std::optional<double> ground_now, std::optional<double> ground_next,
                  std::optional<double> goal_z, double fraction);

/// What the orders read and do. GameServer::BotOrdersRelay is the live one.
class IBotOrdersSink {
public:
    struct Bot {
        std::string name, class_name;
        uint32_t level = 0;
    };
    struct Look {
        BotPlace at;
        double hp = 0, hp_max = 0, mana = 0, mana_max = 0;
        bool dead = false;
        std::string casting;
        // Crowd control on it now (world/crowd_control.h, the creature's own gates): a stun or a sleep stops its
        // presses and its steps, a root its steps.
        bool cannot_act = false, cannot_move = false;
    };
    virtual ~IBotOrdersSink() = default;
    /// The player bots logged in now (TestPlayer).
    virtual std::vector<Bot> bots() = 0;
    /// Where the character of this name stands (a player, a GM or a bot); nothing when none is in the world.
    virtual std::optional<BotPlace> place(const std::string& character_name) = 0;
    /// The bot's place, health, mana and use, for the status file; nothing when it is not standing anywhere.
    virtual std::optional<Look> look(const std::string& bot) = 0;
    /// The one real (not bot) player in the world, for a "me" with no `gm`; nothing when there is none or several.
    virtual std::optional<std::string> only_player() = 0;
    /// Puts the bot at (x, y, z) facing `yaw`: a step of a walk (the server puts z on the ground where it knows
    /// it, bot_step_z) or a teleport (`exact`, z as given).
    virtual void put(const std::string& bot, double x, double y, double z, double yaw, bool exact) = 0;
    /// `!bot fight <bot> <target> reach <m>` (net/bot_fight.h); false when it did not start.
    virtual bool start_fight(const std::string& bot, const std::string& target, double reach_m) = 0;
    virtual bool fighting(const std::string& bot) = 0;
    virtual void stop_fight(const std::string& bot) = 0;
    virtual void log(const std::string& line) = 0;
    /// What the bot's mind senses (net/bot_mind.h): itself, the characters and the creatures within `radius_cm`. The
    /// allies' `role`/`target` are left empty (the orders fill them from the minds). Nothing when it is not standing.
    virtual std::optional<BotMindSense> mind_sense(const std::string& bot, double radius_cm) = 0;
    /// One press as the bot: `!cast <ability> <target>`, `target` being self, a creature (gm-3) or a character's
    /// name (that character is selected first, so a heal lands on that player). False when it could not be aimed.
    virtual bool press(const std::string& bot, const std::string& ability, const std::string& target) = 0;
    /// The creature the character of this name has selected (its placement id), for "fight my target".
    virtual std::optional<std::string> selected_creature(const std::string& character_name) = 0;
    /// One GM line run as the bot (a role book's setup: the `!grant`s its rules need beyond its kit).
    virtual void run_line(const std::string& bot, const std::string& line) = 0;
    /// The server's party (`!party`, net/test_bots.h): the character whose `!party add` started it, and its members.
    struct Party {
        std::string leader;
        std::vector<std::string> members;
    };
    /// For the status file, so a reader can say who is in whose party; none by default.
    virtual Party party() { return {}; }
    /// The bot joins the server's party (`!party`, net/test_bots.h) as `leader` adds it: started by `leader` when there
    /// is none, else only when `leader` leads it or is in it (there is one party per server). Empty when it joined,
    /// else why not.
    virtual std::string join_party(const std::string& bot, const std::string& leader) {
        (void)bot, (void)leader;
        return "no party on this server";
    }
    /// The bot leaves the server's party. Empty when it left, else why not.
    virtual std::string leave_party(const std::string& bot) {
        (void)bot;
        return "no party on this server";
    }
    /// One line in /say from the bot, routed as a player's: how many players heard it; nothing when it could not
    /// speak. None by default.
    virtual std::optional<size_t> say(const std::string& bot, const std::string& text) {
        (void)bot, (void)text;
        return std::nullopt;
    }
};

class BotOrders {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kStepPeriod = std::chrono::milliseconds(50);
    /// How often a mind senses and decides; a walk it chose is stepped every pass.
    static constexpr auto kThinkPeriod = std::chrono::milliseconds(200);
    /// How far a mind looks around it.
    static constexpr double kSenseCm = 4000.0;
    /// How often the role book's file is looked at again (a new one is read without a restart).
    static constexpr auto kRolesPeriod = std::chrono::seconds(5);
    static constexpr const char* kRoles = "bot_roles.json";
    static constexpr const char* kPois = "bot_poi.json";
    static constexpr auto kInboxPeriod = std::chrono::milliseconds(250);
    static constexpr auto kStatusPeriod = std::chrono::seconds(1);
    /// The same event line (`speak`) from one bot no more often than this, so a fight does not fill the chat. Ours.
    static constexpr auto kSpeechGap = std::chrono::seconds(15);
    /// Out of mana below this share, said again only after it climbed back over `kManaBackPct`. Ours.
    static constexpr double kManaLowPct = 15.0, kManaBackPct = 50.0;
    static constexpr size_t kEventsKept = 1000;
    static constexpr const char* kInbox = "bot_inbox";
    static constexpr const char* kEvents = "bot_events.jsonl";
    static constexpr const char* kStatus = "bot_status.json";

    /// `data_directory` nothing: no files (tests). `roles_files`: where
    /// the role book may be (data/bot_roles.json, then config/ beside the server), the first
    /// that exists is read; none: no bot fights by itself. `poi_files`: where net/bot_poi.h's book may be
    /// (config/bot_poi.json, made by design generator), the first that exists is read once, at
    /// construction -- unlike the role book it is not re-read while the server runs, since it holds nothing a GM
    /// changes live; none, or none of them existing: a `place` on an order is refused, never a made-up point.
    BotOrders(IBotOrdersSink& sink, std::optional<std::filesystem::path> data_directory,
              std::vector<std::filesystem::path> roles_files = {}, std::vector<std::filesystem::path> poi_files = {});
    ~BotOrders();
    /// The role book in use from now on (tests; the server reads `roles_files`).
    void use_roles(const BotRoleBook& book);
    /// The bot's mind, nothing for a bot not seen yet (tests).
    const BotMind* mind(const std::string& bot) const;

    /// From the server's loop: polls the inbox, steps every running order, writes the status file.
    void tick(Clock::time_point now);
    /// One inbox file's content: an order or {"orders": [...]}; the `.result` answer.
    nlohmann::json answer(const nlohmann::json& asked, Clock::time_point now);
    /// One order, as `!bot <verb>` asks it: {"id", "accepted": true, "summary"} or {"id", "accepted": false, "reason"}.
    nlohmann::json answer_one(const nlohmann::json& asked, Clock::time_point now) { return accept(asked, now); }
    /// One pass of every running order, `dt_s` after the last.
    void step(Clock::time_point now, double dt_s);
    /// What `bot_status.json` holds.
    nlohmann::json status_json(const std::string& updated_utc);
    /// The events kept, oldest first.
    const std::deque<nlohmann::json>& events() const { return events_; }

private:
    struct Running {
        BotOrder order;
        BotMover mover;
        bool moving = false;
        bool by_mind = false;   // a fight its mind runs with its role rules (else `!bot fight`'s loop)
    };
    /// A walk a mind chose, stepped every pass until the next look.
    struct Glide {
        std::array<double, 3> goal{};
        double stop_cm = 0, speed_cm_s = BotFight::kDefaultSpeedCmS;
    };
    /// Whether a mind's bot is walking, for one log line when it sets off and one when it has stood still a second.
    struct Walk {
        bool walking = false;
        BotPlace from;
        Clock::time_point still_since{};
    };
    static constexpr auto kStillToStop = std::chrono::seconds(1);
    /// The minds of the bots logged in now, made with their class's default role.
    void sync_minds();
    void think(Clock::time_point now, double dt_s);
    void glide(double dt_s);
    /// Logs a bot's walk starting or ending, so a squad's follow has a line that proves it moved.
    void note_walk(Clock::time_point now, const std::string& bot, const BotMind& mind, const BotPlace& at);
    void read_roles(Clock::time_point now);
    /// The table for `role` of `bot`'s class ("auto": its default); nothing when the book has none.
    std::optional<BotRoleTable> table_for(const std::string& class_name, const std::string& role, std::string& role_out) const;
    nlohmann::json accept(const nlohmann::json& one, Clock::time_point now);
    /// The bot's own spelling of `name` among the logged-in bots, or nothing.
    std::optional<std::string> bot_named(const std::string& name);
    /// A "me" resolved to the GM's character name; never a bot (a tool with a bot chosen falls back to the one player).
    std::string resolve(const std::string& target, const std::string& gm);
    void end(const std::string& bot, const std::string& event, Clock::time_point now, nlohmann::json extra = nlohmann::json::object());
    void emit(Clock::time_point now, const std::string& order, const std::string& who, const std::string& event,
              nlohmann::json extra = nlohmann::json::object(), bool to_log = true);
    void poll_inbox(Clock::time_point now);
    /// One event line in /say from `bot`: `event` names it for `kSpeechGap`; logged "[BotMind] <bot> says: <text>" and
    /// written as a `said` event.
    void speak(Clock::time_point now, const std::string& bot, const std::string& event, const std::string& text);
    /// Whether crowd control holds the bot now (`Look::cannot_act`), saying once when it starts and when it ends.
    bool held(Clock::time_point now, const std::string& bot, const std::optional<IBotOrdersSink::Look>& look);

    IBotOrdersSink& sink_;
    std::optional<std::filesystem::path> dir_;
    std::map<std::string, Running> running_;   // by bot name
    std::deque<nlohmann::json> events_;
    uint64_t seq_ = 0;
    uint64_t minted_ = 0;
    Clock::time_point started_ = Clock::now();
    Clock::time_point stepped_at_{}, polled_at_{}, status_at_{};
    std::string run_utc_;
    bool warned_ = false;
    std::map<std::string, std::unique_ptr<BotMind>> minds_;   // by bot name
    std::map<std::string, Glide> glides_;
    std::map<std::string, Walk> walks_;
    std::map<std::string, Clock::time_point> spoke_;        // "<bot>|<event>": when that line was last said
    std::set<std::string> low_mana_;                         // bots that said they are out of mana, until it is back
    std::set<std::string> held_;                             // bots crowd control holds now
    std::unique_ptr<BotRoleBook> roles_;
    std::vector<std::filesystem::path> roles_files_;
    std::filesystem::path roles_read_;
    std::filesystem::file_time_type roles_written_{};
    Clock::time_point roles_at_{};
    std::unique_ptr<BotPoiBook> pois_;
};

}  // namespace aoc::net
