#include "features/commissions/net/mayor_commissions.h"

#include "protocol/emit/callout_codec.h"
#include "protocol/emit/commission_board_codec.h"
#include "protocol/emit/guid_hex.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace aoc::net {

namespace emit = aoc::protocol::emit;
using aoc::world::NodeMayorCommissions;

MayorCommissions::MayorCommissions(const aoc::world::MayorCommissionCatalog& catalog, IMayorCommissionSink& sink,
                                   uint64_t seed)
    : catalog_(catalog), sink_(sink), random_(seed) {
    try {
        nodes_ = sink_.load_all();
    } catch (const std::exception& ex) {
        unavailable_ = true;
        spdlog::warn("[MayorCommissions] Stored commissions unavailable ({}); serving empty hands, refusing every 750", ex.what());
    }
}

std::array<uint32_t, 4> MayorCommissions::new_guid() {
    std::array<uint32_t, 4> guid{};
    for (auto& word : guid) word = static_cast<uint32_t>(random_());
    return guid;
}

emit::RewardInstance MayorCommissions::reward() {
    const auto& design = catalog_.reward();
    emit::RewardInstance out;
    const auto created = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    for (const auto& item : design.items) {
        emit::PlainItemWireState wire;
        wire.instance.id = emit::GuidHex::format(new_guid());
        wire.instance.variant.item_id = item.item;
        wire.instance.quantity = item.quantity;
        wire.quantity = item.quantity;
        wire.quality = item.quality;
        wire.creation_time = created;
        out.items.push_back(std::move(wire));
    }
    out.node_experience = design.node_experience;
    out.guild_experience = design.guild_experience;
    for (const auto& entry : design.experience) out.experience.push_back({{entry.id, entry.type}, entry.amount});
    for (const auto& source : design.sources) out.sources.push_back({source.id, source.type});
    return out;
}

void MayorCommissions::retire(NodeMayorCommissions& state, std::vector<aoc::world::MayorActiveCommission>::iterator active,
                              int64_t now) {
    // The commission leaves the board for its cooldown, marked completed (the 228's FNodeMayorCommissionCooldown.bCompleted,
    // client type layout). Inferred: nothing captured shows it, and the cooldown runs from now, not from the
    // Expiration an unfinished one cools from (issue #213: at 100/100 the card used to stay for the rest of its 48 h and refuse
    // every 382).
    const auto record = active->record;
    state.cooling.push_back({record, now + catalog_.terms(record).cooldown_seconds, true});
    state.active.erase(active);
    // Its node reward (CommissionData.RewardId -> t215 NodeMods): each modification stands its FNodeModDuration from now. Inferred:
    // a mod the node holds already (another commission of the same reward) is extended, not stacked.
    if (rewards_)
        for (const auto& grant : rewards_->grants(catalog_.node_reward(record))) {
            const auto until = now + grant.duration_seconds;
            const auto held = std::find_if(state.boons.begin(), state.boons.end(), [&](const auto& b) { return b.mod == grant.mod; });
            if (held == state.boons.end()) state.boons.push_back({grant.mod, until});
            else held->until = std::max(held->until, until);
        }
    // A reward that names a war (MCOM_War_NodeReward, the five War Preparations') gives the node one token of it (FNodeData.WarTokens):
    // retail's node summaries list one AvailableWars entry per token, 11 of GLB_WAR_EVT_TerritoryControl at Joeva (aoc_map_open.pcap).
    // Inferred: one token a finished commission (docs/mayor-commissions.md "War tokens"). AOC_MAYOR_WAR_TOKENS=0 gives none.
    if (rewards_ && war_tokens_on_)
        if (const auto war = rewards_->war_token(catalog_.node_reward(record))) state.war_tokens.push_back({war, now});
}

