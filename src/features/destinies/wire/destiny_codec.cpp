#include "features/destinies/wire/destiny_codec.h"

#include <stdexcept>
#include <utility>

namespace aoc::destinies {

namespace {

namespace emit = aoc::protocol::emit;
using emit::BunchWriter;
using emit::QuestCodec;
using Reader = emit::craft_wire::Reader;

Reader reader_of(const uint8_t* data, size_t end, size_t pos) { return Reader{data, (end + 7) / 8, pos, end}; }

uint16_t count16(size_t size, const char* what) {
    if (size > 0xFFFF) throw std::invalid_argument(std::string(what) + ": at most 65535 elements");
    return static_cast<uint16_t>(size);
}

void write_track(BunchWriter& out, const DestinyTrackData& track) {
    QuestCodec::write_design_id(out, track.quest);
    QuestCodec::write_design_id(out, track.skill_tree);
    out.write_uint16(count16(track.milestone_objectives.size(), "FDestinyTrackData"));
    for (const auto& objective : track.milestone_objectives) QuestCodec::write_design_id(out, objective);
}

std::optional<DestinyTrackData> read_track(Reader& in) {
    DestinyTrackData out;
    const auto quest = QuestCodec::read_design_id(in);
    const auto tree = quest ? QuestCodec::read_design_id(in) : std::nullopt;
    const auto count = tree ? in.take(16) : std::nullopt;
    if (!count) return std::nullopt;
    out.quest = *quest;
    out.skill_tree = *tree;
    for (uint64_t i = 0; i < *count; ++i) {
        auto objective = QuestCodec::read_design_id(in);
        if (!objective) return std::nullopt;
        out.milestone_objectives.push_back(std::move(*objective));
    }
    return out;
}

}  // namespace

BunchWriter DestinyCodec::client_data_request(const std::vector<DestinyTrackData>& tracks) {
    BunchWriter out;
    if (tracks.empty()) {
        out.write_bit(0);
        return out;
    }
    out.write_bit(1);
    out.write_uint16(count16(tracks.size(), "528"));
    for (const auto& track : tracks) write_track(out, track);
    return out;
}

std::optional<std::vector<DestinyTrackData>> DestinyCodec::read_client_data_request(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    std::vector<DestinyTrackData> out;
    const auto sent = in.take(1);
    if (!sent) return std::nullopt;
    if (*sent) {
        const auto count = in.take(16);
        if (!count) return std::nullopt;
        for (uint64_t i = 0; i < *count; ++i) {
            auto track = read_track(in);
            if (!track) return std::nullopt;
            out.push_back(std::move(*track));
        }
    }
    if (in.pos != end) return std::nullopt;
    return out;
}

BunchWriter DestinyCodec::milestone_request(const DestinyTrackData& track) {
    BunchWriter out;
    out.write_bit(1);
    write_track(out, track);
    return out;
}

std::optional<DestinyTrackData> DestinyCodec::read_milestone_request(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    const auto sent = in.take(1);
    if (!sent) return std::nullopt;
    std::optional<DestinyTrackData> out = DestinyTrackData{};
    if (*sent) out = read_track(in);
    if (!out || in.pos != end) return std::nullopt;
    return out;
}

BunchWriter DestinyCodec::set_blacklisted(const QuestBlacklistRequest& request) {
    BunchWriter out;
    out.write_bit(1);
    QuestCodec::write_guid(out, request.instance);
    out.write_bit(request.blacklisted);  // a bool parameter has no sent bit of its own
    return out;
}

std::optional<QuestBlacklistRequest> DestinyCodec::read_set_blacklisted(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    QuestBlacklistRequest out;
    const auto sent = in.take(1);
    if (!sent || (*sent && !QuestCodec::read_guid(in, out.instance))) return std::nullopt;
    const auto flag = in.take(1);
    if (!flag || in.pos != end) return std::nullopt;
    out.blacklisted = *flag;
    return out;
}

BunchWriter DestinyCodec::blacklisted_completion(const emit::QuestInstanceWire& quest) {
    BunchWriter out;
    out.write_bit(1);
    QuestCodec::write_guid(out, quest.instance);   // FBaseNarrativeInstance first (docs/destinies.md "Claim"; frames 263, 324, 325 of the ration capture)
    out.write_uint64(quest.record);
    QuestCodec::write_quest_members(out, quest);
    return out;
}

std::optional<emit::QuestInstanceWire> DestinyCodec::read_blacklisted_completion(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    emit::QuestInstanceWire quest;
    const auto sent = in.take(1);
    if (!sent || !*sent || !QuestCodec::read_guid(in, quest.instance)) return std::nullopt;
    const auto record = in.take(64);
    if (!record) return std::nullopt;
    quest.record = *record;
    if (!QuestCodec::read_quest_members(in, quest) || in.pos != end) return std::nullopt;
    return quest;
}

BunchWriter DestinyCodec::client_data(const std::vector<DestinyTrackClientData>& tracks) {
    BunchWriter out;
    if (tracks.empty()) {
        out.write_bit(0);
        return out;
    }
    out.write_bit(1);
    out.write_uint16(count16(tracks.size(), "221"));
    for (const auto& track : tracks) {
        QuestCodec::write_design_id(out, track.quest);
        QuestCodec::write_guid(out, track.instance);
        out.write_int32(track.completed);
        out.write_int32(track.total);
        out.write_bit(track.active);
    }
    return out;
}

std::optional<std::vector<DestinyTrackClientData>> DestinyCodec::read_client_data(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    std::vector<DestinyTrackClientData> out;
    const auto sent = in.take(1);
    if (!sent) return std::nullopt;
    if (*sent) {
        const auto count = in.take(16);
        if (!count) return std::nullopt;
        for (uint64_t i = 0; i < *count; ++i) {
            DestinyTrackClientData track;
            const auto quest = QuestCodec::read_design_id(in);
            if (!quest || !QuestCodec::read_guid(in, track.instance)) return std::nullopt;
            const auto completed = in.take(32), total = completed ? in.take(32) : std::nullopt, active = total ? in.take(1) : std::nullopt;
            if (!active) return std::nullopt;
            track.quest = *quest;
            track.completed = static_cast<int32_t>(static_cast<uint32_t>(*completed));
            track.total = static_cast<int32_t>(static_cast<uint32_t>(*total));
            track.active = *active;
            out.push_back(std::move(track));
        }
    }
    if (in.pos != end) return std::nullopt;
    return out;
}

BunchWriter DestinyCodec::milestone_rewards(const DestinyMilestoneRewards& rewards) {
    BunchWriter out;
    if (rewards.track_quest) {
        out.write_bit(1);
        out.write_uint64(rewards.track_quest);
    } else {
        out.write_bit(0);
    }
    if (rewards.previews.empty()) {
        out.write_bit(0);
        return out;
    }
    out.write_bit(1);
    out.write_uint16(count16(rewards.previews.size(), "222"));
    for (const auto& preview : rewards.previews) {
        QuestCodec::write_guid(out, preview.instance);
        QuestCodec::write_design_id(out, preview.quest);
        out.write_uint16(count16(preview.initial_objectives.size(), "FQuestPreview"));
        for (const auto& objective : preview.initial_objectives) QuestCodec::write_design_id(out, objective);
        QuestCodec::write_reward(out, preview.reward);
        out.write_uint64(static_cast<uint64_t>(preview.node));
        out.write_bit(preview.completed_already);
    }
    return out;
}

std::optional<DestinyMilestoneRewards> DestinyCodec::read_milestone_rewards(const uint8_t* data, size_t end, size_t pos) {
    auto in = reader_of(data, end, pos);
    DestinyMilestoneRewards out;
    const auto quest_sent = in.take(1);
    if (!quest_sent) return std::nullopt;
    if (*quest_sent) {
        const auto quest = in.take(64);
        if (!quest) return std::nullopt;
        out.track_quest = *quest;
    }
    const auto previews_sent = in.take(1);
    if (!previews_sent) return std::nullopt;
    if (*previews_sent) {
        const auto count = in.take(16);
        if (!count) return std::nullopt;
        for (uint64_t i = 0; i < *count; ++i) {
            DestinyQuestPreview preview;
            if (!QuestCodec::read_guid(in, preview.instance)) return std::nullopt;
            const auto quest = QuestCodec::read_design_id(in);
            const auto objectives = quest ? in.take(16) : std::nullopt;
            if (!objectives) return std::nullopt;
            preview.quest = *quest;
            for (uint64_t k = 0; k < *objectives; ++k) {
                auto objective = QuestCodec::read_design_id(in);
                if (!objective) return std::nullopt;
                preview.initial_objectives.push_back(std::move(*objective));
            }
            auto reward = QuestCodec::read_reward(in);
            const auto node = reward ? in.take(64) : std::nullopt;
            const auto done = node ? in.take(1) : std::nullopt;
            if (!done) return std::nullopt;
            preview.reward = std::move(*reward);
            preview.node = static_cast<int64_t>(*node);
            preview.completed_already = *done;
            out.previews.push_back(std::move(preview));
        }
    }
    if (in.pos != end) return std::nullopt;
    return out;
}

}  // namespace aoc::destinies
