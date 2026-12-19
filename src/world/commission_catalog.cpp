#include "world/commission_catalog.h"

#include "world/commission_steps.h"
#include "world/goto_arrival.h"
#include "world/trade_catalog.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iterator>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

std::string_view commission_objective_type_name(CommissionObjectiveType type) {
    switch (type) {
    case CommissionObjectiveType::Kill: return "Kill";
    case CommissionObjectiveType::TurnIn: return "TurnIn";
    case CommissionObjectiveType::GoTo: return "GoTo";
    case CommissionObjectiveType::Gather: return "Gather";
    case CommissionObjectiveType::Collect: return "Collect";
    case CommissionObjectiveType::GoToSteps: return "GoToSteps";
    case CommissionObjectiveType::InteractSteps: return "InteractSteps";
    }
    return "Kill";
}

std::vector<CommissionCurrencyPaid> commission_currency_paid(const CommissionReward& reward, const CommissionPayee& payee) {
    std::vector<CommissionCurrencyPaid> out;
    for (const auto& line : reward.currency) {
        if (line.citizen_only && !payee.citizen) continue;
        const int64_t amount = line.rank_bonus && payee.rank >= kCommissionBonusRank
                                   ? static_cast<int64_t>(line.amount) * 3 / 2
                                   : static_cast<int64_t>(line.amount);
        if (amount <= 0) continue;
        auto at = std::find_if(out.begin(), out.end(), [&](const CommissionCurrencyPaid& p) {
            return p.currency == line.currency && p.type == line.type;
        });
        if (at == out.end()) {
            out.push_back({line.currency, line.type, 0});
            at = std::prev(out.end());
        }
        at->amount = static_cast<int32_t>(
            std::min<int64_t>(std::numeric_limits<int32_t>::max(), static_cast<int64_t>(at->amount) + amount));
    }
    return out;
}

bool Commission::credits_kill_of(uint64_t spawn_record, uint64_t asset) const {
    return type == CommissionObjectiveType::Kill && spawn_record &&
           std::binary_search(spawns.begin(), spawns.end(), spawn_record) &&
           (assets.empty() || std::binary_search(assets.begin(), assets.end(), asset));
}

bool Commission::credits_harvest(uint64_t interaction) const {
    return type == CommissionObjectiveType::Gather && interaction &&
           std::binary_search(gather_interactions.begin(), gather_interactions.end(), interaction);
}

