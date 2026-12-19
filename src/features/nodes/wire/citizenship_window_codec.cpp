#include "features/nodes/wire/citizenship_window_codec.h"

#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstring>
#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

// ── decode side: a small bounds-checked bit reader, mirroring
// ChatMessageCodec::Reader's shape so `ChatMessageCodec::read_fstring`
// can share the same `pos`. ──────────────────────────────────────────
struct Reader {
    const uint8_t* data;
    size_t data_len;
    size_t bit_count;
    size_t pos;
    uint64_t bits(int n) {
        if (pos + static_cast<size_t>(n) > bit_count)
            throw std::invalid_argument("Citizenship window parameter truncated");
        return ue5::read_bits(data, data_len, pos, n);
    }
    bool bit() { return bits(1) != 0; }
    CitizenshipGuid guid() {
        CitizenshipGuid g{};
        for (auto& word : g) word = static_cast<uint32_t>(bits(32));
        return g;
    }
    std::string fstring() { return ChatMessageCodec::read_fstring(data, bit_count, pos); }
};

double read_double(Reader& r) {
    const auto raw = r.bits(64);
    double value = 0.0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

// A TArray count (i32), rejected before anything is reserved for it if
// it could not possibly fit in what is left of the payload.
int32_t bounded_count(Reader& r, size_t min_element_bits) {
    const auto raw = static_cast<int32_t>(r.bits(32));
    if (raw < 0) throw std::invalid_argument("Negative count in citizenship window parameter");
    const auto remaining = r.bit_count > r.pos ? r.bit_count - r.pos : size_t{0};
    if (static_cast<size_t>(raw) > remaining / min_element_bits)
        throw std::invalid_argument("Citizenship window count exceeds remaining bits");
    return raw;
}

std::vector<CitizenshipNotification> read_notifications(Reader& r) {
    const auto count = bounded_count(r, CitizenshipWindowCodec::kNotificationMinBits);
    std::vector<CitizenshipNotification> items;
    items.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        CitizenshipNotification n;
        n.type = static_cast<uint8_t>(r.bits(8));
        n.t08 = static_cast<int64_t>(r.bits(64));
        n.t10 = static_cast<int64_t>(r.bits(64));
        n.s18 = r.fstring();
        n.u29 = static_cast<uint8_t>(r.bits(8));
        n.u28 = static_cast<uint8_t>(r.bits(8));
        n.i30 = static_cast<int64_t>(r.bits(64));
        n.i38 = static_cast<int64_t>(r.bits(64));
        n.u48 = static_cast<uint8_t>(r.bits(8));
        n.i40 = static_cast<int64_t>(r.bits(64));
        n.i4c = static_cast<int32_t>(r.bits(32));
        n.i50 = static_cast<int64_t>(r.bits(64));
        n.i58 = static_cast<int64_t>(r.bits(64));
        n.i60 = static_cast<int64_t>(r.bits(64));
        n.i68 = static_cast<int64_t>(r.bits(64));
        n.b70 = r.bits(32) != 0;
        n.u71 = static_cast<uint8_t>(r.bits(8));
        n.i78 = static_cast<int64_t>(r.bits(64));
        items.push_back(std::move(n));
    }
    return items;
}

std::vector<CitizenshipMapEntryA> read_map_a(Reader& r) {
    const auto count = bounded_count(r, CitizenshipWindowCodec::kMapAMinBits);
    std::vector<CitizenshipMapEntryA> items;
    items.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        CitizenshipMapEntryA entry;
        entry.guid = r.guid();
        entry.name = r.fstring();
        const auto member_count = bounded_count(r, CitizenshipWindowCodec::kGuidBits);
        entry.members.reserve(static_cast<size_t>(member_count));
        for (int32_t j = 0; j < member_count; ++j) entry.members.push_back(r.guid());
        items.push_back(std::move(entry));
    }
    return items;
}

