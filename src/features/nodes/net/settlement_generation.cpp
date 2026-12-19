#include "features/nodes/net/settlement_generation.h"
#include "features/live_rates/data/live_rates.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace aoc::world {

namespace {

constexpr int32_t kNoCap = std::numeric_limits<int32_t>::max();

int32_t add_clamped(int32_t held, int64_t more) { return static_cast<int32_t>(std::min<int64_t>(int64_t{held} + more, kNoCap)); }

}  // namespace

SettlementGeneration::SettlementGeneration(const BuildingNodeModCatalog& catalog,
                                           const std::map<int64_t, NodeLayoutCatalog::CommodityDef>& defs, double period_seconds,
                                           int32_t cap, Hooks hooks)
    : catalog_(catalog), defs_(defs), period_(period_seconds), cap_(cap > 0 ? cap : kNoCap), hooks_(std::move(hooks)) {}

int64_t SettlementGeneration::slot_of(double now) const { return static_cast<int64_t>(std::floor(now / period_)); }

std::map<int64_t, int32_t> SettlementGeneration::items_of(const std::vector<uint64_t>& mods) const {
    std::map<int64_t, int32_t> out;
    for (const auto id : mods) {
        const auto* mod = catalog_.mod(id);
        if (!mod) continue;
        for (const auto& gift : mod->commodities) {
            const auto it = defs_.find(static_cast<int64_t>(gift.commodity_def));
            if (it == defs_.end() || !it->second.produced_item || gift.quantity <= 0) continue;
            auto& slot = out[*it->second.produced_item];
            slot = add_clamped(slot, gift.quantity);
        }
    }
    return out;
}

// The same walk as world::standing_mods: an Operational building's own mods, then each finished expansion's.
std::vector<SettlementGeneration::Source> SettlementGeneration::sources(const std::vector<SettlementPlot>& plots) const {
    std::vector<Source> out;
    for (const auto& plot : plots) {
        if (plot.state != kSettlementBuildingOperational || !plot.building) continue;
        if (auto gives = items_of(catalog_.building_mods(plot.building)); !gives.empty())
            out.push_back({plot.building, 0, std::move(gives)});
        for (const auto expansion : plot.expansions)
            if (auto gives = items_of(catalog_.expansion_mods(expansion)); !gives.empty())
                out.push_back({plot.building, expansion, std::move(gives)});
    }
    return out;
}

std::map<int64_t, int32_t> SettlementGeneration::gifts(const std::vector<SettlementPlot>& plots) const {
    std::map<int64_t, int32_t> out;
    const double mult = aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementGeneration);
    const bool scale = std::isfinite(mult) && mult > 0.0 && mult != 1.0;
    for (const auto& source : sources(plots))
        for (const auto& [item, quantity] : source.gives) {
            const int64_t effective = scale && quantity > 0
                                          ? (std::max<int64_t>)(1, std::llround(static_cast<double>(quantity) * mult))
                                          : int64_t{quantity};
            out[item] = add_clamped(out[item], effective);
        }
    return out;
}

SettlementGeneration::Payout SettlementGeneration::pay(int64_t node, std::string_view why) {
    Payout payout;
    payout.node = node;
    payout.due = gifts(hooks_.plots(node));
    if (payout.due.empty()) return payout;
    if (!hooks_.add) payout.error = "no stockpile store";
    else if (hooks_.add(node, payout.due, cap_, payout.added, payout.error)) payout.stored = true;
    if (!payout.stored) {
        payout.added.clear();
        spdlog::warn("[SettlementBoons] node {:#x} ({}): the stockpile could not take its generation: {}", static_cast<uint64_t>(node),
                     why, payout.error);
        return payout;
    }
    spdlog::info("[SettlementBoons] node {:#x} ({}): {}", static_cast<uint64_t>(node), why, payout_text(payout));
    if (hooks_.paid) hooks_.paid(node);
    return payout;
}

void SettlementGeneration::tick() {
    if (period_ <= 0) return;
    const double now = hooks_.now_seconds();
    const auto slot = slot_of(now);
    if (!slot_) {
        // The multiple at or before the start counts as paid: the run before a restart paid it, or the server was down then.
        slot_ = slot;
        spdlog::info("[SettlementBoons] Node Resource Generation every {} s on the clock's multiples: the next at {}", period_,
                     clock_text(next_due(now)));
        return;
    }
    if (slot <= *slot_) return;  // not yet, or the clock stepped back: nothing until it passes the multiple last paid
    if (slot > *slot_ + 1)
        spdlog::warn("[SettlementBoons] {} generation(s) passed while the loop did not tick (a stall or a clock step): one is paid",
                     slot - *slot_ - 1);
    slot_ = slot;
    last_run_ = slot;
    ++generations_;
    const auto why = fmt::format("generation {} at {}", generations_, clock_text(static_cast<double>(slot) * period_));
    size_t paid = 0, refused = 0;
    for (const auto node : hooks_.nodes()) {
        const auto payout = pay(node, why);
        if (payout.stored) ++paid;
        else if (!payout.due.empty()) ++refused;
    }
    spdlog::info("[SettlementBoons] {}: {} node(s) paid{}{}", why, paid, refused ? fmt::format(", {} refused", refused) : "",
                 paid || refused ? "" : " (no node holds an Operational building that generates)");
}

