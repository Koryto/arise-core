#include "features/nodes/net/node_level_service.h"

#include "protocol/emit/actor_content_block.h"
#include "features/nodes/data/node_experience.h"
#include "features/nodes/wire/node_summary_codec.h"
#include "features/nodes/wire/node_table_codec.h"
#include "features/nodes/wire/siege_summary_codec.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <iterator>
#include <map>
#include <tuple>
#include <utility>

namespace aoc::net::world_state {

void NodeLevelService::send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    const auto node_keys = sink_.city_nodes().keys_on_map(kMap);
    if (node_keys.empty()) {
        spdlog::info("[GameState] nodes=0 (no city-nodes.json)");
        return;
    }
    // Once per entry: while the database cannot answer, every loaded() call
    // asks it again, and each ask can wait out a connect timeout with
    // client_mu_ held. Without it this entry gets an all-Wilderness table,
    // built for it alone, rather than failing the connection -- the same
    // fallback character_states_.login()'s own try/catch takes.
    std::string why;
    const NodeLevels* table = loaded(why);
    std::optional<NodeLevels> wilderness;
    if (!table) {
        spdlog::warn("[GameState] Node levels unavailable ({}); this entry starts all-Wilderness "
                     "and takes no node changes, the next one retries the database", why);
        table = &wilderness.emplace(sink_.city_nodes(), kMap, std::map<int64_t, uint8_t>{},
                                    std::map<int64_t, aoc::world::NodeMayor>{}, std::map<int64_t, uint32_t>{},
                                    std::map<int64_t, int64_t>{}, sink_.vehicle_deploy_radii());
    }
    size_t above_wilderness = 0;
    for (const auto key : node_keys) if (table->level(key) >= 1) ++above_wilderness;
    NodeFieldKeys sent;
    const auto node_block = field_block(table->initial_records(sent));
    if (sink_.send_game_state_blocks(cs, addr, client_key, node_block)) {
        // An all-Wilderness table is not the levels a change is built on: the
        // connection holds it, but stays out of the change chain -- keys at
        // zero -- until an entry sends it the stored levels.
        cs.node_keys = wilderness ? NodeFieldKeys{} : sent;
        spdlog::info("[GameState] nodes={} above_wilderness={}", node_keys.size(), above_wilderness);
    } else {
        // Nothing to build a change_records() on top of if the client never
        // got the initial table at all -- the same reset command() gives a
        // broken chain.
        cs.node_keys = {};
        spdlog::warn("[GameState] nodes={} node table send failed", node_keys.size());
    }
}

// The guard on a fall to Wilderness (node_level_service.h, `level`): its reply texts, in one place. A SERVER CHOICE, the user's
// decision of 2026-11-18 ("Refuse unless forced"); no source says what retail does with a market whose node falls. The guard asks only
// where a fall touches the listings (the market runs and returns closed markets), so each text says what `force` then does with them:
// the Marketplace mails every one back to its seller (docs/marketplace.md "When the Manager goes").
std::string NodeLevelService::listings_refusal(const std::string& node, size_t listings) {
    return node + " has " + std::to_string(listings) + (listings == 1 ? " marketplace listing" : " marketplace listings") +
           "; !nodelevel " + node + " 0 force takes them off the market and mails them back to their sellers";
}

std::string NodeLevelService::listings_uncounted_refusal(const std::string& node) {
    return "The marketplace listings at " + node + " cannot be counted now; nothing changed; !nodelevel " + node +
           " 0 force sets it anyway and takes any listings there off the market";
}

std::string NodeLevelService::listings_refusal_all(size_t nodes, size_t listings) {
    return std::to_string(nodes) + (nodes == 1 ? " node has " : " nodes have ") + std::to_string(listings) +
           (listings == 1 ? " marketplace listing" : " marketplace listings") +
           "; !nodelevel all 0 force takes them off the market and mails them back to their sellers";
}

std::string NodeLevelService::listings_uncounted_refusal_all() {
    return "The marketplace listings of a node cannot be counted now; nothing changed; "
           "!nodelevel all 0 force sets every node anyway and takes any listings there off the market";
}

std::string NodeLevelService::command(const ChatCommandInvocation& in) {
    if (in.empty()) return "Which node? e.g. !nodelevel Aven's End Town";
    // The level, if the last word is one -- a number, or one of ENodeLevel's
    // own names -- and the rest, joined, is the node name, so a multi-word
    // name like "Aven's End" still works with no level given. A number is
    // always a level, 004 as much as 4, so one past 6 is a typo ("!nodelevel
    // Joeva 7"), never part of a node name: answering "No node named ..."
    // would hide the actual mistake.
    size_t words = in.size();
    // `force`, in any case, as the last word after at least one other: the GM's say-so for a fall to Wilderness that the guard in
    // `level` would refuse. Taken off first, so the level is still the last word left; a lone `force` stays a node's name, as a lone
    // number does.
    bool force = false;
    if (words > 1 && aoc::world::fold_name(in.arguments[words - 1]) == "force") {
        force = true;
        --words;
    }
    std::optional<uint8_t> new_level;
    if (words > 1) {
        if (const auto number = in.number(words - 1)) {
            if (*number > 6)
                return "Level must be 0-6 or Wilderness/Crossroads/Encampment/"
                       "Village/Town/City/Metropolis";
            new_level = static_cast<uint8_t>(*number);
            --words;
        } else if (const auto named = NodeLevels::level_named(in.arguments[words - 1])) {
            new_level = named;
            --words;
        }
    }
    // "all" alone is every node -- unless a node of the map is named exactly that, which keeps its name. A fragment is
    // not a name: today "all" is one of three (Squall's End and the two Sandsquall harbours), which never named a node.
    if (words == 1 && aoc::world::fold_name(in.arguments[0]) == "all") {
        const auto match = sink_.city_nodes().matching(kMap, in.arguments[0]);
        const auto* first = match.found ? match.found : match.candidates.empty() ? nullptr : match.candidates.front();
        const bool named_all = first && (aoc::world::fold_name(first->name) == "all" || aoc::world::fold_name(first->node_name) == "all");
        if (!named_all) return all_command(new_level, force);
    }
    return level(in.join(0, words), new_level, force).text();
}

