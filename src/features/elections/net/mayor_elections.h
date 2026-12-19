#pragma once
// Mayoral elections (docs/mayor-elections.md): every Village+ node with an election definition runs retail's cycle --
// AwaitingFirstElection (the wait after reaching Village), RegistrationPeriod, ActiveElection, AwaitingElectionResults,
// PostElection (the term) -- on the definition's calendar (data/election_rules.h), with a first and an unscheduled
// election on the FirstTime* windows, and, NOT retail, a town with no mayor on no wait and shorter windows
// (ElectionRules::windows_for). Players register with 397 and vote with 763 (wire/mayor_election_rpc_codec.h);
// the 209 window (CitizenshipWindowCodec) carries the state, the countdown, the viewer's ballot, the candidates and the type-7
// node notifications whose CTA is the client's only Register / Vote button. At the results the winner is appointed
// through NodeMayorService; a vacancy -- the mayor deleted, banned, or out of office -- calls an unscheduled election.
// No vote runs with nobody to vote for, and a node with an empty seat and enough citizens is always registering or voting
// (nobody_stood, advance()).
//
// The service decides; it never touches a socket or a database. The sends, the stored roles, the levels, the appointing
// and the clock go through IMayorElectionSink, which GameServer implements in elections.inl (the NodeLevelService /
// INodeLevelSink pattern). Every call is made with the server's client_mu_ held.
#include "features/elections/data/election_rules.h"
#include "features/elections/data/mayor_election.h"
#include "features/elections/storage/mayor_election_repository.h"
#include "features/nodes/data/node_mayor.h"
#include "features/nodes/wire/citizenship_window_codec.h"
#include "net/console/command_answer.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::elections {

/// A character as the elections see it.
struct ElectionCharacter {
    std::string id, name;
    /// The one-per-account key (election_account_key): the account (32 hex digits), or the character itself on the shared
    /// development account.
    std::string account;
    /// The stored citizen node (player.node_roles); 0 for none.
    int64_t citizen = 0;
};

/// ElectionCharacter::account for a character whose account reads `account` -- ClientState::account for a connection
/// (elections.inl election_character), CharacterStore::account_of for the GM commands (election_character_named): the
/// account itself, or "character:<id>" for no account and for the shared development account in either spelling
/// (accounts::development_or_no_account: the connection's "local", the table's 32-hex kDevAccountId). So every test
/// character of a dev server votes and stands on its own, and a development character's 763 and its `!ballot` key alike.
std::string election_account_key(std::string_view account, const std::string& character_id);

class IMayorElectionSink {
public:
    virtual ~IMayorElectionSink() = default;
    /// Unix seconds now, UTC.
    virtual int64_t now_unix() = 0;
    /// Whether the node levels are loaded (NodeLevelService::levels_loaded): start() waits for them.
    virtual bool levels_loaded() = 0;
    /// The node's level as loaded (NodeLevelService::level_if_loaded): never a query.
    virtual uint8_t node_level(int64_t node) = 0;
    /// When each node's level last changed (node.node_levels.updated_at), unix seconds; read by start() only. Throws when
    /// the store cannot answer.
    virtual std::map<int64_t, int64_t> level_since() = 0;
    /// The node's citizens as cached (idx 29): never a query.
    virtual uint32_t citizen_count(int64_t node) = 0;
    /// Every node's mayor as stored; throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::NodeMayor> mayors() = 0;
    /// The name of the node's mayor as loaded (NodeLevelService::mayor_if_loaded), nothing for an empty seat: never a query,
    /// so the tick may ask it of every node every second.
    virtual std::optional<std::string> seated_mayor(int64_t node) = 0;
    /// The character a connection plays; nullopt for none.
    virtual std::optional<ElectionCharacter> character(const std::string& client_key) = 0;
    /// A character's stored citizen node now; 0 for none or a deleted character; nullopt when the store cannot answer
    /// (the count then waits rather than read it as "not a citizen").
    virtual std::optional<int64_t> citizen_node(const std::string& character_id) = 0;
    /// The connections of the node's citizens in the world (its mayor among them).
    virtual std::vector<std::string> online_citizens(int64_t node) = 0;
    /// The connection a character plays on; nullopt when it is offline.
    virtual std::optional<std::string> client_of(const std::string& character_id) = 0;
    /// The connection's whole 209, as 862 answers it (the election filled in); false when none went out.
    virtual bool send_window(const std::string& client_key) = 0;
    /// A free-text callout; false when it could not be queued.
    virtual bool send_callout(const std::string& client_key, const std::string& text) = 0;
    /// The winner made citizen and mayor of the node (NodeMayorService::appoint); false when the write failed.
    virtual bool appoint(int64_t node, const std::string& character_id, const std::string& name) = 0;
    /// The node's mayor out of office, the citizenship kept (NodeMayorService::vacate); false when nothing changed.
    virtual bool vacate(int64_t node, const std::string& why) = 0;
    /// The nodes whose mayor's account is banned (account.status_of); throws when the store cannot answer.
    virtual std::vector<int64_t> banned_mayor_nodes() = 0;
    /// The node's display name (CityNodeRecord::label).
    virtual std::string node_name(int64_t node) = 0;
};

