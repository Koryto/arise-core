// ============================================================================
//  features/plots/net/node_plot_commands.cpp -- see node_plot_commands.h. Split
//  out of node_plots.cpp; the bodies are unchanged, they reach NodePlots
//  through its public API instead of its members.
// ============================================================================
#include "features/plots/net/node_plot_commands.h"
#include "features/warehouse/data/warehouse_catalog.h"
#include "net/chat_commands.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <set>
#include <utility>

namespace aoc::net {

using aoc::world::NodeInventory;
using aoc::world::NodePlotState;
namespace building_state = aoc::world::building_state;
namespace expansion_state = aoc::world::expansion_state;

namespace {
std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
bool contains_ci(const std::string& haystack, const std::string& needle) {
    return lower(haystack).find(lower(needle)) != std::string::npos;
}
// A trailing all-digit word in [0, max], popped off `words` if it parses --
// the state override every one of `!plot`'s three forms allows at the end
// of its own argument list. A throwaway ChatCommandInvocation (net/chat_
// commands.h) is wrapped around `words` to reuse its own overflow-safe
// number() rather than a second, unguarded std::stoi -- an 11-digit word
// used to throw std::out_of_range straight through this class's own
// never-throw contract.
std::optional<uint8_t> trailing_state(std::vector<std::string>& words, uint8_t max) {
    if (words.empty()) return std::nullopt;
    const auto value = ChatCommandInvocation{words}.number(words.size() - 1);
    if (!value || *value > max) return std::nullopt;
    words.pop_back();
    return static_cast<uint8_t>(*value);
}
// The states asked by word, as `!nodebuild` takes them: operational and construction.
std::optional<uint8_t> state_word(const std::string& word) {
    if (lower(word) == "operational") return building_state::kOperational;
    if (lower(word) == "construction") return building_state::kUnderConstruction;
    return std::nullopt;
}
}  // namespace

NodePlotCommands::NodePlotCommands(NodePlots& plots)
    : plots_(plots), catalog_(plots.catalog()), layouts_(plots.layouts()), skills_(plots.skills()) {}

std::string NodePlotCommands::crate_summary(const NodePlotState& state) const {
    const auto* cost = plots_.active_crate_cost(state);
    if (!cost) return {};
    const bool expansion = NodePlots::expansion_phase(state);
    const auto& list = expansion ? state.expansion_contribution : state.building_contribution;
    std::string out = ", crates";
    int number = 0;
    for (const auto& [item, total] : cost->items) {
        int32_t have = 0;
        for (const auto& c : list) if (c.item == item) have = c.quantity;
        out += fmt::format(" #{} {:#x} {}/{}", ++number, item, have, total);
    }
    return out;
}

int64_t NodePlotCommands::find_building_on_plot(int64_t plot_guid, const std::string& name) const {
    const auto* plot_record = layouts_.plot(plot_guid);
    if (!plot_record) return 0;
    for (const auto guid : plot_record->buildings) {
        const auto* building = layouts_.building(guid);
        if (!building) continue;
        if (lower(building->name) == lower(name) ||
            (!building->display_name.empty() && lower(building->display_name) == lower(name)))
            return guid;
    }
    return 0;
}

int64_t NodePlotCommands::kept_building(int64_t plot_guid, int64_t current) const {
    const auto* plot_record = layouts_.plot(plot_guid);
    if (!plot_record || plot_record->buildings.empty()) return 0;
    const auto& offered = plot_record->buildings;
    return std::find(offered.begin(), offered.end(), current) != offered.end() ? current : offered.front();
}

int64_t NodePlotCommands::find_expansion_by_name(const std::string& name) const {
    // Every ExpansionRecord the catalog knows, not only the ones a skill
    // tree's own ranks happen to name (review finding #10) -- a GM/test
    // override, not a purchase, so unrestricted by which building's
    // expansion tree it belongs to on purpose (`purchase_expansion` above
    // is where that gate lives for the real RPC path). Names are unique.
    for (const auto& [guid, expansion] : layouts_.expansions())
        if (lower(expansion.name) == lower(name)) return guid;
    return 0;
}

int64_t NodePlotCommands::expansion_rank(int64_t building, int64_t expansion) const {
    if (!expansion) return 0;
    const auto* building_record = layouts_.building(building);
    const auto* tree =
        building_record ? skills_.find_by_id(static_cast<uint64_t>(building_record->expansion_tree)) : nullptr;
    if (!tree) return 0;
    const auto unlocks = [expansion](const aoc::abilities::SkillRank& rank) {
        return static_cast<int64_t>(rank.expansion) == expansion;
    };
    for (const auto& node : tree->nodes) {
        for (const auto& rank : node.ranks)
            if (unlocks(rank)) return static_cast<int64_t>(rank.id);
        for (const auto& choice : node.choices)
            for (const auto& rank : choice.ranks)
                if (unlocks(rank)) return static_cast<int64_t>(rank.id);
    }
    return 0;
}

int64_t NodePlotCommands::find_commodity_by_name(const std::string& name) const {
    const auto& defs = layouts_.commodity_defs();
    const auto with_prefix = lower("Commodity_" + name);
    for (const auto& [guid, def] : defs)
        if (lower(def.name) == lower(name) || lower(def.name) == with_prefix) return guid;
    // A 0x hex id, as the item tooltips and the logs print it: the CommodityDef's own, or the item it produces.
    if (name.size() > 2 && name[0] == '0' && (name[1] == 'x' || name[1] == 'X')) {
        uint64_t id = 0;
        const auto parsed = std::from_chars(name.data() + 2, name.data() + name.size(), id, 16);
        if (parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size()) {
            const auto wanted = static_cast<int64_t>(id);
            if (defs.contains(wanted)) return wanted;
            for (const auto& [guid, def] : defs)
                if (def.produced_item == wanted) return guid;
        }
        return 0;
    }
    if (!item_names_) return 0;
    for (const auto& [guid, def] : defs) {
        if (!def.produced_item) continue;
        for (const auto& item_name : item_names_(*def.produced_item))
            if (!item_name.empty() && lower(item_name) == lower(name)) return guid;
    }
    return 0;
}

void NodePlotCommands::set_item_names(ItemNames item_names) { item_names_ = std::move(item_names); }

NodePlots::Outcome NodePlotCommands::command(int64_t node, uint8_t level, const std::vector<std::string>& args, int64_t now) {
    if (plots_.unavailable()) return plots_.refuse("plot state unavailable");
    const auto* node_record = catalog_.record(node);
    if (!node_record) return plots_.refuse("!plot: not a mayor of any known node");
    level = layouts_.placed_level(*node_record, level);
    const auto plot_guids = layouts_.plots(*node_record, level);

    // The plot word: the first argument containing "plot" -- every one of
    // the 192 plot names does.
    auto plot_word =
        std::find_if(args.begin(), args.end(), [](const std::string& word) { return contains_ci(word, "plot"); });
    int64_t plot_guid = 0;
    // Or the first word is the plot's number in `!nodeinfo`'s list (`3` or `#3`): the layout's order, which
    // NodePlots::overview lists in too.
    if (plot_word == args.end() && !args.empty()) {
        const auto number =
            ChatCommandInvocation{std::vector<std::string>{args[0].substr(args[0].rfind('#', 0) == 0 ? 1 : 0)}}.number(0);
        if (number && *number >= 1 && *number <= plot_guids.size()) {
            plot_word = args.begin();
            plot_guid = plot_guids[*number - 1];
        } else if (number) {
            return plots_.refuse(fmt::format("!plot: no plot {} at this node/level ({} plots, !nodeinfo lists them)",
                                             args[0], plot_guids.size()));
        }
    }
    if (plot_word == args.end())
        return plots_.refuse("!plot: no plot named (a plot's own name always contains \"plot\", or its # from !nodeinfo)");
    for (const auto guid : plot_guids) {
        if (plot_guid) break;
        const auto* plot_record = layouts_.plot(guid);
        if (plot_record && lower(plot_record->name) == lower(*plot_word)) { plot_guid = guid; break; }
    }
    if (!plot_guid) return plots_.refuse("!plot: no plot named \"" + *plot_word + "\" at this node/level");

    std::vector<std::string> rest;
    for (auto it = args.begin(); it != args.end(); ++it)
        if (it != plot_word) rest.push_back(*it);
    const auto current = plots_.state(node, plot_guid);

    if (rest.empty()) {
        const auto text = fmt::format(
            "[Plots] {:#x}/{:#x}: building {:#x} state {}, xstate {} xid {:#x} xend {}, {} purchased rank(s)", node,
            plot_guid, current.building, current.state, current.expansion_state, current.expansion,
            current.expansion_phase_end, current.purchased.size());
        return {false, text + crate_summary(current)};
    }

    if (lower(rest[0]) == "contribute") {
        // <plot> contribute <item> [n]: one delivery through NodePlots::contribute, the same path the crate
        // interaction takes. <item> is a hex guid (0x...) or the 1-based number from the crate list of the show line.
        if (rest.size() < 2) return plots_.refuse("!plot: contribute needs an item, e.g. !plot Plot_52_Service contribute 1 33");
        const auto cost = plots_.active_crate_cost(current);
        int64_t item = 0;
        if (rest[1].rfind("0x", 0) == 0) {
            try { item = static_cast<int64_t>(std::stoull(rest[1], nullptr, 16)); } catch (const std::exception&) {}
        } else if (const auto n = ChatCommandInvocation{rest}.number(1); n && *n >= 1 && cost && *n <= cost->items.size()) {
            item = cost->items[*n - 1].first;
        }
        if (!item) return plots_.refuse("!plot: contribute: no such item \"" + rest[1] + "\"");
        int32_t count = 1;
        if (rest.size() > 2) {
            const auto n = ChatCommandInvocation{rest}.number(2);
            if (!n || *n < 1) return plots_.refuse("!plot: contribute: the count must be a number >= 1");
            count = static_cast<int32_t>(*n);
        }
        const auto result = plots_.contribute(node, plot_guid, item, count);
        NodePlots::Outcome outcome{result.accepted, result.text};
        if (result.accepted) outcome.fed = NodePlots::Outcome::Fed{node, plot_guid, current.building, item};
        return outcome;
    }

    if (lower(rest[0]) == "empty") {
        std::string error;
        if (!plots_.commit(node, plot_guid, nullptr, error)) return plots_.refuse("!plot: could not save: " + error);
        const auto text = fmt::format("[Plots] {:#x}/{:#x}: back to its design default", node, plot_guid);
        spdlog::info(text);
        plots_.notify_changed(node);
        return {true, text};
    }

    if (lower(rest[0]) == "exp") {
        std::vector<std::string> words(rest.begin() + 1, rest.end());
        uint8_t state = 0;  // default: finished
        if (const auto parsed = trailing_state(words, expansion_state::kMax)) state = *parsed;
        if (words.empty()) return plots_.refuse("!plot: no expansion named");
        const auto expansion_name = ChatCommandInvocation{words}.join();
        const auto expansion_guid = find_expansion_by_name(expansion_name);
        if (!expansion_guid) return plots_.refuse("!plot: no expansion named \"" + expansion_name + "\"");

        NodePlotState next = current;  // building/state untouched; purchased only gains the rank below
        next.expansion_contribution.clear();  // a new project state starts its crate count over
        // The rank 749 pushes into `purchased` (NodePlots::purchase_expansion), once: the one the plot's building's
        // own expansion tree unlocks this expansion with. PlotPopulationCatalog::spawns and runtime_state_of read
        // `purchased`, not `xid`, so without it a GM-finished expansion stood none of its own stations (no T4/T5
        // bench without the client's purchase). An expansion of another building's tree records nothing.
        const auto rank = expansion_rank(current.building, expansion_guid);
        if (rank && std::find(next.purchased.begin(), next.purchased.end(), rank) == next.purchased.end())
            next.purchased.push_back(rank);
        if (state == 0) {
            // "finished": the rank stays purchased, xid and xend become 0
            // (protocol notes's own grammar note).
            next.expansion_state = 0;
            next.expansion = 0;
            next.expansion_phase_end = 0;
        } else {
            const auto* expansion_record = layouts_.expansion(expansion_guid);
            next.expansion_state = state;
            next.expansion = expansion_guid;
            next.expansion_phase_end = now + plots_.phase_seconds(expansion_record ? expansion_record->player_construction_ms : 0);
        }
        std::string error;
        if (!plots_.commit(node, plot_guid, &next, error)) return plots_.refuse("!plot: could not save: " + error);
        auto text = fmt::format("[Plots] {:#x}/{:#x}: expansion {:#x}, xstate {}, xend {}", node, plot_guid,
                                expansion_guid, next.expansion_state, next.expansion_phase_end);
        text += rank ? fmt::format(", rank {:#x} purchased", rank)
                     : std::string(", not on this building's expansion tree: no rank purchased, none of its stations stand");
        spdlog::info(text);
        plots_.notify_changed(node);
        return {true, text};
    }

    // <plot> [<building…>] [0-7|operational|construction]: the building form, default state 2. With no building the
    // plot keeps its own, as `!nodebuild` does (Keith's retest 2026-10-10 typed "!nodeplot 10 operational").
    std::vector<std::string> words = rest;
    uint8_t state = building_state::kOperational;
    if (const auto parsed = trailing_state(words, building_state::kMax)) state = *parsed;
    else if (const auto named = state_word(words.back())) { state = *named; words.pop_back(); }
    int64_t building_guid = 0;
    if (words.empty()) {
        building_guid = kept_building(plot_guid, current.building);
        if (!building_guid) return plots_.refuse("!plot: this plot offers no building");
    } else {
        const auto building_name = ChatCommandInvocation{words}.join();
        building_guid = find_building_on_plot(plot_guid, building_name);
        if (!building_guid) return plots_.refuse("!plot: no building named \"" + building_name + "\" on this plot");
    }
    const auto next = with_building(current, building_guid, state, now);

    std::string error;
    if (!plots_.commit(node, plot_guid, &next, error)) return plots_.refuse("!plot: could not save: " + error);
    const auto text = fmt::format("[Plots] {:#x}/{:#x}: building {:#x}, state {}, bte {}", node, plot_guid,
                                  building_guid, state, next.building_phase_end);
    spdlog::info(text);
    plots_.notify_changed(node);
    return {true, text};
}

NodePlotState NodePlotCommands::with_building(const NodePlotState& current, int64_t building, uint8_t state,
                                              int64_t now) const {
    const auto* building_record = layouts_.building(building);
    const bool same_building = building == current.building;
    NodePlotState next;
    next.building = building;
    next.state = state;
    if (state == building_state::kUnderConstruction)
        next.building_phase_end = now + plots_.phase_seconds(building_record ? building_record->construction_ms : 0);
    else if (state == building_state::kDemolition)
        next.building_phase_end = now + plots_.phase_seconds(building_record ? building_record->demolition_ms : 0);
    else next.building_phase_end = same_building ? current.building_phase_end : 0;
    if (same_building) {
        next.purchased = current.purchased;
        next.expansion_state = current.expansion_state;
        next.expansion = current.expansion;
        next.expansion_phase_end = current.expansion_phase_end;
    }
    return next;
}

NodePlots::Outcome NodePlotCommands::build_command(int64_t node, uint8_t level, const std::string& form, int64_t now) {
    if (plots_.unavailable()) return plots_.refuse("plot state unavailable");
    const auto* node_record = catalog_.record(node);
    if (!node_record) return plots_.refuse("!nodebuild: no such node");
    level = layouts_.placed_level(*node_record, level);
    const auto word = lower(form.empty() ? "operational" : form);
    if (!state_word(word) && word != "empty" && word != "stations")
        return plots_.refuse("!nodebuild: \"" + form + "\" is not operational, construction, empty or stations");
    const auto plot_guids = layouts_.plots(*node_record, level);
    if (plot_guids.empty())
        return plots_.refuse(fmt::format("!nodebuild: {} places no plot at level {}; raise it first, e.g. !nodelevel {} 3",
                                         node_record->label(), level, node_record->label()));
    if (word == "stations") return build_stations(*node_record, level, plot_guids, now);

    // `empty`: every stored row deleted, as `!plot <plot> empty` deletes one -- the plots without a row already are.
    // Otherwise each plot keeps its building when the plot offers it, else takes the first the plot offers, at the
    // state asked, through `with_building` (the rule `!plot`'s building form follows); a plot that offers none stays.
    const auto stored = plots_.runtime_states(node);
    const uint8_t state = state_word(word).value_or(building_state::kOperational);
    int changed = 0, unchanged = 0, no_building = 0;
    std::string error;
    for (const auto plot_guid : plot_guids) {
        if (word == "empty") {
            if (!stored.count(plot_guid)) { ++unchanged; continue; }
            if (!plots_.commit(node, plot_guid, nullptr, error)) break;
            ++changed;
            continue;
        }
        const auto current = plots_.state(node, plot_guid);
        const auto building = kept_building(plot_guid, current.building);
        if (!building) { ++no_building; continue; }
        if (building == current.building && current.state == state) { ++unchanged; continue; }
        const auto next = with_building(current, building, state, now);
        if (!plots_.commit(node, plot_guid, &next, error)) break;
        ++changed;
    }
    // One reopen for the whole node, after every row is in: the view rebuilds once, not once per plot.
    if (changed) plots_.notify_changed(node);
    auto text = fmt::format("[Plots] {} level {}: {} plot(s) {}: {} changed, {} already so", node_record->label(), level,
                            plot_guids.size(), word, changed, unchanged);
    if (no_building) text += fmt::format(", {} offer no building", no_building);
    if (!error.empty()) text += "; stopped, could not save: " + error;
    spdlog::info(text);
    NodePlots::Outcome out{changed > 0, text};
    out.refused = !error.empty();  // stopped part way: the dev API answers "failed", the rows before it stay
    return out;
}

// The retail way a node gets its Journeyman benches is a mayor's 751 on a service plot: each Artisan building stands its
// T3 crafting/processing stations while Operational (PlotPopulationCatalog::spawns, docs/plot-actors.md "RE finding
// A"). This is that end state for every Artisan building at once, through the same `with_building` and commit the
// building form takes: only plots with an empty building (the ones 751 builds on) are looked at, a plot keeps any
// building it holds, and a missing Artisan building goes on the first such plot still at its empty building. Where
// they do not all fit (a Village: six service plots, eight buildings), the ones whose benches list the node's own
// biome's gear go first: at a Jundark Village the Laboratory's Arcane Engineering bench, the six Shadowfang
// grimoires, foci and wands, takes Plot_18 from the Agricultural Supply.
NodePlots::Outcome NodePlotCommands::build_stations(const aoc::world::CityNodeRecord& node_record, uint8_t level,
                                                    const std::vector<int64_t>& plot_guids, int64_t now) {
    const auto node = node_record.guid;
    const auto artisan = [this](int64_t building) {
        const auto* record = layouts_.building(building);
        return record && record->service_building_type == aoc::world::NodeLayoutCatalog::BuildingRecord::kArtisan;
    };
    std::vector<int64_t> wanted;      // every Artisan building the plots offer, in the order they offer them
    std::vector<int64_t> free_plots;  // plots still at their empty building
    std::set<int64_t> standing;
    int changed = 0, unchanged = 0;
    std::string error;
    for (const auto plot_guid : plot_guids) {
        const auto* plot_record = layouts_.plot(plot_guid);
        if (!plot_record || !plot_record->empty_building) continue;  // a fixed plot (Marketplace, Mayoral Hall)
        for (const auto building : plot_record->buildings)
            if (artisan(building) && std::find(wanted.begin(), wanted.end(), building) == wanted.end())
                wanted.push_back(building);
        if (!error.empty()) continue;
        const auto current = plots_.state(node, plot_guid);
        if (current.building == *plot_record->empty_building) {
            free_plots.push_back(plot_guid);
            continue;
        }
        if (!artisan(current.building)) continue;  // a Factory, a Memorial Site, a Construction House: kept as it is
        standing.insert(current.building);
        if (current.state == building_state::kOperational) {
            ++unchanged;
            continue;
        }
        const auto next = with_building(current, current.building, building_state::kOperational, now);
        if (plots_.commit(node, plot_guid, &next, error)) ++changed;
    }
    const auto offers = [this](int64_t plot, int64_t building) {
        const auto& offered = layouts_.plot(plot)->buildings;
        return std::find(offered.begin(), offered.end(), building) != offered.end();
    };
    std::vector<std::pair<int64_t, int64_t>> placed;  // building, plot
    std::vector<int64_t> unplaced;
    for (const auto building : wanted) {
        if (standing.count(building)) continue;
        const auto plot = std::find_if(free_plots.begin(), free_plots.end(),
                                       [&](int64_t guid) { return offers(guid, building); });
        if (plot == free_plots.end()) {
            unplaced.push_back(building);
            continue;
        }
        placed.emplace_back(building, *plot);
        free_plots.erase(plot);
    }
    // Too few free plots for every missing one: the node's own biome's gear first. A building left out whose benches
    // list recipes gated on the node's biome (NodeLayoutCatalog::lists_biome_recipes) takes the plot of one placed
    // whose benches list none: one that lists no biome's gear anywhere (the Agricultural Supply, the Cookhouse) before
    // one that lists another biome's (the Textile Mill in the Tropics), the last placed of those, so the rest keep
    // `wanted`'s order.
    const auto biome = unplaced.empty() ? std::nullopt : layouts_.biome(node);
    if (biome) {
        const auto own = [&](int64_t building) { return layouts_.lists_biome_recipes(building, *biome); };
        for (auto& building : unplaced) {
            if (!own(building)) continue;
            auto taken = placed.rend();
            for (const bool any_gear : {false, true}) {
                taken = std::find_if(placed.rbegin(), placed.rend(), [&](const std::pair<int64_t, int64_t>& p) {
                    return !own(p.first) && layouts_.lists_biome_recipes(p.first) == any_gear &&
                           offers(p.second, building);
                });
                if (taken != placed.rend()) break;
            }
            if (taken != placed.rend()) std::swap(taken->first, building);
        }
        const auto order = [&](int64_t building) { return std::find(wanted.begin(), wanted.end(), building); };
        std::sort(unplaced.begin(), unplaced.end(), [&](int64_t a, int64_t b) { return order(a) < order(b); });
    }
    for (const auto& [building, plot] : placed) {
        if (!error.empty()) break;
        const auto next = with_building(plots_.state(node, plot), building, building_state::kOperational, now);
        if (!plots_.commit(node, plot, &next, error)) break;
        ++changed;
    }
    // After a failed save nothing more was placed, and the first loop may have stopped before it saw every free plot:
    // no building is named as having none.
    std::string left;
    for (const auto building : unplaced) {
        if (!error.empty()) break;
        const auto* record = layouts_.building(building);
        left += (left.empty() ? "" : ", ") + (record->display_name.empty() ? record->name : record->display_name);
    }
    // One reopen for the whole node, after every row is in, as the other forms.
    if (changed) plots_.notify_changed(node);
    auto text = fmt::format("[Plots] {} level {}: stations: {} Artisan building(s): {} changed, {} already so",
                            node_record.label(), level, wanted.size(), changed, unchanged);
    if (!left.empty())
        text += ", no free plot for " + left + " (!nodeinfo lists the plots; !nodeplot <node> #<n> empty frees one)";
    if (!error.empty()) text += "; stopped, could not save: " + error;
    spdlog::info(text);
    NodePlots::Outcome out{changed > 0, text};
    out.refused = !error.empty();
    return out;
}

NodePlots::Outcome NodePlotCommands::gold_command(int64_t node, const std::string& gold_word, const std::string& actor) {
    // A whole number, as `!givegold` reads it: from_chars takes the minus sign and no plus, and rejects trailing text.
    int64_t gold = 0;
    const auto parsed = std::from_chars(gold_word.data(), gold_word.data() + gold_word.size(), gold);
    // Copper per gold: docs/player-wallet.md ("1 gold = 100 silver = 10 000 copper"), WarehouseCatalog::kCopperPerGold.
    // The treasury is an int64 (NodePlots::kMaxCopper), so no more gold than that holds is meaningful.
    constexpr int64_t kCopperPerGold = aoc::world::WarehouseCatalog::kCopperPerGold;
    constexpr int64_t kMostGold = NodePlots::kMaxCopper / kCopperPerGold;
    if (gold_word.empty() || parsed.ec != std::errc{} || parsed.ptr != gold_word.data() + gold_word.size() || gold == 0 ||
        gold > kMostGold || gold < -kMostGold)
        return plots_.refuse("!nodegold: needs a whole, non-zero number of gold, e.g. !nodegold Joeva 50 or !nodegold Joeva -5");
    // A debit is one price, which the store bounds as an int32 (kNodeCopperDebitLimit); a credit is bounded by the int64 treasury above.
    constexpr int64_t kMostDebitGold = aoc::world::kNodeCopperDebitLimit / kCopperPerGold;
    if (gold < -kMostDebitGold)
        return plots_.refuse(fmt::format("!nodegold: a debit takes at most {} gold at a time", kMostDebitGold));
    const auto before = plots_.current_inventory(node).copper;
    std::string error;
    if (!plots_.adjust_copper(node, gold * kCopperPerGold, actor, error)) return plots_.refuse("!nodegold: " + error);
    const auto after = plots_.current_inventory(node).copper;
    auto text = fmt::format("[Inventory] {:#x}: copper {} -> {}", node, before, after);
    if (gold > 0 && after - before < gold * kCopperPerGold) text += " (the treasury is full: less than asked was added)";
    return {true, text};  // the command logs it with the GM's name ([GM] ... !nodegold, node_commands.inl)
}

NodePlots::Outcome NodePlotCommands::inventory_command(int64_t node, uint8_t level, const std::vector<std::string>& args, const std::string& actor) {
    if (plots_.unavailable()) return plots_.refuse("plot state unavailable");
    const auto* node_record = catalog_.record(node);
    if (!node_record) return plots_.refuse("!nodeinv: not a mayor of any known node");
    level = layouts_.placed_level(*node_record, level);
    const auto inventory = plots_.current_inventory(node);

    if (args.empty() || lower(args[0]) == "show") {
        std::string text = fmt::format("[Inventory] {:#x}: copper {}", node, inventory.copper);
        for (const auto& [item, quantity] : inventory.items) text += fmt::format(", {:#x}={}", item, quantity);
        return {false, text};
    }

    // A throwaway ChatCommandInvocation, the same reuse `trailing_state`
    // above makes: overflow-safe number() (<= 9 digits) rather than a
    // second, unguarded parse.
    const ChatCommandInvocation invocation{args};

    if (lower(args[0]) == "fund") {
        // Raise copper and every item to the per-key maximum over every
        // building offered at node/level -- never lowers an existing higher
        // value, since each key starts from what `inventory` already holds.
        NodeInventory funded = inventory;
        for (const auto plot_guid : layouts_.plots(*node_record, level)) {
            const auto* plot_record = layouts_.plot(plot_guid);
            if (!plot_record) continue;
            for (const auto building_guid : plot_record->buildings) {
                const auto* building = layouts_.building(building_guid);
                const auto* cost = building && building->node_construction_cost
                                        ? layouts_.resource_cost(*building->node_construction_cost) : nullptr;
                if (!cost) continue;
                funded.copper = std::max(funded.copper, static_cast<int64_t>(cost->copper));
                for (const auto& [item, quantity] : cost->items) {
                    auto& held = funded.items[item];  // 0 if this is the first mention
                    held = std::max(held, quantity);
                }
            }
        }
        std::string error;
        if (!plots_.commit_inventory(node, funded, actor, error)) return plots_.refuse("!nodeinv: could not save: " + error);
        const auto text = fmt::format("[Inventory] {:#x}: funded, copper {}", node, funded.copper);
        spdlog::info(text);
        return {true, text};
    }

    if (lower(args[0]) == "copper") {
        const auto value = invocation.number(1);
        if (!value) return plots_.refuse("!nodeinv: copper needs a number, e.g. !nodeinv copper 500000");
        NodeInventory next = inventory;
        next.copper = *value;
        std::string error;
        if (!plots_.commit_inventory(node, next, actor, error)) return plots_.refuse("!nodeinv: could not save: " + error);
        const auto text = fmt::format("[Inventory] {:#x}: copper {}", node, next.copper);
        spdlog::info(text);
        return {true, text};
    }

    // [commodity] <commodity…> <n>: the last word is the quantity, every word before it the commodity (find_commodity_by_name),
    // case-insensitive; 0 erases the item. "commodity" is the word !help shows; it may be typed or left out.
    std::vector<std::string> words = args;
    if (lower(words.front()) == "commodity") words.erase(words.begin());
    constexpr auto kExample = "e.g. !nodeinv Bricks 600, !nodeinv Materials_T1 600 or !nodeinv 0x5429e4345e5500fe 600";
    if (words.size() < 2)
        return plots_.refuse(fmt::format("!nodeinv: needs a commodity and a quantity, {}", kExample));
    const auto quantity_word = words.back();
    words.pop_back();
    auto name = ChatCommandInvocation{words}.join();
    // ChatCommandTable::split already drops double quotes ("Bricks" arrives as Bricks); it keeps single quotes, so a
    // name typed as 'Bricks' is unwrapped here.
    if (name.size() >= 2 && name.front() == '\'' && name.back() == '\'') name = name.substr(1, name.size() - 2);
    const auto commodity_guid = find_commodity_by_name(name);
    if (!commodity_guid) return plots_.refuse(fmt::format("!nodeinv: no commodity named \"{}\", {}", name, kExample));
    const auto value = ChatCommandInvocation{std::vector<std::string>{quantity_word}}.number(0);
    if (!value)
        return plots_.refuse(fmt::format("!nodeinv: \"{}\" is not a quantity (a whole number, at most 9 digits), {}",
                                         quantity_word, kExample));
    const auto& def = layouts_.commodity_defs().at(commodity_guid);
    if (!def.produced_item) return plots_.refuse("!nodeinv: \"" + name + "\" produces no item");
    NodeInventory next = inventory;
    if (*value == 0) next.items.erase(*def.produced_item);
    else next.items[*def.produced_item] = static_cast<int32_t>(*value);
    std::string error;
    if (!plots_.commit_inventory(node, next, actor, error)) return plots_.refuse("!nodeinv: could not save: " + error);
    const auto text = fmt::format("[Inventory] {:#x}: {} ({:#x}) -> {}", node, def.name, *def.produced_item, *value);
    spdlog::info(text);
    return {true, text};
}

}  // namespace aoc::net