CommandAnswer NodeLevelService::level(const std::string& name, std::optional<uint8_t> new_level, bool force) {
    CommandAnswer out;
    if (new_level && *new_level > 6) {
        out.refuse("bad_params", "Level must be 0-6");
        return out;
    }
    const auto* found = find_node(name, out);
    if (!found) return out;
    const auto& node = *found;
    const auto label = node.label();

    // The levels as the store holds them, and the old level read from them,
    // before anything is saved: loaded for the first time after the save,
    // they would already hold the new level, and the change would read as
    // none (Town -> Town) and send no idx 28/29 add. Without them nothing is
    // read or changed: an all-Wilderness guess would answer wrong.
    std::string why;
    auto* levels = loaded(why);
    if (!levels)
        return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why + (new_level ? "; nothing changed" : ""));
    if (!new_level) {
        out.say(label + ": " + NodeLevels::level_name(levels->level(node.guid)) + sink_.settlement_note(node.guid));
        out.data = node_data(node, *levels);
        return out;
    }
    const auto old_level = levels->level(node.guid);
    // The guard on a fall to Wilderness (a SERVER CHOICE, the user's decision of 2026-11-18, "Refuse unless forced"): a node above
    // Wilderness set to 0 while marketplace listings stand there is refused with their count, before anything is saved or sent; a
    // store that cannot count them refuses too. `force` skips both the guard and the count. Only a fall asks: a level above 0, a
    // node already at Wilderness and the experience's and the minimum level's paths (which never lower a node) do not. The sink
    // counts only where the fall would touch the listings (market_listings_at); where it would not, it answers 0 and the level is set.
    if (*new_level == 0 && old_level > 0 && !force) {
        const auto listings = sink_.market_listings_at(node.guid);
        if (!listings) return CommandAnswer::refused("unavailable", listings_uncounted_refusal(label));
        if (*listings > 0) return CommandAnswer::refused(kListingsStand, listings_refusal(label, *listings));
    }
    std::string moved;
    try {
        moved = set_by_hand(*levels, node, *new_level);
    } catch (const std::exception& ex) {
        return CommandAnswer::refused("failed", "Could not save " + label + "'s level: " + std::string(ex.what()));
    }
    out.say(label + ": " + NodeLevels::level_name(old_level) + " -> " + NodeLevels::level_name(*new_level) + moved +
            sink_.settlement_note(node.guid));
    out.data = node_data(node, *levels);
    out.data["was"] = old_level;
    return out;
}

std::string NodeLevelService::set_by_hand(NodeLevels& levels, const aoc::world::CityNodeRecord& node, uint8_t new_level) {
    const auto old_level = levels.level(node.guid);
    // The database first: an unreachable one leaves nothing changed, the same
    // order !setlevel's own inbox write follows.
    store_.save(node.guid, new_level);
    // The experience goes with the level: clamped into the new level's span, so the next grant does not silently level
    // the node again. Store first, cache after, so the two never disagree; a store that cannot answer leaves it.
    std::string moved;
    const auto old_percent = levels.percent(node.guid);
    if (experience_) {
        const auto held = levels.experience(node.guid);
        const auto clamped = aoc::world::NodeExperience::clamp_to_level(new_level, held);
        if (clamped != held) {
            try {
                experience_->set(node.guid, clamped);
                levels.set_experience(node.guid, clamped);
                moved = "; experience " + std::to_string(held) + " -> " + std::to_string(clamped);
            } catch (const std::exception& ex) {
                spdlog::warn("[Nodes] {}'s experience could not be set to {} ({}); it stays {}", node.label(), clamped, ex.what(), held);
                moved = "; experience stays " + std::to_string(held) + " (could not be saved)";
            }
        }
    }
    apply_level(levels, node.guid, old_level, new_level);
    held_logged_.erase(node.guid);
    // The level is the same and its percent moved with the experience: a level change carries it, this does not.
    if (old_level == new_level && levels.percent(node.guid) != old_percent)
        send_to_holders([&](NodeFieldKeys& keys) { return levels.percent_records(node.guid, keys); });
    auto note = vassals_after_set(levels, node.guid, old_level, new_level);
    // A Town set lower opens the cap, a parent set higher opens its vassals: who waited at 100 percent goes up now.
    if (const auto up = advance_waiting(levels, node.guid); !up.empty()) note += "; up from 100 percent: " + named(levels, up);
    return moved + note;
}

NodeLevelService::BulkSet NodeLevelService::set_all(NodeLevels& levels, uint8_t level, bool only_below, bool harbours) {
    using aoc::world::NodeExperience;
    BulkSet out;
    const auto& catalog = sink_.city_nodes();
    const auto keys = catalog.keys_on_map(kMap);
    out.nodes = keys.size();
    for (const auto key : keys) {
        const auto* node = catalog.record(key);
        if (!node) continue;
        // A harbour (the nine and the Turquoise Sea Trading Post): design data details its Wilderness (level_details slot
        // 0), the level its layout is drawn for. Above Wilderness, normal harbours lose NS_Harbor_A_Setdressing_01 (their
        // pier, #1267) and Layout_Lawless_A_Harbor drops Plot_01_Harbor_Caravansary (its harbor dock icon, #1334). When
        // minimum_level_harbours is off, reset any harbour stored above Wilderness back to 0 so pre-73fecad9e DBs heal on start.
        if (!harbours && node->details_level(0)) {
            if (levels.level(key) > 0) {
                if (!out.stopped.empty()) continue;
                try {
                    set_by_hand(levels, *node, 0);
                    ++out.reset_harbours;
                } catch (const std::exception& ex) {
                    out.stopped = node->label() + " (" + ex.what() + ")";
                }
            } else {
                ++out.left;
            }
            continue;
        }
        const auto held = levels.level(key);
        // Nothing to set: at or above the minimum, or already at the level with its experience inside the level's span.
        const auto xp = levels.experience(key);
        if (only_below ? held >= level : held == level && (!experience_ || NodeExperience::clamp_to_level(level, xp) == xp)) {
            ++out.already;
            continue;
        }
        if (!out.stopped.empty()) continue;  // past a refused save: counted, not asked
        try {
            set_by_hand(levels, *node, level);
            ++out.changed;
        } catch (const std::exception& ex) {
            out.stopped = node->label() + " (" + ex.what() + ")";
        }
    }
    return out;
}

