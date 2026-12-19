# nodes

Nodes (settlements): layout selection, levels, mayor, inventory, summary/table/citizenship windows.
Wire format: docs/node-layout-wire.md, docs/node-taxes.md, docs/re-settlements.md, docs/re-mayor-and-buildings.md, docs/buy-orders.md.

- data/node_layout_catalog.{h,cpp} — node layout catalog and selection rule
- data/node_foliage_catalog.{h,cpp} — NodeFoliageCatalog: the gatherable foliage a node's layout props plant at a level (design/node-foliage.json, docs/gathering-wire.md "Node-layout foliage"); opened by src/net/game_server/node_foliage.inl
- data/node_level_names.{h,cpp} — level display names
- data/node_mayor.h — mayor data types
- data/node_inventory.h — node inventory entries
- data/node_relic_{catalog,state}.{h,cpp}, net/node_relics.{h,cpp} — Reliquary catalog and durable transitions: store first, then adopt; carried deposits use the inventory companion transaction
- storage/node_relic_store.{h,cpp} — migration 122, per-node instances/bonus slots and the global revision/GUID allocator; world quantity admission shares the inventory transaction and counts offline storage too
- net/node_layout_replicators.{h,cpp} — NodeLayoutReplicator: native node-town layout replication
- net/node_levels.{h,cpp} — node level state: levels, mayors, citizens, experience and the idx 26/28/29 records
- net/node_roles_view.h — per-connection view of the player's node roles
- net/relic_pedestal_exchange.{h,cpp} — takes a pedestal's keys and grants its relic in one inventory save; a refusal leaves both unchanged
- net/relic_inventory_deposit.{h,cpp} — verifies the selected CargoHold instance and removes it in one session for the paired node deposit
- net/node_relic_delivery.{h,cpp} — transfers an exact locked caravan cargo instance into the node in one transaction; an uncertain result rereads authority
- net/relic_caravan_eligibility.{h,cpp} — strict native 3D node radius/type/stage checks, with the server's relic minimum and closest destination rule
- data/caravan_node_boons.{h,cpp} — the Caravan-classified ZOI effects of a node's standing buildings that a trade wagon holds (the Trade Bureau's caravan speed; docs/settlement-building-boons.md "Caravan boons"), played by CaravanService
- data/node_maintenance.{h,cpp} — MaintenanceSchedule (the due instants), maintenance_bill (what a node's Operational buildings and finished expansions cost at one instant, the live rate and the relics' reduction applied), the settled-bill types; net/node_maintenance.{h,cpp} — NodeMaintenance, the Hooks-driven weekly job ticked beside SettlementGeneration (first deploy charges nothing, a restart the latest missed instant once, a refused store retried); storage/node_maintenance_store.{h,cpp} — node.maintenance_charge and node.maintenance_latest (migration 205); docs/settlement-building-boons.md "Maintenance"
- net/node_mayor_service.{h,cpp} — NodeMayorService, INodeMayorSink: `!mayor` and `!setmayor` appoint a character mayor (stored row, displaced mayor re-read and told, connection re-armed, node table updated); GameServer implements the sink with NodeMayorRelay
- wire/node_layout_codec.{h,cpp} — node layout codec
- wire/node_layout_emitter.{h,cpp} — node layout actor emitter
- data/node_tax_table.{h,cpp} — NodeTaxTable: the 78 tags, defaults, station class -> tag, a node's rows and effective() (design/node-tax-tags.json)
- data/node_tax_override.h — one row a mayor edited
- net/node_taxes.{h,cpp} — NodeTaxes: 530 -> 259, the mayor's 918 (clamp, persist, callout), station_tax (docs/node-taxes.md "Server")
- storage/node_tax_store.{h,cpp} — NodeTaxStore: the mayor's edited rows (migration 20)
- wire/node_tax_codec.{h,cpp} — node tax table: 530 request, 259 reply, 918 override, NODE/TaxRatesUpdated callout (docs/node-taxes.md)
- wire/node_inventory_codec, citizenship_window_codec, node_summary_codec, node_table_codec (.{h,cpp}) — window/table codecs
- data/mayor_message.h — a node's mayor message, the 60 s edit cooldown and what the server accepts (docs/re-mayor-and-buildings.md "888 -> 232 MayorMessage")
- net/mayor_messages.{h,cpp} — MayorMessages: the mayor's 888 (check, cooldown, store, push the summary, citizens' callout)
- storage/mayor_message_store.{h,cpp} — MayorMessageStore: node.mayor_messages (migration 35)
- wire/mayor_message_codec.{h,cpp} — 888 and the Node/"Mayor Message" callout
- wire/siege_summary_codec.{h,cpp} — 790/792 -> 214/233, retail's no-siege replies (docs/re-mayor-and-buildings.md "790/792 -> 214/233")
- wire/node_reputation_codec.{h,cpp} — OwnerInfo NodeToPlayerReputation (field 13), bit-exact against seven captured fields (docs/re-settlements.md "NodeToPlayerReputation")
- data/node_reputation_ranks.h — the five rank thresholds (CityNodeReputationToLevel) and `reputation_rank`
- net/node_reputations.{h,cpp} — NodeReputations: a character's reputation with each node (cache: CharacterPersistence, read at restore), a grant as a companion of the paying transaction (`grant`), `committed` after it, `replicate` of OwnerInfo field 13
- net/node_reputation_replication.h — NodeReputationReplication: the connection's key chain (whole map, then one change at a time), the wallet's shape
- storage/node_reputation_store.h — NodeReputationStore: node.character_reputation (migration 36), sums grants up to 100000 (inferred cap)
- data/node_reputation.h — one standing (amount, LastDecayTime)
- data/node_experience.h — NodeExperience: the thresholds, the Town cap, the idx-28 percent, what a harvest earns (docs/re-settlements.md "Node experience")
- storage/node_experience_{repository,store}.{h,cpp} — INodeExperienceRepository, NodeExperienceStore: node.node_experience (migration 37); grants are summed per node and written in one statement every AOC_NODE_XP_FLUSH_INTERVAL_S off the game lock, `set` is synchronous
- data/node_settings.{h,cpp} — NodeSettings: config/nodes.json, the minimum level every node but the harbours is raised to at each start (NodeLevelService::raise_to_minimum, docs/re-settlements.md "A minimum level"), the Town cap (`max_level_nodes`) and the vassalship rules
- data/node_vassalship.{h,cpp} — VassalshipRules, NodeAdjacency (design/node-adjacency.json, tools/re/node_adjacency.py), VassalLinks, Vassalship::plan / level_cap / outgrown: who a node takes as vassals, the level a parent caps (docs/re-settlements.md "Vassalship")
- storage/node_vassal_{repository,store}.{h,cpp} — INodeVassalRepository, NodeVassalStore: node.node_vassals (migration 139), one synchronous upsert per change; NodeLevelService takes vassals on a level-up, at start (`settle`) and on `!nodelevel`, frees them on `!nodesiege` (`siege_won`)
- wire/buy_order_codec.{h,cpp} — the buy-order RPCs 533, 298, 387, 521, 189 (and the derived rejection 128), bit-exact against four protocol observations (docs/buy-orders.md "Wire")
- data/buy_order.h — BuyOrder, BuyOrderContribution and the constants (slots, contribution window, reward table, the reputation and rank bonus of a turn-in)
- data/buy_order_catalog.{h,cpp} — BuyOrderCatalog: design/buy-order-commodities.json (36 commodities, 69 recipes for each of the five regions, offered by the node's biome), the rules of a scheduled order and its price
- net/buy_orders.{h,cpp} — BuyOrders: 533 -> 298 from a cache, the mayor's 387, the turn-in 521 (what the server decides, what it refuses); IBuyOrderSink
- storage/buy_order_store.{h,cpp} — BuyOrderStore: node.buy_orders and node.buy_order_contributions (migration 62); `fulfil` is the companion of a turn-in's inventory save

Reputation sources and decay (docs/re-settlements.md "NodeToPlayerReputation"): the only source with a captured amount is a
delivered construction crate, +666 with the plot's node (five captures), paid to the citizens (and the mayor) of that node only; a buy
order turn-in pays a citizen 25 per reward (RewardTable_Commodity_Base, CacheDB table 255, docs/buy-orders.md "Money") and nobody else; a source with no amount in any capture is not
implemented -- citizenship dues, commissions (the Lootbox_Commission_Base_NodeReputation_G1..3 tables pay Node_Currency, not
reputation, design/reward-tables.json), the Mayor Reputation Vendor (no store in design/vendors.json), caravan hand-ins (a
Kal Torhum character reached 100000.0 between two captures by some mix of them) and the client's GM grants 678/680. Decay is not
implemented: LastDecayTime is stored and sent, no capture holds a decayed value.

Relic wire and actions follow the CL439850 registrations and native callers in docs/node-relic-wire.md.
The client activates by real instance GUID and selected slot, and deactivates with explicit Slot 255.
The populated FRelicInstance regression checks the original replay's packets 657/658; an independent oracle
also executes native vector/rotation serializers offline for nonzero spawn fields. No client UI rendering
check has run against this implementation. Ordinary delivery uses relic crates in caravan cargo arriving
near an accepting node; the caravan remains active. CargoHold is the native intermediate carry/load path.
The caravan delivery section of docs/node-relic-wire.md separates the chosen server behavior from the
retained native node eligibility check and the stripped retail delivery callback.
