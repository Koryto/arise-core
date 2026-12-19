#pragma once
// The GM chat commands `!plot` and `!nodeinv` (node_commands.inl), split out
// of NodePlots: they parse a command line and change state through NodePlots'
// own public commit/refuse/latch, so a chat write is refused whenever an RPC
// one is. Every successful `!plot` write notifies NodePlots' listeners (the
// layout view and the plot actors); `!nodeinv` changes no plot, so it
// notifies nobody.
#include "features/plots/net/node_plots.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aoc::net {

class NodePlotCommands {
public:
    explicit NodePlotCommands(NodePlots& plots);
    /// The names an item answers to (its record name, "Commodity_T1_Materials", and the name the client shows,
    /// "Bricks"); empty for an item the caller does not know. GameServer answers from the item definitions
    /// (design/item-definitions.json), which this library does not link; without it `!nodeinv` knows a commodity
    /// by its CommodityDef name and hex id only.
    using ItemNames = std::function<std::vector<std::string>(int64_t item)>;
    void set_item_names(ItemNames item_names);

    /// `!plot`: `args` is the whole command line after "!plot" -- `node`/
    /// `level` are the sender's own mayor node and its current level, already
    /// resolved by the caller the same way 441's own implicit node is.
    /// Grammar (see the .cpp for the parser):
    ///   <plot>                     shows the plot
    ///   <plot> empty               deletes the row (back to the design default)
    ///   <plot> [<building…>] [0-7|operational|construction]   sets the building (none: the plot keeps its own,
    ///                              as `build_command` does) and state (default 2);
    ///                              states 1/7 set `bte` from design data,
    ///                              otherwise `bte` (and every expansion
    ///                              field) is kept only if the building is
    ///                              unchanged
    ///   <plot> contribute <item> [n]  delivers n (default 1) crates of <item> (a 0x guid or the # of the show
    ///                              line's crate list) through NodePlots::contribute, completing the project
    ///                              when every total is reached (a plot under construction / in xstate 4 only)
    ///   <plot> exp <expansion…> [0-10]  sets the expansion state (default 0
    ///                              = finished: the rank stays purchased,
    ///                              `xid`/`xend` become 0) and, when the plot's
    ///                              building's own expansion tree holds the
    ///                              expansion, records its rank as purchased
    ///                              (once), as 749 does: what stands the
    ///                              expansion's own stations (T4/T5 benches)
    /// The plot word is the first argument containing "plot" -- every one of
    /// the 192 plot names does. Always refused, "plot state unavailable",
    /// once NodePlots' own `load` has thrown.
    NodePlots::Outcome command(int64_t node, uint8_t level, const std::vector<std::string>& args, int64_t now);

    /// `!nodeinv`: `node`/`level` are the sender's own mayor node and its
    /// current level, the same as `command()` above.
    /// Grammar (see the .cpp for the parser):
    ///   (nothing) | show          shows the node's copper and held items
    ///   copper <n>                sets copper
    ///   [commodity] <commodity…> <n>  sets the CommodityDef's produced item's
    ///                             quantity; 0 erases the item. The commodity
    ///                             (every word before <n>, single quotes
    ///                             around it dropped -- the chat tokenizer
    ///                             already drops double quotes --
    ///                             case-insensitive) is a CommodityDef
    ///                             name ("Commodity_" prefix optional), the
    ///                             produced item's name or display name
    ///                             (`ItemNames`: "Bricks"), or a 0x hex id of
    ///                             either the CommodityDef or its item
    ///   fund                      raises copper and every item to the
    ///                             per-key maximum over every building
    ///                             offered at node/level (every resource_cost()
    ///                             `layouts_.plots(node, level)` reaches)
    /// No "add" verb -- every number is an absolute set. Always refused,
    /// "plot state unavailable", once NodePlots' own `load`/`load_inventories`
    /// has thrown.
    /// `actor` is the game master's character id, booked with the copper it sets (money ledger, gm_node_set).
    NodePlots::Outcome inventory_command(int64_t node, uint8_t level, const std::vector<std::string>& args, const std::string& actor);

