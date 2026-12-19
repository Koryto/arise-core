#include "features/item_dialogue/net/item_dialogue.h"

#include <exception>

#include <spdlog/spdlog.h>

namespace aoc::item_dialogue {

bool ItemDialogue::on_item_used(const std::string& client_key, const std::string& who, const aoc::items::ItemInstance& used,
                                const aoc::items::ItemActivation& activation, const std::string& name) {
    namespace emit = aoc::protocol::emit;
    if (activation.action != "Dialogue") return false;
    if (!activation.opens_dialogue()) {
        spdlog::info("[ItemUse] {}'s {} opens a dialogue its record does not name; nothing sent", who, name);
        return true;
    }
    ItemDialogueOpen open{activation.dialogue_root, name, {}};
    // Written here once, so the send cannot throw on the receive thread, where nothing catches: from_owned refuses an item
    // with no creation state, encode_plain one the wire subset does not hold.
    try {
        open.source = emit::ItemInstanceCodec::from_owned(used);
        emit::ItemInstanceCodec::encode_plain(open.source);
    } catch (const std::exception& e) {
        spdlog::warn("[ItemUse] {}'s {} opens dialogue {}, but the item cannot be named as its source ({}); nothing sent", who,
                     name, activation.dialogue_root_name, e.what());
        return true;
    }
    if (!activation.offered_quests.empty())
        spdlog::info("[ItemUse] {}'s {} also names {} quest(s) to offer (OfferedQuests), which this server does not offer "
                     "from an item", who, name, activation.offered_quests.size());
    sink_.open_dialogue(client_key, open);
    return true;
}

}  // namespace aoc::item_dialogue