NodeMayorCommissions& MayorCommissions::advance(int64_t node, int64_t now) {
    auto& state = nodes_[node];
    if (unavailable_) return state;  // the stored state is unknown: never draw over it
    const auto& terms = catalog_.terms();
    bool changed = false;
    for (auto it = state.active.begin(); it != state.active.end();) {
        // An entry already at its count -- stored 100/100 by a server that left it on the board (issue #213) -- is retired as a
        // completion would retire it, whether or not its Expiration has passed. Its cooldown and node boons run from now, the
        // time it is found (inferred: the time it reached the count is not stored).
        const auto count = catalog_.completion_count(it->record);
        if (count > 0 && it->completions >= count) {
            const auto record = it->record;
            retire(state, it, now);
            spdlog::info("[MayorCommissions] {:#x} {:#x} found at its count on load: retired, completed, cooling until {}",
                         static_cast<uint64_t>(node), record, state.cooling.back().cooldown_end);
            it = state.active.begin();  // `retire` erased from the vector
            changed = true;
            continue;
        }
        if (it->expiration > now) {
            ++it;
            continue;
        }
        // Each record cools for its own Cooldown (a War one 72 h, the rest 6 h).
        const auto cooldown_end = it->expiration + catalog_.terms(it->record).cooldown_seconds;
        state.cooling.push_back({it->record, cooldown_end});
        spdlog::info("[MayorCommissions] {:#x} {:#x} expired, cooling until {}", static_cast<uint64_t>(node), it->record,
                     cooldown_end);
        it = state.active.erase(it);
        changed = true;
    }
    const auto cooling_before = state.cooling.size();
    std::erase_if(state.cooling, [now](const auto& c) { return c.cooldown_end <= now; });
    changed |= state.cooling.size() != cooling_before;
    if (rewards_) {
        // A spent war token only stays while a completed cooling row from that `granted_at` still stands (so
        // `give_missing_war_tokens` never re-grants it on restart). Once that cooling row expires, drop the spent marker.
        const auto tokens_before = state.war_tokens.size();
        std::erase_if(state.war_tokens, [&](const auto& t) {
            if (!t.spent) return false;
            return std::none_of(state.cooling.begin(), state.cooling.end(), [&](const auto& c) {
                return c.completed && rewards_->war_token(catalog_.node_reward(c.record)) == t.war &&
                       c.cooldown_end - catalog_.terms(c.record).cooldown_seconds == t.granted_at;
            });
        });
        changed |= state.war_tokens.size() != tokens_before;
    }
    // A hand stored before a record was marked bDisabled keeps no offer of it, nor of one this server does not play (#1660).
    const auto hand_before = state.hand.size();
    std::erase_if(state.hand, [this](uint64_t id) { return catalog_.disabled(id) || !catalog_.played(id); });
    changed |= state.hand.size() != hand_before;
    const auto boons_before = state.boons.size();
    std::erase_if(state.boons, [now](const auto& b) { return b.until <= now; });
    changed |= state.boons.size() != boons_before;

    const auto pool = catalog_.pool(node, sink_.node_level(node));
    const bool due = state.hand_refilled_at == 0 || now >= state.hand_refilled_at + terms.hand_refresh_seconds;
    if (due && pool.hand_slots > 0 && !pool.ids.empty()) {
        // What is bought or cooling is not dealt again (docs/mayor-commissions.md "Hand": inferred), nor what this server
        // does not play: no player could take it, and buying it would spend the treasury for nothing (#1660).
        std::vector<uint64_t> candidates;
        for (const auto id : pool.ids) {
            if (!catalog_.played(id)) continue;
            const auto held = [id](const auto& entry) { return entry.record == id; };
            if (std::none_of(state.active.begin(), state.active.end(), held) &&
                std::none_of(state.cooling.begin(), state.cooling.end(), held))
                candidates.push_back(id);
        }
        std::shuffle(candidates.begin(), candidates.end(), random_);
        candidates.resize(std::min<size_t>(candidates.size(), static_cast<size_t>(pool.hand_slots)));
        state.hand = std::move(candidates);
        state.hand_refilled_at = now;
        changed = true;
        spdlog::info("[MayorCommissions] {:#x} hand drawn: {} of {} in the pool", static_cast<uint64_t>(node), state.hand.size(),
                     pool.ids.size());
    }
    if (changed) save(node, "state");
    return state;
}