    /// `!nodegold`: `gold_word` is a signed whole number of gold (a minus takes), added to `node`'s treasury through
    /// NodePlots::adjust_copper -- the one delta against the stored balance, so a credit that committed since is
    /// kept, unlike `!nodeinv copper`'s absolute set. Refused: a word that is not a whole number, 0, more gold than an
    /// int64 treasury holds, and every refusal of adjust_copper (an unknown node, a full treasury, a debit past what
    /// the treasury holds or past a single price's int32). The reply names the copper before and after, and says when
    /// a credit was cut short by a full treasury.
    /// `actor` is the game master's character id, booked with the change (money ledger, gm_node_gold).
    NodePlots::Outcome gold_command(int64_t node, const std::string& gold_word, const std::string& actor);

    /// `!nodebuild`: every plot `node`'s layout places at `level`, in one go -- `form` is
    ///   operational (or empty text)  each plot's building, kept when the plot offers it, else the first it offers,
    ///                                Operational: "show me the finished town"
    ///   construction                 the same buildings UnderConstruction, `bte` from design data
    ///   empty                        every stored row deleted, back to the design default
    ///   stations                     each Artisan building (BuildingRecord::kArtisan: the eight station buildings)
    ///                                the plots offer, once, Operational: a plot holding one keeps it (finished), a
    ///                                plot at its empty building takes a missing one, every other building stays; the
    ///                                reply names any left without a free plot (a Village has six service plots: the
    ///                                ones whose benches list the node's biome's gear go first,
    ///                                NodeLayoutCatalog::lists_biome_recipes)
    /// through the same commit `command()` takes, and ONE notify for the node after the last row, so the layout view
    /// reopens once. A plot that offers no building (Plot_22_PatronGuildHall) is left alone. Stops at the first save
    /// that fails; the rows saved before it stay and are notified, and `stations` names none as left without a plot.
    NodePlots::Outcome build_command(int64_t node, uint8_t level, const std::string& form, int64_t now);

private:
    // `build_command`'s `stations` form, over `plot_guids` (the plots `node` places at `level`).
    NodePlots::Outcome build_stations(const aoc::world::CityNodeRecord& node, uint8_t level,
                                      const std::vector<int64_t>& plot_guids, int64_t now);
    // The state `!plot`'s building form and `!nodebuild` write: `building` at `state`, the phase end from design
    // data for states 1 and 7, otherwise (and the expansion fields) kept only when the building is unchanged.
    aoc::world::NodePlotState with_building(const aoc::world::NodePlotState& current, int64_t building, uint8_t state,
                                            int64_t now) const;
    // The show line's ", crates #1 <guid> have/total ..." tail (empty when no crate project is running).
    std::string crate_summary(const aoc::world::NodePlotState& state) const;
    // `!plot`'s own name lookups: a building among the plot's own
    // candidates (design-restricted, the same set 751 validates against),
    // an expansion anywhere a skill-tree rank names one (a GM/test
    // override, not a purchase -- unrestricted by building on purpose).
    int64_t find_building_on_plot(int64_t plot_guid, const std::string& name) const;
    // The building a plot keeps when only a state is asked (`!plot <plot> operational`, `!nodebuild`): its own when
    // the plot offers it, else the first the plot offers; 0 for a plot that offers none.
    int64_t kept_building(int64_t plot_guid, int64_t current) const;
    int64_t find_expansion_by_name(const std::string& name) const;
    // The rank of `building`'s own expansion tree that unlocks `expansion` (each of the 178 ranks that name an
    // expansion names a different one, design/skill-trees.json); 0 when the tree holds none, or for no building.
    int64_t expansion_rank(int64_t building, int64_t expansion) const;
    // `!nodeinv`'s own lookup: a CommodityDef by name, "Commodity_" prefix
    // optional (`layouts_.commodity_defs()`'s own name, or that name with "Commodity_" prepended --
    // "Materials_T1" and "Commodity_Materials_T1" both resolve `Commodity_Materials_T1`); a 0x hex id naming a
    // CommodityDef or its produced item; then a name `item_names_` gives the produced item ("Bricks"). All
    // case-insensitive, first match in guid order; 0 for no match. Two defs that produce one item
    // (Commodity_Materials_T1, Test_Nicolae_CommodityDef) set the same stock, so which one a name or id finds does not
    // matter.
    int64_t find_commodity_by_name(const std::string& name) const;

    NodePlots& plots_;
    ItemNames item_names_;
    const aoc::world::CityNodeCatalog& catalog_;
    const aoc::world::NodeLayoutCatalog& layouts_;
    const aoc::abilities::SkillTreeCatalog& skills_;
};

}  // namespace aoc::net
