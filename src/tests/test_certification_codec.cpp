// CertificationCodec (features/professions/wire/certification_codec.h) against the retail promote/demote captures
// (artisan/skill promote-demote/{fishing,alchemy}, gitignored). Fixtures: design generator/*.json,
// written by design generator from the pcap, each with its pcap and packet.
//   pkt298 ClientShowDemoteCertConfirmation (267) written bit for bit
//   pkt383 ServerDemoteCertification (LevelingComponent field 9) read, and nothing left over
//   pkt236 / pkt387 / pkt227 the field-5 delta of the XPTracker written bit for bit
//   the generated function table answers 267 and 9
#include "features/professions/wire/certification_codec.h"
#include "net/rpc/net_function_table.h"
#include "protocol/emit/experience_replication_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

using namespace aoc::protocol::emit;
using aoc::net::rpc::NetFunctionTable;
using Cache = NetFunctionTable::Cache;

namespace {

struct Fixture {
    std::string bits;
    int pkt = 0;
};
Fixture load(const std::string& name) {
    nlohmann::json j;
    std::ifstream file(std::string(AOC_REPO_ROOT) + "/tools/re/professions/certification/fixtures/" + name + ".json");
    assert(file && "fixture missing: run tools/re/professions/certification/extract_certification.py");
    file >> j;
    return {j.at("bits").get<std::string>(), j.at("pkt").get<int>()};
}
std::string bits_of(const BunchWriter& w, size_t from = 0, size_t count = std::string::npos) {
    std::string out;
    for (size_t i = from; i < w.bit_pos() && out.size() < count; ++i) out.push_back(((w.data()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return out;
}
std::vector<uint8_t> pack(const std::string& bits) {
    std::vector<uint8_t> out((bits.size() + 7) / 8);
    for (size_t i = 0; i < bits.size(); ++i)
        if (bits[i] == '1') out[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
    return out;
}
void same(const std::string& actual, const std::string& expected, const std::string& what) {
    if (actual == expected) {
        std::cout << "  [ok] " << what << ": " << expected.size() << " bits\n";
        return;
    }
    std::cout << what << ": " << actual.size() << " bits, expected " << expected.size() << "\n";
    for (size_t i = 0; i < std::min(actual.size(), expected.size()); ++i)
        if (actual[i] != expected[i]) { std::cout << "  first difference at bit " << i << "\n"; break; }
    assert(false);
}

// The field-5 delta: the output block is [0][0][u64 guid][u32][u32][1][SIP payload bits][payload]; the payload is the
// retail "sub 1889930/70/4169808564" block (its ServerId 70 and randomizer are not ours: experience_replication_codec.cpp
// writes 0 there, as the live-proven bootstrap does).
void check_delta(const char* fixture, uint32_t rid, uint64_t leveling_type, uint64_t value, int32_t base_key) {
    const auto retail = load(fixture);
    const BunchWriter block = CertificationCodec::tier_delta({rid, leveling_type, static_cast<int64_t>(value)}, 1889930, base_key);
    constexpr size_t kHeader = 2 + 64 + 32 + 32 + 1;
    assert(block.bit_pos() == kHeader + 16 + retail.bits.size()); // SIP 381 = two bytes
    same(bits_of(block, kHeader + 16), retail.bits, std::string("pkt") + std::to_string(retail.pkt) + " field-5 delta");
}

}  // namespace

int main() {
    const std::string trainer = "a4904cdab04a44c9be929eec12c7d919"; // pkt383: a4904cda b04a44c9 be929eec 12c7d919
    constexpr uint64_t kFishing = 0x62e8fa3a568cULL;

    // ---- 267 ClientShowDemoteCertConfirmation (pkt298) ------------------------------------------------------------
    {
        const auto retail = load("demote_confirm_pkt298");
        assert(retail.pkt == 298 && retail.bits.size() == 267);
        same(bits_of(CertificationCodec::demote_confirmation(kFishing, trainer)), retail.bits, "pkt298 267 parameters");
        bool refused = false;
        try { CertificationCodec::demote_confirmation(kFishing, "not a guid"); } catch (const std::invalid_argument&) { refused = true; }
        assert(refused);
    }

    // ---- ServerDemoteCertification (pkt383) -----------------------------------------------------------------------
    {
        const auto retail = load("demote_confirm_reply_pkt383");
        assert(retail.pkt == 383 && retail.bits.size() == 288);
        // Field header: SerializeInt(9, 11), then the SIP of the 268 parameter bits.
        BunchWriter header;
        header.write_serialize_int(CertificationCodec::kServerDemoteCertification, 11);
        header.write_sip(268);
        same(bits_of(header), retail.bits.substr(0, header.bit_pos()), "pkt383 field header");
        const size_t at = header.bit_pos();
        assert(at == 20);

        const auto data = pack(retail.bits);
        const auto read = CertificationCodec::read_demote(data.data(), retail.bits.size(), at);
        assert(read);
        const std::array<uint32_t, 4> words{0xa4904cda, 0xb04a44c9, 0xbe929eec, 0x12c7d919};
        assert(read->interact_actor == words);
        assert(read->id.guid == kFishing && read->id.type_id == CertificationCodec::kProfessionIdType);
        assert(read->id.name.empty() && read->key == 0);
        assert(read->end == retail.bits.size()); // 268 parameter bits, none left over

        // Short input is refused at every length shorter than the 268 parameter bits, whatever the cut.
        for (size_t cut = at; cut < retail.bits.size(); ++cut)
            assert(!CertificationCodec::read_demote(data.data(), cut, at));
        // Parameters left at their defaults (bit 0 each) read as zero.
        const std::string defaults = "000";
        const auto zero = pack(defaults);
        const auto none = CertificationCodec::read_demote(zero.data(), 3, 0);
        assert(none && none->id.guid == 0 && none->key == 0 && none->end == 3);
    }

    // ---- field-5 delta (pkt236, pkt387, pkt227) -------------------------------------------------------------------
    // ReplicationID, leveling type, tier record guid, BaseReplicationKey (ArrayKey is Base + 1) as the captures carry them.
    check_delta("delta_fishing_promote_pkt236", 21, 0x638dceee5678ULL, 0x630cbbc15679ULL, 72);
    check_delta("delta_fishing_demote_pkt387", 21, 0x638dceee5678ULL, 0x630cbbb05678ULL, 71);
    check_delta("delta_alchemy_demote_pkt227", 16, 0x638dd0f9568aULL, 0x630cbbb05678ULL, 199);

    // The defaults are what every caller before the delta got: base -1, leading bit 0.
    {
        const std::vector<ExperienceItem> items{{21, 0x638dceee5678ULL, 0x630cbbc15679LL}};
        const auto old_way = ExperienceReplicationCodec::component(items, 1889930, 73, ExperienceReplicationCodec::kCertificationField);
        const auto spelled = ExperienceReplicationCodec::component(items, 1889930, 73, ExperienceReplicationCodec::kCertificationField, -1, false);
        same(bits_of(old_way), bits_of(spelled), "defaults are base -1, leading bit 0");
        const auto retail = CertificationCodec::tier_delta(items[0], 1889930, 72);
        assert(bits_of(retail) != bits_of(old_way));
    }

    // ---- the function table ---------------------------------------------------------------------------------------
    {
        assert(NetFunctionTable::index_of("ClientShowDemoteCertConfirmation", Cache::Controller) ==
               CertificationCodec::kClientShowDemoteCertConfirmation);
        assert(CertificationCodec::kClientShowDemoteCertConfirmation == 267);
        assert(NetFunctionTable::index_of("ServerDemoteCertification", Cache::LevelingComponent) ==
               CertificationCodec::kServerDemoteCertification);
        assert(CertificationCodec::kServerDemoteCertification == 9);
        const auto entry = NetFunctionTable::find(9, Cache::LevelingComponent);
        assert(entry && entry->name == "ServerDemoteCertification" && entry->net_server && entry->net_reliable);
        assert(NetFunctionTable::find(10, Cache::LevelingComponent) == std::nullopt);
        assert(NetFunctionTable::find(6, Cache::LevelingComponent) == std::nullopt);
    }
    std::cout << "test_certification_codec: all passed\n";
}
