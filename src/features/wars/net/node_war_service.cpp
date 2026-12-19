#include "features/wars/net/node_war_service.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc::wars {
namespace {

constexpr const char* kInstigator = "NodeWarInstigator";
constexpr const char* kRecipient = "NodeWarRecipient";

const char* side_name(WarSide side) { return side == WarSide::Declaring ? "declaring" : "target"; }

const char* end_name(WarEndReason reason) {
    switch (reason) {
    case WarEndReason::InProgress: return "in progress";
    case WarEndReason::InvalidWar: return "invalid";
    case WarEndReason::OrgDisbanded: return "a side disbanded";
    case WarEndReason::Finished: return "finished";
    case WarEndReason::Surrender: return "surrender";
    case WarEndReason::GMForce: return "a GM ended it";
    }
    return "?";
}

}  // namespace

NodeWarService::NodeWarService(const WarCatalog& catalog, aoc::storage::INodeWarRepository* store, Hooks hooks)
    : catalog_(catalog), store_(store), hooks_(std::move(hooks)), book_(catalog) {}

bool NodeWarService::load() {
    if (!store_) return true;
    try {
        auto loaded = store_->load(hooks_.now() - catalog_.charge_recovery_seconds());
        const auto running = std::count_if(loaded.wars.begin(), loaded.wars.end(), [](const auto& w) { return w.active(); });
        spdlog::info("[NodeWar] {} wars stored, {} running; {} declaration charges spent in the last {} s",
                     loaded.wars.size(), running, loaded.charges_spent.size(), catalog_.charge_recovery_seconds());
        book_.restore(std::move(loaded.wars), std::move(loaded.charges_spent));
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[NodeWar] The stored wars could not be read: {}; no war runs until a restart reads them",
                      error.what());
        return false;
    }
}

std::string NodeWarService::describe(const NodeWar& war) const {
    const auto* record = catalog_.war(war.record);
    const auto* phase = book_.phase_of(war);
    std::string out = (record ? record->display_name : std::string("war")) + " " + to_string(war.guid) + ": " +
                      hooks_.node_name(war.declaring) + " " + std::to_string(war.declaring_score) + " - " +
                      std::to_string(war.target_score) + " " + hooks_.node_name(war.target);
    if (war.active()) out += ", " + (phase ? phase->display_name : std::string("no phase"));
    else out += ", ended (" + std::string(end_name(war.end_reason)) + ")";
    return out;
}

WarView NodeWarService::view_of(const NodeWar& war) const {
    return {&war, hooks_.node_name(war.declaring), hooks_.node_name(war.target)};
}

std::vector<WarView> NodeWarService::views_of_node(int64_t node) const {
    std::vector<WarView> out;
    for (const auto* war : book_.active_of(node)) out.push_back(view_of(*war));
    return out;
}

void NodeWarService::store(const NodeWar& war) {
    if (!store_) return;
    try {
        store_->save(war);
    } catch (const std::exception& error) {
        spdlog::error("[NodeWar] {} could not be stored: {}", to_string(war.guid), error.what());
    }
}

void NodeWarService::send_active_wars(const std::string& client_key, int64_t node) {
    hooks_.send_character(client_key, WarCodec::kActiveWarsField, WarCodec::active_wars(views_of_node(node), WarType::Node));
}

void NodeWarService::announce(const std::vector<WarChange>& changes) {
    if (changes.empty() || !hooks_.connections) return;
    const auto connections = hooks_.connections();
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto& change = changes[i];
        const auto* war = book_.find(change.guid);
        if (!war) continue;
        // When the winning point also advances a phase or ends the war in the same batch, let the trailing transition
        // store the final state and send the single ActiveWars update.
        const bool superseded = std::any_of(changes.begin() + static_cast<std::ptrdiff_t>(i + 1), changes.end(),
                                            [&](const WarChange& later) { return later.guid == change.guid; });
        if (superseded) continue;
        store(*war);
        if (change.kind == WarChange::Kind::Scored) {
            for (const auto& c : connections)
                if (war->side_of(c.citizen_node)) send_active_wars(c.client_key, c.citizen_node);
            continue;
        }
        spdlog::info("[NodeWar] {}", describe(*war));
        const auto view = view_of(*war);
        for (const auto& c : connections) {
            if (!war->side_of(c.citizen_node)) continue;
            if (change.kind == WarChange::Kind::Ended)
                hooks_.send_character(c.client_key, WarCodec::kNotifyWarEndField, WarCodec::war_end(view, WarType::Node));
            else
                hooks_.send_controller(c.client_key, WarCodec::kShowWarToastField,
                                       WarCodec::show_toast(view, change.kind == WarChange::Kind::Declared
                                                                      ? WarToastType::WarDeclaration
                                                                      : WarToastType::PhaseProgression));
            send_active_wars(c.client_key, c.citizen_node);
        }
    }
}