bool MayorCommissions::save(int64_t node, const char* what) {
    try {
        sink_.save(node, nodes_[node]);
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[MayorCommissions] {:#x}: the {} could not be stored: {}", static_cast<uint64_t>(node), what, ex.what());
        return false;
    }
}

NodeMayorCommissions MayorCommissions::state(int64_t node) {
    return advance(node, static_cast<int64_t>(sink_.now_seconds()));
}

std::vector<aoc::world::MayorActiveCommission> MayorCommissions::board(int64_t node) {
    // Read only: a player's F must not draw the node a hand nor write its state (tick() moves the expired ones to cooling,
    // and the mayor's 804 draws), so an expired one is left out here rather than moved.
    std::vector<aoc::world::MayorActiveCommission> out;
    const auto it = nodes_.find(node);
    if (unavailable_ || it == nodes_.end()) return out;
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    for (const auto& active : it->second.active)
        if (active.expiration > now) out.push_back(active);
    return out;
}

std::optional<NodeMayorCommissions> MayorCommissions::staged_completion(int64_t node, const std::array<uint32_t, 4>& instance,
                                                                       int32_t completion_count) {
    const auto it = nodes_.find(node);
    if (unavailable_ || it == nodes_.end()) return std::nullopt;
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    auto next = it->second;
    for (auto active = next.active.begin(); active != next.active.end(); ++active) {
        if (active->instance_guid != instance) continue;
        if (active->expiration <= now || active->completions >= completion_count) return std::nullopt;
        if (++active->completions < completion_count) return next;
        // The count is reached: the commission is retired (see `retire`).
        retire(next, active, now);
        return next;
    }
    return std::nullopt;
}

void MayorCommissions::adopt(int64_t node, NodeMayorCommissions state) {
    auto& held = nodes_[node];
    for (const auto& boon : state.boons) {
        if (std::find(held.boons.begin(), held.boons.end(), boon) != held.boons.end()) continue;
        const auto* mod = rewards_ ? rewards_->mod(boon.mod) : nullptr;
        spdlog::info("[MayorCommissions] {:#x}: node boon {} until {}", static_cast<uint64_t>(node),
                     mod ? mod->name : fmt::format("{:#x}", boon.mod), boon.until);
    }
    const auto unspent = [](const NodeMayorCommissions& s) {
        return static_cast<size_t>(std::count_if(s.war_tokens.begin(), s.war_tokens.end(), [](const auto& t) { return !t.spent; }));
    };
    const auto held_before = unspent(held);
    const auto held_after = unspent(state);
    for (size_t i = held.war_tokens.size(); i < state.war_tokens.size(); ++i) {
        const auto& token = state.war_tokens[i];
        if (token.spent) continue;
        const auto name = rewards_ ? rewards_->war_name(token.war) : std::string{};
        spdlog::info("[MayorCommissions] {:#x}: war token {} ({} held)", static_cast<uint64_t>(node),
                     name.empty() ? fmt::format("{:#x}", token.war) : name, held_after);
    }
    held = std::move(state);
    // The node summary's AvailableWars changed (GameServer pushes it to whoever holds it).
    if (held_after != held_before && war_tokens_changed_) war_tokens_changed_(node);
}

size_t MayorCommissions::give_missing_war_tokens() {
    if (unavailable_ || !rewards_ || !war_tokens_on_) return 0;
    size_t given = 0;
    for (auto& [node, state] : nodes_) {
        // The completions the cooling entries show, by the war their reward names and the time `retire` ran (its `now`).
        std::map<std::pair<uint64_t, int64_t>, size_t> owed;
        for (const auto& cooling : state.cooling) {
            if (!cooling.completed) continue;
            if (const auto war = rewards_->war_token(catalog_.node_reward(cooling.record)))
                ++owed[{war, cooling.cooldown_end - catalog_.terms(cooling.record).cooldown_seconds}];
        }
        if (owed.empty()) continue;
        // A token of the same war granted at that time is the one that completion gave (two finished at one `now`, two tokens),
        // whether still available or already spent on a declared war.
        for (const auto& token : state.war_tokens)
            if (const auto it = owed.find({token.war, token.granted_at}); it != owed.end() && it->second > 0) --it->second;
        auto next = state;
        for (const auto& [at, count] : owed)
            for (size_t i = 0; i < count; ++i) next.war_tokens.push_back({at.first, at.second});
        const auto added = next.war_tokens.size() - state.war_tokens.size();
        if (!added) continue;
        std::stable_sort(next.war_tokens.begin(), next.war_tokens.end(),
                         [](const auto& a, const auto& b) { return a.granted_at < b.granted_at; });  // oldest first
        try {
            sink_.save(node, next);
        } catch (const std::exception& ex) {
            spdlog::warn("[MayorCommissions] {:#x}: the {} war token(s) of the War Preparations finished before they were given "
                         "could not be stored: {}", static_cast<uint64_t>(node), added, ex.what());
            continue;
        }
        state = std::move(next);
        given += added;
        const auto available = std::count_if(state.war_tokens.begin(), state.war_tokens.end(), [](const auto& t) { return !t.spent; });
        const auto name = rewards_->war_name(state.war_tokens.back().war);
        spdlog::info("[MayorCommissions] {:#x}: {} war token(s) given for the War Preparations finished before this server gave "
                     "them ({} {} held)", static_cast<uint64_t>(node), added, available,
                     name.empty() ? fmt::format("{:#x}", state.war_tokens.back().war) : name);
    }
    return given;
}

std::vector<int64_t> MayorCommissions::war_tokens(int64_t node) const {
    std::vector<int64_t> out;
    const auto it = nodes_.find(node);
    if (unavailable_ || !war_tokens_on_ || it == nodes_.end()) return out;
    for (const auto& token : it->second.war_tokens)
        if (!token.spent) out.push_back(static_cast<int64_t>(token.war));
    return out;
}

std::string MayorCommissions::consume_war_token(int64_t node, uint64_t war_record) {
    if (unavailable_) return "the stored mayoral commissions are unavailable";
    if (!war_tokens_on_) return "war tokens are disabled on this server";
    const auto held_it = nodes_.find(node);
    if (held_it == nodes_.end()) return "that node holds no war token for this war";
    auto next = held_it->second;
    const auto token_it = std::find_if(next.war_tokens.begin(), next.war_tokens.end(),
                                       [war_record](const auto& t) { return !t.spent && t.war == war_record; });
    if (token_it == next.war_tokens.end()) return "that node holds no war token for this war";
    const auto granted_at = token_it->granted_at;
    const auto cooling_owed = rewards_ ? std::count_if(next.cooling.begin(), next.cooling.end(), [&](const auto& c) {
        return c.completed && rewards_->war_token(catalog_.node_reward(c.record)) == war_record &&
               c.cooldown_end - catalog_.terms(c.record).cooldown_seconds == granted_at;
    }) : 0;
    const auto already_spent = std::count_if(next.war_tokens.begin(), next.war_tokens.end(), [&](const auto& t) {
        return t.spent && t.war == war_record && t.granted_at == granted_at;
    });
    if (!rewards_ || already_spent < cooling_owed) token_it->spent = true;
    else next.war_tokens.erase(token_it);
    try {
        sink_.save(node, next);
    } catch (const std::exception& ex) {
        spdlog::warn("[MayorCommissions] {:#x}: spent war token {:#x} could not be stored: {}",
                     static_cast<uint64_t>(node), war_record, ex.what());
        return std::string("the war token could not be spent: ") + ex.what();
    }
    const auto remaining = std::count_if(next.war_tokens.begin(), next.war_tokens.end(), [](const auto& t) { return !t.spent; });
    held_it->second = std::move(next);
    const auto name = rewards_ ? rewards_->war_name(war_record) : std::string{};
    spdlog::info("[MayorCommissions] {:#x}: war token {} spent ({} held)", static_cast<uint64_t>(node),
                 name.empty() ? fmt::format("{:#x}", war_record) : name, remaining);
    if (war_tokens_changed_) war_tokens_changed_(node);
    return {};
}

std::map<int64_t, std::vector<aoc::world::MayorNodeBoon>> MayorCommissions::standing_boons() {
    std::map<int64_t, std::vector<aoc::world::MayorNodeBoon>> out;
    if (unavailable_) return out;
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    for (const auto& [node, state] : nodes_)
        for (const auto& boon : state.boons)
            if (boon.until > now) out[node].push_back(boon);
    return out;
}

MayorCommissions::GmStart MayorCommissions::gm_start(int64_t node, uint64_t record,
                                                    const std::function<bool(uint64_t)>& playable) {
    GmStart out;
    if (unavailable_) {
        out.refusal = "the stored mayoral commissions are unavailable";
        return out;
    }
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    auto& state = advance(node, now);
    const auto pool = catalog_.pool(node, sink_.node_level(node));
    if (pool.slots <= 0) {
        out.refusal = "the node has no commission slot at its level (a Village has 6)";
        return out;
    }
    const auto free = pool.slots - static_cast<int64_t>(state.active.size());
    if (free <= 0) {
        out.refusal = "every one of its " + std::to_string(pool.slots) + " slots is taken";
        return out;
    }
    const auto running = [&state](uint64_t id) {
        return std::any_of(state.active.begin(), state.active.end(), [id](const auto& a) { return a.record == id; });
    };
    std::vector<uint64_t> chosen;
    if (record) {
        if (!std::binary_search(pool.ids.begin(), pool.ids.end(), record)) {
            out.refusal = "it is not in the node's pool";
            return out;
        }
        if (running(record)) {
            out.refusal = "it runs there already";
            return out;
        }
        chosen.push_back(record);
    } else {
        for (const auto id : pool.ids) {
            const bool cooling =
                std::any_of(state.cooling.begin(), state.cooling.end(), [id](const auto& c) { return c.record == id; });
            if (!running(id) && !cooling && playable(id)) chosen.push_back(id);
        }
        std::shuffle(chosen.begin(), chosen.end(), random_);
        chosen.resize(std::min<size_t>(chosen.size(), static_cast<size_t>(free)));
        if (chosen.empty()) {
            out.refusal = "none of its pool is free to start and played by this server";
            return out;
        }
    }
    auto next = state;
    for (const auto id : chosen) {
        std::erase(next.hand, id);
        std::erase_if(next.cooling, [id](const auto& c) { return c.record == id; });
        next.active.push_back({new_guid(), id, now + catalog_.terms(id).expiration_seconds, 0, false});
    }
    try {
        sink_.save(node, next);
    } catch (const std::exception& ex) {
        out.refusal = std::string("it could not be stored: ") + ex.what();
        return out;
    }
    state = std::move(next);
    out.started = std::move(chosen);
    spdlog::info("[MayorCommissions] {:#x}: a game master starts {} commission(s) without the treasury ({} active of {})",
                 static_cast<uint64_t>(node), out.started.size(), state.active.size(), pool.slots);
    return out;
}

MayorCommissions::GmFinish MayorCommissions::gm_finish(int64_t node) {
    GmFinish out;
    if (unavailable_) {
        out.refusal = "the stored mayoral commissions are unavailable";
        return out;
    }
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    auto next = advance(node, now);
    const auto boons_before = next.boons;
    const auto tokens_before = next.war_tokens.size();
    for (auto it = next.active.begin(); it != next.active.end();) {
        const auto count = catalog_.completion_count(it->record);
        if (count <= 0 || it->expiration <= now) {
            ++it;
            continue;
        }
        it->completions = count;
        out.finished.push_back(it->record);
        retire(next, it, now);
        it = next.active.begin();  // `retire` erased from the vector; the ones before were skipped and are again
    }
    // What is left running has no known count (`advance` moved the expired ones to cooling): a record of the pool with no row,
    // which the hand deals and a 750 buys like any other.
    for (const auto& active : next.active)
        if (catalog_.completion_count(active.record) <= 0) out.countless.push_back(active.record);
    if (out.finished.empty()) {
        out.refusal = out.countless.empty()
                          ? "no bought commission runs there (start one: !mayorcom <node> <commission>)"
                          : std::to_string(out.countless.size()) +
                                " commission(s) run there, but this server knows no completion count for them (no row)";
        return out;
    }
    for (const auto& boon : next.boons)
        if (std::find(boons_before.begin(), boons_before.end(), boon) == boons_before.end()) out.boons.push_back(boon);
    const auto unspent_before = static_cast<size_t>(
        std::count_if(next.war_tokens.begin(), next.war_tokens.begin() + static_cast<std::ptrdiff_t>(tokens_before),
                      [](const auto& t) { return !t.spent; }));
    out.war_tokens.assign(next.war_tokens.begin() + static_cast<std::ptrdiff_t>(tokens_before), next.war_tokens.end());
    out.war_tokens_held = static_cast<size_t>(
        std::count_if(next.war_tokens.begin(), next.war_tokens.end(), [](const auto& t) { return !t.spent; }));
    try {
        sink_.save(node, next);
    } catch (const std::exception& ex) {
        out.finished.clear();
        out.boons.clear();
        out.war_tokens.clear();
        out.war_tokens_held = unspent_before;
        out.refusal = std::string("it could not be stored: ") + ex.what();
        return out;
    }
    adopt(node, std::move(next));
    spdlog::info("[MayorCommissions] {:#x}: a game master finishes {} commission(s) at their count ({} node boon(s) given or "
                 "extended, {} war token(s) given; {} left running with no known count)",
                 static_cast<uint64_t>(node), out.finished.size(), out.boons.size(), out.war_tokens.size(), out.countless.size());
    return out;
}

MayorCommissions::GmGrant MayorCommissions::gm_grant_war_token(int64_t node) {
    GmGrant out;
    if (unavailable_) {
        out.refusal = "the stored mayoral commissions are unavailable";
        return out;
    }
    if (!war_tokens_on_) {
        out.refusal = "AOC_MAYOR_WAR_TOKENS=0: no war token is given or listed";
        return out;
    }
    const auto wars = rewards_ ? rewards_->wars() : std::vector<uint64_t>{};
    if (wars.empty()) {
        out.refusal = rewards_ ? "no node reward names a war" : "the node rewards are not loaded (design/mayor-node-rewards.json)";
        return out;
    }
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    auto next = advance(node, now);
    next.war_tokens.push_back({wars.front(), now});
    try {
        sink_.save(node, next);
    } catch (const std::exception& ex) {
        out.refusal = std::string("it could not be stored: ") + ex.what();
        return out;
    }
    out.war = wars.front();
    out.held = static_cast<size_t>(
        std::count_if(next.war_tokens.begin(), next.war_tokens.end(), [](const auto& t) { return !t.spent; }));
    adopt(node, std::move(next));  // logs the token
    return out;
}

void MayorCommissions::request_hand(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t mayor_node) {
    if (!mayor_node) {
        spdlog::warn("[MayorCommissions] {}: 804 refused, the sender is not a mayor", client_key);
        return;
    }
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    const auto& state = advance(mayor_node, now);
    emit::NodeMayorCommissionData data;
    data.node = mayor_node;
    for (const auto record : state.hand) data.hand.push_back({record, reward()});
    for (const auto& a : state.active) {
        emit::MayorActiveCommission active;
        active.instance_guid = a.instance_guid;
        active.record = a.record;
        active.expiration_time = a.expiration;
        active.completions = a.completions;
        active.supercharged = a.supercharged;
        active.reward = reward();
        data.active.push_back(std::move(active));
    }
    for (const auto& c : state.cooling) data.cooling.push_back({c.record, c.cooldown_end, c.completed, false});
    data.slot_count = catalog_.pool(mayor_node, sink_.node_level(mayor_node)).slots;
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::MayorCommissionCodec::kHandField,
                                   emit::MayorCommissionCodec::hand_reply(data)))
        spdlog::warn("[MayorCommissions] The hand of {:#x} could not be sent to {}", static_cast<uint64_t>(mayor_node), client_key);
    else
        spdlog::info("[MayorCommissions] {:#x} hand {} / active {} / cooling {} / slots {} -> {}", static_cast<uint64_t>(mayor_node),
                     data.hand.size(), data.active.size(), data.cooling.size(), data.slot_count, client_key);
}

