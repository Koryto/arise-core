# enchanting

Gear enchanting from the backpack: an enchantment scroll (and optionally a charm) on a piece of equipment, rolled the
way the client's design data says. Wire format and rules: docs/enchanting.md.

- data/enchanting_catalog.{h,cpp} — EnchantingCatalog: what enchanting reads from design/enchanting.json (written by
  tools/re/enchanting/make_enchanting.py from CacheDB.dbc): the shared level table, the 19 item defs, 15 scroll and 6
  charm defs, grade cost multipliers, percentage stats. Plain lookups; nothing here rolls or decides
- data/enchanting_rules.{h,cpp} — EnchantingRules: the decisions of one attempt (refusals, the preview, the two 15-bit
  draws, the result and stat increase). The caller owns items, rolls and effects
- net/enchanting_service.{h,cpp} — EnchantingService: one attempt for a decoded request (field 502, or the GM command),
  refused while a trade is in progress; sends 196, 303 and 176
- wire/enchanting_rpc_codec.{h,cpp} — the RPC parameters of 502, 196, 303 and 176. SDK-derived: no enchanting RPC is
  captured yet

Tests: test_enchanting_catalog, test_enchanting_rules, test_enchanting_rpc_codec, test_enchanting_service,
test_enchanting_pins.