std::string NodeLevelService::all_command(std::optional<uint8_t> new_level, bool force) {
    std::string why;
    auto* levels = loaded(why);
    if (!levels) return "Node levels are unavailable: " + why + (new_level ? "; nothing changed" : "");
    const auto keys = sink_.city_nodes().keys_on_map(kMap);
    if (!new_level) {
        // Every level's count, highest first: "46 nodes: 5 Town, 9 Village, 32 Wilderness".
        std::map<uint8_t, size_t, std::greater<>> counted;
        for (const auto key : keys) ++counted[levels->level(key)];
        std::string out = std::to_string(keys.size()) + " nodes:";
        for (const auto& [level, count] : counted)
            out += (out.back() == ':' ? " " : ", ") + std::to_string(count) + " " + NodeLevels::level_name(level);
        return out;
    }
    // The guard of `level`, as a whole (the same SERVER CHOICE, 2026-11-18): `all 0` is a fall for every node above Wilderness, and
    // is refused before any node is set while listings stand at them, naming how many nodes and listings. A store that cannot count
    // refuses it at the first node it is asked about -- each further ask could wait out a connect timeout. `force` skips the count.
    if (*new_level == 0 && !force) {
        size_t holding = 0;
        size_t listings = 0;
        for (const auto key : keys) {
            if (levels->level(key) == 0) continue;
            const auto count = sink_.market_listings_at(key);
            if (!count) return listings_uncounted_refusal_all();
            if (*count == 0) continue;
            ++holding;
            listings += *count;
        }
        if (holding > 0) return listings_refusal_all(holding, listings);
    }
    // Every node, the harbours too: a game master's own choice, as one node's level is.
    const auto done = set_all(*levels, *new_level, /*only_below=*/false, /*harbours=*/true);
    const auto name = NodeLevels::level_name(*new_level);
    auto reply = "All " + std::to_string(done.nodes) + " nodes -> " + name + ": " + std::to_string(done.changed) + " set";
    if (!done.stopped.empty())
        return reply + "; stopped at " + done.stopped + ": it and the nodes after it are as they were";
    return reply + ", " + std::to_string(done.already) + " already " + name;
}

std::string NodeLevelService::raise_to_minimum(uint8_t minimum, bool harbours) {
    const auto prefix = "[Nodes] minimum level " + std::to_string(minimum) + ": ";
    if (minimum == 0) {
        spdlog::info("{}off, every node keeps its stored level", prefix);
        return prefix + "off, every node keeps its stored level";
    }
    if (minimum > 6) {
        spdlog::warn("{}not a level (0-6); every node keeps its stored level", prefix);
        return prefix + "not a level (0-6); every node keeps its stored level";
    }
    std::string why;
    auto* levels = loaded(why);
    if (!levels) {
        const auto line = prefix + "the node levels are unavailable (" + why + "); every node keeps its stored level";
        spdlog::warn("{}", line);
        return line;
    }
    const auto done = set_all(*levels, minimum, /*only_below=*/true, harbours);
    auto line = prefix + "raised " + std::to_string(done.changed) + " of " + std::to_string(done.nodes) + " nodes (to " +
                NodeLevels::level_name(minimum) + "; " + std::to_string(done.already) + " already at or above it";
    if (done.left) line += "; " + std::to_string(done.left) + " harbours left as stored";
    if (done.reset_harbours)
        line += "; " + std::to_string(done.reset_harbours) +
                (done.reset_harbours == 1 ? " harbour reset to Wilderness" : " harbours reset to Wilderness");
    if (!done.stopped.empty()) {
        line += "; stopped at " + done.stopped + ": it and the nodes after it keep their stored levels)";
        spdlog::warn("{}", line);
        return line;
    }
    line += ")";
    spdlog::info("{}", line);
    return line;
}

const aoc::world::CityNodeRecord* NodeLevelService::find_node(const std::string& name, CommandAnswer& out) {
    const auto match = sink_.city_nodes().matching(kMap, name);
    if (match.found) return match.found;
    if (match.candidates.empty()) {
        out.refuse("not_found", "No node named \"" + name + "\"");
        return nullptr;
    }
    // Refused, the way !goto refuses a fragment several shrines share,
    // with the names to choose from.
    constexpr size_t kShown = 8;
    std::string names;
    for (size_t i = 0; i < std::min(kShown, match.candidates.size()); ++i)
        names += (i ? ", " : "") + match.candidates[i]->label();
    if (match.candidates.size() > kShown)
        names += " and " + std::to_string(match.candidates.size() - kShown) + " more";
    out.refuse("ambiguous", std::to_string(match.candidates.size()) + " nodes match \"" + name + "\": " + names);
    return nullptr;
}

nlohmann::json NodeLevelService::node_data(const aoc::world::CityNodeRecord& node, const NodeLevels& levels) {
    const auto level = levels.level(node.guid);
    return {{"node", node.label()},           {"guid", fmt::format("{:#x}", node.guid)},
            {"level", level},                 {"level_name", NodeLevels::level_name(level)},
            {"experience", levels.experience(node.guid)}, {"percent", levels.percent(node.guid)}};
}

void NodeLevelService::send_to_holders(const std::function<std::vector<NodeFieldRecord>(NodeFieldKeys&)>& records) {
    for (auto& connection : sink_.connections()) {
        auto& other = *connection.client;
        if (other.node_keys.table == 0) continue;
        const auto built = records(other.node_keys);
        if (built.empty()) continue;
        if (!sink_.send_game_state_blocks(other, other.addr, connection.client_key, field_block(built)))
            other.node_keys = {};
    }
}

void NodeLevelService::apply_level(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level) {
    levels.set(node, new_level);
    // Every connection that has seen the node table at all (node_keys.table != 0) gets its own change_records,
    // keyed off its own idx 26/28/29 state -- a send that fails zeroes that connection's keys (send_to_holders);
    // any fragments already kept from the failed send may still be resent by the usual reliable-resend path,
    // which does not touch node_keys either way.
    send_to_holders([&](NodeFieldKeys& keys) { return levels.change_records(node, old_level, new_level, keys); });
    // What else follows the level hears a change, not a save: the level the
    // node already had leaves its buildings as they are, where passing it on
    // would bump their key and make every client rebuild the town.
    if (new_level != old_level) sink_.level_changed(node, new_level);
}

