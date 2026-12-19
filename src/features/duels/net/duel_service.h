#pragma once
// Duels between two players (#584; docs/duels.md, "What this server does"). The wire is features/duels/wire (the four client RPCs in
// duel_rpc_codec.h, the DuelCenter actor in duel_center_emitter.h), the numbers are features/duels/data/duel_rules.h.
//
// The flow, as the one protocol observations shows it (docs/duels.md "The sequence"): a request (176) names the player asked; the requester's DuelGuid is
// set and the DuelCenter is opened to both. The recipient accepts (149) with that GUID: SyncBeginTime is set and the recipient's DuelGuid too.
// kStartSeconds later the duel is active: bIsActive goes out and both players get the Duel alignment, whose Hostile relationship lets the two harm
// each other whatever their PvP tier. The duel ends when a duelist's health is brought down to kLoserHealthRatio of its maximum (the floor the
// server holds an opponent's blow at, GameServer::health_floor(key, striker)), when one forfeits (160), flees (further than kFleeDistanceCm of the centre for kFleeCountdownSeconds)
// or dies or disconnects, or after kMaxDurationSeconds with no winner. Nobody dies by the duel: the loser keeps that fraction. A declined (154) or unanswered
// invite ends with no callout.
//
// What it keeps: the duels, by the connection and the character each duelist is on. A player is in one duel at most. A duel does not outlive either
// connection (`forget`, below).
//
// What it never touches: a socket, a database, GameServer. The world and the connections go through IDuelSink, which GameServer implements with a
// private relay, as TradeService reaches ITradeSink (features/player_trade/net/trade_service.h). Every call into the service is made with the
// server's client_mu_ held.
#include "features/duels/data/duel_rules.h"
#include "features/duels/wire/duel_rpc_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/callout_codec.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::duels {

class IDuelSink {
public:
    /// A seated player on a connection.
    struct Player {
        std::string key;           ///< The connection.
        std::string character_id;
        std::string name;
        Guid guid{};               ///< CharacterGuidCodec::parse(character_id): the guid FDuelParticipant.CharacterGuid and the Duel alignment's instance carry.
    };
    /// What the service reads of one player.
    struct Standing {
        std::optional<std::array<double, 3>> position;  ///< x y z in cm, as the server holds it; nullopt when it holds none.
        bool dead = false;
        float health = 0, max_health = 0;
    };
    /// What the DuelCenter's open names (DuelCenterPlacement): the duel, its two players and the point.
    struct Center {
        Guid duel{};
        Player instigator, recipient;
        std::array<double, 3> location{};
    };

    virtual ~IDuelSink() = default;

    // ---- Lookups ----

    virtual std::optional<Player> player_by_key(const std::string& client_key) = 0;
    /// The seated player of that name, ASCII-folded as a whisper's target is; nullopt for none.
    virtual std::optional<Player> player_by_name(const std::string& name) = 0;
    virtual Standing standing(const std::string& client_key) = 0;
    /// The synchronized clock in seconds (docs/cooldown-clock.md:291), the one SyncBeginTime and the Duel timer's SetTimeStamp are on.
    virtual double synchronized_seconds() = 0;
    /// A random guid of version-4 shape, never zero: the duel's own.
    virtual Guid new_guid() = 0;
    virtual std::chrono::steady_clock::time_point now() = 0;
    /// The connections of the players within `radius_cm` of `centre` (x y z in cm).
    virtual std::vector<std::string> players_near(const std::array<double, 3>& centre, double radius_cm) = 0;

    // ---- Sends. Best effort. ----

    /// Opens the DuelCenter to both duelists, and only to them.
    virtual void open_center(const Center& center) = 0;
    /// SyncBeginTime (h24) on the centre, to both duelists.
    virtual void center_sync_begin(const Guid& duel, double seconds) = 0;
    /// bIsActive (h25) on the centre, to both duelists.
    virtual void center_active(const Guid& duel) = 0;
    /// Closes the centre's channel to both duelists, reason 0 (captured_duel_center_close_f1694) and gives its actor back.
    virtual void close_center(const Guid& duel) = 0;
    /// UPlayerInfo.DuelGuid of that player (all zero: none): its own, to that player, and the partner's to every open view of it.
    virtual void send_duel_guid(const std::string& client_key, const Guid& guid) = 0;
    /// The player's alignments changed (DuelService::alignments/timers hold the new list): its own container goes again, and the views of its body.
    virtual void alignments_changed(const std::string& client_key) = 0;
    /// Raises the player's Health to at least `ratio` of its maximum (EndOfDuelHealthRecoveryPercentage).
    virtual void recover_health(const std::string& client_key, double ratio) = 0;
    /// Ends the PvP combat state between two players: bInPVPCombat off, and the pair's personal hostility cleared.
    virtual void clear_pvp_combat(const std::string& a_key, const std::string& b_key) = 0;
    /// The duel is now active: strips standing non-debuff effects placed by the opponent or party members on each duelist.
    virtual void on_duel_started(const std::string& a_key, const std::string& b_key) = 0;
    virtual void send_callout(const std::string& client_key, const protocol::emit::Callout& callout) = 0;
};

class DuelService {
public:
    using Clock = std::chrono::steady_clock;

    explicit DuelService(IDuelSink& sink) : sink_(sink) {}

