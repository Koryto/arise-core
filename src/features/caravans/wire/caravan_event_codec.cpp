// The bodies of caravan_event_codec.h; the header's own comment says what is held against retail and what is not.
#include "features/caravans/wire/caravan_event_codec.h"

#include "protocol/emit/craft_state_codec.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace aoc::protocol::emit {

std::array<BunchWriter, 2> CaravanEventCodec::offer_refresh(uint64_t component, const std::vector<Alignment>& alignments,
                                                         const std::vector<AlignmentTimer>& timers) {
    // PlayerBody::alignments_nudge uses this same PVPSuppressed_Perceiver toggle to force OnRep_Alignments (protocol-ref).
    constexpr uint64_t perceiver = 0x5429e6a793e70000ULL;
    auto nudged = alignments;
    const auto found = std::find_if(nudged.begin(), nudged.end(), [](const Alignment& value) { return value.record_id == perceiver; });
    if (found == nudged.end()) nudged.push_back({perceiver, {}});
    else nudged.erase(found);
    return {AlignmentCodec::alignments_block(component, nudged, timers), AlignmentCodec::alignments_block(component, alignments, timers)};
}

namespace {

// A group is the text of an FName that is no hardcoded one and has number 0: ASCII, never empty (the names of the captures are
// caravan_Defender, caravan_Attacker, caravan_Owner and caravan_ActorAuth, the four of the captures). What the reader takes is what the writer
// writes, so a request read can be written again.
bool is_group_name(const std::string& text) {
    if (text.empty()) return false;
    for (const char c : text)
        if (c == '\0' || static_cast<unsigned char>(c) >= 0x80) return false;
    return true;
}

// [u16 n]{ FName }: a TArray<FName> inside a struct, written even when empty (an array that is a parameter on its own is the one that is left out).
void write_names(BunchWriter& out, const std::vector<std::string>& names) {
    if (names.size() > 0xFFFF) throw std::invalid_argument("Too many participation groups for one list");
    out.write_uint16(static_cast<uint16_t>(names.size()));
    for (const auto& name : names) {
        if (!is_group_name(name)) throw std::invalid_argument("A participation group is a plain ASCII name");
        QuestCodec::write_fname(out, QuestFName{false, 0, name, 0});
    }
}

std::optional<std::vector<std::string>> read_names(craft_wire::Reader& in) {
    const auto count = in.take(16);
    if (!count) return std::nullopt;
    std::vector<std::string> names;
    for (uint64_t i = 0; i < *count; ++i) {
        auto name = QuestCodec::read_fname(in);
        if (!name || name->hardcoded || name->number != 0 || !is_group_name(name->text)) return std::nullopt;
        names.push_back(std::move(name->text));
    }
    return names;
}

// The reader over a call's parameters: nothing before `pos`, nothing past the parameters and nothing past the buffer.
std::optional<craft_wire::Reader> parameters_of(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits) {
    const size_t buffer_bits = data ? data_len * 8 : 0;
    if (pos > buffer_bits || parameter_bits > buffer_bits - pos) return std::nullopt;
    return craft_wire::Reader{data, data_len, pos, pos + static_cast<size_t>(parameter_bits)};
}

}  // namespace

// ---- the 950 -------------------------------------------------------------------------------------------------

std::optional<std::vector<QuestJoinRequest>> CaravanEventCodec::read_join_requests(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits) {
    std::vector<QuestJoinRequest> requests;
    if (parameter_bits == 0) return requests;
    auto in = parameters_of(data, data_len, pos, parameter_bits);
    if (!in) return std::nullopt;
    const auto written = in->take(1);
    if (!written) return std::nullopt;
    if (*written == 0) return requests;   // left at its default
    const auto count = in->take(16);
    if (!count) return std::nullopt;
    for (uint64_t i = 0; i < *count; ++i) {
        QuestJoinRequest request;
        const auto record = in->take(64);
        if (!record || !QuestCodec::read_guid(*in, request.quest_instance) || !QuestCodec::read_guid(*in, request.source_actor)) return std::nullopt;
        auto groups = read_names(*in);
        if (!groups) return std::nullopt;
        request.quest_record = *record;
        request.groups = std::move(*groups);
        requests.push_back(std::move(request));
    }
    return requests;
}

// ---- the 951 -------------------------------------------------------------------------------------------------

std::optional<std::vector<QuestGuid>> CaravanEventCodec::read_leave_requests(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits) {
    std::vector<QuestGuid> instances;
    if (parameter_bits == 0) return instances;
    auto in = parameters_of(data, data_len, pos, parameter_bits);
    if (!in) return std::nullopt;
    const auto written = in->take(1);
    if (!written) return std::nullopt;
    if (*written == 0) return instances;   // left at its default
    const auto count = in->take(16);
    if (!count) return std::nullopt;
    for (uint64_t i = 0; i < *count; ++i) {
        QuestGuid instance{};
        if (!QuestCodec::read_guid(*in, instance)) return std::nullopt;
        instances.push_back(instance);
    }
    return instances;
}

// ---- field 8 -------------------------------------------------------------------------------------------------

BunchWriter CaravanEventCodec::participation_groups(const QuestFastArray<QuestParticipationGroups>& array) {
    return QuestCodec::fast_array(array, [](BunchWriter& out, const QuestParticipationGroups& item) {
        QuestCodec::write_guid(out, item.quest_instance);
        write_names(out, item.groups);
    });
}

// ---- the HUD row ---------------------------------------------------------------------------------------------

BunchWriter CaravanEventCodec::row_cache(const CaravanQuest& quest, EventRowCopy copy, const QuestGuid& participant, const EventRowKeys& keys) {
    CaravanQuestCopy item;
    // pkt223 (an Attacker) holds the Attack objective alone, 598216 (the launcher) the TurnIn alone; the participant is the viewer's character in both.
    item.objectives = {copy == EventRowCopy::Launcher ? CaravanObjective::TurnIn : CaravanObjective::Attack};
    item.participants = {participant};
    item.participant_count = copy == EventRowCopy::Launcher ? kLauncherParticipantCount : kAttackerParticipantCount;
    QuestFastArray<QuestInstanceWire> array;
    array.array_key = keys.array_key;
    array.base_key = keys.base_key;
    array.changed.emplace_back(keys.replication_id, CaravanOpenCodec::quest_instance(quest, item));
    return QuestCodec::quest_cache(array);
}

BunchWriter CaravanEventCodec::row_variables(const CaravanQuest& quest, const EventRowKeys& keys, int32_t attack_count) {
    QuestFastArray<QuestVariablesWire> array;
    array.array_key = keys.array_key;
    array.base_key = keys.base_key;
    array.changed.emplace_back(keys.replication_id, CaravanOpenCodec::quest_variables(quest, attack_count));
    return QuestCodec::variables_array(array);
}

BunchWriter CaravanEventCodec::row_cache_removed(const EventRowKeys& keys) {
    QuestFastArray<QuestInstanceWire> array;
    array.array_key = keys.array_key;
    array.base_key = keys.base_key;
    array.deleted = {keys.replication_id};
    return QuestCodec::quest_cache(array);
}

BunchWriter CaravanEventCodec::row_variables_removed(const EventRowKeys& keys) {
    QuestFastArray<QuestVariablesWire> array;
    array.array_key = keys.array_key;
    array.base_key = keys.base_key;
    array.deleted = {keys.replication_id};
    return QuestCodec::variables_array(array);
}

}  // namespace aoc::protocol::emit