bool NodeLevelService::add_experience(int64_t node, int64_t amount) {
    if (!experience_ || amount <= 0 || !on_map(node)) return false;
    std::string why;
    auto* levels = loaded(why);
    if (!levels) {
        spdlog::warn("[Nodes] {:#x} earned {} experience but the node levels are unavailable ({}); not counted", node,
                     amount, why);
        return false;
    }
    using aoc::world::NodeExperience;
    const auto held = levels->experience(node);
    // The cache holds the live total, so the percent and the level are decided now; the store only has to catch up.
    // Nothing is queued at the cap: the database cannot go past it either.
    const auto gained = std::min(amount, std::max<int64_t>(NodeExperience::kCap - held, 0));
    if (gained > 0) {
        try {
            experience_->add(node, gained);
        } catch (const std::exception& ex) {
            spdlog::warn("[Nodes] {:#x} earned {} experience and the store refused it ({}); not counted", node, amount,
                         ex.what());
            return false;
        }
    }
    const auto total = held + gained;
    const auto old_percent = levels->set_experience(node, total);
    const auto old_level = levels->level(node);
    const auto next = next_level(*levels, node, total);
    if (next.level != old_level && advance(*levels, node, old_level, next.level, total)) {
        // What it holds back may have moved with it: its vassals waiting one level below it.
        advance_waiting(*levels);
        return true;
    }
    if (!next.held.empty() && held_logged_.insert(node).second)
        spdlog::info("[Nodes] {} waits at {}, 100 percent: {}", sink_.city_nodes().label(node),
                     NodeLevels::level_name(levels->level(node)), next.held);
    if (levels->percent(node) != old_percent)
        send_to_holders([&](NodeFieldKeys& keys) { return levels->percent_records(node, keys); });
    return true;
}

NodeLevelService::NextLevel NodeLevelService::next_level(NodeLevels& levels, int64_t node, int64_t xp) {
    using aoc::world::NodeExperience;
    using aoc::world::Vassalship;
    const auto level_of = [&levels](int64_t n) { return levels.level(n); };
    const auto old_level = levels.level(node);
    // A harbour (design data details its Wilderness, its layout is drawn for it) never moves by experience: retail holds
    // all ten at Wilderness, and above it the harbour loses NS_Harbor_A_Setdressing_01, its pier (#1267). Only a GM moves it.
    if (const auto* record = sink_.city_nodes().record(node); record && record->details_level(0)) return {old_level, {}};
    const auto towns = levels.settlements_at_or_above(NodeExperience::kMaxLevel);
    const auto cap = vassalship_on() ? Vassalship::level_cap(levels.vassals(), node, level_of) : NodeExperience::kMaxLevel;
    NextLevel out{NodeExperience::level_after(old_level, xp, towns, max_level_nodes_, cap), {}};
    std::optional<aoc::world::VassalPlan> short_region;
    if (vassalship_on() && vassal_rules_.region_required && eligible(node))
        for (uint8_t step = old_level + 1; step <= out.level; ++step) {
            if (step < vassal_rules_.minimum_level_to_acquire || levels.vassals().acquired_level(node) >= step) continue;
            auto plan = Vassalship::plan(vassal_rules_, adjacency_, levels.vassals(), node, step, level_of,
                                         [this](int64_t n) { return eligible(n); });
            if (!plan.enough()) {
                out.level = static_cast<uint8_t>(step - 1);
                short_region = std::move(plan);
                break;
            }
        }
    if (!NodeExperience::waiting(out.level, xp)) return out;
    const auto wanted = static_cast<uint8_t>(out.level + 1);
    if (wanted > cap) {
        const auto parent = levels.vassals().parent(node);
        out.held = "a vassal of " + named(levels, parent) + " stands below it (ViolatesSovereignLevel) until a won siege frees it";
    } else if (wanted == NodeExperience::kMaxLevel && max_level_nodes_ > 0 && towns >= max_level_nodes_) {
        out.held = std::to_string(towns) + " of " + std::to_string(max_level_nodes_) + " " + NodeLevels::level_name(wanted) +
                   "s stand (config/nodes.json max_level_nodes, retail's MaxNumOfMaxLevelNodes)";
    } else if (short_region) {
        out.held = "its region would hold " + std::to_string(short_region->region_size) + " of the " +
                   std::to_string(short_region->required) + " nodes a " + NodeLevels::level_name(wanted) +
                   " needs (vassalship.region_required, retail's AcquireVassalsFailed)";
    }
    return out;
}

bool NodeLevelService::advance(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level, int64_t xp) {
    // The same order `!nodelevel` follows: the database first. A store that cannot answer leaves the level where it
    // was; the experience stays, and the next addition asks again. Rare, so synchronous.
    try {
        store_.save(node, new_level);
    } catch (const std::exception& ex) {
        spdlog::warn("[Nodes] {} reaches {} but its level could not be saved ({}); it stays {}", sink_.city_nodes().label(node),
                     NodeLevels::level_name(new_level), ex.what(), NodeLevels::level_name(old_level));
        return false;
    }
    spdlog::info("[Nodes] {} levels up by experience: {} -> {} ({} experience)", sink_.city_nodes().label(node),
                 NodeLevels::level_name(old_level), NodeLevels::level_name(new_level), xp);
    apply_level(levels, node, old_level, new_level);
    held_logged_.erase(node);
    take_vassals(levels, node, new_level);
    return true;
}

std::vector<int64_t> NodeLevelService::advance_waiting(NodeLevels& levels, int64_t except) {
    using aoc::world::NodeExperience;
    std::vector<int64_t> moved;
    for (bool again = true; again;) {
        again = false;
        std::vector<int64_t> waiting;
        for (const auto key : levels.keys())
            if (key != except && NodeExperience::waiting(levels.level(key), levels.experience(key))) waiting.push_back(key);
        std::stable_sort(waiting.begin(), waiting.end(),
                         [&](int64_t a, int64_t b) { return levels.experience(a) > levels.experience(b); });
        for (const auto key : waiting) {
            const auto old_level = levels.level(key);
            const auto xp = levels.experience(key);
            const auto next = next_level(levels, key, xp);
            if (next.level == old_level || !advance(levels, key, old_level, next.level, xp)) continue;
            moved.push_back(key);
            again = true;  // a Town slot taken, a parent risen: the rest are asked again
            break;
        }
    }
    return moved;
}