CommissionCatalog CommissionCatalog::from_json(const nlohmann::json& document) {
    CommissionCatalog catalog;
    const auto id = [](const nlohmann::json& value) { return trade_record_id(value.get<std::string>()); };
    // "placement": "retail" (or absent) or "reported", which names what it
    // rests on in "placement_source".
    const auto placement = [](const nlohmann::json& row, const std::string& what, bool& reported,
                              std::string& source) {
        const auto kind = row.value("placement", std::string("retail"));
        if (kind != "retail" && kind != "reported")
            throw std::runtime_error(what + ": a placement is retail or reported, not " + kind);
        reported = kind == "reported";
        source = row.value("placement_source", std::string{});
        if (reported && source.empty())
            throw std::runtime_error(what + ": a reported placement names what it rests on (placement_source)");
    };
    const auto& board = document.at("board");
    auto& b = catalog.board_;
    b.class_checksum = board.at("class_checksum").get<uint32_t>();
    b.fallback_class_path = board.value("fallback_class_path", std::string{});
    b.interaction_def = id(board.at("interaction_def"));
    b.input = id(board.at("input"));
    b.interact_radius_cm = board.at("interact_radius_cm").get<double>();
    b.interact_tolerance_cm = board.at("interact_tolerance_cm").get<double>();
    b.commissions_per_board = board.at("commissions_per_board").get<uint32_t>();
    b.refresh_minutes = board.at("refresh_minutes").get<uint32_t>();
    const auto& box = document.at("turn_in_box");
    auto& t = catalog.box_;
    t.class_path = box.at("class_path").get<std::string>();
    t.class_checksum = box.at("class_checksum").get<uint32_t>();
    t.montage_checksum = box.at("montage_checksum").get<uint32_t>();
    t.legacy_actor_def = id(box.at("legacy").at("actor_def"));
    t.legacy_input = id(box.at("legacy").at("input"));
    t.legacy_mounted_interaction_mode = box.at("legacy").at("mounted_interaction_mode").get<uint8_t>();
    t.actor_def = id(box.at("commission").at("actor_def"));
    t.interaction_def = id(box.at("commission").at("interaction_def"));
    t.input = id(box.at("commission").at("input"));
    t.interact_radius_cm = box.at("interact_radius_cm").get<double>();
    t.interact_tolerance_cm = box.at("interact_tolerance_cm").get<double>();
    if (t.legacy_mounted_interaction_mode > 7) throw std::runtime_error("a mounted interaction mode is three bits");
    const auto& types = document.at("types");
    catalog.types_ = {id(types.at("quest")), id(types.at("objective")), id(types.at("reward_table")),
                      id(types.at("item")), id(types.at("leveling_type"))};
    const auto& toasts = document.at("toasts");
    catalog.toasts_ = {id(toasts.at("started")), id(toasts.at("completed")), id(toasts.at("abandoned"))};

    std::set<uint64_t> quests;
    for (const auto& row : document.at("commissions")) {
        Commission c;
        c.quest = id(row.at("quest"));
        c.name = row.at("name").get<std::string>();
        c.title = row.at("title").get<std::string>();
        c.summary = row.value("summary", std::string{});
        c.objective = id(row.at("objective"));
        c.objective_name = row.at("objective_name").get<std::string>();
        const auto type = row.at("type").get<std::string>();
        if (type == "Kill") c.type = CommissionObjectiveType::Kill;
        else if (type == "TurnIn") c.type = CommissionObjectiveType::TurnIn;
        else if (type == "GoTo") c.type = CommissionObjectiveType::GoTo;
        else if (type == "Gather") c.type = CommissionObjectiveType::Gather;
        else if (type == "Collect") c.type = CommissionObjectiveType::Collect;
        else if (type == "GoToSteps") c.type = CommissionObjectiveType::GoToSteps;
        else if (type == "InteractSteps") c.type = CommissionObjectiveType::InteractSteps;
        else
            throw std::runtime_error(c.name + ": an objective is Kill, TurnIn, GoTo, GoToSteps, InteractSteps, Gather or Collect, not " +
                                     type);
        // Read wide and checked before it is narrowed, as a display type and a number of points are (cluster
        // above): a uint32_t read of a JSON number wraps, so a count of 4294967297 (2^32 + 1) would load as 1.
        const auto count = row.at("count").get<int64_t>();
        if (count < 1 || count > 1000) throw std::runtime_error(c.name + ": a count is 1 to 1000");
        c.count = static_cast<uint32_t>(count);
        if (row.contains("spawns"))
            for (const auto& spawn : row.at("spawns")) c.spawns.push_back(id(spawn));
        std::sort(c.spawns.begin(), c.spawns.end());
        if (row.contains("assets")) {
            if (c.type != CommissionObjectiveType::Kill) throw std::runtime_error(c.name + ": only a kill commission lists assets");
            for (const auto& asset : row.at("assets")) c.assets.push_back(id(asset));
            if (c.assets.empty()) throw std::runtime_error(c.name + ": a kill commission's assets list none");
            std::sort(c.assets.begin(), c.assets.end());
        }
        if (row.contains("item")) {
            c.item = id(row.at("item"));
            c.item_name = row.value("item_name", std::string{});
        }
        // A kill is credited by spawn record, a node board's and a mayor's by its asset too (`assets`, credits_kill_of).
        // The "targets" a starter board's row lists are the sets or record its spawns were made from: nothing reads them
        // (a go-to row that lists any is refused, below).
        if (c.type == CommissionObjectiveType::Kill && c.spawns.empty())
            throw std::runtime_error(c.name + ": a kill commission needs its spawns");
        if (c.type == CommissionObjectiveType::TurnIn && !c.item)
            throw std::runtime_error(c.name + ": a turn-in needs its item");
        // A Gather is credited by its interactions, a Collect by
        // the items it counts; a `then` (the TurnIn after a Collect) is the one second objective.
        const auto ids_of = [&](const char* key, std::vector<uint64_t>& out) {
            if (row.contains(key))
                for (const auto& each : row.at(key)) out.push_back(id(each));
            std::sort(out.begin(), out.end());
        };
        ids_of("interactions", c.gather_interactions);
        ids_of("filter_items", c.filter_items);
        // A TurnIn's filter of several items: only a TurnIn lists one, and it holds the row's item.
        ids_of("turn_in_items", c.turn_in_items);
        if (!c.turn_in_items.empty() &&
            (c.type != CommissionObjectiveType::TurnIn ||
             !std::binary_search(c.turn_in_items.begin(), c.turn_in_items.end(), c.item)))
            throw std::runtime_error(c.name + ": turn_in_items are a TurnIn's, and hold its item");
        if (c.type == CommissionObjectiveType::Gather && c.gather_interactions.empty())
            throw std::runtime_error(c.name + ": a gather commission needs its interactions");
        if (c.type == CommissionObjectiveType::Collect && c.filter_items.empty())
            throw std::runtime_error(c.name + ": a collect commission needs its items");
        if (row.contains("then")) {
            const auto& then = row.at("then");
            if (c.type != CommissionObjectiveType::Collect)
                throw std::runtime_error(c.name + ": only a collect commission is followed by an objective");
            if (then.at("type").get<std::string>() != "TurnIn")
                throw std::runtime_error(c.name + ": the objective after a collect is a TurnIn");
            CommissionNextObjective n;
            n.objective = id(then.at("objective"));
            n.objective_name = then.at("objective_name").get<std::string>();
            const auto n_count = then.at("count").get<int64_t>();
            if (n_count < 1 || n_count > 1000) throw std::runtime_error(c.name + ": a count is 1 to 1000");
            n.count = static_cast<uint32_t>(n_count);
            n.item = id(then.at("item"));
            n.item_name = then.value("item_name", std::string{});
            if (then.contains("items"))
                for (const auto& each : then.at("items")) n.items.push_back(id(each));
            std::sort(n.items.begin(), n.items.end());
            if (!n.items.empty() && !std::binary_search(n.items.begin(), n.items.end(), n.item))
                throw std::runtime_error(c.name + ": the items of its TurnIn hold its item");
            n.default_awake = then.value("default_awake", true);
            c.next = std::move(n);
        }
        if (row.contains("mayoral")) {
            const auto& terms = row.at("mayoral");
            MayoralCommissionTerms m;
            m.allow_multiple_completion = terms.at("allow_multiple_completion").get<bool>();
            // Read wide and checked before it is narrowed, as a count is (above).
            const auto completions = terms.at("completion_count").get<int64_t>();
            if (completions < 1 || completions > std::numeric_limits<int32_t>::max())
                throw std::runtime_error(c.name + ": a mayoral completion count is a positive number");
            m.completion_count = static_cast<int32_t>(completions);
            m.money_cost = terms.at("money_cost").get<int64_t>();
            m.expiration_seconds = terms.at("expiration_s").get<int64_t>();
            m.cooldown_seconds = terms.at("cooldown_s").get<int64_t>();
            if (m.money_cost <= 0 || m.expiration_seconds <= 0 || m.cooldown_seconds < 0)
                throw std::runtime_error(c.name + ": a mayoral money cost and expiration are positive, and a cooldown is not "
                                                  "negative");
            if (const auto reward = terms.find("node_reward"); reward != terms.end() && reward->is_string())
                m.node_reward = std::stoull(reward->get<std::string>(), nullptr, 16);
            c.mayoral = m;
        }
        if (row.contains("markers"))
            for (const auto& marker : row.at("markers"))
                c.markers.push_back(commission_marker_from_json(marker, c.name, "a marker's"));
        if (row.contains("goto"))
            for (const auto& area : row.at("goto")) {
                const auto where = commission_marker_from_json(area, c.name, "a go-to area's");
                c.goto_areas.push_back({where.center, where.radius});
            }
        if (c.type == CommissionObjectiveType::GoTo) {
            // One step: arriving() is asked at every heartbeat, so a count of N would be done after N seconds in
            // the area; a go-to of several points is the GoToSteps kind. Every single-GoTo commission has CompletionCount
            // 1 (design generator, "gotos"[]."objective"."count").
            if (c.count != 1)
                throw std::runtime_error(c.name + ": a go-to objective counts 1, not " + std::to_string(c.count));
            if (row.contains("targets") || !c.spawns.empty() || c.item)
                throw std::runtime_error(c.name + ": a go-to commission has no targets, spawns or item");
            if (c.goto_areas.empty())
                throw std::runtime_error(c.name + ": a go-to commission needs its area (goto)");
            if (c.markers.empty())
                throw std::runtime_error(c.name + ": a go-to commission needs its map marker");
        }
        // A multi-step go-to is N GoTo points and a Custom (docs/crafting.md 2.4, "The five SAN go-tos of several steps"): the row's count is the
        // number of points (the Custom completes at N), its areas and circles are its points', and it names no creature, item or
        // interaction. No other row has steps.
        if (c.has_steps()) {
            const bool interacts = c.type == CommissionObjectiveType::InteractSteps;
            if (!row.contains("steps"))
                throw std::runtime_error(c.name + ": a multi-step go-to commission needs its steps");
            c.steps = commission_steps_from_json(row.at("steps"), c.name);
            if (c.count != c.steps.size())
                throw std::runtime_error(c.name + ": a multi-step go-to's count is its number of steps, " +
                                         std::to_string(c.steps.size()) + ", not " + std::to_string(c.count));
            if (row.contains("targets") || !c.spawns.empty() || c.item || !c.gather_interactions.empty())
                throw std::runtime_error(c.name + ": a multi-step go-to commission has no targets, spawns, item or interactions");
            // A GoToSteps row has no circle of its own (its points draw theirs); an InteractSteps row's is its Custom's.
            if (!c.goto_areas.empty() || (!interacts && !c.markers.empty()))
                throw std::runtime_error(c.name + ": a multi-step go-to commission has no area" + (interacts ? "" : " or marker") +
                                         " of its own; its steps do");
            for (const auto& step : c.steps) {
                if (step.objective == c.objective)
                    throw std::runtime_error(c.name + ": a step's objective is not the commission's");
                if ((step.interact != 0) != interacts)
                    throw std::runtime_error(c.name + ": " + (interacts ? "an Interact" : "a GoTo") + " row's points are all " +
                                             (interacts ? "Interact points (an actor def)" : "GoTo points (an area)"));
            }
        } else if (row.contains("steps")) {
            throw std::runtime_error(c.name + ": only a multi-step go-to commission has steps");
        }
        const auto& reward = row.at("reward");
        c.reward.sample = reward.value("sample", true);
        for (const auto& table : reward.at("tables"))
            c.reward.tables.push_back({id(table.at(0)), table.at(1).get<std::string>()});
        for (const auto& item : reward.at("items")) {
            CommissionRewardItem r{id(item.at("item")), item.value("name", std::string{}),
                                   item.at("count").get<uint32_t>(), item.at("quality").get<uint32_t>()};
            if (!r.count || !r.quality) throw std::runtime_error(c.name + ": a reward item needs a count and quality");
            c.reward.items.push_back(std::move(r));
        }
        c.reward.node_xp = reward.value("node_xp", 0);
        for (const auto& xp : reward.at("experience"))
            c.reward.experience.push_back({id(xp.at("id")), id(xp.at("type")), xp.value("name", std::string{}),
                                           id(xp.at("leveling_type")), xp.at("amount").get<int32_t>()});
        // A mayoral row's Currency lines (make_commissions.py mayoral_currency); a row without the key pays none.
        if (reward.contains("currency"))
            for (const auto& line : reward.at("currency")) {
                CommissionCurrency r;
                r.currency = id(line.at("currency"));
                r.type = id(line.at("type"));
                r.name = line.value("name", std::string{});
                const auto amount = line.at("amount").get<int64_t>();
                r.citizen_only = line.at("citizen_only").get<bool>();
                r.rank_bonus = line.at("rank_bonus").get<bool>();
                if (r.currency != kNodeCurrencyDef && r.currency != kNodeReputationCurrency)
                    throw std::runtime_error(c.name + ": a commission pays Node_Currency_Def or NodeToPlayerReputation, not " +
                                             line.at("currency").get<std::string>());
                if (r.type != kCurrencyDefType)
                    throw std::runtime_error(c.name + ": a currency line's type is the CurrencyDef table's");
                if (amount < 1 || amount > std::numeric_limits<int32_t>::max())
                    throw std::runtime_error(c.name + ": a currency line pays at least 1");
                r.amount = static_cast<int32_t>(amount);
                c.reward.currency.push_back(std::move(r));
            }
        if (!quests.insert(c.quest).second) throw std::runtime_error(c.name + ": listed twice");
        catalog.commissions_.push_back(std::move(c));
    }
    std::set<std::string> ids;
    std::set<std::pair<std::string, uint64_t>> spawns;
    for (const auto& row : document.at("boards")) {
        CommissionBoardRow r;
        r.id = row.at("id").get<std::string>();
        r.place = row.at("place").get<std::string>();
        r.node = id(row.at("node"));
        r.spawn = id(row.at("spawn"));
        r.spawn_name = row.value("spawn_name", std::string{});
        r.class_path = row.at("class_path").get<std::string>();
        r.definition = id(row.at("definition"));
        r.definition_name = row.value("definition_name", std::string{});
        r.kind = row.at("kind").get<std::string>();
        r.position_cm = commission_position(row.at("position_cm"));
        r.yaw_deg = row.at("yaw_deg").get<double>();
        placement(row, r.id, r.reported, r.placement_source);
        for (const auto& quest : row.at("commissions")) {
            const auto q = id(quest);
            if (!quests.count(q)) throw std::runtime_error(r.id + " offers a commission the file does not list");
            r.commissions.push_back(q);
        }
        check_row(r.id, r.place, r.class_path, ids, spawns, r.spawn);
        if (r.commissions.empty() || r.commissions.size() > b.commissions_per_board)
            throw std::runtime_error(r.id + " offers 1 to " + std::to_string(b.commissions_per_board) +
                                     " commissions");
        catalog.boards_.push_back(std::move(r));
    }
    for (const auto& row : document.at("boxes")) {
        TurnInBoxRow r;
        r.id = row.at("id").get<std::string>();
        r.place = row.at("place").get<std::string>();
        r.node = id(row.at("node"));
        r.spawn = id(row.at("spawn"));
        r.spawn_name = row.value("spawn_name", std::string{});
        const auto kind = row.at("kind").get<std::string>();
        if (kind != "legacy" && kind != "commission")
            throw std::runtime_error(r.id + ": a box is legacy or commission");
        r.legacy = kind == "legacy";
        r.position_cm = commission_position(row.at("position_cm"));
        r.yaw_deg = row.at("yaw_deg").get<double>();
        placement(row, "box " + r.id, r.reported, r.placement_source);
        check_row("box " + r.id, r.place, t.class_path, ids, spawns, r.spawn);
        catalog.boxes_.push_back(std::move(r));
    }
    return catalog;
}

