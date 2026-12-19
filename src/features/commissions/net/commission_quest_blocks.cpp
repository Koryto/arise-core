#include "features/commissions/net/commission_quest_blocks.h"

#include "protocol/emit/quest_codec.h"
#include "protocol/emit/reliable_actor_fragments.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace aoc::net {

namespace emit = aoc::protocol::emit;

namespace {

/// One of a commission's field-3 items: under the commission's own ReplicationID, or a point's.
struct EntryMarker {
    uint32_t id = 0;
    const aoc::world::CommissionGoToPoint* step = nullptr;   // null for the commission's own
    emit::QuestObjectiveMarkerWire wire;
};

/// One commission's three items, built once whatever block it lands in.
struct Entry {
    const aoc::world::CommissionInstance* instance = nullptr;
    const aoc::world::Commission* commission = nullptr;
    uint32_t id = 0;
    emit::QuestInstanceWire quest;                          // field 2's item; unused without the quest
    std::vector<EntryMarker> markers;                       // field 3's items, when their circles go
    emit::QuestVariablesWire variables;                     // field 4's item
};

/// The block for entries [first, last) on the keys `at`, built as it will go.
CommissionQuestBlock make_block(const std::vector<Entry>& entries, size_t first, size_t last, bool with_quest,
                                const QuestCacheKeys& at, uint64_t component) {
    emit::QuestFastArray<emit::QuestInstanceWire> quests;
    emit::QuestFastArray<emit::QuestObjectiveMarkerWire> markers;
    emit::QuestFastArray<emit::QuestVariablesWire> variables;
    quests.base_key = static_cast<int32_t>(at.cache);
    quests.array_key = at.cache + 1;
    markers.base_key = static_cast<int32_t>(at.markers);
    markers.array_key = at.markers + 1;
    variables.base_key = static_cast<int32_t>(at.variables);
    variables.array_key = at.variables + 1;
    CommissionQuestBlock block;
    for (size_t i = first; i < last; ++i) {
        const auto& entry = entries[i];
        block.commissions.push_back(entry.instance);
        if (with_quest) quests.changed.push_back({entry.id, entry.quest});
        for (const auto& marker : entry.markers) {
            markers.changed.push_back({marker.id, marker.wire});
            block.markers.push_back({marker.id, entry.commission, marker.step});
        }
        variables.changed.push_back({entry.id, entry.variables});
    }
    const auto f2 = emit::QuestCodec::quest_cache(quests);
    const auto f3 = emit::QuestCodec::marker_cache(markers);
    const auto f4 = emit::QuestCodec::variables_array(variables);
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> fields;
    if (with_quest) fields.push_back({emit::QuestCodec::kQuestCacheField, &f2});
    if (!markers.changed.empty()) fields.push_back({emit::QuestCodec::kMarkerCacheField, &f3});
    fields.push_back({emit::QuestCodec::kVariablesField, &f4});
    block.payload = emit::QuestCodec::component_block(component, emit::QuestCodec::fields(fields));
    block.markers_bits = markers.changed.empty() ? 0 : f3.bit_pos();
    block.after.cache = with_quest ? at.cache + 1 : at.cache;
    block.after.markers = markers.changed.empty() ? at.markers : at.markers + 1;
    block.after.variables = at.variables + 1;
    return block;
}

}  // namespace

CommissionQuestBlocks::Result CommissionQuestBlocks::build(const aoc::world::CommissionCatalog& catalog,
                                                           const Request& request) {
    const bool map = request.with_quest && request.map_markers;
    std::vector<Entry> entries;
    entries.reserve(request.commissions.size());
    for (const auto* c : request.commissions) {
        const auto* commission = catalog.commission(c->quest);
        if (!commission) continue;
        Entry entry;
        entry.instance = c;
        entry.commission = commission;
        entry.id = request.replication_id(c->instance);
        if (request.with_quest)
            entry.quest = aoc::world::commission_quest_wire(*c, *commission, catalog.types(), request.definitions,
                                                            request.payee ? request.payee(c->node) : std::nullopt,
                                                            request.xp_scale);
        const auto held = [&](uint32_t id) { return request.held_markers && request.held_markers->count(id) > 0; };
        if (commission->has_steps()) {
            // One item for each point that is active now, under the point's own ReplicationID, each held or not on its own.
            if (map && !c->done()) {
                // The Custom's own circle, on the row (the Investigate commissions; a GoToSteps row has none): the Custom is the
                // objective the client shows while the clues are hidden. INFERRED (plan's HIGH risk: no capture holds one).
                if (!commission->markers.empty() && !held(entry.id))
                    entry.markers.push_back({entry.id, nullptr, aoc::world::commission_marker_wire(*c, *commission)});
                for (uint32_t k = 0; k < commission->steps.size(); ++k) {
                    if (!aoc::world::commission_step_active(commission->steps, c->steps_done, k)) continue;
                    // An Investigate clue without a circle of its own gets no item (INFERRED, plan's HIGH risk; every GoTo point has one).
                    if (commission->steps[k].markers.empty()) continue;
                    const auto id = request.replication_id(aoc::world::commission_step_guid(c->objective_instance, k));
                    if (held(id)) continue;
                    entry.markers.push_back({id, &commission->steps[k],
                                             aoc::world::commission_step_marker_wire(*c, *commission, k)});
                }
            }
        } else {
            // An item goes for an objective with circles, and for a Gather that has none: retail's pkt476 holds ANV Eastern Hemlock
            // and Western Larch with an item of 0 clusters (design generator
            // emberspring_revive_pkt476). A Collect and a TurnIn get none (no capture shows one), and a done objective none.
            const bool gather = commission->type_at(c->step()) == aoc::world::CommissionObjectiveType::Gather;
            if (map && !c->done() && (!commission->markers.empty() || gather) && !held(entry.id))
                entry.markers.push_back({entry.id, nullptr, aoc::world::commission_marker_wire(*c, *commission)});
        }
        entry.variables = aoc::world::commission_variables_wire(*c, commission);
        entries.push_back(std::move(entry));
    }

    // A block takes commissions while it still fits: it is built with the real codec for each one added and measured
    // as ReliableActorFragments::encode measures it. The block that went over is dropped, and its commission begins the
    // next. Adding a commission only adds bits, so the first one that does not fit ends the block.
    Result result;
    QuestCacheKeys keys = request.keys;
    size_t first = 0;
    while (first < entries.size()) {
        auto block = make_block(entries, first, first + 1, request.with_quest, keys, request.component);
        if (block.bits() > emit::ReliableActorFragments::kMaxPayloadBits) {
            result.refused.push_back({entries[first].instance, block.bits()});
            ++first;
            continue;
        }
        size_t last = first + 1;
        while (last < entries.size()) {
            auto more = make_block(entries, first, last + 1, request.with_quest, keys, request.component);
            if (more.bits() > emit::ReliableActorFragments::kMaxPayloadBits) break;
            block = std::move(more);
            ++last;
        }
        keys = block.after;
        result.blocks.push_back(std::move(block));
        first = last;
    }
    return result;
}

}  // namespace aoc::net
