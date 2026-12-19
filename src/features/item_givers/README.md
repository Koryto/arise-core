# item_givers

NPCs a GM places that give each character ONE copy of one of the owner's custom items (config/items-tuning.json `custom_items`; docs/inventory-domain.md
"Custom items"). Once per character, kept in Postgres. The first kind is "Project Arise", which gives the Scroll of Ascension (the 25x Adventuring
experience scroll). Commands: docs/chat-commands.md (`!placegiver`, `!givers`, `!removegiver`).

How it works: the giver is a population actor dressed as one of design/starter-npcs.json's characters (`template`: Arin Vess of Aela Gateway -- no quest
offered, in no story quest, a captured retail look, an OpenDialogueV2 input on its ICD), under the nameplate `npc_name`. F on it opens the retail dialogue
node `zLegacy_DD_ServiceNPC_StorageClerk_3` ("Oh, finally! Thanks, here's your reward.", one choice "Great.") the way the freehold well's purchase window
opens on a start node. The server answers that choice with the grant itself; the retail action on it (RemoveItem) is never run. The grant is
`GameServer::give_custom_item` (the code `!givecustom` runs) with the claim row as the companion of the inventory save, so the scroll and the claim commit
together or neither does (`PostgresInventoryRepository::with_companion`); the primary key (character_id, label) is what makes it once per character.

- data/item_giver_config.{h,cpp} — ItemGiverConfig: config/item-givers.json, the kinds (label, nameplate, template key, and either the dialogue root and node and the claim choice's index, or a `vendor_def`). Absent file: no kinds.
- net/item_givers.{h,cpp} — ItemGivers and IItemGiverSink: place, list, remove, the F and the claim choice; the claims of a character are read once and kept. GameServer's side is `ItemGiverRelay` in net/game_server/game_server.h (thin forwards) and net/game_server/item_givers.inl (the world work: standing the actor, the dialogue, the callouts, the grant).
- storage/item_giver_repository.h, item_giver_store.{h,cpp} — IItemGiverRepository and ItemGiverStore: world.item_givers (where each stands) and player.item_giver_claims (migration 93).

A kind with a `vendor_def` instead of the dialogue fields is a store (#158; `AOC_TESTING_VENDORS=0` at launch and none of them stands; the 14 "Quartermaster: ..." kinds, retail's PTR_ONLY testing vendors, docs/trading.md
"Testing vendors"): F, after the reach check, opens that VendorDef's store at no node through `IItemGiverSink::open_store` (`GameServer::open_vendor_store`), and that is all
-- no claim, no item, no dialogue, `on_choice` never answers it.

Seen live 2026-10-15 (docs/inventory-domain.md "The item giver"): placing, F, the grant, "already received", standing again after a restart, removing.
The dialogue's text is the client mod's (arise-core-mod, Scripts/custom_dialogues.lua, told by the node's retail line: docs/mod-protocol.md); without the mod the client shows the node's retail text.
The messages a player is told name the item as config/items-tuning.json's `name` has it (IItemGiverSink::item_name).