std::vector<int64_t> NodeLevelService::take_vassals(NodeLevels& levels, int64_t node, uint8_t level) {
    using aoc::world::Vassalship;
    if (!vassalship_on() || level < vassal_rules_.minimum_level_to_acquire || !eligible(node) ||
        levels.vassals().acquired_level(node) >= level)
        return {};
    const auto plan = Vassalship::plan(vassal_rules_, adjacency_, levels.vassals(), node, level,
                                       [&levels](int64_t n) { return levels.level(n); },
                                       [this](int64_t n) { return eligible(n); });
    std::vector<int64_t> taken;
    for (const auto vassal : plan.taken) {
        auto link = levels.vassals().link(vassal);
        link.parent = node;
        if (store_link(levels, vassal, link)) taken.push_back(vassal);
    }
    auto own = levels.vassals().link(node);
    own.acquired_level = level;
    store_link(levels, node, own);
    const auto region = levels.vassals().region(node).size();
    if (taken.empty())
        spdlog::info("[Nodes] {} takes no vassal at {}: none borders it free and below it; its region holds {} of {}",
                     sink_.city_nodes().label(node), NodeLevels::level_name(level), region, plan.required);
    else
        spdlog::info("[Nodes] {} takes {} as vassals at {}; its region holds {} of {}", sink_.city_nodes().label(node),
                     named(levels, taken), NodeLevels::level_name(level), region, plan.required);
    return taken;
}

bool NodeLevelService::store_link(NodeLevels& levels, int64_t node, aoc::world::VassalLink link) {
    const auto before = levels.vassals().link(node);
    if (before == link) return true;
    if (link.parent) {
        const auto below = levels.vassals().region(node);
        if (std::find(below.begin(), below.end(), link.parent) != below.end()) {
            spdlog::warn("[Nodes] {} cannot stand under {}, which stands under it", sink_.city_nodes().label(node),
                         sink_.city_nodes().label(link.parent));
            return false;
        }
    }
    if (!vassal_store_) return false;
    try {
        vassal_store_->save(node, link);
    } catch (const std::exception& ex) {
        spdlog::warn("[Nodes] {}'s vassalship could not be saved ({}); it stays as it was", sink_.city_nodes().label(node),
                     ex.what());
        return false;
    }
    levels.vassals().set_parent(node, link.parent);
    levels.vassals().set_acquired_level(node, link.acquired_level);
    if (before.parent != link.parent) {
        held_logged_.erase(node);
        send_to_holders([&](NodeFieldKeys& keys) { return levels.item_records(node, keys); });
    }
    return true;
}

std::string NodeLevelService::vassals_after_set(NodeLevels& levels, int64_t node, uint8_t old_level, uint8_t new_level) {
    using aoc::world::Vassalship;
    if (!vassalship_on()) return {};
    std::string note;
    // A game master's level outranks the vassalship: at or above its parent's level the node stands alone.
    if (const auto parent = levels.vassals().parent(node); parent && new_level >= levels.level(parent)) {
        auto link = levels.vassals().link(node);
        link.parent = 0;
        if (store_link(levels, node, link)) note += "; no longer a vassal of " + named(levels, parent);
    }
    std::vector<int64_t> freed;
    for (const auto vassal : Vassalship::outgrown(vassal_rules_, levels.vassals(), node, new_level,
                                                  [&levels](int64_t n) { return levels.level(n); })) {
        auto link = levels.vassals().link(vassal);
        link.parent = 0;
        if (store_link(levels, vassal, link)) freed.push_back(vassal);
    }
    if (!freed.empty()) note += "; frees " + named(levels, freed);
    // A drop lowers the level it took vassals at, so rising again takes them again.
    if (auto own = levels.vassals().link(node); own.acquired_level > new_level) {
        own.acquired_level = new_level;
        store_link(levels, node, own);
    }
    if (new_level > old_level) {
        const auto taken = take_vassals(levels, node, new_level);
        if (!taken.empty()) note += "; takes " + named(levels, taken) + " as vassals";
    }
    return note;
}

bool NodeLevelService::eligible(int64_t node) {
    const auto* record = sink_.city_nodes().record(node);
    if (!record || record->map_name != kMap) return false;
    return !vassal_rules_.settlements_only || record->settlement();
}

std::string NodeLevelService::named(const NodeLevels& levels, int64_t node) {
    return sink_.city_nodes().label(node) + " (" + NodeLevels::level_name(levels.level(node)) + ")";
}

std::string NodeLevelService::named(const NodeLevels& levels, const std::vector<int64_t>& nodes) {
    std::string out;
    for (const auto node : nodes) out += (out.empty() ? "" : ", ") + named(levels, node);
    return out;
}

void NodeLevelService::configure(const aoc::world::NodeSettings& settings, aoc::world::NodeAdjacency adjacency) {
    max_level_nodes_ = settings.max_level_nodes;
    vassal_rules_ = settings.vassalship;
    adjacency_ = std::move(adjacency);
    if (vassal_rules_.enabled && (!vassal_store_ || adjacency_.empty())) {
        spdlog::warn("[Nodes] vassalship: {}; off", vassal_store_ ? "no node borders (design/node-adjacency.json)" : "no store");
        vassal_rules_.enabled = false;
    }
    if (levels_ && vassal_rules_.enabled) {
        try {
            levels_->vassals() = aoc::world::VassalLinks(vassal_store_->load_all());
        } catch (const std::exception& ex) {
            spdlog::warn("[Nodes] vassalship: the stored links could not be read ({}); off", ex.what());
            vassal_rules_.enabled = false;
        }
    }
}

