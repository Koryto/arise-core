#include "features/wars/wire/war_codec.h"

#include "protocol/emit/rpc_parameters.h"

#include <cstdint>
#include <stdexcept>

namespace aoc::wars {
namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::RpcParameterReader;
using aoc::protocol::emit::RpcParameterWriter;

constexpr uint64_t kNotYet = UINT64_MAX;

// A UE FString leaf: SaveNum, the characters and the NUL; the empty one is SaveNum 0 alone (siege_summary_codec.cpp).
void fstring_leaf(BunchWriter& w, const std::string& text) {
    if (text.empty()) w.write_uint32(0);
    else w.write_fstring_ansi(text);
}

void guid_leaf(BunchWriter& w, const std::array<uint32_t, 4>& guid) {
    for (const auto word : guid) w.write_uint32(word);
}

uint64_t date(int64_t seconds) { return seconds > 0 ? static_cast<uint64_t>(seconds) : kNotYet; }

uint16_t score(int points) { return static_cast<uint16_t>(points < 0 ? 0 : points > 0xFFFF ? 0xFFFF : points); }

// FWarDisplayData (client type layout), as the siege summary writes it.
void display_leaves(BunchWriter& w, const WarView& view) {
    const auto& war = *view.war;
    w.write_uint64(war.record);
    w.write_bits(war.phase, 8);
    w.write_uint64(date(war.started));
    w.write_uint64(date(war.ended));
    w.write_uint64(date(war.phase_started));
    fstring_leaf(w, view.declaring_name);
    fstring_leaf(w, view.target_name);
    w.write_uint16(score(war.declaring_score));
    w.write_uint16(score(war.target_score));
    guid_leaf(w, war.guid);
}

// An enum parameter: its "written" bit and the value.
void enum_parameter(BunchWriter& out, uint8_t value, int bits) {
    RpcParameterWriter(out).structure([&](BunchWriter& w) { w.write_bits(value, bits); });
}

void fstring_parameter(BunchWriter& out, const std::string& text) {
    if (text.empty()) RpcParameterWriter(out).skipped();
    else RpcParameterWriter(out).structure([&](BunchWriter& w) { w.write_fstring_ansi(text); });
}

}  // namespace

std::array<uint32_t, 4> WarCodec::org_guid(int64_t node) {
    const auto bits = static_cast<uint64_t>(node);
    return {0, 0, static_cast<uint32_t>(bits >> 32), static_cast<uint32_t>(bits)};
}

BunchWriter WarCodec::at_war_on_login(WarType type) {
    BunchWriter out;
    enum_parameter(out, static_cast<uint8_t>(type), kWarTypeBits);
    return out;
}

BunchWriter WarCodec::show_toast(const WarView& view, WarToastType type) {
    BunchWriter out;
    const auto& war = *view.war;
    // FLightweightWarData (client type layout).
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        guid_leaf(w, war.guid);
        w.write_uint64(war.record);
        w.write_bits(war.phase, 8);
        w.write_uint64(date(war.started));
        w.write_uint64(date(war.ended));
        w.write_uint64(date(war.phase_started));
        guid_leaf(w, org_guid(war.declaring));
        guid_leaf(w, org_guid(war.target));
        w.write_uint16(score(war.declaring_score));
        w.write_uint16(score(war.declaring_phase_score));
        w.write_uint16(score(war.target_score));
        w.write_uint16(score(war.target_phase_score));
        w.write_uint16(0);   // WarQuestDetails: none
    });
    enum_parameter(out, static_cast<uint8_t>(type), 2);
    fstring_parameter(out, view.declaring_name);
    fstring_parameter(out, view.target_name);
    return out;
}

BunchWriter WarCodec::war_end(const WarView& view, WarType type) {
    BunchWriter out;
    const auto& war = *view.war;
    // FHistoricalWarInfo (client type layout).
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        guid_leaf(w, war.guid);
        w.write_uint64(war.record);
        w.write_bits(static_cast<uint8_t>(type), kWarTypeBits);
        w.write_uint64(date(war.started));
        w.write_uint64(date(war.ended));
        guid_leaf(w, org_guid(war.declaring));
        guid_leaf(w, org_guid(war.target));
        w.write_uint16(score(war.declaring_score));
        w.write_uint16(score(war.target_score));
        w.write_bits(static_cast<uint8_t>(war.end_reason), kWarEndReasonBits);
        guid_leaf(w, war.surrendering ? org_guid(war.surrendering) : std::array<uint32_t, 4>{});
    });
    fstring_parameter(out, view.declaring_name);
    fstring_parameter(out, view.target_name);
    return out;
}

BunchWriter WarCodec::active_wars(const std::vector<WarView>& wars, WarType type) {
    BunchWriter out;
    RpcParameterWriter(out).array(wars, [](BunchWriter& w, const WarView& view) { display_leaves(w, view); });
    enum_parameter(out, static_cast<uint8_t>(type), kWarTypeBits);
    return out;
}

BunchWriter WarCodec::requested_active_wars(const std::vector<WarView>& wars) {
    BunchWriter out;
    RpcParameterWriter(out).array(wars, [](BunchWriter& w, const WarView& view) { display_leaves(w, view); });
    return out;
}

std::optional<WarCodec::Declare> WarCodec::read_declare(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Declare out;
        out.record = in.int64().value_or(0);
        out.node = static_cast<int64_t>(in.int64().value_or(0));
        out.require_token = in.boolean();
        if (in.position() > end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarCodec::Surrender> WarCodec::read_surrender(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Surrender out;
        if (in.present()) out.type = static_cast<WarType>(in.leaf(kWarTypeBits));
        if (in.present())
            for (auto& word : out.guid) word = static_cast<uint32_t>(in.leaf(32));
        if (in.position() > end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<WarType> WarCodec::read_get_active(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        WarType out = WarType::None;
        if (in.present()) out = static_cast<WarType>(in.leaf(kWarTypeBits));
        if (in.position() > end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::wars
