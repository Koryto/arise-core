#pragma once
// Demoting a profession's certification, on the wire (docs/gathering-wire.md "Promotion and demotion").
// protocol observations, pcaps/wire fixture-main/artisan/skill promote-demote/ (gitignored); the packets are extracted by
// design generator into design generator/
// and held bit for bit by test_certification_codec:
//
//   fishing_demote_apprentice_novice.pcap
//     pkt298 S>C ch3  267 ClientShowDemoteCertConfirmation, 267 parameter bits
//     pkt383 C>S      the XPTracker's sub-object block, field 9 ServerDemoteCertification, 288 bits = field 4 + SIP 16 + 268
//     pkt387 S>C      the answer: 433-bit dialogue reset, then the XPTracker's field-5 delta (381 bits)
//   fishing_promote_novice_apprentice.pcap  pkt236 the same field-5 delta, one tier up
//   alchemy_demote_apprentice_novice.pcap   pkt227 the same field-5 delta, another profession
//
// Parameter order and types: client type layout
// (ClientShowDemoteCertConfirmation: FCharacterProfessionsId ProfessionsId, FGuid InteractionActorGuid) and
// :43720-43729 (LevelingComponent.ServerDemoteCertification: FGuid InteractActorGuid, FDesignDataObjectId ID, uint8 Key).
// Every parameter follows RpcParameterWriter's rule (protocol/emit/rpc_parameters.h): a written bit, then its leaves.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/experience_replication_codec.h"
#include "protocol/emit/skill_purchase_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {

// An FCharacterProfessionsId / FDesignDataObjectId is a DesignObjectId (skill_purchase_codec.h): [u64 Guid][u64 TypeId][FName],
// the guid being the profession's leveling-type record, e.g. 0x62e8fa3a568c fishing (pkt298, pkt383); the name NAME_None in every capture.

// ServerDemoteCertification's parameters. A parameter the client left at its default (bit 0) reads as zero.
struct DemoteCertification {
    std::array<uint32_t, 4> interact_actor{};  // the trainer's FGuid, the four words as written (pkt383: a4904cda b04a44c9 be929eec 12c7d919)
    DesignObjectId id;
    uint8_t key = 0;
    size_t end = 0;  // the bit position after the last parameter read
};

class CertificationCodec {
public:
    // AAoCPlayerController::ClientShowDemoteCertConfirmation: net_function_table.inc "kAoCPlayerControllerBase = 117" + row 150
    // (the table, not a literal, is the source: test_certification_codec reads it back). Seen at pkt298.
    static constexpr uint32_t kClientShowDemoteCertConfirmation = 267;
    // ULevelingComponent::ServerDemoteCertification, a field of the XPTracker's own class cache (base 7, three net functions,
    // tools/generate_net_function_table.py), seen at pkt383 under the field header SerializeInt(9, 11)
    // (bound 11: experience_replication_codec.cpp:30), which the caller reads before read_demote.
    static constexpr uint32_t kServerDemoteCertification = 9;
    // The bound of that field header's SerializeInt, the class cache's count (experience_replication_codec.cpp:30, "Confirmed FClassNetCache field/max").
    static constexpr uint32_t kLevelingComponentFieldMax = 11;
    // FCharacterProfessionsId / FDesignDataObjectId TypeId of a profession: pkt298 and pkt383 both carry it.
    static constexpr uint64_t kProfessionIdType = 0x4de5233a47b064b0ULL;

    /// 267: the parameter bits of the confirmation the trainer asks the client to show (pkt298, 267 bits):
    /// [1][u64 Guid][u64 TypeId][1][SIP 0] [1][four u32 words]. `trainer` is the 32 hex digits of an FGuid
    /// (CharacterGuidCodec::parse); an unparsable string throws std::invalid_argument.
    static BunchWriter demote_confirmation(uint64_t profession, std::string_view trainer);

    /// ServerDemoteCertification's parameters, read from `pos` (pkt383, 268 bits). nullopt on short input
    /// (never throws); `end` says where the last parameter finished, so a caller can check it consumed the block.
    static std::optional<DemoteCertification> read_demote(const uint8_t* data, size_t bit_count, size_t pos);

    /// The XPTracker's Certifications (field 5) delta, retail's shape: the client holds `base_key`, this is
    /// `base_key + 1` with the one changed item (rid, leveling type, the tier's record guid). pkt236, pkt387, pkt227.
    static BunchWriter tier_delta(const ExperienceItem& item, uint64_t xp_tracker_guid, int32_t base_key);
};

}  // namespace aoc::protocol::emit
