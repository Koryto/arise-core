// Holds the bodies of certification_codec.h; its file comment explains the thing.
#include "features/professions/wire/certification_codec.h"

#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

namespace {
// FName NAME_None as a struct leaf: [1 hardcoded][SIP 0] (pkt298 bits 129..137, pkt383 bits 4+16+137..).
void write_name_none(BunchWriter& out) {
    out.write_bit(1);
    out.write_sip(0);
}
}  // namespace

BunchWriter CertificationCodec::demote_confirmation(uint64_t profession, std::string_view trainer) {
    const auto words = CharacterGuidCodec::parse(trainer);
    if (!words) throw std::invalid_argument("Invalid trainer guid: " + std::string(trainer));
    BunchWriter out;
    RpcParameterWriter w(out);
    w.structure([&](BunchWriter& b) {
        b.write_uint64(profession);
        b.write_uint64(kProfessionIdType);
        write_name_none(b);
    });
    w.structure([&](BunchWriter& b) { for (const auto word : *words) b.write_uint32(word); });
    return out;
}

std::optional<DemoteCertification> CertificationCodec::read_demote(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        DemoteCertification out;
        if (in.present())
            for (auto& word : out.interact_actor) word = static_cast<uint32_t>(in.leaf(32));
        if (in.present()) {
            out.id = SkillPurchaseCodec::design_id(in);  // NAME_None in the capture: an empty name
        }
        if (in.present()) out.key = static_cast<uint8_t>(in.leaf(8));
        out.end = in.position();
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter CertificationCodec::tier_delta(const ExperienceItem& item, uint64_t xp_tracker_guid, int32_t base_key) {
    // Retail: field 5, leading bit 1, ArrayKey = Base + 1, one changed item (pkt236/387/227).
    return ExperienceReplicationCodec::component({item}, xp_tracker_guid, static_cast<uint32_t>(base_key) + 1,
                                                 ExperienceReplicationCodec::kCertificationField, base_key, true);
}

}  // namespace aoc::protocol::emit