void MayorCommissions::purchase(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count, size_t pos) {
    const auto record = emit::MayorCommissionCodec::read_purchase(data, bit_count, pos);
    if (!record) {
        spdlog::warn("[MayorCommissions] {}: 750 refused, the parameter cannot be read", client_key);
        return;
    }
    const auto refuse = [&](const char* why) {
        spdlog::warn("[MayorCommissions] {}: 750 for {:#x} refused, {}", client_key, *record, why);
    };
    if (!mayor_node) return refuse("the sender is not a mayor");
    if (unavailable_) return refuse("the stored commissions are unavailable");
    if (!catalog_.played(*record)) return refuse("it has no row in design/commissions.json, so no player could take it");
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    auto& state = advance(mayor_node, now);
    const auto in_hand = std::find(state.hand.begin(), state.hand.end(), *record);
    if (in_hand == state.hand.end()) return refuse("it is not in the hand");
    const auto pool = catalog_.pool(mayor_node, sink_.node_level(mayor_node));
    if (static_cast<int64_t>(state.active.size()) >= pool.slots) return refuse("no active slot is free");
    // The record's own MoneyCost and Expiration (a War one 500000 copper for 24 h, the rest 50000 for 48 h).
    const auto terms = catalog_.terms(*record);
    const auto cost = terms.money_cost;
    if (sink_.treasury_copper(mayor_node) < cost) return refuse("the treasury holds less than the cost");

    // The new state and the price are ONE transaction: a crash or a failed store can neither take the copper without
    // the commission nor give the commission without the copper. Memory takes the new state after the commit.
    auto next = state;
    next.hand.erase(std::find(next.hand.begin(), next.hand.end(), *record));
    next.active.push_back({new_guid(), *record, now + terms.expiration_seconds, 0, false});
    try {
        sink_.save_purchase(mayor_node, next, cost);
    } catch (const std::exception& ex) {
        spdlog::warn("[MayorCommissions] {:#x}: the purchase could not be stored: {}", static_cast<uint64_t>(mayor_node),
                     ex.what());
        return refuse("it could not be stored, the treasury is unchanged");
    }
    state = std::move(next);
    spdlog::info("[MayorCommissions] {:#x} bought {:#x} for {} copper, expires {} ({} active)", static_cast<uint64_t>(mayor_node),
                 *record, cost, state.active.back().expiration, state.active.size());
}

