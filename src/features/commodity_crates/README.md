# commodity_crates

Commodity crates (Starter, Market, Citizen, Node, Guild, Harbor, Smugglers): what they are worth, where they are sold from, who buys them and in what, and what packs them. One
price function for all of them, `crate_payout` in src/world/trade_payout.h; this folder is the data it is fed and the sale it prices. The story with its sources is docs/trading.md
("Commodity crate sale price: the rounding chain", "Selling at a node's commodity vendors", "Packing a node's commodity crates"); docs/harbours.md for the harbours' side.

- data/commodity_crate_catalog.h — `CommodityCrateCatalog`: design/commodity-crates.json (tools/re/trading/design_data/make_commodity_crates.py, from the client's CacheDB t161/t20/t74/t155/
  t338/t363/t100, design/stat-equations.json, design/crafting-recipes.json, design/reward-tables.json and design/harbours.json). Header-only.
  - `categories`: `category_of(item type tags)`, `base(category, rarity)` (the expression's value, not rounded: the one place a base is read), the branch the equation gives it.
  - `node_regions`, `economic_region_mult`: `region(node)`, `econ(from, to)`.
  - `vendors`, `payouts`: the eight vendors that buy crates by ICD (the Construction Crate Vendor's row has a `chain`: it prices by the generic vendor sell chain `ceil(ceil(base) x modifier)`, 10 Money a crate, `price_chain_crate`, and writes no turn-in counter; the Guild vendor's row is `members_only`: `ICrateSaleSink::may_sell` refuses a character in no guild at the Sell Crate and again at the 685, with the ICD's FailMessage) (`vendor_for_icd`, `buys`: the sell input's tags, so Market's takes Market or Starter) and how a tier is handed over
    (`payout(tier)`: copper into the purse, a currency into the purse, or items; `Payout::split`: 1196337 Seal of Valor units are 11 T6, 9 T5, 6 T4, 3 T3, 3 T2, 7 T1).
  - `packing`: the 104 recipes the plot commodity stations pack (`pack_recipe`: node, category, certificate, tag costs, fee tier and amount), the station of each category, how a fee tier is
    paid (`fee_tier`).
  - `crate_items`: the 185 items tagged `Item.Crate.Commodity.*` (the seven parents included) with the value record each one names itself (test_crate_value_parity holds it to be its
    category's) and the CrateId its item record names (`crate_id`, the t79 record: Crate_Small/Medium/Large_Commodity). The catalog reads the CrateId: `crate_id_of(item)`, and
    `turn_in_crate_id(item, chain_crate_id)` for what GameServer::commit_crate_sale tells the Destinies a sale counts as -- a crate the Construction Crate Vendor takes (`chain.items`)
    answers `chain_crate_id`, ConstructionDelivery::kCrateType, which make_commodity_crates.py checks all 15 name. `selling_tiers`: no code reads it; test_crate_value_parity does
    (each category's SellingCurrencyTierId, matched to its category by `tag`). Last in the file, so the line cites into it hold.
- data/crate_loot.h — `CrateLootCatalog`: design/crate-loot.json (tools/re/trading/design_data/make_crate_loot.py, CacheDB t161 CargoLootTableId and the t255
  Stolen_Commodity_T1..T5 tables, in items::RewardTableCatalog's schema), what a crate broken open with a crowbar holds: `loot(crate, percent)` rolls its table and
  keeps the crowbar's share of each stack, `crowbar_share` (rounded down, INFERRED; docs/trading.md "Breaking a crate open with a crowbar"). Header-only. Its caller is
  GameServer's `finish_crate_break_open` (src/net/game_server/crate_drop.cpp); test_crate_break_open holds the five tables and the share.
- data/crate_price.h — `price_crate`: a crate's facts (design tags, `NodeGuidPurchasedFrom`, quality) and the server's catalogs in, a `CratePrice` or the reason there is none out. Pure, so it
  reads nothing a client sent; it fails closed (no origin, no region, no category, no rarity, a price that is NaN, negative or past `kMaxPayout` all refuse with a `why`). GameServer's
  `price_crate` (trading.inl) feeds it the inventory's ItemInstance and the node's turn-in count: a sale counts at once, so the next seller already sees the higher count, over
  `turn_in_days` = 7 (config/trade.json; the user, 2026-10-15).
- data/pack_recipe_names.{h,cpp} — `pack_recipes_named`: a node's crate recipe by id, by a whole name or by a part of a name over the 104 packing recipes, by `CraftingRecipes::named_among`
  (src/world/crafting_recipes.h), the one rule that `CraftingRecipes::named` finds a profession station's recipe by too; what `!giverecipe` asks (src/net/game_server/crafting_stations.inl). Library `aoc_commodity_crates`.
- net/crate_sale.{h,cpp} — `CrateSale` and `ICrateSaleSink`: "Sell Crate" opens the 193 for the crate on the back (`open`), the 685 that follows is checked against that window, the reach
  (`reach.interact_cm`) and the crate (`sell`: this sale's only when the cart names the window's crate, as a node vendor's certificate store shares the window's VendorDef; a cart that adds items
  to the crate or names it after it left the back is a `[Suspect] sale`, docs/anticheat.md entry 18), a walk-away closes it (`settle`). The decisions are the service's, the reads and the one stored
  step the sink's: GameServer's `CrateSaleRelay`, `commit_crate_sale` and `handle_commodity_vendor_interact` (src/net/game_server/crate_sales.inl). Whatever the tier, the crate off the back, the
  payout and the node's turn-in count are ONE stored transaction (docs/anticheat.md entry 11). crate_sale.h also holds the sale's rules as free functions beside the class, one text for the
  relay and the tests: `sale_refusal` (whether a vendor takes a crate: its tags, the harbour crate trade's switch, the home sale), `home_sale_refused` (a crate packed at this very node, with
  `allow_home_sale` off), `sale_window` (which VendorDef and which node list the 193 names), `sell_window_vendor_def` (the starter trader's VendorDef as config/trade.json names it) and `crate_facts`
  (what `price_crate` is told of a crate) and `payout_refusal_callout` (what the player is told of a commit the store refused: bags with no place for the payout, EquipmentService's wordings, read with `aoc::items::store_says_no_room` (src/items/store_refusal.h) and "resource bag"; test_store_refusal holds each wording). `CrateSaleRelay` calls them, and so do GameServer's `home_sale_refused` and `price_crate` (src/net/game_server/trading.inl); test_atomic_call_sites pins
  the calls. Library `aoc_commodity_crates`.
- net/crate_vendor_icd.{h,cpp} — `crate_vendor_icd`: the IC a plot's crate vendor opens with, made from the NPC's ICD (design/starter-npcs.json) and its row of `vendors`: the sell input is Sell Crate,
  the store input the store and, when the greeting opens, the input at the row's `dialogue_zone` (OpenDialogueV2, zone 2) the dialogue (a 78 on it is the starter NPCs', `handle_starter_npc_interact`), in place of the dressing's talk-only IC, which has no Sell
  Crate. GameServer's `plot_npc_placement` (src/net/game_server/starter_npcs.inl) asks it for every NPC whose ICD is a crate vendor's, and `world::vendor_interactable` makes the IC of it. No icon; the FailMessage (h14 leaf 25) of the vendor's row on the inputs retail sends one on: the Guild's Sell Crate and store (`sell_fail_message`, `store_fail_message`, the FText's `sell_fail_id`/`store_fail_id`) and the Construction Crate Vendor's Sell Crate; Market, Citizen, Node, Harbor and Smugglers have none (tools/re/trading/vendor_ic/README.md Table 1).
  Library `aoc_commodity_crates`.
- Packing is `StationCraft::begin_crate` / `finish_crate` (src/features/crafting/net/station_craft.cpp) over `world::plan_crate_craft` (src/world/crate_craft.h, shared with the harbour stations):
  a recipe packs at its own node only, at its category's station, onto a free back, with certificate, 12/12/5 materials and the fee (Glint, Node_Currency or copper, taxed by the node) in hand, in one
  stored step, the crate stamped with the station's node.

The price (client CL439850, `Commodity_Sell_PriceMult` 0x5429e87a509f0006):

```
paid = ceil( ceil(base) x FinalMult )         per crate, in the category's currency tier
FinalMult = 1.0                               a crate whose tag the equation does not list (Smugglers)
          ; 1.0 if base < 10 else 0.1         at the node the crate was packed at (allow_home_sale, on)
          ; DistanceMult x EconomicRegionMult x TurnInMult
              Starter: Clamp(1.0, 1.2, that), which the client evaluates as 1.2 whatever that is; the others not clamped
```

The Starter Clamp is the client's (`payout_reading` value_first, config/trade.json; docs/trading.md "Which Clamp the client runs"): its expression
Clamp is max(min(a, c), b), so its sell window shows ceil(ceil(base) x 1.2) for a Starter crate anywhere but at home, and the sale pays that.

Wire-protocol findings (2026-10-15; details in docs/trading.md,
"Commodity crate sale price: the rounding chain"): the evaluator rounds the cost expression up, applies every modifier in double, and rounds up once more. In the code the first rounding is
`crate_unit_value`, the one place to change.

The distance is 3D between the two city-node records' `location` (design/city-nodes.json); the origin is any city node (a crate's `NodeGuidPurchasedFrom`). `node_regions` holds the nodes the
client names a region for: every Verra node of the five regions; the Lawless Desert and the Open Ocean have none, and a sale from or to them is refused.

Tests: test_commodity_crate_payout (the captured sales, the money tables, the rounding and its guard), test_commodity_crate_sale (the window, the cart, the reach, the reports, the vendor table, the
seal split), test_store_refusal (EquipmentService's refusal words, each still thrown there and read as a plot craft and a crate sale's payout tell it), test_station_crate_pack (the packs and their refusals), test_crate_quality (a packed crate's quality, `world::crate_quality`, against the five captured node packs and the rule's edges), test_glint_fee (the Glint a
fee takes from the bags and the change it gives back, against the three captured fees and the rule's edges), test_pack_recipe_names (a node's crate recipe by id, name or part of a name), test_crate_vendor_icd (a plot crate vendor's inputs, and h14 against
retail's opens), test_starter_crate_node_sale (a starter crate packed at an outpost, sold at a node's Market vendor end to end: the vendor's prompt, the 193, the 685 and its payout, the Citizen vendor's
refusal, and each of the sale's rules driven on its own), test_crate_value_parity (every crate item names its category's value record; the category's tier is its record's selling tier and its vendors';
7 x 6 x 48 x 48 prices never refuse and match `crate_payout`; the 193's count is the count the 685 prices), test_trade_payout, test_trade_payout_edges, test_harbour_crate_trade, test_atomic_call_sites (the stored step, the routing and the calls of
the sale's rules).