class MayorElections {
public:
    /// ENodeLevel Village: the first level a node holds elections at (docs/mayor-elections.md, the report).
    static constexpr uint8_t kVillage = 3;
    /// How long a registration the minimum citizens held shut, or a count the store could not finish, waits before it
    /// tries again.
    static constexpr int64_t kRetrySeconds = 60;
    /// How often a count the store could not finish (a citizenship unreadable, the appointment refused) is tried, a
    /// kRetrySeconds apart -- 24 h -- before the cycle ends without it and the mayor stays who it was.
    static constexpr int32_t kCountAttempts = 1440;
    /// How late a tick reaches a vote's end, or on an empty seat its opening, before that counts as fallen inside downtime
    /// (reopen_vote). The tick runs every second, so a live server is never this late unless it stopped ticking.
    static constexpr int64_t kMissedVoteSeconds = 60;
    /// AddNodeMayorCandidate (design/dialogues.json): the ActionResponse of the Sheriff's "I'd like to register as a
    /// candidate", greeting 43c1's choice #4 (GameServer's dialogue.inl calls on_dialogue_register).
    static constexpr uint64_t kAddCandidateResponse = 0x5429e3eb76eb0000ULL;
    /// The AcceptQuest 43d0 of CSQ_0150, which the Sheriff's "Where can I go to vote" (43c1's #6) walks through to its answer,
    /// the Citizenship UI line 43cf. The quest is not run (it is not in design/story-quests.json), so story_quests.inl goes
    /// straight to the answer.
    static constexpr uint64_t kVoteQuestOfferNode = 0x5429e8cf357143d0ULL;
    /// change_mayor_vote's callout (field 115, docs/mayor-elections.md W6): retail's words, in retail's order.
    static constexpr const char* kBallotReplaced =
        "Your previous mayoral ballot has been removed. Only one mayoral ballot per account allowed.";
    static constexpr const char* kBallotRecorded = "Your mayoral ballot has been recorded.";
    /// What another character of an account that already voted is told (AccountBallot::Refuse). NOT retail: the server's
    /// own words (no capture holds a 763 refused).
    static constexpr const char* kAccountAlreadyVoted =
        "Another character of your account has already cast this account's mayoral ballot. Only one mayoral ballot per "
        "account is allowed.";

    /// Who else on an account may vote once one of its characters holds a ballot (AOC_MAYOR_BALLOT_PER_ACCOUNT,
    /// docs/mayor-elections.md section 4). Refuse (the user's rule of 2026-11-01): nobody -- the account's other characters
    /// are refused with kAccountAlreadyVoted until that ballot is gone (the election's end, or its voter withdrawn by
    /// citizenship_changed / character_deleted); the voter itself may change its own ballot, retail's two callouts.
    /// Replace (as before): a later character's ballot replaces the account's earlier one, with the same two callouts.
    enum class AccountBallot { Refuse, Replace };
    void account_ballot(AccountBallot mode) { account_ballot_ = mode; }