NodeWarService::Result NodeWarService::declare(uint64_t record, int64_t declaring, int64_t target, const std::string& by,
                                               bool require_token) {
    if (hooks_.node_name(declaring).empty() || hooks_.node_name(target).empty()) return {"both sides must be nodes of the map"};
    const auto refuse = [&](std::string why) -> Result {
        spdlog::info("[NodeWar] {}'s declaration of {:#x} by {} on {} refused: {}", by, record,
                     hooks_.node_name(declaring), hooks_.node_name(target), why);
        return {std::move(why)};
    };
    if (hooks_.node_level) {
        if (hooks_.node_level(declaring) < kMinWarNodeLevel) return refuse("the declaring node must be at least a Village");
        if (hooks_.node_level(target) < kMinWarNodeLevel) return refuse("the target node must be at least a Village");
    }
    if (hooks_.sovereign_of && declaring != target && hooks_.sovereign_of(declaring) == hooks_.sovereign_of(target))
        return refuse("a node cannot declare war on its sovereign, vassal, or fellow vassal");
    const auto now = hooks_.now();
    const auto fresh = hooks_.fresh_guid();
    if (const auto refusal = book_.check_declare(record, declaring, target, now, fresh)) return refuse(refusal->why);
    if (require_token) {
        const std::string why = hooks_.consume_war_token ? hooks_.consume_war_token(declaring, record)
                                                         : std::string("war tokens are unavailable");
        if (!why.empty()) return refuse(why);
    }
    auto declared = book_.declare(record, declaring, target, now, fresh);
    if (const auto* refusal = std::get_if<NodeWarBook::Refusal>(&declared)) return refuse(refusal->why);
    const auto guid = std::get<NodeWar>(declared).guid;
    if (store_) {
        try {
            store_->spend_charge(declaring, now);
        } catch (const std::exception& error) {
            spdlog::error("[NodeWar] {}'s spent charge could not be stored: {}", hooks_.node_name(declaring), error.what());
        }
    }
    if (hooks_.charges_changed) hooks_.charges_changed(declaring);
    spdlog::info("[NodeWar] {} declared by {}", describe(*book_.find(guid)), by);
    announce({{WarChange::Kind::Declared, guid}});
    pass();
    return {"", book_.find(guid)};
}

NodeWarService::Result NodeWarService::surrender(const WarGuid& guid, int64_t node, const std::string& by) {
    auto done = book_.surrender(guid, node, hooks_.now());
    if (const auto* refusal = std::get_if<NodeWarBook::Refusal>(&done)) return {refusal->why};
    spdlog::info("[NodeWar] {} surrendered by {} ({})", to_string(guid), hooks_.node_name(node), by);
    announce({std::get<WarChange>(done)});
    pass();
    return {"", book_.find(guid)};
}

NodeWarService::Result NodeWarService::gm_end(const WarGuid& guid, const std::string& by) {
    const auto change = book_.gm_end(guid, hooks_.now());
    if (!change) return {"no running war has that guid"};
    spdlog::info("[NodeWar] {} ended by {}", to_string(guid), by);
    announce({*change});
    pass();
    return {"", book_.find(guid)};
}

NodeWarService::Result NodeWarService::gm_advance(const WarGuid& guid, const std::string& by) {
    const auto changes = book_.gm_advance(guid, hooks_.now());
    if (changes.empty()) return {"no running war has that guid"};
    spdlog::info("[NodeWar] {} advanced by {}", to_string(guid), by);
    announce(changes);
    pass();
    return {"", book_.find(guid)};
}

NodeWarService::Result NodeWarService::gm_score(const WarGuid& guid, WarSide side, int points, const std::string& by) {
    const auto changes = book_.gm_score(guid, side, points, hooks_.now());
    if (changes.empty()) return {"no running war has that guid, or no points"};
    spdlog::info("[NodeWar] {} gave {} points to the {} side of {}", by, points, side_name(side), to_string(guid));
    announce(changes);
    pass();
    return {"", book_.find(guid)};
}

bool NodeWarService::handle_declare(const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    const auto declare_rpc = WarCodec::read_declare(data, end, pos);
    if (!declare_rpc) return false;
    const auto mayor = hooks_.mayor_of(client_key);
    if (!mayor) {
        hooks_.tell(client_key, "Only a mayor can declare a node war.");
        return true;
    }
    // A mayor's declaration always spends a war token: the client's bRequireToken is read so the RPC parses, but it is
    // not trusted (retail's own modal always sends true). Only the GM path (!nodewar declare) declares without one.
    const auto result = declare(declare_rpc->record, mayor, declare_rpc->node, client_key, /*require_token=*/true);
    if (!result.refused.empty()) hooks_.tell(client_key, "The war could not be declared: " + result.refused + ".");
    return true;
}