std::string NodeLevelService::settle() {
    std::string why;
    auto* levels = loaded(why);
    if (!levels) {
        const auto line = "[Nodes] vassalship: the node levels are unavailable (" + why + "); nothing settled";
        spdlog::warn("{}", line);
        return line;
    }
    size_t took = 0;
    if (vassalship_on()) {
        std::vector<int64_t> order;
        for (const auto key : levels->keys())
            if (eligible(key) && levels->level(key) >= vassal_rules_.minimum_level_to_acquire &&
                levels->vassals().acquired_level(key) < levels->level(key))
                order.push_back(key);
        std::sort(order.begin(), order.end(), [&](int64_t a, int64_t b) {
            return std::make_tuple(-static_cast<int>(levels->level(a)), -levels->experience(a), a) <
                   std::make_tuple(-static_cast<int>(levels->level(b)), -levels->experience(b), b);
        });
        for (const auto key : order) {
            take_vassals(*levels, key, levels->level(key));
            ++took;
        }
    }
    const auto moved = advance_waiting(*levels);
    size_t regions = 0, vassals = 0;
    for (const auto key : levels->keys()) {
        if (levels->vassals().parent(key)) ++vassals;
        else if (!levels->vassals().vassals(key).empty()) ++regions;
    }
    std::string line = "[Nodes] vassalship " + std::string(vassalship_on() ? "on" : "off") + ": " + std::to_string(regions) +
                       " regions, " + std::to_string(vassals) + " vassals; " + std::to_string(took) +
                       " nodes took theirs now; " + std::to_string(moved.size()) + " waiting nodes advanced; Town cap " +
                       (max_level_nodes_ > 0 ? std::to_string(max_level_nodes_) : std::string("off"));
    spdlog::info("{}", line);
    return line;
}

CommandAnswer NodeLevelService::siege_won(const std::string& name) {
    CommandAnswer out;
    const auto* found = find_node(name, out);
    if (!found) return out;
    if (!vassalship_on()) return CommandAnswer::refused("unavailable", "The vassalship is off (config/nodes.json vassalship)");
    std::string why;
    auto* levels = loaded(why);
    if (!levels) return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why + "; nothing changed");
    const auto node = found->guid;
    std::vector<int64_t> freed;
    for (const auto vassal : levels->vassals().vassals(node)) {
        auto link = levels->vassals().link(vassal);
        link.parent = 0;
        if (store_link(*levels, vassal, link)) freed.push_back(vassal);
    }
    std::string text = "A siege won against " + named(*levels, node) + ": ";
    text += freed.empty() ? "it had no vassals" : "frees " + named(*levels, freed);
    if (const auto parent = levels->vassals().parent(node)) {
        auto link = levels->vassals().link(node);
        link.parent = 0;
        if (store_link(*levels, node, link)) text += "; it leaves " + named(*levels, parent);
    }
    if (const auto up = advance_waiting(*levels); !up.empty()) text += "; up from 100 percent: " + named(*levels, up);
    spdlog::info("[Nodes] {}", text);
    out.say(text);
    out.data = node_data(*found, *levels);
    out.data["freed"] = freed.size();
    return out;
}

std::string NodeLevelService::siege_command(const ChatCommandInvocation& in) {
    if (in.empty()) return "Which node fell? e.g. !nodesiege Winstead (frees its vassals and itself)";
    return siege_won(in.join(0)).text();
}

CommandAnswer NodeLevelService::vassals(const std::string& name) {
    using aoc::world::NodeExperience;
    CommandAnswer out;
    std::string why;
    if (!name.empty()) {
        const auto* found = find_node(name, out);
        if (!found) return out;
        auto* levels = loaded(why);
        if (!levels) return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why);
        const auto node = found->guid;
        const auto& links = levels->vassals();
        const auto level = levels->level(node);
        std::string text = named(*levels, node) + ": ";
        if (const auto parent = links.parent(node)) {
            text += "vassal of " + named(*levels, parent);
            if (links.sovereign(node) != parent) text += ", sovereign " + named(*levels, links.sovereign(node));
        } else {
            text += "free";
        }
        const auto own = links.vassals(node);
        text += own.empty() ? "; no vassals" : "; vassals " + named(*levels, own);
        text += "; region " + std::to_string(links.region(node).size()) + " of the " +
                std::to_string(vassal_rules_.region_size_at_level[std::min<size_t>(level, 6)]) + " a " +
                NodeLevels::level_name(level) + " asks";
        if (!vassalship_on()) text += " (the vassalship is off)";
        out.say(text);
        if (const auto held = held_reason(node); !held.empty())
            out.say(found->label() + " waits at " + NodeLevels::level_name(level) + ", 100 percent: " + held);
        out.data = node_data(*found, *levels);
        out.data["parent"] = fmt::format("{:#x}", links.parent(node));
        out.data["vassals"] = own.size();
        return out;
    }
    auto* levels = loaded(why);
    if (!levels) return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why);
    out.say(std::string("Vassalship ") + (vassalship_on() ? "on" : "off") + ": from " +
            NodeLevels::level_name(vassal_rules_.minimum_level_to_acquire) + " a node takes vassals (at most " +
            std::to_string(vassal_rules_.max_vassals) + "), a vassal stays below its parent; Town cap " +
            (max_level_nodes_ > 0 ? std::to_string(levels->settlements_at_or_above(NodeExperience::kMaxLevel)) + " of " +
                                        std::to_string(max_level_nodes_)
                                  : std::string("off")));
    size_t shown = 0;
    for (const auto key : levels->keys()) {
        if (levels->vassals().parent(key)) continue;
        const auto region = levels->vassals().region(key);
        if (region.size() < 2) continue;
        ++shown;
        std::string line = named(*levels, key) + ":";
        for (size_t i = 1; i < region.size(); ++i)
            line += (i == 1 ? " " : ", ") + named(*levels, region[i]) +
                    (levels->vassals().parent(region[i]) != key ? " under " + sink_.city_nodes().label(levels->vassals().parent(region[i])) : "");
        out.say(line);
    }
    if (!shown) out.say("No node has vassals");
    return out;
}

CommandAnswer NodeLevelService::vassals_command(const ChatCommandInvocation& in) { return vassals(in.join(0)); }

std::string NodeLevelService::held_reason(int64_t node) {
    if (!levels_ || !on_map(node)) return {};
    return next_level(*levels_, node, levels_->experience(node)).held;
}

std::string NodeLevelService::experience_command(const ChatCommandInvocation& in) {
    if (in.empty()) return "Which node? e.g. !nodexp Aven's End 100000";
    // The amount, if the last word is a number; the rest, joined, is the node name.
    size_t words = in.size();
    std::optional<uint32_t> amount;
    if (words > 1) {
        amount = in.number(words - 1);
        if (amount) --words;
    }
    return experience(in.join(0, words), amount).text();
}

