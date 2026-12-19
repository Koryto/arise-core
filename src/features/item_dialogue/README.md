# item_dialogue

An item whose use opens a dialogue (#46): an *OpenDialogue item whose DialogueRoot (design/item-activations.json) names
a dialogue, such as Hymn 7:7 for Seven Save Us!'s ReadHymn or Varnok's Journal for The Old Smith. Used from the bags
(ServerItemUsed), the dialogue opens with the item as its source (h155 SourceType 1, h157 the item, no h156), as
retail's treasure map capture shows (captured_dialogue_item_source_treasuremap_pkt63). The dialogue's own actions move
the quest objective, as an NPC's do. Wire format: docs/npc-interaction-vendor-quest.md, "An item as the source".

- net/item_dialogue.{h,cpp} — ItemDialogue: decides whether a used item opens a dialogue and with which root. Never
  touches a socket: the window goes through IItemDialogueSink, which GameServer implements (ItemDialogueRelay in
  net/game_server/game_server.h). Called with client_mu_ held, so nothing here locks

Library: aoc_item_dialogue. Tests: test_item_dialogue, test_item_dialogue_roots.
