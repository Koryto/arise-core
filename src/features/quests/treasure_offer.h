#pragma once
// #356: what using a treasure map shows -- one QuestAccept sub-dialogue offering the map's hunt, with the map itself as the
// dialogue's ItemSource, and nothing else: no node, no choices, no QuestGuid, no rewards
// (captured_dialogue_item_source_treasuremap_pkt63.meta.txt; its first 1651 bits are
// captured_subdialogue_quest_accept_treasuremap_pkt63's). test_dialogue_codec rebuilds that block bit for bit from this.
#include "protocol/emit/dialogue_codec.h"

#include <cstdint>

namespace aoc::features::quests {

/// The offer of the treasure hunt `quest` made by the map `map`. QuestPreview.InitialObjectives names the hunt's one
/// TreasureMap objective (`objective`; 0x5429e8cf356f1cf7 for Tulnar in the capture), and QuestId repeats the preview's.
inline protocol::emit::DialogueInstanceWire treasure_offer_dialogue(uint64_t quest, uint64_t objective,
                                                                     const protocol::emit::PlainItemWireState& map) {
    namespace emit = protocol::emit;
    emit::SubDialogueWire offer;
    offer.type = emit::DialogueCodec::kSubQuestAccept;
    offer.preview_quest = offer.quest = quest;
    if (objective) offer.initial_objectives = {objective};
    emit::DialogueInstanceWire out;
    out.sub_dialogues = {offer};
    out.source_type = emit::DialogueCodec::kSourceItem;
    out.item_source = map;
    return out;
}

} // namespace aoc::features::quests
