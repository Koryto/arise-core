#include "features/destinies/storage/destiny_store.h"

#include <cstdio>
#include <sstream>

namespace aoc::storage::pg {

namespace {

using aoc::destinies::DestinyTaskRow;
using aoc::destinies::DestinyTrackRow;

std::string number(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

std::string join(const std::vector<double>& values) {
    std::string out;
    for (const auto value : values) out += (out.empty() ? "" : ",") + number(value);
    return out;
}

std::string join(const std::vector<int32_t>& values) {
    std::string out;
    for (const auto value : values) out += (out.empty() ? "" : ",") + std::to_string(value);
    return out;
}

// A Postgres array literal of text elements, each quoted ("1,2" holds a comma). The elements here are hex, digits, commas, dots and minus signs:
// nothing that needs escaping inside the quotes.
template <class T, class F>
std::string array_of(const std::vector<T>& rows, F&& element) {
    std::string out = "{";
    for (size_t i = 0; i < rows.size(); ++i) out += (i ? ",\"" : "\"") + element(rows[i]) + "\"";
    return out + "}";
}

std::vector<double> split_doubles(const std::string& text) {
    std::vector<double> out;
    std::stringstream in(text);
    for (std::string part; std::getline(in, part, ',');) out.push_back(std::stod(part));
    return out;
}

std::vector<int32_t> split_ints(const std::string& text) {
    std::vector<int32_t> out;
    std::stringstream in(text);
    for (std::string part; std::getline(in, part, ',');) out.push_back(std::stoi(part));
    return out;
}

}  // namespace

aoc::destinies::StoredDestinies DestinyStore::load(const std::string& character_id) {
    aoc::destinies::StoredDestinies out;
    auto session = database_.session();
    const auto tracks = session.exec(
        "select track_quest::text, instance_guid, blacklisted, started_at, reward, array_to_string(milestone_at, ','), milestones_paid"
        " from quest.character_destinies where character_id = $1 order by track_quest",
        {character_id});
    for (int row = 0; row < tracks.rows(); ++row) {
        DestinyTrackRow t;
        t.track_quest = std::stoull(tracks.text(row, 0));
        t.instance = tracks.text(row, 1);
        t.blacklisted = tracks.boolean(row, 2);
        t.started_at = tracks.real(row, 3);
        t.reward = static_cast<int32_t>(tracks.integer(row, 4));
        t.milestone_at = split_doubles(tracks.text_or(row, 5, ""));
        t.milestones_paid = static_cast<int32_t>(tracks.integer(row, 6));
        out.tracks.push_back(std::move(t));
    }
    const auto tasks = session.exec(
        "select task_quest::text, instance_guid, array_to_string(counts, ','), done_mask, coalesce(completed_at, -1), paid"
        " from quest.character_destiny_tasks where character_id = $1 order by task_quest",
        {character_id});
    for (int row = 0; row < tasks.rows(); ++row) {
        DestinyTaskRow t;
        t.task_quest = std::stoull(tasks.text(row, 0));
        t.instance = tasks.text(row, 1);
        t.counts = split_ints(tasks.text_or(row, 2, ""));
        t.done_mask = static_cast<uint32_t>(tasks.integer(row, 3));
        t.completed_at = tasks.real(row, 4);
        t.paid = tasks.boolean(row, 5);
        out.tasks.push_back(std::move(t));
    }
    return out;
}

void DestinyStore::save(const std::string& character_id, const std::vector<DestinyTrackRow>& tracks, const std::vector<DestinyTaskRow>& tasks) {
    if (tracks.empty() && tasks.empty()) return;
    auto session = database_.session();
    Transaction transaction(session);
    save_in(session, character_id, tracks, tasks);
    transaction.commit();
}

void DestinyStore::save_in(Session& session, const std::string& character_id, const std::vector<DestinyTrackRow>& tracks, const std::vector<DestinyTaskRow>& tasks) {
    // Migration 175: quest.destiny_tracks_save and quest.destiny_tasks_save. The instance GUID and the start are the row's identity: set when it is made,
    // never changed by a later save. A paid marker only goes up.
    if (!tracks.empty())
        session.exec(
            "select quest.destiny_tracks_save($1::text, $2::numeric[], $3::text[], $4::boolean[], $5::double precision[], $6::integer[], $7::text[], $8::integer[])",
            {character_id, array_of(tracks, [](const DestinyTrackRow& t) { return std::to_string(t.track_quest); }),
             array_of(tracks, [](const DestinyTrackRow& t) { return t.instance; }),
             array_of(tracks, [](const DestinyTrackRow& t) { return std::string(t.blacklisted ? "true" : "false"); }),
             array_of(tracks, [](const DestinyTrackRow& t) { return number(t.started_at); }),
             array_of(tracks, [](const DestinyTrackRow& t) { return std::to_string(t.reward); }),
             array_of(tracks, [](const DestinyTrackRow& t) { return join(t.milestone_at); }),
             array_of(tracks, [](const DestinyTrackRow& t) { return std::to_string(t.milestones_paid); })});
    if (!tasks.empty())
        session.exec(
            "select quest.destiny_tasks_save($1::text, $2::numeric[], $3::text[], $4::text[], $5::integer[], $6::double precision[], $7::boolean[])",
            {character_id, array_of(tasks, [](const DestinyTaskRow& t) { return std::to_string(t.task_quest); }),
             array_of(tasks, [](const DestinyTaskRow& t) { return t.instance; }),
             array_of(tasks, [](const DestinyTaskRow& t) { return join(t.counts); }),
             array_of(tasks, [](const DestinyTaskRow& t) { return std::to_string(t.done_mask); }),
             array_of(tasks, [](const DestinyTaskRow& t) { return number(t.completed_at); }),
             array_of(tasks, [](const DestinyTaskRow& t) { return std::string(t.paid ? "true" : "false"); })});
}

}  // namespace aoc::storage::pg
