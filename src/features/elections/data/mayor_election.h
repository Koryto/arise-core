#pragma once
// One node's mayoral election as the server keeps it (docs/mayor-elections.md): the server's form of retail's
// FMayorElectionData (FNodeData +0x270, client type layout) -- the state,
// the cycle's times, the candidates and the ranked ballots. Plain data: MayorElections (net/mayor_elections.h) decides,
// the repository (storage/mayor_election_repository.h) keeps it.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::elections {

/// EMayorElectionState (client type layout, SEEN): the byte the 209 carries at +0x00 and each type-7 node
/// notification at +0x29.
enum class MayorElectionState : uint8_t {
    AwaitingFirstElection = 0,
    RegistrationPeriod = 1,
    ActiveElection = 2,
    AwaitingElectionResults = 3,
    PostElection = 4,
};

const char* state_name(MayorElectionState state);

/// Where a cycle's windows come from. Scheduled: the definition's calendar (ElectionRules::calendar). FirstTime and
/// Unscheduled: the FirstTime* seconds, or an empty seat's (ElectionRules::windows_for), counted from the cycle's start. A
/// cycle a GM forced (`!election <node> <phase>`) is Unscheduled from then on.
enum class CycleKind : uint8_t { Scheduled = 0, FirstTime = 1, Unscheduled = 2 };

/// A registered candidate (397): MayorCandidateList's guid -> name, plus what the server needs to keep one per account.
struct ElectionCandidate {
    std::string character_id;  // 32 hex digits: the FGuid the 209 and the 763 name it by
    std::string name;
    std::string account;       // the one-per-account key (MayorElections' sink: the account, or the character on the dev account)
    int64_t registered_at = 0; // unix seconds; the order of registration breaks ties
};

/// A ballot (763): MayorRankedChoiceBallots' voter guid -> {RankedCandidates, AccountId}.
struct ElectionBallot {
    std::string voter_id;             // the voting character
    std::string account;              // one live ballot per account, any node (retail's callout)
    std::vector<std::string> ranked;  // candidate character ids, best first, 1 to RankedChoiceVoteCountLimit
    int64_t cast_at = 0;
};

/// What the last results decided (the MayorElected notification): nothing when nobody won.
struct ElectionResult {
    std::string winner_id, winner_name;
    int32_t votes = 0;      // the winner's votes in the deciding round
    int64_t decided_at = 0; // the results time
};

struct MayorElection {
    int64_t node = 0;
    MayorElectionState state = MayorElectionState::AwaitingFirstElection;
    CycleKind kind = CycleKind::Scheduled;
    bool unscheduled = false;          // bIsUnscheduledElection
    bool first_term_too_short = false; // bFirstTermTooShort: the calendar's next cycle was skipped for the minimum term

    int64_t phase_started_at = 0;      // when the state began (unix seconds, UTC); a registration that rolled keeps the first's
    int64_t phase_ends_at = 0;         // the 209 countdown's target
    // The cycle (RegistrationPeriod .. AwaitingElectionResults) and, after it, PostElection's start.
    int64_t registration_start = 0;
    int64_t election_start = 0;
    int64_t election_end = 0;
    int64_t results_at = 0;

    std::vector<ElectionCandidate> candidates;  // registration order
    std::vector<ElectionBallot> ballots;        // cast order (a replaced ballot goes to the end, change_mayor_vote)
    std::optional<ElectionResult> last_result;

    /// Not kept: when to look again at a registration the minimum citizens held shut.
    int64_t retry_at = 0;
    /// Not kept: the tries of a count the store could not finish (MayorElections::kCountAttempts).
    int32_t count_attempts = 0;
};

}  // namespace aoc::elections
