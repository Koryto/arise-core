#pragma once
// Every node war on the map and what a node may still declare (docs/node-wars.md). Pure: times are unix seconds the caller
// gives, guids the caller draws, and nothing is stored or sent here -- NodeWarService (features/wars/net/node_war_service.h)
// does that with what these calls return.
//
// The rules, from the client's data (design/wars.json) where it has them:
//  * A node declares a node war (WarType Node) on another node with one of its declaration charges: three at most
//    (WarConstants MaxWarDeclarationCharges), each coming back 86400 s after it was spent
//    (WarDeclarationChargeRecoveryTimeSeconds). Not on itself, not on a node it is already at war with, not while the
//    war's cooldown stands on it (CooldownDurationSeconds on the side ApplyCooldownTo names; 0 for Territory Control).
//  * The war starts in its first phase. A phase ends when its time has run (Elapsed) or one side's points in it reach its
//    target (Score); the war then goes to its next phase, and past its last it is over: Finished, won by the side that
//    scored the target (an Elapsed last phase is won by whoever has more points; a tie by nobody).
//  * A kill of an enemy (the two sides' flagged citizens) is worth the phase's KillValue to the killer's side, added to
//    the war's total and the phase's.
//  * A side may surrender in a phase that allows it once SurrenderAvailableSecondsAfterPhaseStart has passed: the war
//    ends, won by the other side. A GM may end any war (GMForce), advance its phase or give points.
//  * Who is flagged: during a phase that flags the two sides against each other, a citizen of either node -- and, with
//    bFlaggedInRelevantNodeZOIs, only while standing in one of the two nodes' ZOIs. INFERRED: retail's "relevant" ZOIs may
//    take in vassals; here they are the two nodes'.
#include "features/wars/data/war_catalog.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace aoc::wars {

/// A war's guid, four words as an FGuid's A B C D.
using WarGuid = std::array<uint32_t, 4>;

/// EWarEndReason (client type layout): 3 bits on the wire, CeilLogTwo(MAX 6 + 1).
enum class WarEndReason : uint8_t { InProgress = 0, InvalidWar = 1, OrgDisbanded = 2, Finished = 3, Surrender = 4, GMForce = 5 };
inline constexpr int kWarEndReasonBits = 3;

enum class WarSide : uint8_t { Declaring, Target };

struct NodeWar {
    WarGuid guid{};
    uint64_t record = 0;
    int64_t declaring = 0, target = 0;   // node guids
    uint8_t phase = 0;                   // index into the record's phases
    int64_t started = 0, phase_started = 0, ended = 0;   // unix seconds; ended 0 while it runs
    int declaring_score = 0, target_score = 0;
    int declaring_phase_score = 0, target_phase_score = 0;
    WarEndReason end_reason = WarEndReason::InProgress;
    int64_t surrendering = 0;            // the node that surrendered, 0 none
    bool active() const { return ended == 0; }
    std::optional<WarSide> side_of(int64_t node) const {
        if (node == declaring) return WarSide::Declaring;
        if (node == target) return WarSide::Target;
        return std::nullopt;
    }
    int64_t node_of(WarSide side) const { return side == WarSide::Declaring ? declaring : target; }
    /// The side that won an ended war, none for a tie, a GM's end or a war still running.
    std::optional<WarSide> winner() const;
};

/// A side's flag in one war: the war, and which alignment its citizens carry (NodeWarInstigator for the declaring side,
/// NodeWarRecipient for the target).
struct WarFlag {
    WarGuid guid{};
    WarSide side = WarSide::Declaring;
    bool operator==(const WarFlag&) const = default;
};

/// What changed in a war, for the caller to tell the players and store.
struct WarChange {
    enum class Kind : uint8_t { Declared, PhaseStarted, Ended, Scored } kind = Kind::Scored;
    WarGuid guid{};
};

class NodeWarBook {
public:
    explicit NodeWarBook(const WarCatalog& catalog) : catalog_(catalog) {}