CommandAnswer NodeLevelService::experience(const std::string& name, std::optional<uint32_t> amount) {
    CommandAnswer out;
    const auto* node = find_node(name, out);
    if (!node) return out;
    std::string why;
    auto* levels = loaded(why);
    if (!levels)
        return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why + (amount ? "; nothing changed" : ""));
    const auto label = node->label();
    const auto described = [&] {
        const auto level = levels->level(node->guid);
        const auto held = held_reason(node->guid);
        return label + ": " + NodeLevels::level_name(level) + ", " + std::to_string(levels->experience(node->guid)) +
               " experience" + (level >= 1 ? ", " + std::to_string(levels->percent(node->guid)) + " percent" : "") +
               (held.empty() ? "" : "; waits: " + held);
    };
    if (!amount) {
        out.say(described());
        out.data = node_data(*node, *levels);
        return out;
    }
    if (!*amount) return CommandAnswer::refused("bad_params", "The amount must be above 0");
    if (!experience_) return CommandAnswer::refused("unavailable", "Node experience is not available here");
    if (!add_experience(node->guid, *amount))
        return CommandAnswer::refused("failed", "Could not add experience to " + label + " (see the log)");
    out.say("+" + std::to_string(*amount) + " -- " + described());
    out.data = node_data(*node, *levels);
    out.data["added"] = *amount;
    return out;
}

CommandAnswer NodeLevelService::info_command(const ChatCommandInvocation& in, const std::string& here) {
    if (!in.empty()) return info(in.join(0));
    if (!here.empty()) return info(here);
    return CommandAnswer::refused("bad_params", "Which node? You stand at none; e.g. !nodeinfo Winstead");
}

CommandAnswer NodeLevelService::info(const std::string& name) {
    CommandAnswer out;
    const auto* node = find_node(name, out);
    if (!node) return out;
    std::string why;
    const auto* levels = loaded(why);
    if (!levels) return CommandAnswer::refused("unavailable", "Node levels are unavailable: " + why);
    const auto level = levels->level(node->guid);
    std::string text = node->label() + ": " + NodeLevels::level_name(level) + " (" + std::to_string(level) + "), " +
                       std::to_string(levels->experience(node->guid)) + " experience";
    if (level >= 1) text += ", " + std::to_string(levels->percent(node->guid)) + " percent";
    text += ", " + std::to_string(levels->citizens(node->guid)) + " citizens";
    const auto* mayor = levels->mayor(node->guid);
    text += mayor ? ", mayor " + mayor->name : ", no mayor";
    if (const auto parent = levels->vassals().parent(node->guid)) text += ", vassal of " + sink_.city_nodes().label(parent);
    if (const auto own = levels->vassals().vassals(node->guid).size()) text += ", " + std::to_string(own) + " vassals";
    if (const auto held = held_reason(node->guid); !held.empty()) text += "; waits: " + held;
    // EBuildingState's names (client type layout), in that order.
    static constexpr const char* kStates[] = {"empty",     "under construction", "operational", "disarray",
                                              "damaged",   "repairing",          "destroyed",   "demolition"};
    const auto plots = sink_.plot_overview(node->guid, level);
    std::map<uint8_t, int> by_state;
    for (const auto& plot : plots) ++by_state[plot.state];
    text += "; " + std::to_string(plots.size()) + " plots";
    auto states = nlohmann::json::object();
    for (const auto& [state, count] : by_state) {
        const std::string state_name = state < std::size(kStates) ? kStates[state] : "state " + std::to_string(state);
        text += (state == by_state.begin()->first ? ": " : ", ") + std::to_string(count) + " " + state_name;
        states[state_name] = count;
    }
    out.say(text);
    const auto maintenance = sink_.maintenance_note(node->guid);
    if (!maintenance.empty()) out.say(maintenance);
    // One line per plot, in the layout's order -- the number `!nodeplot <n>` takes (node_commands.inl).
    const auto named = [](const std::string& name, int64_t guid) {
        return name.empty() ? fmt::format("{:#x}", guid) : name;
    };
    auto list = nlohmann::json::array();
    for (size_t i = 0; i < plots.size(); ++i) {
        const auto& plot = plots[i];
        const std::string state_name =
            plot.state < std::size(kStates) ? kStates[plot.state] : "state " + std::to_string(plot.state);
        const auto plot_name = named(sink_.plot_name(plot.plot), plot.plot);
        const auto building_name = plot.building ? named(sink_.building_name(plot.building), plot.building) : "";
        out.say(fmt::format("#{} {}: {}, {}", i + 1, plot_name, plot.building ? building_name : "no building",
                            state_name));
        list.push_back({{"n", i + 1}, {"plot", fmt::format("{:#x}", plot.plot)}, {"plot_name", plot_name},
                        {"building", fmt::format("{:#x}", plot.building)}, {"building_name", building_name},
                        {"state", state_name}});
    }
    out.data = node_data(*node, *levels);
    out.data["citizens"] = levels->citizens(node->guid);
    out.data["mayor"] = mayor ? nlohmann::json(mayor->name) : nlohmann::json(nullptr);
    if (!maintenance.empty()) out.data["maintenance"] = maintenance;
    out.data["plots"] = plots.size();
    out.data["plot_states"] = std::move(states);
    out.data["plot_list"] = std::move(list);
    return out;
}

std::map<int64_t, uint8_t> NodeLevelService::levels() {
    std::map<int64_t, uint8_t> out;
    std::string why;
    const auto* table = loaded(why);
    if (!table) {
        levels_owed_ = true;
        spdlog::warn("[GameState] Node levels unavailable ({}); every node's buildings start Wilderness "
                     "and take the stored levels when the store first answers", why);
        return out;
    }
    for (const auto key : sink_.city_nodes().keys_on_map(kMap)) out[key] = table->level(key);
    return out;
}

void NodeLevelService::set_mayor(int64_t node_guid, std::optional<aoc::world::NodeMayor> mayor) {
    std::string why;
    auto* levels = loaded(why);
    if (!levels) return;
    levels->set_mayor(node_guid, std::move(mayor));
    // The same per-connection chain and failure rule as a level change (apply_level).
    send_to_holders([&](NodeFieldKeys& keys) { return levels->mayor_records(node_guid, keys); });
}