CommissionCatalog CommissionCatalog::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return {};
    return from_json(nlohmann::json::parse(input));
}

const Commission* CommissionCatalog::commission(uint64_t quest) const {
    for (const auto& each : commissions_)
        if (each.quest == quest) return &each;
    return nullptr;
}

std::vector<const Commission*> CommissionCatalog::named(const std::string& text) const {
    std::vector<const Commission*> whole, partial;
    const auto key = word(text);
    if (key.empty()) return whole;
    uint64_t quest = 0;
    try {
        quest = trade_record_id(text);
    } catch (const std::exception&) {
    }
    for (const auto& each : commissions_) {
        if (each.quest == quest || word(each.name) == key || word(each.title) == key) whole.push_back(&each);
        else if (word(each.name).find(key) != std::string::npos || word(each.title).find(key) != std::string::npos)
            partial.push_back(&each);
    }
    return whole.empty() ? partial : whole;
}

std::string CommissionCatalog::word(std::string_view text) {
    std::string out;
    for (const char c : text)
        if (std::isalnum(static_cast<unsigned char>(c)))
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

void CommissionCatalog::check_row(const std::string& what, const std::string& place, const std::string& class_path,
                                  std::set<std::string>& ids, std::set<std::pair<std::string, uint64_t>>& spawns,
                                  uint64_t spawn) {
    if (place.empty()) throw std::runtime_error(what + " names no place");
    const auto dot = class_path.rfind('.');
    if (class_path.rfind("/Game/", 0) != 0 || dot == std::string::npos || class_path.size() < dot + 3 ||
        class_path.compare(class_path.size() - 2, 2, "_C") != 0)
        throw std::runtime_error(what + ": a class is /Game/<package>.<Class>_C");
    if (!ids.insert(what).second) throw std::runtime_error(what + " is listed twice");
    // Keyed by place and spawn: the two outposts share their ArtisanPOI
    // set's spawn records, as the villages share their stations'.
    if (!spawns.insert({place, spawn}).second)
        throw std::runtime_error(what + ": its place stands that spawn already");
}

}  // namespace aoc::world