    /// The stored wars and spent charges, at the start (NodeWarRepository::load).
    void restore(std::vector<NodeWar> wars, std::vector<std::pair<int64_t, int64_t>> charges_spent);

    /// Why a declaration is refused, for the reply and the log.
    struct Refusal { std::string why; };
    /// Checks whether `declaring` can declare `record` on `target` at `now` as `guid` without changing the book.
    std::optional<Refusal> check_declare(uint64_t record, int64_t declaring, int64_t target, int64_t now,
                                         const WarGuid& guid) const;
    /// `declaring` declares the war `record` on `target` at `now`, as `guid`. The war and the charge it spent are the
    /// caller's to store.
    std::variant<NodeWar, Refusal> declare(uint64_t record, int64_t declaring, int64_t target, int64_t now,
                                           const WarGuid& guid);
    /// Charges `node` has left at `now`.
    int charges_left(int64_t node, int64_t now) const;
    /// Expiration unix seconds (`spent_at + charge_recovery_seconds`) of each charge `node` is still recovering at `now`,
    /// sorted earliest-expiring first: FAoCNodeSummary.WarDeclarationChargesOnCooldown (UWarChargeTooltip protocol-ref).
    std::vector<int64_t> charges_on_cooldown(int64_t node, int64_t now) const;
    /// When the war's cooldown on `node` for `record` ends; 0 when none stands.
    int64_t cooldown_until(int64_t node, uint64_t record, int64_t now) const;

    /// Moves every running war whose phase has run its time. One change per phase started or war ended.
    std::vector<WarChange> tick(int64_t now);
    /// A kill: `killer_side` of `guid` scores the phase's KillValue. A change for the points (none when the kill is worth
    /// nothing, the war is not running or unknown), and one more when that ended the phase or the war.
    std::vector<WarChange> kill(const WarGuid& guid, WarSide killer_side, int64_t now);
    /// `node` surrenders `guid`. Refused when it is not a side, the phase allows none, or not yet.
    std::variant<WarChange, Refusal> surrender(const WarGuid& guid, int64_t node, int64_t now);
    /// A GM: ends the war (GMForce), moves it to its next phase (past the last it ends as Finished), gives points.
    std::optional<WarChange> gm_end(const WarGuid& guid, int64_t now);
    std::vector<WarChange> gm_advance(const WarGuid& guid, int64_t now);
    std::vector<WarChange> gm_score(const WarGuid& guid, WarSide side, int points, int64_t now);

    const NodeWar* find(const WarGuid& guid) const;
    /// Every war, running and ended, in declaration order.
    const std::vector<NodeWar>& wars() const { return wars_; }
    /// The running wars `node` is a side of.
    std::vector<const NodeWar*> active_of(int64_t node) const;
    /// The running war between the two nodes, either way round.
    const NodeWar* between(int64_t a, int64_t b) const;
    /// The flags a citizen of `citizen_node` carries now, standing in the ZOI of `zoi_node` (0: no node's).
    std::vector<WarFlag> flags_for(int64_t citizen_node, int64_t zoi_node) const;
    /// The phase the war is in, none once it is past its last.
    const WarPhase* phase_of(const NodeWar& war) const;

private:
    NodeWar* mutable_find(const WarGuid& guid);
    /// Ends the phase: the next one starts, or the war ends Finished.
    WarChange next_phase(NodeWar& war, int64_t now);
    WarChange end(NodeWar& war, WarEndReason reason, int64_t now);
    /// A Score phase that a side's points reached ends.
    std::optional<WarChange> settle_score(NodeWar& war, int64_t now);

    const WarCatalog& catalog_;
    std::vector<NodeWar> wars_;
    std::vector<std::pair<int64_t, int64_t>> charges_spent_;   // (node, when)
};

/// "1a2b3c4d-..." for the log and the GM commands, and back (32 hex digits, dashes and case free).
std::string to_string(const WarGuid& guid);
std::optional<WarGuid> parse_war_guid(const std::string& text);

}  // namespace aoc::wars