    /// A 763 naming more than one candidate (on_ranked_vote). NOT retail: no capture holds a 763 refused.
    static constexpr const char* kBallotOneChoice = "A mayoral ballot may name one candidate.";
    /// How long an account's ballot stands before a connection may change it: each change is a transaction under client_mu_.
    /// A `!ballot` is not held to it.
    static constexpr int64_t kBallotChangeSeconds = 5;
    /// A 763 inside kBallotChangeSeconds. NOT retail: no capture holds a 763 refused.
    static constexpr const char* kBallotTooSoon = "Your mayoral ballot changed a moment ago. Try again in a few seconds.";

    /// All three outlive the service.
    MayorElections(const ElectionRules& rules, IMayorElectionRepository& repository, IMayorElectionSink& sink);

    /// What a running phase's type-7 entry carries in t10 (AOC_ELECTION_TIMER, docs/mayor-elections.md section 3). The client
    /// shows t10 plus N days of its own record as the time remaining, when that is still ahead (protocol-ref): N is
    /// RegistrationPeriodDurationDays, ElectionPeriodDurationDays or ElectionResultsHour by the entry's state. TrueEnd (the
    /// default) sends the phase's end less those days, so the end shown is the true one. Retail sends the end itself, as f227
    /// and f249 hold it, which by the client's own sum reads N days long.
    enum class NotificationTimer { TrueEnd, Retail };
    void notification_timer(NotificationTimer mode) { notification_timer_ = mode; }

    /// What a 209's map08 carries (AOC_ELECTION_BALLOTS, docs/mayor-elections.md section 3). Own (the default) is the viewer's
    /// ballot alone, which is what the client's Change Vote looks for. Retail is every ballot, as f227 and f249 hold them, which
    /// shows anyone reading the packets who voted for whom.
    enum class BallotView { Own, Retail };
    void ballot_view(BallotView mode) { ballot_view_ = mode; }

    /// Every Village+ node's election, from the repository, else rebuilt from what is stored: a node with a mayor is on
    /// the calendar (held shut below the minimum citizens); one without holds its first election from now on an empty seat's
    /// windows, or the first tick the minimum is met. With ElectionRules::empty_seat_skips_wait false it waits out
    /// first_election_delay_s from its level time, then holds its first election on the windows counted from the wait's end,
    /// and once those are over follows the calendar too -- so a rebuild is the same after every restart. A cycle running on an
    /// empty seat then shrinks to that seat's windows (shrink_on_empty_seat).
    /// With ElectionSettings::calendar_only a Village without a mayor is stored AwaitingFirstElection until its wait is over, and
    /// advance() joins the calendar's registration from there; no first election of its own is built.
    /// False, with nothing built, while the levels are not loaded or the store cannot answer; tick() then tries again
    /// every minute.
    bool start();
    bool started() const { return started_; }

    /// Every overdue transition of every node, in order (a stopped clock catches up), each saved and pushed to the node's
    /// online citizens; a vote left with no candidate stops, a term with an empty seat and enough citizens opens a
    /// registration, the same tick, as does the wait before a first election on such a seat, and a vote nobody could take part
    /// in opens again (reopen_vote). Every ban_check_s the banned mayors are vacated. Call it every server tick: it does its
    /// work at most once per second.
    void tick();

    /// A node's level changed: reaching Village opens its AwaitingFirstElection; falling below cancels the cycle.
    void level_changed(int64_t node, uint8_t level);
    /// The node lost its mayor without gaining one: in PostElection an unscheduled election starts now (below the minimum
    /// citizens tick() starts it when they come); in AwaitingFirstElection the first tick with enough citizens opens the first
    /// election, and during a running cycle that one fills the seat, shrunk to an empty seat's windows.
    void on_vacancy(int64_t node);
    /// A character's citizen node is `citizen` now (0: none) -- it renounced, or an appointment moved it: its candidacy
    /// and its ballot in any other node go (a non-citizen may neither run nor vote there), and that node's online
    /// citizens get the 209 again. Nothing changes in `citizen` itself.
    void citizenship_changed(const std::string& character_id, int64_t citizen);
    /// A character was deleted: its candidacies and its ballot go (citizenship_changed with no node).
    void character_deleted(const std::string& character_id);

