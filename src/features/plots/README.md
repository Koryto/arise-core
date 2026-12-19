# plots

Building plots on a node: population catalog, the three building RPCs, plot actors replicated to the client.
Wire format: docs/plot-actors.md (the boards and drop boxes: "Node boards"), docs/re-mayor-and-buildings.md.

- data/node_plot_state.h — per-node plot state value types
- data/plot_population_catalog.{h,cpp} — retail plot population records (design data): a plot's spawns, the commission boards and drop boxes a node's layout names (`layout_spawns`), scaffolds and lights
- data/plots_tuning.{h,cpp} — server tuning for plots
- net/node_plots.{h,cpp} — NodePlots: plot state and building RPC handling
- net/node_plot_commands.{h,cpp} — chat/admin commands on plots
- net/construction_delivery.{h,cpp} — ConstructionDelivery: a crate delivered to a scaffold (78, the IC channel, contribution, 527 -> 216)
- net/plot_actors.{h,cpp} — PlotActors: spawn/despawn of plot actors through a sink; the commission boards and drop boxes of a node stand through CommissionBoardEmitter and TurnInBoxEmitter (src/net/emitters)
- net/plot_actor_views.h — per-connection view of replicated plot actors
- wire/node_plot_rpc_codec.{h,cpp} — codec for the plot RPC parameters
- wire/construction_codec.{h,cpp} — codec for 527/216/123, ClientOnDoInteract and the scaffold IC updates
- wire/plot_actor_emitter.{h,cpp} — actor emitter for plot actors (stations, NPCs, scaffolds, lights; boards and drop boxes have their own emitters)
- storage/node_plot_store.{h,cpp} — Postgres store for plot state
