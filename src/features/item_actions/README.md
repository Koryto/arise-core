# item_actions

An item whose use runs action responses: the testing vendors' (retail `PTR_ONLY_Vendor_*`, our "Quartermaster") gear sets, kits and
scrolls, and the Treasure Map gold pouches ("Small Gold Pouch", copper by the pouch's rarity). Research and the record chain: docs/item-activation-action-responses.md. Data: design/item-activations.json (`action_responses`,
the archetype's level window, `professions`) and design/reward-tables.json, written by tools/re/consumables/scan_item_actions.py and
make_consumables.py.

- data/player_action_context.h — the expression context the responses' tables are evaluated in: MobLootContext plus GetPlayerLevel,
  GetActorGuid, GetPlayerXPForCurrentLevel, GetXPDebtRatio, GetPlayerProfessionLevel, and EvalCurve on the three profession curves
  (design/profession-level-curves.json)
- net/item_actions.h, .cpp — `ItemActions`: the level window, the rolls, one stored step for the items and the item itself, then the
  steps in the item's order. The player goes through `IItemActionHost`.

GameServer's side of the host is net/game_server/item_actions.inl (included inside the class, after consumables.inl); `note_item_use` hands an
`ActivateActionResponses` item to it.

Not done, and said to the player with the item kept: `SetPrimaryArchetype` (no runtime class change) and the tempering kits (`TemperItem`:
what a temper value does is in none of the four evidence sources).