double SettlementGeneration::next_due(double now) const {
    if (period_ <= 0) return 0;
    return static_cast<double>(slot_of(now) + 1) * period_;
}

std::optional<double> SettlementGeneration::last_generation() const {
    if (!last_run_) return std::nullopt;
    return static_cast<double>(*last_run_) * period_;
}

std::string SettlementGeneration::clock_text(double unix_seconds) {
    const auto whole = static_cast<int64_t>(std::floor(unix_seconds));
    const auto day = (whole % 86400 + 86400) % 86400;
    return fmt::format("{:02}:{:02}:{:02} UTC", day / 3600, day % 3600 / 60, day % 60);
}

std::string SettlementGeneration::item_label(int64_t item) const {
    if (hooks_.item_name)
        if (auto name = hooks_.item_name(item); !name.empty()) return name;
    const NodeLayoutCatalog::CommodityDef* found = nullptr;
    for (const auto& [guid, def] : defs_)
        if (def.produced_item == item && (!found || found->name.starts_with("Test_"))) found = &def;
    return found ? found->name : fmt::format("{:#x}", static_cast<uint64_t>(item));
}

std::string SettlementGeneration::record_label(uint64_t record) const {
    if (hooks_.record_name)
        if (auto name = hooks_.record_name(record); !name.empty()) return name;
    return fmt::format("{:#x}", record);
}

std::string SettlementGeneration::payout_text(const Payout& payout) const {
    if (payout.due.empty()) return "nothing stands that generates";
    if (!payout.stored) return "not stored: " + payout.error;
    std::string out;
    for (const auto& [item, quantity] : payout.due) {
        const auto it = payout.added.find(item);
        const auto added = it == payout.added.end() ? NodeStockAdded{} : it->second;
        if (!out.empty()) out += ", ";
        if (added.taken == quantity) out += fmt::format("+{} {} ({} held)", quantity, item_label(item), added.held);
        else out += fmt::format("+{} of {} {} ({} held: the cap is {})", added.taken, quantity, item_label(item), added.held, cap_);
    }
    return out;
}

std::string SettlementGeneration::schedule_text(double now) const {
    if (period_ <= 0) return "Node Resource Generation is off (config/nodes.json building_resource_seconds 0)";
    const auto next = next_due(now);
    const auto wait = std::max<int64_t>(0, static_cast<int64_t>(std::ceil(next - now)));
    auto text = fmt::format("Node Resource Generation: every {} s, on the clock's multiples; the next at {}, in {} min {} s", period_,
                            clock_text(next), wait / 60, wait % 60);
    if (const auto last = last_generation())
        text += fmt::format("; {} since the server started, the last at {}", generations_, clock_text(*last));
    else
        text += "; none yet since the server started";
    text += cap_ == kNoCap ? "; no cap" : fmt::format("; a stockpile fills to {} of one item at most", cap_);
    return text;
}

std::string SettlementGeneration::node_text(int64_t node, const std::string& label, const std::map<int64_t, int32_t>& held) const {
    const auto found = sources(hooks_.plots(node));
    if (found.empty())
        return label + ": nothing stands that generates (an Operational Factory or Farm, or a Construction House with EXP_0A)";
    // Alike sources once each, with their count: "3x Factory (+1 Standard Weapons, ...)".
    std::vector<std::pair<const Source*, int>> grouped;
    for (const auto& source : found) {
        auto same = std::find_if(grouped.begin(), grouped.end(), [&](const auto& g) {
            return g.first->building == source.building && g.first->expansion == source.expansion;
        });
        if (same == grouped.end()) grouped.emplace_back(&source, 1);
        else ++same->second;
    }
    const auto list = [&](const std::map<int64_t, int32_t>& gives) {
        std::string out;
        for (const auto& [item, quantity] : gives) out += fmt::format("{}+{} {}", out.empty() ? "" : ", ", quantity, item_label(item));
        return out;
    };
    std::string text = label + ":";
    for (const auto& [source, count] : grouped) {
        const auto name = source->expansion ? record_label(source->building) + " " + record_label(source->expansion)
                                            : record_label(source->building);
        text += fmt::format(" {}{} ({}{});", count > 1 ? fmt::format("{}x ", count) : "", name, list(source->gives),
                            count > 1 ? " each" : "");
    }
    const auto due = gifts(hooks_.plots(node));
    const double gen_mult = aoc::live_rates::dynamic_factor(aoc::live_rates::DynamicRate::SettlementGeneration);
    if (std::isfinite(gen_mult) && gen_mult > 0.0 && gen_mult != 1.0)
        text += fmt::format(" each generation (x{:.2f} dynamic) {}; held now", gen_mult, list(due));
    else
        text += " each generation " + list(due) + "; held now";
    bool first = true;
    for (const auto& [item, quantity] : due) {
        const auto it = held.find(item);
        text += fmt::format("{} {} {}", first ? "" : ",", it == held.end() ? 0 : it->second, item_label(item));
        first = false;
    }
    return text;
}

}  // namespace aoc::world