    /// A duel RPC the client sent (DuelRpcCodec::handles: 149, 154, 160, 176). `end` is the end of the block in bits, `pos` where its parameters
    /// start. A block that does not decode is dropped and logged and changes nothing.
    void on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);

    // The four things a player can ask for, decoded.

    /// 176: the player asked is named `name`. Refused, in this order: for itself, no such player, either already in a duel, either dead, the requester
    /// asked again within kRequestCooldownSeconds, no position or more than kMostRequestDistanceCm apart.
    void request(const std::string& client_key, const std::string& name);
    /// 149: the recipient's accept of the duel `duel`. Ignored (logged) from any other player or for any other guid.
    void accept(const std::string& client_key, const Guid& duel);
    /// 154: the recipient's decline; the duel is dropped with no callout.
    void decline(const std::string& client_key, const Guid& duel);
    /// 160: the player forfeits the duel `duel`: the other wins when it is active. The zero guid names no duel and is ignored (frame 162 sends one).
    void forfeit(const std::string& client_key, const Guid& duel);

    /// Once per server pass: an invite that ran out, a countdown that finished, a duelist brought down to the floor, one that stayed too far from the
    /// centre, a duel that ran out of time.
    void tick(Clock::time_point now);

    /// A connection going away: called BEFORE its character is unseated, so the sink still finds the player. The other wins an active duel; before
    /// the start the duel is dropped. Nothing is sent to the connection that went.
    void forget(const std::string& client_key);
    /// The player died (settle_player_death, `died` for the same death again does nothing: the duel is gone): the other wins an active duel.
    void died(const std::string& client_key);
    /// Checks whether an active duelist on `client_key` has been brought down to or below kLoserHealthRatio of its maximum
    /// (after having been above it since the start) and ends the duel immediately if so. Returns true when the duel ended here.
    bool settle_health(const std::string& client_key);

    // ---- What the rules of the rest of the server ask ----

    /// Whether the character is a duelist in a duel that stands (any phase).
    bool in_duel(const std::string& character_id) const;
    /// Whether the two characters are the two sides of one ACTIVE duel: the Duel alignment is on both, and nobody else may harm either (docs/duels.md "The PvP permission").
    bool fighting(const std::string& a_character_id, const std::string& b_character_id) const;
    /// Whether the character is in an ACTIVE duel: its opponent's blows may not take it below kLoserHealthRatio of its maximum (GameServer::health_floor(key, striker)).
    bool active(const std::string& character_id) const;
    /// The Duel alignment of an active duelist: the record with the instigator's CharacterGuid as its one instance (NOT the duel's guid), captured on both fighters
    /// (captured_duel_alignments_own_duel_f595, captured_duel_alignments_view_duel_f598). Empty for anyone else.
    std::vector<protocol::emit::Alignment> alignments(const std::string& character_id) const;
    /// Its instance timer: key kDuelTimerKey, SetTimeStamp the start on the synchronized clock, record Duel. Empty for anyone else.
    std::vector<protocol::emit::AlignmentTimer> timers(const std::string& character_id) const;

    enum class Phase : uint8_t { Invited, Countdown, Active };
    /// What the service holds of one player's duel, for the log and the tests.
    struct View {
        Phase phase = Phase::Invited;
        Guid duel{};
        IDuelSink::Player self, other;
        bool instigator = false;   ///< self asked.
    };
    std::optional<View> view_of(const std::string& client_key) const;

private:
    using Player = IDuelSink::Player;
    static constexpr size_t kNobody = 2;

    struct Duel {
        Guid guid{};
        std::array<Player, 2> who;                          ///< [0] the instigator, who asked; [1] the recipient.
        std::array<double, 3> centre{};
        Phase phase = Phase::Invited;
        Clock::time_point expires{}, countdown_ends{}, activated{};
        double stamp = 0;                                    ///< The start on the synchronized clock: the Duel timer's SetTimeStamp.
        std::array<bool, 2> armed{};                         ///< Its health has been above the floor since the start: only then can it be brought down to it.
        std::array<std::optional<Clock::time_point>, 2> outside_since;
        size_t index_of_key(const std::string& key) const { return who[0].key == key ? 0 : who[1].key == key ? 1 : kNobody; }
        size_t index_of_character(const std::string& id) const { return who[0].character_id == id ? 0 : who[1].character_id == id ? 1 : kNobody; }
    };
    /// How a duel ends, EDuelResult's words (client type layout).
    enum class Result : uint8_t { WinLoss, Forfeit, Flee, TimeOut, Cancelled };

    std::list<Duel>::iterator duel_of_key(const std::string& client_key);
    std::list<Duel>::const_iterator duel_of_character(const std::string& character_id) const;
    /// The duel is removed from the registry before the sink is called. `winner` is 0, 1 or kNobody; `gone` is the connection not to send to.
    void end(std::list<Duel>::iterator found, size_t winner, Result how, const std::string& gone, const std::string& why);
    /// Updates armed state for participant `i` from `standing` and ends the duel if brought down to the loser health floor.
    bool check_health_defeat(std::list<Duel>::iterator found, size_t i, const IDuelSink::Standing& standing);
    void activate(Duel& duel);
    protocol::emit::Callout won_callout(const Player& winner, const Player& loser) const;

    IDuelSink& sink_;
    std::list<Duel> duels_;
    /// When each requester last asked, by character: kRequestCooldownSeconds. Dropped from the tick once it no longer binds.
    std::map<std::string, Clock::time_point> last_request_;
};

}  // namespace aoc::duels