std::vector<emit::MayoralCommissionClientData> MayorCommissions::client_list(int64_t node) {
    // board(): read only, so a player's F neither draws the node a hand nor stores its state.
    std::vector<emit::MayoralCommissionClientData> list;
    for (const auto& a : board(node)) {
        emit::MayoralCommissionClientData entry;
        entry.record = a.record;
        entry.instance_guid = a.instance_guid;
        entry.supercharged = a.supercharged;
        entry.completions = a.completions;
        entry.expiration = a.expiration;
        entry.reward = reward();
        list.push_back(std::move(entry));
    }
    return list;
}

bool MayorCommissions::open_board(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node,
                                  bool with_dialog) {
    return open_board(cs, addr, client_key, node, client_list(node), with_dialog);
}

bool MayorCommissions::open_board(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node,
                                  const std::vector<emit::MayoralCommissionClientData>& list, bool with_dialog) {
    const auto parameters = emit::MayorCommissionCodec::commission_list(node, list);
    const bool sent = sink_.send_controller_rpc(cs, addr, client_key, emit::MayorCommissionCodec::kListField, parameters);
    // The 190 follows only a 229 that went; it carries no parameter (CommissionBoardCodec::open_board_dialog_parameters).
    const bool dialog = sent && with_dialog &&
                        sink_.send_controller_rpc(cs, addr, client_key, emit::CommissionBoardCodec::kClientOpenCommissionBoardDialog,
                                                  emit::CommissionBoardCodec::open_board_dialog_parameters());
    spdlog::info("[MayorCommissions] {} presses F on {:#x}'s Mayoral board: ClientReceiveMayoralCommissions (229) {} with {} "
                 "commission(s), {} parameter bits; ClientOpenCommissionBoardDialog (190) {}", client_key,
                 static_cast<uint64_t>(node), sent ? "sent" : "NOT sent", list.size(), parameters.bit_pos(),
                 !with_dialog ? "off (AOC_MAYORAL_BOARD_DIALOG=0)" : dialog ? "sent" : "NOT sent");
    return sent;
}

void MayorCommissions::tick() {
    const auto now = static_cast<int64_t>(sink_.now_seconds());
    std::vector<int64_t> due;
    for (const auto& [node, state] : nodes_)
        if (std::any_of(state.active.begin(), state.active.end(),
                        [&](const auto& a) {
                            const auto count = catalog_.completion_count(a.record);
                            return a.expiration <= now || (count > 0 && a.completions >= count);
                        }) ||
            std::any_of(state.cooling.begin(), state.cooling.end(), [now](const auto& c) { return c.cooldown_end <= now; }) ||
            std::any_of(state.boons.begin(), state.boons.end(), [now](const auto& b) { return b.until <= now; }))
            due.push_back(node);
    for (const auto node : due) advance(node, now);
}

}  // namespace aoc::net