    /// The Sheriff's AddNodeMayorCandidate from a connection, for the node the NPC belongs to: the same registration as a
    /// 397, with the same callouts and 209, and refused the same way when the character is not that node's citizen. Returns
    /// whether it registered: on false the dialogue must not go on to its "officially registered" line.
    bool on_dialogue_register(const std::string& client_key, int64_t node);
    /// 397 from a connection: the character registers in its node's RegistrationPeriod. The answer is a callout and,
    /// on success, the 209. Returns whether it registered.
    bool on_add_candidate(const std::string& client_key);
    /// 763 from a connection: the character's ballot in its node's ActiveElection, replacing its own earlier one -- or, by
    /// account_ballot, refused (Refuse, the default) or replacing (Replace) one another character of its account holds,
    /// in any node. The callouts are retail's; on success the 209 follows. One candidate only, as the shipping client sends,
    /// and all-zero guids name nobody: more is refused, so the most votes wins. A ranked ballot is `!ballot`'s alone.
    /// The ballot it already has is answered "recorded" with nothing stored and no 209; a different one is refused for
    /// kBallotChangeSeconds after the account's last. Returns whether it stands as recorded.
    bool on_ranked_vote(const std::string& client_key, const std::vector<aoc::protocol::emit::CitizenshipGuid>& guids);

    /// The node's election in the 209 `viewer_id` will get: the state, the countdown (the true end whatever notification_timer
    /// says), the ballots ballot_view says (AccountId empty, padded to the ranked limit, cast order), the candidates
    /// (registration order) and the type-7 notifications, merged newest first into what the window holds. A node with no
    /// election is left as it is (PostElection, no countdown).
    void fill(aoc::protocol::emit::EssentialCitizenshipWindowData& window, int64_t node, const std::string& viewer_id) const;

    const MayorElection* election(int64_t node) const;

    // ---- GM tools (node_commands.inl), the analogues of retail's GM RPCs 595 / 651 / 654 / 621 ----
    /// `!election <node…>`: the state, its end, the citizens against the minimum, the candidates with their first
    /// choices, the mayor and the last result.
    aoc::net::CommandAnswer describe(int64_t node) const;
    /// `!election <node…> <phase> [seconds]`: the phase forced, ending in `seconds` (else its own length); the cycle is
    /// Unscheduled from then on. PostElection ends the cycle without a count.
    aoc::net::CommandAnswer force(int64_t node, MayorElectionState state, std::optional<int64_t> seconds);
    /// `!candidate <player> <node…> [off]`: registered (or withdrawn) during any phase of a running cycle; a citizen of
    /// the node, one per account.
    aoc::net::CommandAnswer gm_candidate(const ElectionCharacter& who, int64_t node, bool remove);
    /// `!ballot <player> <candidate>[;…]`: the player's ballot, by the candidates' names, as if they had voted.
    aoc::net::CommandAnswer gm_ballot(const ElectionCharacter& who, const std::vector<std::string>& candidate_names);

    /// The count (docs/mayor-elections.md 2.4): an instant runoff over the ballots' live choices -- a candidate with more
    /// than half of the ballots that still name a live one wins; else the one with the fewest is out (on a tie the latest
    /// registered), and its ballots pass on. Ties at the top go to the earliest registered. With one-choice ballots, which
    /// is all a connection can cast, it is plurality. Nothing when no ballot names a candidate (the caller's rule then:
    /// decide()). `candidates` in registration order.
    struct Tally {
        std::string winner;
        int32_t votes = 0;  // in the deciding round
        int rounds = 0;
    };
    static std::optional<Tally> instant_runoff(const std::vector<ElectionCandidate>& candidates,
                                               const std::vector<ElectionBallot>& ballots);

