#pragma once
// An item whose use opens a dialogue (#46; docs/npc-interaction-vendor-quest.md, "An item as the source"): an *OpenDialogue
// archetype whose FItemRecordBase.DialogueRoot design/item-activations.json names -- Hymn 7:7 for Seven Save Us!'s ReadHymn,
// Varnok's Journal for The Old Smith. Used from the bags (ServerItemUsed), its root opens with the item as the dialogue's source:
// h155 SourceType 1 and h157 the item, and no h156, the way retail's pkt63 names the treasure map
// (captured_dialogue_item_source_treasuremap_pkt63). The dialogue's own actions move the objective, as an NPC's do.
//
// The component never touches a socket: the window goes through IItemDialogueSink, which GameServer implements
// (net/game_server/game_server.h, ItemDialogueRelay). Every call is made with the server's client_mu_ held, so nothing here locks.
#include "items/inventory.h"
#include "items/item_activation_catalog.h"
#include "protocol/emit/item_instance_codec.h"

#include <cstdint>
#include <string>

namespace aoc::item_dialogue {

/// The dialogue an item's use opens: its root, and the item as the source the instance names (h157).
struct ItemDialogueOpen {
    uint64_t root = 0;
    std::string item_name;
    aoc::protocol::emit::PlainItemWireState source;
};

class IItemDialogueSink {
public:
    virtual ~IItemDialogueSink() = default;
    /// Opens `open.root` on the connection with the item as its source. Nothing is said back: the use is answered whatever
    /// came of the open.
    virtual void open_dialogue(const std::string& client_key, const ItemDialogueOpen& open) = 0;
};

class ItemDialogue {
public:
    explicit ItemDialogue(IItemDialogueSink& sink) : sink_(sink) {}

    /// ServerItemUsed for `used` (`who`'s, its display name `name`), whose activation is `activation`: true when the item is a
    /// Dialogue item, whatever came of it; false for any other, which the caller goes on with. The item stays in the bags --
    /// both such items are kept on use (consume_on_use false) -- and the dialogue stays open after it leaves them.
    bool on_item_used(const std::string& client_key, const std::string& who, const aoc::items::ItemInstance& used,
                      const aoc::items::ItemActivation& activation, const std::string& name);

private:
    IItemDialogueSink& sink_;
};

}  // namespace aoc::item_dialogue