bool NodeWarService::handle_surrender(const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    const auto surrender_rpc = WarCodec::read_surrender(data, end, pos);
    if (!surrender_rpc) return false;
    const auto mayor = hooks_.mayor_of(client_key);
    if (!mayor) {
        hooks_.tell(client_key, "Only a mayor can surrender a node war.");
        return true;
    }
    const auto result = surrender(surrender_rpc->guid, mayor, client_key);
    if (!result.refused.empty()) hooks_.tell(client_key, "The war could not be surrendered: " + result.refused + ".");
    return true;
}

bool NodeWarService::handle_get_active(const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    const auto type = WarCodec::read_get_active(data, end, pos);
    if (!type) return false;
    int64_t node = 0;
    for (const auto& c : hooks_.connections())
        if (c.client_key == client_key) node = c.citizen_node;
    // Only node wars are kept here: a guild war or a siege asked for gets the empty list of its type.
    if (*type == WarType::Node) send_active_wars(client_key, node);
    else hooks_.send_character(client_key, WarCodec::kActiveWarsField, WarCodec::active_wars({}, *type));
    return true;
}

void NodeWarService::logged_in(const std::string& client_key, int64_t citizen_node) {
    if (!citizen_node || book_.active_of(citizen_node).empty()) return;
    hooks_.send_controller(client_key, WarCodec::kAtWarOnLoginField, WarCodec::at_war_on_login(WarType::Node));
    send_active_wars(client_key, citizen_node);
}

void NodeWarService::tick(double dt_seconds) {
    if (dt_seconds > 0) waited_ += dt_seconds;
    if (waited_ < kPassSeconds) return;
    waited_ = 0;
    pass();
}

void NodeWarService::pass() {
    announce(book_.tick(hooks_.now()));
    if (!hooks_.connections) return;
    std::map<std::string, std::vector<WarFlag>> now;
    for (const auto& c : hooks_.connections()) {
        auto flags = book_.flags_for(c.citizen_node, c.zoi_node);
        if (!flags.empty()) now[c.client_key] = std::move(flags);
    }
    // A connection whose flags changed -- taken, given, or another war's -- has its alignments sent again.
    std::vector<std::string> changed;
    for (const auto& [key, flags] : now) {
        const auto it = flags_.find(key);
        if (it == flags_.end() || it->second != flags) changed.push_back(key);
    }
    for (const auto& [key, flags] : flags_)
        if (!now.count(key)) changed.push_back(key);
    flags_ = std::move(now);
    if (hooks_.alignments_changed)
        for (const auto& key : changed) hooks_.alignments_changed(key);
}

std::vector<aoc::protocol::emit::Alignment> NodeWarService::alignments(const std::string& client_key) const {
    std::vector<aoc::protocol::emit::Alignment> out;
    const auto it = flags_.find(client_key);
    if (it == flags_.end()) return out;
    const auto instigator = hooks_.alignment_named(kInstigator), recipient = hooks_.alignment_named(kRecipient);
    for (const auto& flag : it->second) {
        const auto record = flag.side == WarSide::Declaring ? instigator : recipient;
        if (!record) continue;
        // One entry per record, every war's guid on it: a citizen at war with two nodes carries both wars.
        auto entry = std::find_if(out.begin(), out.end(), [&](const auto& a) { return a.record_id == record; });
        if (entry == out.end()) out.push_back({record, {flag.guid}});
        else entry->instances.push_back(flag.guid);
    }
    return out;
}

std::vector<uint64_t> NodeWarService::alignment_records() const {
    std::vector<uint64_t> out;
    if (!hooks_.alignment_named) return out;
    for (const auto* name : {kInstigator, kRecipient})
        if (const auto record = hooks_.alignment_named(name)) out.push_back(record);
    return out;
}

std::optional<NodeWarService::Opposed> NodeWarService::opponents(const std::string& killer_key,
                                                                 const std::string& victim_key) const {
    const auto killer = flags_.find(killer_key), victim = flags_.find(victim_key);
    if (killer == flags_.end() || victim == flags_.end()) return std::nullopt;
    for (const auto& mine : killer->second)
        for (const auto& theirs : victim->second)
            if (mine.guid == theirs.guid && mine.side != theirs.side) return Opposed{mine.guid, mine.side};
    return std::nullopt;
}

bool NodeWarService::kill(const std::string& killer_key, const std::string& victim_key) {
    const auto opposed = opponents(killer_key, victim_key);
    if (!opposed) return false;
    const auto changes = book_.kill(opposed->guid, opposed->killer_side, hooks_.now());
    if (changes.empty()) return false;
    announce(changes);
    if (changes.size() > 1) pass();
    return true;
}

}  // namespace aoc::wars