std::vector<CitizenshipMapEntryB> read_map_b(Reader& r) {
    const auto count = bounded_count(r, CitizenshipWindowCodec::kMapBMinBits);
    std::vector<CitizenshipMapEntryB> items;
    items.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        CitizenshipMapEntryB entry;
        entry.guid = r.guid();
        entry.name = r.fstring();
        items.push_back(std::move(entry));
    }
    return items;
}

CitizenshipCharacterBlock read_character(Reader& r) {
    CitizenshipCharacterBlock c;
    c.guid = r.guid();
    c.name = r.fstring();
    const auto alt_count = bounded_count(r, CitizenshipWindowCodec::kAltMinBits);
    c.alts.reserve(static_cast<size_t>(alt_count));
    for (int32_t i = 0; i < alt_count; ++i) {
        CitizenshipAltCharacter alt;
        alt.guid = r.guid();
        alt.name = r.fstring();
        c.alts.push_back(std::move(alt));
    }
    c.dues_paid = static_cast<int32_t>(r.bits(32));
    c.dues_required = static_cast<int32_t>(r.bits(32));
    c.level_impact = read_double(r);
    c.rank_impact = read_double(r);
    c.non_property_owner_impact = read_double(r);
    c.i80 = static_cast<int64_t>(r.bits(64));
    c.dues_overdue = r.bits(32) != 0;
    c.citizenship_rank = static_cast<int32_t>(r.bits(32));
    c.player_level = static_cast<int32_t>(r.bits(32));
    c.highest_character_level = static_cast<int32_t>(r.bits(32));
    c.property_ownership_state = static_cast<uint8_t>(r.bits(8));
    return c;
}

CitizenshipDues read_dues(Reader& r) {
    CitizenshipDues d;
    d.due = static_cast<int64_t>(r.bits(64));
    d.overdue = static_cast<int64_t>(r.bits(64));
    d.flag = static_cast<uint8_t>(r.bits(8));
    return d;
}

// ── encode side ──────────────────────────────────────────────────────
void write_count(BunchWriter& w, size_t n, const char* what) {
    if (n > 0x7FFFFFFFu) throw std::invalid_argument(std::string("Too many ") + what);
    w.write_int32(static_cast<int32_t>(n));
}

void write_guid(BunchWriter& w, const CitizenshipGuid& g) {
    for (auto word : g) w.write_uint32(word);
}

void write_notifications(BunchWriter& w, const std::vector<CitizenshipNotification>& items) {
    write_count(w, items.size(), "notifications");
    for (const auto& n : items) {
        w.write_bits(n.type, 8);
        w.write_uint64(static_cast<uint64_t>(n.t08));
        w.write_uint64(static_cast<uint64_t>(n.t10));
        ChatMessageCodec::write_fstring(w, n.s18);
        w.write_bits(n.u29, 8);
        w.write_bits(n.u28, 8);
        w.write_uint64(static_cast<uint64_t>(n.i30));
        w.write_uint64(static_cast<uint64_t>(n.i38));
        w.write_bits(n.u48, 8);
        w.write_uint64(static_cast<uint64_t>(n.i40));
        w.write_int32(n.i4c);
        w.write_uint64(static_cast<uint64_t>(n.i50));
        w.write_uint64(static_cast<uint64_t>(n.i58));
        w.write_uint64(static_cast<uint64_t>(n.i60));
        w.write_uint64(static_cast<uint64_t>(n.i68));
        w.write_bits(n.b70 ? 1u : 0u, 32);
        w.write_bits(n.u71, 8);
        w.write_uint64(static_cast<uint64_t>(n.i78));
    }
}

void write_map_a(BunchWriter& w, const std::vector<CitizenshipMapEntryA>& items) {
    write_count(w, items.size(), "map08 entries");
    for (const auto& entry : items) {
        write_guid(w, entry.guid);
        ChatMessageCodec::write_fstring(w, entry.name);
        write_count(w, entry.members.size(), "map08 members");
        for (const auto& member : entry.members) write_guid(w, member);
    }
}