    /// "YYYY-MM-DD HH:MM:SS UTC".
    static std::string utc(int64_t t);

private:
    /// A refusal's callout, or nothing on success.
    std::optional<std::string> register_candidate(const ElectionCharacter& who, int64_t node, bool any_running_phase);
    /// A connection's registration in `node`, by the 397 or the Sheriff: the callouts and the 209 as on_add_candidate says.
    bool register_from(const std::string& client_key, const ElectionCharacter& who, int64_t node, const char* via);
    /// A refusal's callout, or nothing with the ballot recorded. `unchanged` is a connection's (on_ranked_vote) and brings
    /// its limits: set true when the voter already holds exactly this ballot, in which case nothing changes or is saved.
    std::optional<std::string> cast(const ElectionCharacter& who, std::vector<std::string> ranked, bool& replaced,
                                    bool* unchanged = nullptr);
    bool minimum_met(int64_t node);
    void begin_cycle(MayorElection& e, const ElectionDefinition& def, int64_t at, CycleKind kind);
    void enter_post(MayorElection& e, const ElectionDefinition& def, int64_t at);
    void from_calendar(MayorElection& e, const ElectionDefinition& def, int64_t now);
    /// start()'s rebuild of a node on the calendar: the scheduled phase at `now`, or, below the minimum citizens during a
    /// cycle, the term running on to the next cycle's registration -- where a running server would have the node.
    void rebuild_on_calendar(MayorElection& e, const ElectionDefinition& def, int64_t now);
    /// What a count came to: a winner appointed, truly no winner, or not finished -- the store could not say who is a
    /// citizen, or could not take the appointment -- so it must run again.
    enum class Count { Elected, NoWinner, Unfinished };
    Count decide(MayorElection& e, int64_t at);
    /// The t10 of a type-7 entry of `state` whose phase ends at `end` (NotificationTimer).
    int64_t entry_end(int64_t node, MayorElectionState state, int64_t end) const;
    /// A registration ended, or a vote ran out of candidates, with nobody standing: no vote is held. An empty seat with
    /// enough citizens gets a fresh registration from `now`, so a catch-up cannot spin; else the term, from `at`. The online
    /// citizens are told, a rolling registration only once somebody was online to hear it (each step with empty_seat_windows
    /// null). Retail's answer is UNKNOWN (docs/mayor-elections.md section 4).
    void nobody_stood(MayorElection& e, const ElectionDefinition& def, int64_t at, int64_t now);
    /// A vote nobody could take part in -- all of it inside downtime, its end inside downtime with no ballot, or on an empty
    /// seat its opening inside downtime with no ballot -- decides nothing: the candidates stay and a fresh vote opens from
    /// `now` on the seat's windows (ElectionRules::windows_for).
    void reopen_vote(MayorElection& e, const ElectionDefinition& def, int64_t now);
    /// A registration or a vote found running on an empty seat ends no later than that seat's windows from `now` allow, the
    /// later times following; candidates and ballots stay, and other states are left alone. It cannot extend a cycle and a
    /// second call changes nothing. True when it moved a time. Called at start() and on_vacancy only, never on a tick, so a
    /// GM's `!election <node> voting 7200` stands. Off when empty_seat_windows is null.
    bool shrink_on_empty_seat(MayorElection& e, const ElectionDefinition& def, int64_t now);
    /// Whether this node goes without first_election_delay_s: the rule is on and nobody holds the seat.
    bool skips_wait(const MayorElection& e) { return rules_.empty_seat_skips_wait() && !sink_.seated_mayor(e.node); }
    /// Whether an empty seat's rule (ElectionSettings::empty_seat_windows) applies to this node: it is on and nobody holds the seat.
    bool under_empty_seat_rule(const MayorElection& e) { return rules_.settings().empty_seat_windows && !sink_.seated_mayor(e.node); }
    /// Runs the overdue transitions; true when anything changed.
    bool advance(MayorElection& e, int64_t now);
    void save(const MayorElection& e);
    void push(int64_t node);
    void check_bans();

    const ElectionRules& rules_;
    IMayorElectionRepository& repository_;
    IMayorElectionSink& sink_;
    std::map<int64_t, MayorElection> elections_;
    NotificationTimer notification_timer_ = NotificationTimer::TrueEnd;
    BallotView ballot_view_ = BallotView::Own;
    bool started_ = false;
    int64_t last_tick_ = 0;
    int64_t next_start_try_ = 0;
    int64_t next_ban_check_ = 0;
    AccountBallot account_ballot_ = AccountBallot::Refuse;  // AOC_MAYOR_BALLOT_PER_ACCOUNT, set by GameServer at the start
};

}  // namespace aoc::elections
