# gm_items

The server's half of the Arise client mod's GM item window: a game master browses the item catalog by category or by name and gives
an item to themselves. Wire contract and formats: docs/mod-protocol.md ("gm:"); the gate and the commands it mirrors: docs/gm-mode.md.

- data/item_categories.h — the categories, `<Filter>.<Subgroup>`: the filter is the game's `EInventoryFilterType` (`ItemDefinition::inventory_filter`, read from
  design/item-inventory-filters.json, `All` shown as `Other`), the subgroup the first level of the record's first `Item.*` tag that is not a generic prefix
  (`Gear`, `Resource`, `Crate`, `Consumable`) or the filter's name (`Weapon.Shield`, `Material.Raw`, `Equipment.Recipe`), `Other` when none is left. Ordered by
  filter in the enum's order, then subgroup. `categories`, `items_in` (by shown name, then id), `shown_name` (the record name when no display name is exported).
- net/gm_item_service.{h,cpp} — `handle(request, catalog, game_master, grant)`: `gm:cats|list|search|info|give|icons`, 12 rows a page, every reply under 900 bytes
  (the longest over design/item-definitions.json is 872, test_gm_items). A non-game-master gets `gm:error gm`. It never throws: a grant that throws
  becomes `gm:error grant <reason>`. The grant itself is GameServer's `grant_item_stacks` (net/game_server/game_server_console.inl, the one `!giveitem` uses);
  the seam is `answer_mod_request` in net/game_server/guild.inl.
  `gm:info <0xid>` answers `lo hi def description` (rarities a give can ask for, the default's rarity, ItemDefinition::description cut at kDescriptionBytes = 600; longest
  real reply 535 bytes); `gm:give <0xid> <qty> [<t>]` grants at `quality_at_rarity(id, t)` or refuses with `gm:error rarity`; the quality travels through the grant callback to `grant_item_stacks`.
  `gm:icons` takes 1-4 record ids (kIconsPerRequest) and answers each with its design display_icon; empty for an unknown id, no icon, a path over kIconBytes (200) or one with a byte outside [A-Za-z0-9_/-]; worst case 888 bytes < 900 (docs/mod-protocol.md)