void NodeLevelService::citizens_changed(int64_t node) {
    // A node off the map's table has no idx-29 entry (and `citizens_records` throws for it); this runs after a roles
    // commit on the RPC path, which has no catch above it.
    if (!levels_ || !on_map(node)) return;
    try {
        levels_->set_citizens(node, sink_.citizen_count(node));
    } catch (const std::exception& ex) {
        spdlog::warn("[Nodes] The citizens of {:#x} could not be counted ({}); the cached count stays", node, ex.what());
        return;
    }
    // The same per-connection chain and failure rule as a level change (apply_level).
    send_to_holders([&](NodeFieldKeys& keys) { return levels_->citizens_records(node, keys); });
}

aoc::protocol::emit::BunchWriter NodeLevelService::field_block(const std::vector<NodeFieldRecord>& records) {
    std::vector<aoc::protocol::emit::FieldRecord> fields;
    fields.reserve(records.size());
    for (const auto& record : records)
        fields.push_back({record.index, &record.delta, aoc::protocol::emit::NodeTableCodec::kFieldMax});
    return aoc::protocol::emit::actor_content_block(fields);
}

void NodeLevelService::answer_summary_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                              const uint8_t* data, size_t data_len, size_t pos,
                                              uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto node = emit::NodeSummaryCodec::requested_node(data, pos + static_cast<size_t>(payload_bits), pos);
    if (!node) {
        sink_.log_unhandled_rpc(cs, client_key, emit::NodeSummaryCodec::kRequestField, data, data_len, pos,
                                payload_bits);
        return;
    }
    const auto summary = summary_of(*node);
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::NodeSummaryCodec::kReplyField,
                                   emit::NodeSummaryCodec::encode(summary)))
        spdlog::warn("[NodeSummary] Reply for {:#x} to {} could not be sent", *node, client_key);
    else {
        if (on_map(*node)) cs.node_summaries.insert(*node);  // a client's random ids must not grow the set
        spdlog::info("[NodeSummary] {:#x} -> level {}", *node, summary.node_level);
    }
}

aoc::protocol::emit::NodeSummary NodeLevelService::summary_of(int64_t node) {
    const auto overview = [this](int64_t n, uint8_t level) { return sink_.plot_overview(n, level); };
    auto summary = levels_ ? levels_->summary(node, overview)
                           : NodeLevels(sink_.city_nodes(), kMap, std::map<int64_t, uint8_t>{}).summary(node, overview);
    // A node of the map's table has a message window; one outside it keeps its retail shape (INT64_MAX, no text).
    if (summary.next_mayor_message_edit_time != INT64_MAX) {
        const auto message = sink_.mayor_message(node);
        const int64_t edited_at = message ? message->edited_at : 0;
        if (message) summary.mayor_message = message->text;
        summary.next_mayor_message_edit_time = edited_at + aoc::world::kMayorMessageCooldownSeconds;
        sink_.fill_relics(summary);
        summary.available_wars = sink_.war_tokens(node);
        summary.node_skill_points = sink_.skill_points(node);
        summary.time_until_next_maintenance = sink_.next_maintenance(node);
        summary.war_declaration_charges_on_cooldown = sink_.war_charges_on_cooldown(node);
    }
    return summary;
}

void NodeLevelService::push_summary(int64_t node, const std::string& except_key) {
    namespace emit = aoc::protocol::emit;
    const auto summary = summary_of(node);
    for (auto& connection : sink_.connections()) {
        auto& other = *connection.client;
        if (connection.client_key == except_key || !other.node_summaries.count(node)) continue;
        if (!sink_.send_controller_rpc(other, other.addr, connection.client_key, emit::NodeSummaryCodec::kReplyField,
                                       emit::NodeSummaryCodec::encode(summary)))
            spdlog::warn("[NodeSummary] The new summary of {:#x} could not be sent to {}", node, connection.client_key);
    }
}

bool NodeLevelService::on_map(int64_t node) {
    const auto* record = sink_.city_nodes().record(node);
    return record && record->map_name == kMap;
}

void NodeLevelService::answer_siege_cooldowns_request(ClientState& cs, const sockaddr_in& addr,
                                                      const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::SiegeSummaryCodec::kCooldownsReplyField,
                                   emit::SiegeSummaryCodec::no_cooldowns()))
        spdlog::warn("[Siege] The cooldowns reply to {} could not be sent", client_key);
}

void NodeLevelService::answer_siege_summary_request(ClientState& cs, const sockaddr_in& addr,
                                                    const std::string& client_key, const uint8_t* data,
                                                    size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto node = emit::NodeSummaryCodec::requested_node(data, pos + static_cast<size_t>(payload_bits), pos);
    if (!node) {
        sink_.log_unhandled_rpc(cs, client_key, emit::SiegeSummaryCodec::kSummaryRequestField, data, data_len, pos,
                                payload_bits);
        return;
    }
    const auto* record = sink_.city_nodes().record(*node);
    if (!record || record->map_name != kMap) return;  // retail answers the map's table only (aoc_tank_open_map: 46 of 49)
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::SiegeSummaryCodec::kSummaryReplyField,
                                   emit::SiegeSummaryCodec::no_siege(*node, record->label())))
        spdlog::warn("[Siege] The summary reply for {:#x} to {} could not be sent", *node, client_key);
}

NodeLevels* NodeLevelService::loaded(std::string& why) {
    if (levels_) return &*levels_;
    try {
        auto stored = store_.load_all();
        auto mayors = sink_.mayors();
        auto citizens = sink_.citizen_counts();
        std::map<int64_t, int64_t> experience;
        if (experience_) experience = experience_->load_all();
        std::map<int64_t, aoc::world::VassalLink> vassals;
        if (vassalship_on()) vassals = vassal_store_->load_all();
        levels_.emplace(sink_.city_nodes(), kMap, std::move(stored), std::move(mayors), std::move(citizens),
                        std::move(experience), sink_.vehicle_deploy_radii(), std::move(vassals));
    } catch (const std::exception& ex) {
        why = ex.what();
        return nullptr;
    }
    if (levels_owed_) {
        // levels() answered without the store, so what took that answer
        // started every node at Wilderness: each one stored above it has
        // changed, as far as it knows.
        levels_owed_ = false;
        for (const auto key : sink_.city_nodes().keys_on_map(kMap))
            if (const auto level = levels_->level(key)) sink_.level_changed(key, level);
    }
    return &*levels_;
}

}
