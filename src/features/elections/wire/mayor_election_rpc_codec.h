#pragma once
// The mayoral election's two client RPCs on the PlayerController channel (docs/mayor-elections.md section 2.2), both
// sent by the Settlement window's node notification buttons (UNodeMaster::HandleNotificationCtaClicked protocol-ref):
//   397 ServerAddNodeMayorCandidate()  -- "Register" on a RegistrationPeriod entry, no parameters
//                                         (UNodeMaster::HandleConfirmCandidacyConfirmed -> protocol-ref, null parameters);
//   763 ServerRankedChoiceVoteForMayor(TArray<FGuid> RankedCandidateGuids) -- "Vote" on an ActiveElection entry
//                                         (UNodeMaster::HandleMayoralVoteSubmitted -> protocol-ref, ONE guid).
// The client follows each with an 862 (RequestCitizenshipWindowData(true)).
//
// 763's array is RpcParameterWriter's (rpc_parameters.h): a present bit, a u16 count, then each FGuid as four raw words.
// Fixture: src/protocol/tools/captured_mayor_vote_763_f234.{bin,json} (change_mayor_vote, 145 bits, one guid), written
// by design generator and held bit for bit by test_mayor_election_rpc_codec.
#include "features/nodes/wire/citizenship_window_codec.h"
#include "protocol/emit/bunch_writer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class MayorElectionRpcCodec {
public:
    // AoCPlayerController function indices, net_function_table.inc line + 27 (:370 and :736); the test checks both
    // against the generated table.
    static constexpr uint32_t kAddCandidate = 397;  // ServerAddNodeMayorCandidate
    static constexpr uint32_t kRankedVote = 763;    // ServerRankedChoiceVoteForMayor
    /// The most guids a 763 may carry before it is refused unread: RankedChoiceVoteCountLimit (CacheDB t102) is 3, and
    /// the service checks the configured limit again; this only bounds what the decoder reserves.
    static constexpr size_t kMaxRankedGuids = 3;

    /// The candidates of a 763, best first: empty when the array was not written. Never throws: nullopt for a truncated
    /// payload, a count over kMaxRankedGuids, or a count the remaining bits cannot hold.
    static std::optional<std::vector<CitizenshipGuid>> read_ranked_vote(const uint8_t* data, size_t bit_count, size_t pos);
    /// 763's parameters as the client writes them (tests).
    static BunchWriter ranked_vote(const std::vector<CitizenshipGuid>& guids);
};

}  // namespace aoc::protocol::emit