void write_map_b(BunchWriter& w, const std::vector<CitizenshipMapEntryB>& items) {
    write_count(w, items.size(), "map58 entries");
    for (const auto& entry : items) {
        write_guid(w, entry.guid);
        ChatMessageCodec::write_fstring(w, entry.name);
    }
}

void write_character(BunchWriter& w, const CitizenshipCharacterBlock& c) {
    write_guid(w, c.guid);
    ChatMessageCodec::write_fstring(w, c.name);
    write_count(w, c.alts.size(), "character alts");
    for (const auto& alt : c.alts) {
        write_guid(w, alt.guid);
        ChatMessageCodec::write_fstring(w, alt.name);
    }
    w.write_int32(c.dues_paid);
    w.write_int32(c.dues_required);
    w.write_double(c.level_impact);
    w.write_double(c.rank_impact);
    w.write_double(c.non_property_owner_impact);
    w.write_uint64(static_cast<uint64_t>(c.i80));
    w.write_bits(c.dues_overdue ? 1u : 0u, 32);
    w.write_int32(c.citizenship_rank);
    w.write_int32(c.player_level);
    w.write_int32(c.highest_character_level);
    w.write_bits(c.property_ownership_state, 8);
}

void write_dues(BunchWriter& w, const CitizenshipDues& d) {
    w.write_uint64(static_cast<uint64_t>(d.due));
    w.write_uint64(static_cast<uint64_t>(d.overdue));
    w.write_bits(d.flag, 8);
}
}  // namespace

BunchWriter CitizenshipWindowCodec::encode(const EssentialCitizenshipWindowData& data) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        write_notifications(w, data.notifications);
        w.write_bits(data.election_state, 8);
        write_map_a(w, data.map08);
        write_map_b(w, data.map58);
        w.write_int32(data.countdown);
        write_character(w, data.character);
        write_dues(w, data.dues);
    });
    return out;
}

std::optional<EssentialCitizenshipWindowData> CitizenshipWindowCodec::decode(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader r{data, (bit_count + 7) / 8, bit_count, pos};
        EssentialCitizenshipWindowData out;
        if (!r.bit()) return out;
        out.notifications = read_notifications(r);
        out.election_state = static_cast<uint8_t>(r.bits(8));
        out.map08 = read_map_a(r);
        out.map58 = read_map_b(r);
        out.countdown = static_cast<int32_t>(r.bits(32));
        out.character = read_character(r);
        out.dues = read_dues(r);
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

EssentialCitizenshipWindowData CitizenshipWindowCodec::fresh_mayor(CitizenshipGuid guid, std::string name) {
    EssentialCitizenshipWindowData out;
    out.election_state = 4;
    out.countdown = 0;
    out.character.guid = guid;
    out.character.name = std::move(name);
    out.character.dues_paid = 0;
    out.character.dues_required = 0;
    out.character.level_impact = 5.0;
    out.character.rank_impact = 1.36;
    out.character.non_property_owner_impact = 1.0;
    out.character.i80 = 0;
    out.character.dues_overdue = false;
    out.character.citizenship_rank = 34;
    out.character.player_level = 13;
    out.character.highest_character_level = 25;
    out.character.property_ownership_state = 2;
    out.dues.due = 0;
    out.dues.overdue = 0;
    out.dues.flag = 1;
    return out;
}

EssentialCitizenshipWindowData CitizenshipWindowCodec::citizen_window(CitizenshipCharacterBlock character,
                                                                      CitizenshipDues dues) {
    EssentialCitizenshipWindowData out;
    out.election_state = 4;  // fresh_mayor: no vote running
    out.countdown = 0;
    out.character = std::move(character);
    out.dues = dues;
    return out;
}

std::optional<EssentialCitizenshipWindowData> CitizenshipWindowCodec::own_mayor_window(
        int64_t mayor, int64_t citizen, std::string_view character_id, std::string name) {
    if (!mayor || mayor != citizen) return std::nullopt;
    const auto guid = CharacterGuidCodec::parse(character_id).value_or(CitizenshipGuid{});
    return fresh_mayor(guid, std::move(name));
}

}  // namespace aoc::protocol::emit
